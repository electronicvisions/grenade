#include "grenade/vx/network/abstract/mapped_topology_rewrite/populations_per_chip.h"

#include "grenade/common/connection_on_executor.h"
#include "grenade/common/execution_instance_id.h"
#include "grenade/common/execution_instance_on_executor.h"
#include "grenade/common/inter_topology_hyper_edge/population.h"
#include "grenade/common/linked_topology.h"
#include "grenade/common/multi_index_sequence/cuboid.h"
#include "grenade/common/multi_index_sequence/list.h"
#include "grenade/common/multi_index_sequence_dimension_unit/cell_on_population.h"
#include "grenade/common/population.h"
#include "grenade/common/topology_rewrite/population.h"
#include "hate/math.h"
#include <memory>

namespace grenade::vx::network::abstract {

PopulationsPerChipTopologyRewrite::PopulationsPerChipTopologyRewrite(
    PlacementResult& placement_result,
    std::map<grenade::vx::common::ChipOnConnection, grenade::common::ConnectionOnExecutor>
        chip_connections,
    std::shared_ptr<grenade::common::LinkedTopology> topology) :
    TopologyRewrite(std::move(topology)),
    m_placement_result(placement_result),
    m_chip_connections(std::move(chip_connections))
{
}

void PopulationsPerChipTopologyRewrite::operator()() const
{
	// Copy all population vertex descriptors
	std::set<grenade::common::VertexOnTopology> all_population_vertices;
	for (auto const& vertex_descriptor : get_topology().vertices()) {
		if (auto const ptr = dynamic_cast<grenade::common::Population const*>(
		        &(get_topology().get(vertex_descriptor)));
		    ptr) {
			all_population_vertices.insert(vertex_descriptor);
		}
	}

	std::map<
	    grenade::common::VertexOnTopology,
	    std::map<
	        grenade::common::ExecutionInstanceOnExecutor,
	        std::map<grenade::vx::common::ChipOnConnection, std::set<size_t>>>>
	    neuron_indices_per_vertex_per_execution_instance_per_chip;

	for (auto const& [execution_instance, execution_instance_placement_result] :
	     m_placement_result.chips) {
		for (auto const& [chip, chip_placement_result] : execution_instance_placement_result) {
			for (auto const& [vertex_descriptor, neuron_mapping] :
			     chip_placement_result.neuron_anchors) {
				if (!all_population_vertices.contains(vertex_descriptor)) {
					throw std::logic_error("Neuron anchors for a vertex given which is not a "
					                       "population on given topology.");
				}
				for (auto const& [neuron_index, _] : neuron_mapping) {
					neuron_indices_per_vertex_per_execution_instance_per_chip[vertex_descriptor]
					                                                         [execution_instance]
					                                                         [chip]
					                                                             .insert(
					                                                                 neuron_index);
				}
			}
		}
	}
	for (auto const& [vertex_descriptor, neuron_indices_per_execution_instance_per_chip] :
	     neuron_indices_per_vertex_per_execution_instance_per_chip) {
		for (auto const& [execution_instance, neuron_indices_per_chip] :
		     neuron_indices_per_execution_instance_per_chip) {
			auto const& population = dynamic_cast<grenade::common::Population const&>(
			    get_topology().get(vertex_descriptor));

			// get reference population vertex descriptor
			std::unordered_set<
			    typename grenade::common::LinkedTopology::ReferenceGraph::VertexDescriptor>
			    old_references;
			for (auto const& link :
			     get_topology().inter_graph_hyper_edges_by_linked(vertex_descriptor)) {
				auto const& references = get_topology().references(link);
				assert(references.size() == 1);
				old_references.insert(references.at(0));
			}
			assert(old_references.size() == 1);
			auto const& old_reference = *old_references.begin();

			// Create shapes of new populations and corresponding connections for each new
			// population.
			auto const& population_shape = population.get_shape();
			std::vector<std::unique_ptr<grenade::common::MultiIndexSequence>> new_population_shapes;
			std::vector<grenade::common::ConnectionOnExecutor> connections_on_executor;
			for (auto const& [chip, neuron_indices] : neuron_indices_per_chip) {
				std::vector<grenade::common::MultiIndex> multi_neuron_indices;
				multi_neuron_indices.reserve(neuron_indices.size());
				for (auto const& neuron_index : neuron_indices) {
					multi_neuron_indices.push_back(grenade::common::MultiIndex({neuron_index}));
				}
				std::vector<
				    dapr::PropertyHolder<grenade::common::MultiIndexSequence::DimensionUnit>>
				    new_dimension_units;
				new_dimension_units.push_back(grenade::common::CellOnPopulationDimensionUnit());
				grenade::common::ListMultiIndexSequence new_indices(multi_neuron_indices);
				new_indices.set_dimension_units(std::move(new_dimension_units));

				auto new_shape = population_shape.subset_restriction(new_indices);
				new_population_shapes.push_back(std::move(new_shape));

				connections_on_executor.push_back(m_chip_connections.at(chip));
			}

			grenade::common::PopulationTopologyRewrite(
			    vertex_descriptor, old_reference, std::move(new_population_shapes),
			    std::move(connections_on_executor), m_topology)();

			// Rewrite placement result with new vertex descriptors of population splits.
			for (auto const& inter_topology_hyper_edge :
			     get_topology().inter_graph_hyper_edges_by_reference(old_reference)) {
				auto const& links = get_topology().links(inter_topology_hyper_edge);
				assert(
				    std::next(links.begin()) ==
				    links.end()); // Each hyper edge only links to a single split.
				auto const& link = *links.begin();
				std::set<size_t> neuron_indices_link;
				for (auto const& neuron_index :
				     dynamic_cast<grenade::common::Population const&>(m_topology->get(link))
				         .get_shape()
				         .get_elements()) {
					neuron_indices_link.insert(neuron_index.value.at(0));
				}


				std::optional<grenade::vx::common::ChipOnConnection> link_chip;
				for (auto const& [chip, chip_neuron_indices] : neuron_indices_per_chip) {
					if (chip_neuron_indices == neuron_indices_link) {
						link_chip = chip;
						break;
					}
				}

				if (!link_chip) {
					throw std::logic_error(
					    "Split of neuron indices of split up population does not "
					    "match any split in the placement result.");
				}

				auto tmp_anchors = m_placement_result.chips.at(execution_instance)
				                       .at(link_chip.value())
				                       .neuron_anchors.at(vertex_descriptor);
				m_placement_result.chips.at(execution_instance)
				    .at(link_chip.value())
				    .neuron_anchors.erase(vertex_descriptor);
				m_placement_result.chips.at(execution_instance)
				    .at(link_chip.value())
				    .neuron_anchors.emplace(link, std::move(tmp_anchors));
			}
		}
	}
}

} // namespace grenade::vx::network/abstract

#include "grenade/vx/network/abstract/mapped_topology_rewrite/population_chip_transition.h"

#include "grenade/common/connection_on_executor.h"
#include "grenade/common/execution_instance_id.h"
#include "grenade/common/execution_instance_on_executor.h"
#include "grenade/common/inter_topology_hyper_edge/population.h"
#include "grenade/common/linked_topology.h"
#include "grenade/common/multi_index_sequence/cuboid.h"
#include "grenade/common/multi_index_sequence/list.h"
#include "grenade/common/population.h"
#include "grenade/common/projection.h"
#include "grenade/common/projection_connector/sequence.h"
#include "grenade/common/topology_rewrite/population.h"
#include "grenade/vx/network/abstract/population_cell/external_source.h"
#include "grenade/vx/network/abstract/projection_synapse/uncalibrated.h"
#include "hate/math.h"
#include <memory>

#include "grenade/common/multi_index_sequence_dimension_unit/cell_on_population.h"
#include "grenade/common/multi_index_sequence_dimension_unit/compartment_on_neuron.h"

namespace grenade::vx::network::abstract {

PopulationChipTransitionTopologyRewrite::PopulationChipTransitionTopologyRewrite(
    PlacementResult& placement_result, std::shared_ptr<grenade::common::LinkedTopology> topology) :
    TopologyRewrite(std::move(topology)), m_placement_result(placement_result)
{
}

void PopulationChipTransitionTopologyRewrite::operator()() const
{
	// Collect all chips on which a population is used.
	std::map<grenade::common::VertexOnTopology, std::set<grenade::vx::common::ChipOnConnection>>
	    population_chips;
	for (auto const& [_, execution_instance_placement_result] : m_placement_result.chips) {
		for (auto const& [chip, chip_placement_result] : execution_instance_placement_result) {
			for (auto const& [vertex_descriptor, _] : chip_placement_result.neuron_anchors) {
				population_chips[vertex_descriptor].insert(chip);
			}
		}
	}

	for (auto const& [vertex_descriptor, chips] : population_chips) {
		// If PopulationsPerChipTopologyRewrite was done before this should only be a single
		// chip per population.
		assert(chips.size() == 1);

		auto const& source =
		    dynamic_cast<grenade::common::Population const&>(get_topology().get(vertex_descriptor));

		auto const& source_chip = *chips.begin();

		// Copy edge descriptors because edges might be deleted in the following loop.
		std::vector<grenade::common::EdgeOnTopology> out_edge_descriptors{
		    get_topology().out_edges(vertex_descriptor).begin(),
		    get_topology().out_edges(vertex_descriptor).end()};
		for (auto const& out_edge_descriptor : out_edge_descriptors) {
			auto const& target_descriptor = get_topology().target(out_edge_descriptor);
			if (auto const* projection = dynamic_cast<grenade::common::Projection const*>(
			        &get_topology().get(target_descriptor));
			    projection) {
				for (auto const& projection_out_edge_descriptor :
				     get_topology().out_edges(target_descriptor)) {
					auto const& target_population_descriptor =
					    get_topology().target(projection_out_edge_descriptor);
					if (auto const* target_population =
					        dynamic_cast<grenade::common::Population const*>(
					            &get_topology().get(target_population_descriptor));
					    target_population) {
						// If PopulationsPerChipTopologyRewrite was done before this should only
						// be a single chip per population.
						assert(population_chips.at(target_population_descriptor).size() == 1);

						auto const& target_chip =
						    *population_chips.at(target_population_descriptor).begin();
						auto const& target_time_domain = target_population->get_time_domain();
						auto const& target_execution_instance =
						    target_population->get_execution_instance_on_executor();

						if (source_chip == target_chip) {
							continue;
						}

						auto out_edge = get_topology().get(out_edge_descriptor).copy();
						get_topology().remove_edge(out_edge_descriptor);

						// Add intermediate external population.
						grenade::common::Population external_intermediate_population(
						    ExternalSourceNeuron(), source.get_shape(),
						    ExternalSourceNeuron::ParameterSpace(
						        out_edge->get_channels_on_source().size()),
						    target_time_domain, target_execution_instance);

						auto const& external_intermediate_population_descriptor =
						    get_topology().add_vertex(std::move(external_intermediate_population));

						m_placement_result.chips.at(*target_execution_instance)
						    .at(target_chip)
						    .external_sources.insert(external_intermediate_population_descriptor);

						// Connect source vertex to intermediate external population.
						get_topology().add_edge(
						    vertex_descriptor, external_intermediate_population_descriptor,
						    grenade::common::Edge(
						        out_edge->get_channels_on_source(),
						        out_edge->get_channels_on_source(), out_edge->port_on_source, 0));

						get_topology().add_edge(
						    external_intermediate_population_descriptor, target_descriptor,
						    grenade::common::Edge(
						        out_edge->get_channels_on_source(),
						        out_edge->get_channels_on_target(), 0, out_edge->port_on_target));

						break; // Assume only a single target population is given at this point
						       // of rewriting.
					}
				}
			}
		}
	}
}

} // namespace grenade::vx::network/abstract

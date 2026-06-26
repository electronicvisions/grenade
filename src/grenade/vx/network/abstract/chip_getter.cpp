#include "grenade/vx/network/chip_getter.h"
#include "grenade/common/population.h"
#include "grenade/common/projection.h"
#include "grenade/vx/network/abstract/plasticity_rule.h"
#include "grenade/vx/network/abstract/recorder.h"
#include "grenade/vx/signal_flow/vertex/entity_on_chip.h"

namespace grenade::vx::network {


std::map<
    grenade::common::ExecutionInstanceOnExecutor,
    std::map<grenade::vx::common::ChipOnConnection, std::set<grenade::common::VertexOnTopology>>>
ChipGetter::operator()(grenade::common::LinkedTopology const& topology) const
{
	std::map<
	    grenade::common::ExecutionInstanceOnExecutor,
	    std::map<
	        grenade::vx::common::ChipOnConnection, std::set<grenade::common::VertexOnTopology>>>
	    result;

	std::map<
	    grenade::common::VertexOnTopology,
	    std::set<std::pair<
	        grenade::common::ExecutionInstanceOnExecutor, grenade::vx::common::ChipOnConnection>>>
	    vertex_execution_instances_and_chips;

	auto const& reference_topology = topology.get_reference();
	// Loop over all populations
	for (auto const& vertex_descriptor : reference_topology.vertices()) {
		if (auto const& population = dynamic_cast<grenade::common::Population const*>(
		        &reference_topology.get(vertex_descriptor));
		    population) {
			auto inter_topology_hyper_edges =
			    topology.inter_graph_hyper_edges_by_reference(vertex_descriptor);
			for (auto const& inter_topology_hyper_edge : inter_topology_hyper_edges)
				for (auto const& linked_vertex_descriptor :
				     topology.links(inter_topology_hyper_edge)) {
					auto const& hardware_vertex = topology.get(linked_vertex_descriptor);
					if (auto entity_on_chip =
					        dynamic_cast<grenade::vx::signal_flow::vertex::EntityOnChip const*>(
					            &hardware_vertex)) {
						auto const& execution_instance =
						    population->get_execution_instance_on_executor().value();
						auto const& chip = entity_on_chip->chip_on_connection;

						result[execution_instance][chip].insert(vertex_descriptor);

						vertex_execution_instances_and_chips[vertex_descriptor].insert(
						    {execution_instance, chip});
					}
				}
		}
	}

	// Loop over projections and recorders
	for (auto const& vertex_descriptor : reference_topology.vertices()) {
		if (auto const projection = dynamic_cast<grenade::common::Projection const*>(
		        &reference_topology.get(vertex_descriptor));
		    projection) {
			auto const& post_population_descriptor =
			    get_out_edge_population(vertex_descriptor, reference_topology);
			for (auto [execution_instance, chip] :
			     vertex_execution_instances_and_chips.at(post_population_descriptor.value())) {
				result[execution_instance][chip].insert(vertex_descriptor);
			}
		} else if (auto const recorder =
		               dynamic_cast<grenade::vx::network::abstract::Recorder const*>(
		                   &reference_topology.get(vertex_descriptor));
		           recorder) {
			auto const& pre_population_descriptor =
			    get_in_edge_population(vertex_descriptor, reference_topology);
			for (auto [execution_instance, chip] :
			     vertex_execution_instances_and_chips.at(pre_population_descriptor.value())) {
				result[execution_instance][chip].insert(vertex_descriptor);
			}
		} else if (auto const plasticity_rule =
		               dynamic_cast<grenade::vx::network::abstract::PlasticityRule const*>(
		                   &reference_topology.get(vertex_descriptor));
		           plasticity_rule) {
			auto const& pre_population_descriptor =
			    get_previous_population(vertex_descriptor, reference_topology);
			for (auto [execution_instance, chip] :
			     vertex_execution_instances_and_chips.at(pre_population_descriptor.value())) {
				result[execution_instance][chip].insert(vertex_descriptor);
			}
		}
	}

	return result;
}

std::optional<grenade::common::VertexOnTopology> ChipGetter::get_out_edge_population(
    grenade::common::VertexOnTopology const& vertex_descriptor,
    grenade::common::Topology const& topology) const
{
	for (auto const& out_edge_descriptor : topology.out_edges(vertex_descriptor)) {
		auto const& target_descriptor = topology.target(out_edge_descriptor);
		if (dynamic_cast<grenade::common::Population const*>(&topology.get(target_descriptor))) {
			return target_descriptor;
		}
	}
	return std::nullopt;
}

std::optional<grenade::common::VertexOnTopology> ChipGetter::get_in_edge_population(
    grenade::common::VertexOnTopology const& vertex_descriptor,
    grenade::common::Topology const& topology) const
{
	for (auto const& in_edge_descriptor : topology.in_edges(vertex_descriptor)) {
		auto const& source_descriptor = topology.source(in_edge_descriptor);
		if (dynamic_cast<grenade::common::Population const*>(&topology.get(source_descriptor))) {
			return source_descriptor;
		}
	}
	return std::nullopt;
}

std::optional<grenade::common::VertexOnTopology> ChipGetter::get_previous_population(
    grenade::common::VertexOnTopology const& vertex_descriptor,
    grenade::common::Topology const& topology) const
{
	for (auto const& in_edge_descriptor : topology.in_edges(vertex_descriptor)) {
		auto const& source_descriptor = topology.source(in_edge_descriptor);
		if (dynamic_cast<grenade::common::Population const*>(&topology.get(source_descriptor))) {
			return source_descriptor;
		}
		if (dynamic_cast<grenade::common::Projection const*>(&topology.get(source_descriptor))) {
			return get_in_edge_population(source_descriptor, topology);
		}
	}
	return std::nullopt;
}

} // namespace grenade::vx::network
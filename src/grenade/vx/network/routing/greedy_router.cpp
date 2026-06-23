#include "grenade/vx/network/routing/greedy_router.h"

#include "grenade/common/partitioned_vertex.h"
#include "grenade/vx/network/build_connection_routing.h"
#include "grenade/vx/network/chip_getter.h"
#include "grenade/vx/network/routing/greedy/routing_builder.h"
#include "grenade/vx/signal_flow/vertex/entity_on_chip.h"
#include "hate/timer.h"
#include <chrono>
#include <iostream>
#include <ostream>
#include <stdexcept>

namespace grenade::vx::network::routing {

GreedyRouter::Options::Options() {}

std::ostream& operator<<(std::ostream& os, GreedyRouter::Options const& options)
{
	os << "Options(\n";
	os << "\tsynapse_driver_allocation_policy: " << options.synapse_driver_allocation_policy
	   << "\n";
	os << "\tsynapse_driver_allocation_timeout: "
	   << (options.synapse_driver_allocation_timeout
	           ? hate::to_string(*options.synapse_driver_allocation_timeout)
	           : "infinite");
	os << "\n)";
	return os;
}


struct GreedyRouter::Impl
{
	Impl(GreedyRouter::Options const& options) : m_options(options), m_builder() {}

	GreedyRouter::Options m_options;
	routing::greedy::RoutingBuilder m_builder;
};


GreedyRouter::GreedyRouter(Options const& options) : m_impl(std::make_unique<Impl>(options)) {}

GreedyRouter::~GreedyRouter() {}

RoutingResult GreedyRouter::operator()(grenade::common::LinkedTopology const& topology)
{
	if (!m_impl) {
		throw std::logic_error("Unexpected access to moved-from object.");
	}

	std::map<
	    grenade::common::ExecutionInstanceOnExecutor,
	    std::map<common::ChipOnConnection, std::set<grenade::common::VertexOnTopology>>>
	    partitioned_vertices_per_chip_per_execution_instance = ChipGetter()(topology);

	hate::Timer timer;
	RoutingResult result;
	for (auto const& [execution_instance, partitioned_vertices_per_chip] :
	     partitioned_vertices_per_chip_per_execution_instance)
		for (auto const& [chip, partitioned_vertices] : partitioned_vertices_per_chip) {
			std::vector<grenade::common::VertexOnTopology> partitioned_vertices_vector;
			partitioned_vertices_vector.insert(
			    partitioned_vertices_vector.end(), partitioned_vertices.begin(),
			    partitioned_vertices.end());
			auto const connection_routing_result =
			    build_connection_routing(topology, partitioned_vertices_vector);
			result.chips[execution_instance].emplace(
			    chip, m_impl->m_builder.route(
			              topology, chip, partitioned_vertices_vector, connection_routing_result,
			              m_impl->m_options));
		}
	result.timing_statistics.routing += std::chrono::microseconds(timer.get_us());
	return result;
}

} // namespace grenade::vx::network::routing

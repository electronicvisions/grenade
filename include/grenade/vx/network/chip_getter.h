#pragma once
#include "grenade/common/linked_topology.h"
#include "grenade/common/vertex_on_topology.h"
#include "grenade/vx/common/chip_on_connection.h"
#include <map>
#include <optional>

namespace grenade::vx::network {

struct ChipGetter
{
	std::map<
	    grenade::common::ExecutionInstanceOnExecutor,
	    std::
	        map<grenade::vx::common::ChipOnConnection, std::set<grenade::common::VertexOnTopology>>>
	operator()(grenade::common::LinkedTopology const& topology) const;

private:
	std::optional<grenade::common::VertexOnTopology> get_out_edge_population(
	    grenade::common::VertexOnTopology const& vertex_descriptor,
	    grenade::common::Topology const& topology) const;

	std::optional<grenade::common::VertexOnTopology> get_in_edge_population(
	    grenade::common::VertexOnTopology const& vertex_descriptor,
	    grenade::common::Topology const& topology) const;

	std::optional<grenade::common::VertexOnTopology> get_previous_population(
	    grenade::common::VertexOnTopology const& vertex_descriptor,
	    grenade::common::Topology const& topology) const;
};

} // namespace grenade::vx::network
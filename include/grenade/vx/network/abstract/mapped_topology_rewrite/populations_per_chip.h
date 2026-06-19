#pragma once
#include "grenade/common/connection_on_executor.h"
#include "grenade/common/resource_estimator.h"
#include "grenade/common/topology_rewrite.h"
#include "grenade/vx/network/abstract/placement_result.h"
#include "hate/visibility.h"

namespace grenade::vx::network::abstract {

/**
 * Population rewrite, which splits population based on there placement on different chips.
 */
struct SYMBOL_VISIBLE PopulationsPerChipTopologyRewrite : public grenade::common::TopologyRewrite
{
	/**
	 * Construct topology rewrite operation targeting given topology.
	 * @param placemen_result Placement result which contains population-chip assignments
	 * @param chip_connections Map from each chip to its connection
	 * @param topology Linked topology
	 */
	PopulationsPerChipTopologyRewrite(
	    PlacementResult& placement_result,
	    std::map<grenade::vx::common::ChipOnConnection, grenade::common::ConnectionOnExecutor>
	        chip_connections,
	    std::shared_ptr<grenade::common::LinkedTopology> topology);

	virtual void operator()() const override;

private:
	PlacementResult& m_placement_result;
	std::map<grenade::vx::common::ChipOnConnection, grenade::common::ConnectionOnExecutor>
	    m_chip_connections;
};

} // namespace grenade::vx::network::abstract

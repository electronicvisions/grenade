#pragma once
#include "grenade/common/connection_on_executor.h"
#include "grenade/common/resource_estimator.h"
#include "grenade/common/topology_rewrite.h"
#include "grenade/vx/network/abstract/placement_result.h"
#include "hate/visibility.h"

namespace grenade::vx::network::abstract {

/**
 * Population rewrite, which adds for (internal/background) populations that are (also) used on a
 * different chip an external population at the target chip.
 */
struct SYMBOL_VISIBLE PopulationChipTransitionTopologyRewrite
    : public grenade::common::TopologyRewrite
{
	/**
	 * Construct topology rewrite operation targeting given topology.
	 * @param placemen_result Placement result which contains population-chip assignments
	 * @param topology Linked topology
	 */
	PopulationChipTransitionTopologyRewrite(
	    PlacementResult& placement_result,
	    std::shared_ptr<grenade::common::LinkedTopology> topology);

	virtual void operator()() const override;

private:
	PlacementResult& m_placement_result;
};

} // namespace grenade::vx::network::abstract

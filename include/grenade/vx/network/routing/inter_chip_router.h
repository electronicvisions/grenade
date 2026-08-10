#pragma once
#include "grenade/common/linked_topology.h"
#include "grenade/vx/common/chip_on_connection.h"
#include "grenade/vx/network/routing_result.h"
#include "haldls/vx/v3/routing_table_entry.h"

namespace grenade::vx::network {
namespace routing GENPYBIND_TAG_GRENADE_VX_NETWORK_ROUTING {

struct SYMBOL_VISIBLE InterChipRouter
{
	struct Result
	{
		using OutputRoutingTables = std::map<
		    grenade::common::ExecutionInstanceOnExecutor,
		    std::map<
		        grenade::vx::common::ChipOnConnection,
		        std::map<
		            halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA, // is SpikeLabel
		            haldls::vx::v3::OutputRoutingTableEntry::Label>>>;
		OutputRoutingTables output;

		using InputRoutingTable = std::map<
		    grenade::common::ExecutionInstanceOnExecutor,
		    std::map<
		        grenade::vx::common::ChipOnConnection,
		        std::map<
		            halco::hicann_dls::vx::v3::InputRoutingTableEntryOnFPGA,
		            haldls::vx::v3::InputRoutingTableEntry::Label>>>; // is SpikeLabel
		InputRoutingTable input;
	};

	InterChipRouter() = default;

	/**
	 * Build routing tables for all chips.
	 * @param routing_result Routing results for the single chips.
	 * @return Input and output routing table for each chip.
	 */
	Result operator()(
	    RoutingResult const& routing_result,
	    std::shared_ptr<grenade::common::LinkedTopology> topology);

private:
	/**
	 * Fill the routing tables of a source chip with a background source population that is an
	 * external population on the target chip.
	 * @param routing_result Single chip routing results.
	 * @param vertex Population that is source population on one chip and target population on the
	 * other.
	 * @param source Source chip.
	 * @param target Target chip.
	 * @param global_routing_index Global routing index which tracks the current inter chip routing
	 * label index.
	 * @param routing_table Global routing tables of all chips.
	 */
	void build_single_background_population_chip_pair_routing_table(
	    RoutingResult const& routing_result,
	    grenade::common::ExecutionInstanceOnExecutor const& execution_instance,
	    grenade::common::VertexOnTopology const& vertex,
	    grenade::vx::common::ChipOnConnection const& source,
	    grenade::vx::common::ChipOnConnection const& target,
	    size_t& global_routing_index,
	    Result& routing_tables);

	/**
	 * Fill the routing tables of a source chip with a internal population that is an external
	 * population on the target chip.
	 * @param routing_result Single chip routing results.
	 * @param vertex Population that is source population on one chip and target population on the
	 * other.
	 * @param source Source chip.
	 * @param target Target chip.
	 * @param global_routing_index Global routing index which tracks the current inter chip routing
	 * label index.
	 * @param routing_table Global routing tables of all chips.
	 */
	void build_single_internal_population_chip_pair_routing_table(
	    RoutingResult const& routing_result,
	    std::vector<halco::hicann_dls::vx::v3::SpikeLabel> const& internal_spike_labels,
	    grenade::common::ExecutionInstanceOnExecutor const& execution_instance,
	    grenade::common::VertexOnTopology const& vertex,
	    grenade::vx::common::ChipOnConnection const& source,
	    grenade::vx::common::ChipOnConnection const& target,
	    size_t& global_routing_index,
	    Result& routing_tables);

	/**
	 * Build spike labels for internal sources.
	 * This is necessary as the routing result only contains the background addresses of internal
	 * labels.
	 * @param routing_result Routing results for all chips on all execution instances.
	 * @param topology Execution graph.
	 * @return Map over all exectution instances over all chips over all populations with list of
	 * spike labels for all neurons on a population.
	 */
	std::map<
	    grenade::common::ExecutionInstanceOnExecutor,
	    std::map<
	        grenade::vx::common::ChipOnConnection,
	        std::map<
	            grenade::common::VertexOnTopology,
	            std::vector<halco::hicann_dls::vx::v3::SpikeLabel>>>>
	build_internal_spike_labels(
	    RoutingResult const& routing_result,
	    std::shared_ptr<grenade::common::LinkedTopology> topology);

	/**
	 * Get list of neuron anchors for all populations.
	 * Helper function for build_internal_spike_labels.
	 * @param topology Execution graph.
	 * @return Map over all populations with list of anchors of each neuron on a population.
	 */
	std::map<
	    grenade::common::VertexOnTopology,
	    std::vector<halco::hicann_dls::vx::v3::AtomicNeuronOnDLS>>
	get_neuron_anchors(std::shared_ptr<grenade::common::LinkedTopology> topology);
};
} // namespace routing
} // namespace grenade::vx::network
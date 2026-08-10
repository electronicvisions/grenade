#include "grenade/vx/network/routing/inter_chip_router.h"

#include "grenade/common/compartment_on_neuron.h"
#include "grenade/common/multi_index_sequence/cuboid.h"
#include "grenade/common/multi_index_sequence/list.h"
#include "grenade/common/multi_index_sequence_dimension_unit/cell_on_population.h"
#include "grenade/common/multi_index_sequence_dimension_unit/compartment_on_neuron.h"
#include "grenade/common/partitioned_vertex.h"
#include "grenade/common/population.h"
#include "grenade/vx/network/abstract/mapping/locally_placed_neuron.h"
#include "grenade/vx/network/abstract/population_cell/external_source.h"
#include "grenade/vx/network/abstract/population_cell/locally_placed.h"
#include <set>

namespace grenade::vx::network {
namespace routing GENPYBIND_TAG_GRENADE_VX_NETWORK_ROUTING {

InterChipRouter::Result InterChipRouter::operator()(
    RoutingResult const& routing_result, std::shared_ptr<grenade::common::LinkedTopology> topology)
{
	// Collect information on which chips an external population is given.
	std::map<grenade::common::VertexOnTopology, std::set<grenade::common::VertexOnTopology>>
	    population_mapping;
	auto const& reference_topology = topology->get_reference();
	for (auto const& vertex : reference_topology.vertices()) {
		if (auto const population =
		        dynamic_cast<grenade::common::Population const*>(&reference_topology.get(vertex));
		    population) {
			auto const& neuron = population->get_cell();
			if (auto const external_source_neuron =
			        dynamic_cast<grenade::vx::network::abstract::ExternalSourceNeuron const*>(
			            &neuron);
			    external_source_neuron) {
				std::set<grenade::common::VertexOnTopology> input_populations;
				for (auto const& in_edge : reference_topology.in_edges(vertex)) {
					auto const& source_vertex = reference_topology.source(in_edge);
					if (auto const population = dynamic_cast<grenade::common::Population const*>(
					        &reference_topology.get(source_vertex));
					    population) {
						input_populations.insert(source_vertex);
					}
				}
				if (input_populations.size() == 0) {
					continue;
				}

				if (input_populations.size() != 1) {
					throw std::logic_error("Only input from a single input population is supported "
					                       "by an external population.");
				}

				population_mapping[*input_populations.begin()].insert(vertex);
			}
		}
	}

	std::map<grenade::common::VertexOnTopology, grenade::vx::common::ChipOnConnection>
	    external_chip_mapping;
	for (auto const& [execution_instance, execution_instance_routing] : routing_result.chips) {
		for (auto const& [chip, chip_routing] : execution_instance_routing) {
			for (auto const& [population, _] : chip_routing.external_spike_labels) {
				external_chip_mapping.emplace(population, chip);
			}
		}
	}

	// Construct internal spike labels from routing results.
	auto internal_spike_labels = build_internal_spike_labels(routing_result, topology);

	// Create all routing tables.
	Result result;
	size_t global_routing_index = 0;

	// Match populations on source and target chip.
	for (auto const& [execution_instance, execution_instance_routing] : routing_result.chips) {
		for (auto const& [chip, chip_routing] : execution_instance_routing) {
			// Internal populations
			for (auto const& [population, _] : chip_routing.internal_neuron_labels) {
				// Not used on any other chip.
				if (!population_mapping.contains(population)) {
					continue;
				}
				for (auto const& external_population : population_mapping.at(population)) {
					build_single_internal_population_chip_pair_routing_table(
					    routing_result,
					    internal_spike_labels.at(execution_instance).at(chip).at(population),
					    execution_instance, external_population, chip,
					    external_chip_mapping.at(external_population), global_routing_index,
					    result);
				}
			}

			// Background populations
			for (auto const& [population, _] : chip_routing.background_spike_source_labels) {
				// Not used on any other chip.
				if (!population_mapping.contains(population)) {
					continue;
				}
				for (auto const& external_population : population_mapping.at(population)) {
					build_single_background_population_chip_pair_routing_table(
					    routing_result, execution_instance, external_population, chip,
					    external_chip_mapping.at(external_population), global_routing_index,
					    result);
				}
			}
		}
	}

	return result;
}

void InterChipRouter::build_single_background_population_chip_pair_routing_table(
    RoutingResult const& routing_result,
    grenade::common::ExecutionInstanceOnExecutor const& execution_instance,
    grenade::common::VertexOnTopology const& vertex,
    grenade::vx::common::ChipOnConnection const& source,
    grenade::vx::common::ChipOnConnection const& target,
    size_t& global_routing_index,
    Result& routing_tables)
{
	// Collect source labels.
	std::vector<halco::hicann_dls::vx::v3::SpikeLabel> background_spike_labels;
	auto const& spike_labels_per_hemisphere =
	    routing_result.chips.at(execution_instance)
	        .at(source)
	        .background_spike_source_labels.at(vertex)
	        .at(halco::hicann_dls::vx::v3::HemisphereOnDLS(0));

	background_spike_labels.insert(
	    background_spike_labels.end(), spike_labels_per_hemisphere.begin(),
	    spike_labels_per_hemisphere.end());


	// Target labels.
	auto& external_spike_labels =
	    routing_result.chips.at(execution_instance).at(target).external_spike_labels.at(vertex);

	if (background_spike_labels.size() != external_spike_labels.size()) {
		throw std::logic_error(
		    "Number of background spike labels on source chip and number of external "
		    "labels on target chip do not match for given population.");
	}

	for (size_t i = 0; i < external_spike_labels.size(); i++) {
		if (external_spike_labels.at(i).empty()) {
			continue;
		}

		auto& incoming_label =
		    external_spike_labels.at(i).at(0); // Only support one label per external neuron.
		auto& outgoing_label = background_spike_labels.at(i);

		bool reusing_routing_label = false;
		size_t routing_index = global_routing_index;

		if (routing_tables.output.contains(execution_instance) &&
		    routing_tables.output.at(execution_instance).contains(source) &&
		    routing_tables.output.at(execution_instance)
		        .at(source)
		        .contains(
		            halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label))) {
			reusing_routing_label = true;
			routing_index =
			    routing_tables.output.at(execution_instance)
			        .at(source)
			        .at(halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label))
			        .value();
		}

		// Fill table entry at target chip
		routing_tables
		    .input[execution_instance][target]
		          [halco::hicann_dls::vx::v3::InputRoutingTableEntryOnFPGA(routing_index)] =
		    haldls::vx::v3::InputRoutingTableEntry::Label(incoming_label);

		if (!reusing_routing_label) {
			// Fill table entry at source chip
			routing_tables
			    .output[execution_instance][source]
			           [halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label)] =
			    haldls::vx::v3::OutputRoutingTableEntry::Label(routing_index);

			global_routing_index++;
		}
	}
};

void InterChipRouter::build_single_internal_population_chip_pair_routing_table(
    RoutingResult const& routing_result,
    std::vector<halco::hicann_dls::vx::v3::SpikeLabel> const& internal_spike_labels,
    grenade::common::ExecutionInstanceOnExecutor const& execution_instance,
    grenade::common::VertexOnTopology const& vertex,
    grenade::vx::common::ChipOnConnection const& source,
    grenade::vx::common::ChipOnConnection const& target,
    size_t& global_routing_index,
    Result& routing_tables)
{
	// Target labels.
	auto& external_spike_labels =
	    routing_result.chips.at(execution_instance).at(target).external_spike_labels.at(vertex);

	if (internal_spike_labels.size() != external_spike_labels.size()) {
		throw std::logic_error(
		    "Number of internal spike labels on source chip and number of external "
		    "labels on target chip do not match for given population.");
	}

	for (size_t i = 0; i < external_spike_labels.size(); i++) {
		if (external_spike_labels.at(i).empty()) {
			continue;
		}

		auto& incoming_label =
		    external_spike_labels.at(i).at(0); // Only support one label per external neuron.
		auto& outgoing_label = internal_spike_labels.at(i);

		bool reusing_routing_label = false;
		size_t routing_index = global_routing_index;

		if (routing_tables.output.contains(execution_instance) &&
		    routing_tables.output.at(execution_instance).contains(source) &&
		    routing_tables.output.at(execution_instance)
		        .at(source)
		        .contains(
		            halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label))) {
			reusing_routing_label = true;
			routing_index =
			    routing_tables.output.at(execution_instance)
			        .at(source)
			        .at(halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label))
			        .value();
		}

		// Fill table entry at target chip
		routing_tables
		    .input[execution_instance][target]
		          [halco::hicann_dls::vx::v3::InputRoutingTableEntryOnFPGA(routing_index)] =
		    haldls::vx::v3::InputRoutingTableEntry::Label(incoming_label);


		if (!reusing_routing_label) {
			// Fill table entry at source chip.
			routing_tables
			    .output[execution_instance][source]
			           [halco::hicann_dls::vx::v3::OutputRoutingTableEntryOnFPGA(outgoing_label)] =
			    haldls::vx::v3::OutputRoutingTableEntry::Label(routing_index);

			global_routing_index++;
		}
	}
};

std::map<
    grenade::common::ExecutionInstanceOnExecutor,
    std::map<
        grenade::vx::common::ChipOnConnection,
        std::map<
            grenade::common::VertexOnTopology,
            std::vector<halco::hicann_dls::vx::v3::SpikeLabel>>>>
InterChipRouter::build_internal_spike_labels(
    RoutingResult const& routing_result, std::shared_ptr<grenade::common::LinkedTopology> topology)
{
	if (!topology) {
		throw std::logic_error("Invalid topology given. Can not build internal spike lables.");
	}

	auto neuron_anchors = get_neuron_anchors(topology);

	std::map<
	    grenade::common::ExecutionInstanceOnExecutor,
	    std::map<
	        grenade::vx::common::ChipOnConnection,
	        std::map<
	            grenade::common::VertexOnTopology,
	            std::vector<halco::hicann_dls::vx::v3::SpikeLabel>>>>
	    spike_labels;

	std::map<grenade::common::VertexOnTopology, grenade::vx::common::ChipOnConnection>
	    population_chips;
	for (auto const& [execution_instance, routing_result_per_chip] : routing_result.chips) {
		for (auto const& [chip, chip_routing_result] : routing_result_per_chip) {
			for (auto const& [vertex, _] : chip_routing_result.external_spike_labels) {
				population_chips.emplace(vertex, chip);
			}
			for (auto const& [vertex, _] : chip_routing_result.internal_neuron_labels) {
				population_chips.emplace(vertex, chip);
			}
			for (auto const& [vertex, _] : chip_routing_result.background_spike_source_labels) {
				population_chips.emplace(vertex, chip);
			}
		}
	}

	for (auto const& [execution_instance, routing_result_per_chip] : routing_result.chips) {
		for (auto const& [chip, _] : routing_result_per_chip) {
			auto& local_routing_result = routing_result.chips.at(execution_instance).at(chip);

			for (auto const& [vertex_descriptor, _] : local_routing_result.external_spike_labels) {
				for (auto const in_edge_descriptor : boost::make_iterator_range(
				         topology->get_reference().in_edges(vertex_descriptor))) {
					auto const& in_edge = topology->get_reference().get(in_edge_descriptor);

					// Source population
					auto const source_vertex_descriptor =
					    topology->get_reference().source(in_edge_descriptor);


					if (auto const* source_population =
					        dynamic_cast<grenade::common::Population const*>(
					            &topology->get_reference().get(source_vertex_descriptor));
					    source_population) {
						if (auto const* internal_source_neuron = dynamic_cast<
						        grenade::vx::network::abstract::LocallyPlacedNeuron const*>(
						        &source_population->get_cell())) {
							// If source to multiple targets, do not add label duplicates.
							if (spike_labels[execution_instance]
							                [population_chips.at(source_vertex_descriptor)]
							                    .contains(source_vertex_descriptor)) {
								continue;
							}

							// Get dimensions on population
							std::set<size_t> neuron_on_population_dimensions;
							std::set<size_t> compartment_on_neuron_dimensions;
							for (size_t i = 0;
							     auto const& dimension_unit :
							     in_edge.get_channels_on_source().get_dimension_units()) {
								if (dimension_unit &&
								    dynamic_cast<
								        grenade::common::CellOnPopulationDimensionUnit const*>(
								        &(*dimension_unit))) {
									neuron_on_population_dimensions.insert(i);
								} else {
									compartment_on_neuron_dimensions.insert(i);
								}
								i++;
							}

							// Build neurons on population
							auto const neurons_on_population =
							    grenade::common::CuboidMultiIndexSequence(
							        {source_population->size()})
							        .related_sequence_subset_restriction(
							            source_population->get_shape(),
							            *in_edge.get_channels_on_source().projection(
							                neuron_on_population_dimensions))
							        ->get_elements();

							// Build compartments on population
							auto const compartments_on_neuron =
							    in_edge.get_channels_on_source()
							        .projection(compartment_on_neuron_dimensions)
							        ->get_elements();

							assert(neurons_on_population.size() == compartments_on_neuron.size());

							// For each neuron on population construct the spike label
							for (size_t i = 0; i < neurons_on_population.size(); i++) {
								halco::hicann_dls::vx::v3::CompartmentOnLogicalNeuron
								    compartment_on_neuron(compartments_on_neuron.at(i).value.at(0));
								auto const atomic_neuron_on_compartment =
								    internal_source_neuron->compartments
								        .at(grenade::common::CompartmentOnNeuron(
								            compartment_on_neuron))
								        .spike_master.value()
								        .atomic_neuron_on_compartment;

								// Build atomic neuron from given anchors
								auto const atomic_neuron =
								    halco::hicann_dls::vx::v3::LogicalNeuronOnDLS(
								        internal_source_neuron->shape,
								        neuron_anchors.at(source_vertex_descriptor)
								            .at(neurons_on_population.at(i).value.at(0)))
								        .get_placed_compartments()
								        .at(compartment_on_neuron)
								        .at(atomic_neuron_on_compartment);

								// Build spike label
								halco::hicann_dls::vx::v3::SpikeLabel spike_label;

								// Set anchor information of spike label
								spike_label.set_neuron_event_output(
								    atomic_neuron.toNeuronColumnOnDLS().toNeuronEventOutputOnDLS());
								spike_label.set_spl1_address(halco::hicann_dls::vx::v3::SPL1Address(
								    atomic_neuron.toNeuronColumnOnDLS().toNeuronEventOutputOnDLS() %
								    halco::hicann_dls::vx::v3::SPL1Address::size));

								// Set backend address information on spike label
								spike_label.set_neuron_backend_address_out(
								    routing_result_per_chip
								        .at(population_chips.at(source_vertex_descriptor))
								        .internal_neuron_labels.at(source_vertex_descriptor)
								        .at(neurons_on_population.at(i).value.at(0))
								        .at(compartment_on_neuron)
								        .at(atomic_neuron_on_compartment)
								        .value());

								// Insert built spike label into global map
								spike_labels[execution_instance][population_chips.at(
								    source_vertex_descriptor)][source_vertex_descriptor]
								    .push_back(spike_label);
							}
						}
					}
				}
			}
		}
	}

	return spike_labels;
}


std::map<
    grenade::common::VertexOnTopology,
    std::vector<halco::hicann_dls::vx::v3::AtomicNeuronOnDLS>>
InterChipRouter::get_neuron_anchors(std::shared_ptr<grenade::common::LinkedTopology> topology)
{
	if (!topology) {
		throw std::logic_error("Invalid topology given. Can not get neuron anchors.");
	}

	std::map<
	    grenade::common::VertexOnTopology,
	    std::vector<halco::hicann_dls::vx::v3::AtomicNeuronOnDLS>>
	    neuron_anchors;

	for (auto const& inter_topology_hyper_edge_descriptor :
	     boost::make_iterator_range(topology->inter_graph_hyper_edges())) {
		auto inter_topology_hyper_edge = topology->get(inter_topology_hyper_edge_descriptor).copy();
		if (auto* locally_placed_neuron_mapping =
		        dynamic_cast<grenade::vx::network::abstract::LocallyPlacedNeuronMapping*>(
		            &(*inter_topology_hyper_edge))) {
			auto const& anchors = locally_placed_neuron_mapping->anchors;

			auto const& reference_vertices =
			    topology->references(inter_topology_hyper_edge_descriptor);
			assert(reference_vertices.size() == 1);

			auto const& vertex = reference_vertices.at(0);
			for (auto const& [_, neuron_anchor] : anchors) {
				neuron_anchors[vertex].push_back(
				    std::get<halco::hicann_dls::vx::v3::AtomicNeuronOnDLS>(neuron_anchor));
			}
		}
	}

	return neuron_anchors;
}

} // namespace routing
} // namespace grenade::vx::network
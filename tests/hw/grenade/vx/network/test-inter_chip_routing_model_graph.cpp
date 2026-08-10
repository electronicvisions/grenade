#include "grenade/common/edge.h"
#include "grenade/common/input_data.h"
#include "grenade/common/inter_topology_hyper_edge/fixture.h"
#include "grenade/common/linked_topology.h"
#include "grenade/common/multi_index_sequence/cuboid.h"
#include "grenade/common/multi_index_sequence/list.h"
#include "grenade/common/multi_index_sequence_dimension_unit/cell_on_population.h"
#include "grenade/common/multi_index_sequence_dimension_unit/compartment_on_neuron.h"
#include "grenade/common/multi_index_sequence_dimension_unit/receptor_on_compartment.h"
#include "grenade/common/projection_connector/sequence.h"
#include "grenade/vx/execution/jit_graph_executor.h"
#include "grenade/vx/execution/run.h"
#include "grenade/vx/network/abstract/calibration/fixture.h"
#include "grenade/vx/network/abstract/clock_cycle_time_domain_runtimes.h"
#include "grenade/vx/network/abstract/mapper/greedy.h"
#include "grenade/vx/network/abstract/population_cell/external_source.h"
#include "grenade/vx/network/abstract/population_cell/uncalibrated.h"
#include "grenade/vx/network/abstract/projection_synapse/uncalibrated.h"
#include "grenade/vx/network/abstract/recorder/spike.h"
#include "halco/hicann-dls/vx/v3/chip.h"
#include "helper.h"

#include <gtest/gtest.h>

#include "halco/common/iter_all.h"
#include "halco/hicann-dls/vx/v3/neuron.h"
#include "halco/hicann-dls/vx/v3/padi.h"
#include "lola/vx/v3/neuron.h"
lola::vx::v3::Chip get_chip_config_bypass_excitatory()
{
	using namespace halco::common;
	using namespace halco::hicann_dls::vx::v3;
	using namespace lola::vx::v3;
	using namespace haldls::vx::v3;
	Chip chip;
	for (auto const c : iter_all<CommonNeuronBackendConfigOnDLS>()) {
		chip.neuron_block.backends[c].set_enable_clocks(true);
	}
	for (auto const s : iter_all<SynapseOnSynapseRow>()) {
		for (auto& current_row : chip.neuron_block.current_rows) {
			auto& sw = current_row.values[s];
			sw.set_enable_synaptic_current_excitatory(true);
			sw.set_enable_synaptic_current_inhibitory(true);
		}
		for (auto const neuron : iter_all<AtomicNeuronOnDLS>()) {
			auto& config = chip.neuron_block.atomic_neurons[neuron];
			config.event_routing.enable_digital = true;
			config.event_routing.analog_output =
			    AtomicNeuron::EventRouting::AnalogOutputMode::normal;
			config.event_routing.enable_bypass_excitatory = true;
			config.threshold.enable = false;
		}
		for (auto const block : iter_all<CommonPADIBusConfigOnDLS>()) {
			auto& padi_config =
			    chip.synapse_driver_blocks[block.toSynapseDriverBlockOnDLS()].padi_bus;
			auto dacen = padi_config.get_dacen_pulse_extension();
			for (auto const block : iter_all<PADIBusOnPADIBusBlock>()) {
				dacen[block] = CommonPADIBusConfig::DacenPulseExtension(15);
			}
			padi_config.set_dacen_pulse_extension(dacen);
		}
		for (auto const drv : iter_all<SynapseDriverOnDLS>()) {
			auto& config = chip.synapse_driver_blocks[drv.toSynapseDriverBlockOnDLS()]
			                   .synapse_drivers[drv.toSynapseDriverOnSynapseDriverBlock()];
			config.set_enable_receiver(true);
			config.set_enable_address_out(true);
		}
		for (auto const block : iter_all<SynapseBlockOnDLS>()) {
			chip.synapse_blocks[block].i_bias_dac.fill(CapMemCell::Value(1022));
		}
	}
	return chip;
}


auto test_chain = [](size_t internal_population_size,
                     size_t internal_population_count,
                     size_t num_spikes) {
	using namespace grenade::vx::network::abstract;
	using namespace grenade::common;
	using namespace halco::hicann_dls::vx::v3;

	TimeDomainOnTopology const time_domain;

	// Model graph
	Topology model_graph;

	// External source
	CuboidMultiIndexSequence external_population_shape(
	    {internal_population_size}, {CellOnPopulationDimensionUnit()});

	ExternalSourceNeuron::ParameterSpace external_neuron_parameter_space(internal_population_size);

	// External population
	Population external_population{
	    ExternalSourceNeuron(), external_population_shape, external_neuron_parameter_space,
	    time_domain};
	auto const external_population_descriptor = model_graph.add_vertex(external_population);

	// Internal population
	UncalibratedNeuron internal_neuron{
	    UncalibratedNeuron::Compartments{
	        {CompartmentOnNeuron(),
	         UncalibratedNeuron::Compartment{
	             UncalibratedNeuron::Compartment::SpikeMaster(0),
	             {{{ReceptorOnCompartment(0),
	                grenade::vx::network::Receptor::Type::excitatory}}}}}},
	    LogicalNeuronCompartments(
	        {{CompartmentOnLogicalNeuron(), {AtomicNeuronOnLogicalNeuron()}}})};

	CuboidMultiIndexSequence internal_population_shape(
	    {internal_population_size}, {CellOnPopulationDimensionUnit()});

	UncalibratedNeuron::ParameterSpace internal_neuron_parameter_space(
	    internal_population_size,
	    UncalibratedNeuron::ParameterSpace::NumNeuronCircuits({{CompartmentOnNeuron(), 1}}));

	Population internal_population{
	    internal_neuron, internal_population_shape, internal_neuron_parameter_space, time_domain};

	// Projection
	UncalibratedSynapse synapse;

	std::vector<UncalibratedSynapse::Weight> synapse_weights(
	    internal_population_size, UncalibratedSynapse::Weight(63));

	UncalibratedSynapse::ParameterSpace projection_paramter_space(synapse_weights);

	std::vector<MultiIndex> connection_indices;
	connection_indices.reserve(internal_population_size);
	for (size_t i = 0; i < internal_population_size; i++) {
		connection_indices.push_back(MultiIndex({i, i}));
	}
	ListMultiIndexSequence one_to_one_sequence(connection_indices);

	SequenceConnector connector{
	    CuboidMultiIndexSequence({internal_population_size}),
	    CuboidMultiIndexSequence({internal_population_size}), one_to_one_sequence};

	Projection projection(synapse, projection_paramter_space, connector, time_domain);

	// Spiker recorders
	SpikeRecorder spike_recorder(CuboidMultiIndexSequence({internal_population_size}), time_domain);

	// Input data
	InputData input_data;

	// Internal population input data
	auto const chip = lola::vx::v3::Chip::default_neuron_bypass;
	UncalibratedNeuron::ParameterSpace::Parameterization internal_population_paramterization;
	std::vector<size_t> all_source_neurons;
	for (size_t i = 0; i < internal_population_size; ++i) {
		all_source_neurons.push_back(i);
	}
	internal_population_paramterization.configs.resize(
	    internal_population_size, {{grenade::common::CompartmentOnNeuron(),
	                                {chip.neuron_block.atomic_neurons.at(AtomicNeuronOnDLS())}}});
	internal_population_paramterization.base_configs.emplace_back(all_source_neurons, chip);

	// Projection input data
	std::vector<UncalibratedSynapse::Weight> weights;
	for (size_t i = 0; i < projection.size(); i++) {
		weights.push_back(UncalibratedSynapse::Weight(63));
	}
	UncalibratedSynapse::ParameterSpace::Parameterization projection_input_data(weights);


	// Construct network
	std::vector<grenade::common::VertexOnTopology> population_descriptors{
	    external_population_descriptor};
	std::vector<grenade::common::VertexOnTopology> spike_recorder_descriptors;
	for (size_t _ = 0; _ < internal_population_count; _++) {
		auto internal_population_descriptor = model_graph.add_vertex(internal_population);

		auto spike_recorder_descriptor = model_graph.add_vertex(spike_recorder);
		model_graph.add_edge(
		    internal_population_descriptor, spike_recorder_descriptor,
		    Edge(
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit()}),
		        CuboidMultiIndexSequence({internal_population_size}), 0, 0));

		auto projection_descriptor = model_graph.add_vertex(projection);
		model_graph.add_edge(
		    population_descriptors.back(), projection_descriptor,
		    Edge(
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit()}),
		        CuboidMultiIndexSequence({internal_population_size}), 0, 0));
		model_graph.add_edge(
		    projection_descriptor, internal_population_descriptor,
		    Edge(
		        CuboidMultiIndexSequence({internal_population_size}),
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit(),
		             ReceptorOnCompartmentDimensionUnit()}),
		        0, 0));

		input_data.ports.set(
		    {internal_population_descriptor, 1}, internal_population_paramterization);
		input_data.ports.set({projection_descriptor, 1}, projection_input_data);

		population_descriptors.push_back(internal_population_descriptor);
		spike_recorder_descriptors.push_back(spike_recorder_descriptor);
	}


	// Runtime
	input_data.time_domain_runtimes.set(
	    time_domain, ClockCycleTimeDomainRuntimes(
	                     {grenade::vx::common::Time(
	                         grenade::vx::common::Time::fpga_clock_cycles_per_us *
	                         1000000)},               // 1s just one batch entry
	                     grenade::vx::common::Time()) // no inter batch wait as only one batch entry
	);

	// External input
	std::vector<std::vector<grenade::vx::common::Time>> spike_times_single_batch;
	for (size_t neuron_index = 0; neuron_index < internal_population_size; neuron_index++) {
		std::vector<grenade::vx::common::Time> spike_sequence;
		spike_sequence.resize(num_spikes);
		for (size_t spike = 0; spike < num_spikes; spike++) {
			spike_sequence.at(spike) = grenade::vx::common::Time(
			    grenade::vx::common::Time::fpga_clock_cycles_per_us *
			    (1000 * spike + neuron_index));
		}
		spike_times_single_batch.push_back(spike_sequence);
	}
	std::vector<std::vector<std::vector<grenade::vx::common::Time>>> spike_times{
	    spike_times_single_batch};
	ExternalSourceNeuron::Dynamics external_input(spike_times);
	input_data.ports.set({external_population_descriptor, 0}, external_input);

	// Executor
	grenade::vx::execution::JITGraphExecutor executor(true);

	// Map to hw level
	FixtureCalibration calibration;
	auto const mapped_topology =
	    GreedyMapper()(std::make_shared<Topology>(model_graph), calibration, executor);
	auto const mapped_input_data = mapped_topology.map_root_input_data(input_data);

	// Execute on hw
	auto const mapped_results = grenade::vx::execution::run(
	    executor, std::make_shared<LinkedTopology>(mapped_topology), mapped_input_data);

	// Read results
	auto const results = mapped_topology.map_root_output_data(mapped_results);

	std::vector<SpikeRecorder::Results::Spikes> spike_recordings;
	for (auto const& spike_recorder_descriptor : spike_recorder_descriptors) {
		spike_recordings.push_back(dynamic_cast<SpikeRecorder::Results const&>(
		                               results.ports.get({spike_recorder_descriptor, 0}))
		                               .spikes);
	}
	return spike_recordings;
};


auto test_network_from_connection_list = [](size_t internal_population_size,
                                            size_t num_internal_populations,
                                            std::vector<size_t> num_external_spikes_per_population,
                                            std::vector<std::pair<size_t, size_t>> connections) {
	using namespace grenade::vx::network::abstract;
	using namespace grenade::common;
	using namespace halco::hicann_dls::vx::v3;

	TimeDomainOnTopology const time_domain;

	// Model graph
	Topology model_graph;
	// External source
	CuboidMultiIndexSequence external_population_shape(
	    {internal_population_size}, {CellOnPopulationDimensionUnit()});

	ExternalSourceNeuron::ParameterSpace external_neuron_parameter_space(internal_population_size);

	// External population
	Population external_population{
	    ExternalSourceNeuron(), external_population_shape, external_neuron_parameter_space,
	    time_domain};

	// Internal population
	UncalibratedNeuron internal_neuron{
	    UncalibratedNeuron::Compartments{
	        {CompartmentOnNeuron(),
	         UncalibratedNeuron::Compartment{
	             UncalibratedNeuron::Compartment::SpikeMaster(0),
	             {{{ReceptorOnCompartment(0),
	                grenade::vx::network::Receptor::Type::excitatory}}}}}},
	    LogicalNeuronCompartments(
	        {{CompartmentOnLogicalNeuron(), {AtomicNeuronOnLogicalNeuron()}}})};

	CuboidMultiIndexSequence internal_population_shape(
	    {internal_population_size}, {CellOnPopulationDimensionUnit()});

	UncalibratedNeuron::ParameterSpace internal_neuron_parameter_space(
	    internal_population_size,
	    UncalibratedNeuron::ParameterSpace::NumNeuronCircuits({{CompartmentOnNeuron(), 1}}));
	Population internal_population{
	    internal_neuron, internal_population_shape, internal_neuron_parameter_space, time_domain};

	// Projection
	UncalibratedSynapse synapse;

	std::vector<UncalibratedSynapse::Weight> synapse_weights(
	    internal_population_size, UncalibratedSynapse::Weight(63));

	UncalibratedSynapse::ParameterSpace projection_paramter_space(synapse_weights);

	std::vector<MultiIndex> connection_indices;
	connection_indices.reserve(internal_population_size);
	for (size_t i = 0; i < internal_population_size; i++) {
		connection_indices.push_back(MultiIndex({i, i}));
	}
	ListMultiIndexSequence one_to_one_sequence(connection_indices);

	SequenceConnector connector{
	    CuboidMultiIndexSequence({internal_population_size}),
	    CuboidMultiIndexSequence({internal_population_size}), one_to_one_sequence};

	Projection projection(synapse, projection_paramter_space, connector, time_domain);

	// Spiker recorders
	SpikeRecorder spike_recorder(CuboidMultiIndexSequence({internal_population_size}), time_domain);
	// Input data
	InputData input_data;


	// Construct network
	std::vector<grenade::common::VertexOnTopology> external_population_descriptors;
	std::vector<grenade::common::VertexOnTopology> internal_population_descriptors;
	std::vector<grenade::common::VertexOnTopology> spike_recorder_descriptors;
	for (size_t _ = 0; _ < num_internal_populations; _++) {
		// Internal population input data
		auto const chip = get_chip_config_bypass_excitatory();
		UncalibratedNeuron::ParameterSpace::Parameterization internal_population_paramterization;
		std::vector<size_t> all_source_neurons;
		for (size_t i = 0; i < internal_population_size; ++i) {
			all_source_neurons.push_back(i);
		}
		internal_population_paramterization.configs.resize(
		    internal_population_size,
		    {{grenade::common::CompartmentOnNeuron(),
		      {chip.neuron_block.atomic_neurons.at(AtomicNeuronOnDLS())}}});
		internal_population_paramterization.base_configs.emplace_back(all_source_neurons, chip);

		// Projection input data
		std::vector<UncalibratedSynapse::Weight> weights;
		for (size_t i = 0; i < projection.size(); i++) {
			weights.push_back(UncalibratedSynapse::Weight(63));
		}
		UncalibratedSynapse::ParameterSpace::Parameterization projection_input_data(weights);


		auto external_population_descriptor = model_graph.add_vertex(external_population);

		auto internal_population_descriptor = model_graph.add_vertex(internal_population);
		input_data.ports.set(
		    {internal_population_descriptor, 1}, internal_population_paramterization);

		auto projection_descriptor = model_graph.add_vertex(projection);
		model_graph.add_edge(
		    external_population_descriptor, projection_descriptor,
		    Edge(
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit()}),
		        CuboidMultiIndexSequence({internal_population_size}), 0, 0));
		model_graph.add_edge(
		    projection_descriptor, internal_population_descriptor,
		    Edge(
		        CuboidMultiIndexSequence({internal_population_size}),
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit(),
		             ReceptorOnCompartmentDimensionUnit()}),
		        0, 0));
		input_data.ports.set({projection_descriptor, 1}, projection_input_data);

		auto spike_recorder_descriptor = model_graph.add_vertex(spike_recorder);
		model_graph.add_edge(
		    internal_population_descriptor, spike_recorder_descriptor,
		    Edge(
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit()}),
		        CuboidMultiIndexSequence({internal_population_size}), 0, 0));

		external_population_descriptors.push_back(external_population_descriptor);
		internal_population_descriptors.push_back(internal_population_descriptor);
		spike_recorder_descriptors.push_back(spike_recorder_descriptor);
	}

	for (auto const& [source, target] : connections) {
		// Projection input data
		std::vector<UncalibratedSynapse::Weight> weights;
		for (size_t i = 0; i < projection.size(); i++) {
			weights.push_back(UncalibratedSynapse::Weight(63));
		}
		UncalibratedSynapse::ParameterSpace::Parameterization projection_input_data(weights);

		auto projection_descriptor = model_graph.add_vertex(projection);
		model_graph.add_edge(
		    internal_population_descriptors.at(source), projection_descriptor,
		    Edge(
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit()}),
		        CuboidMultiIndexSequence({internal_population_size}), 0, 0));
		model_graph.add_edge(
		    projection_descriptor, internal_population_descriptors.at(target),
		    Edge(
		        CuboidMultiIndexSequence({internal_population_size}),
		        CuboidMultiIndexSequence(
		            {internal_population_size, 1, 1},
		            {CellOnPopulationDimensionUnit(), CompartmentOnNeuronDimensionUnit(),
		             ReceptorOnCompartmentDimensionUnit()}),
		        0, 0));

		input_data.ports.set({projection_descriptor, 1}, projection_input_data);
	}

	// Runtime
	input_data.time_domain_runtimes.set(
	    time_domain, ClockCycleTimeDomainRuntimes(
	                     {grenade::vx::common::Time(
	                         grenade::vx::common::Time::fpga_clock_cycles_per_us *
	                         1000000)},               // 1s just one batch entry
	                     grenade::vx::common::Time()) // no inter batch wait as only one batch entry
	);

	// External input
	size_t spike_count = 0;
	for (size_t pop_index = 0; pop_index < num_external_spikes_per_population.size(); pop_index++) {
		auto const& external_population_descriptor = external_population_descriptors.at(pop_index);

		std::vector<std::vector<grenade::vx::common::Time>> spike_times_single_batch;
		for (size_t _ = 0; _ < internal_population_size; _++) {
			std::vector<grenade::vx::common::Time> spike_sequence;
			spike_sequence.resize(num_external_spikes_per_population.at(pop_index));
			for (size_t spike = 0; spike < num_external_spikes_per_population.at(pop_index);
			     spike++) {
				spike_sequence.at(spike) = grenade::vx::common::Time(
				    grenade::vx::common::Time::fpga_clock_cycles_per_us * (10 * spike_count + 10));
				spike_count++;
			}
			spike_times_single_batch.push_back(spike_sequence);
		}
		std::vector<std::vector<std::vector<grenade::vx::common::Time>>> spike_times{
		    spike_times_single_batch};
		ExternalSourceNeuron::Dynamics external_input(spike_times);
		input_data.ports.set({external_population_descriptor, 0}, external_input);
	}

	// Executor
	grenade::vx::execution::JITGraphExecutor executor(true);

	// Map to hw level
	FixtureCalibration calibration;
	auto const mapped_topology =
	    GreedyMapper()(std::make_shared<Topology>(model_graph), calibration, executor);
	auto const mapped_input_data = mapped_topology.map_root_input_data(input_data);

	// Execute on hw
	auto const mapped_results = grenade::vx::execution::run(
	    executor, std::make_shared<LinkedTopology>(mapped_topology), mapped_input_data);

	// Read results
	auto const results = mapped_topology.map_root_output_data(mapped_results);

	std::vector<SpikeRecorder::Results::Spikes> spike_recordings;
	for (auto const& spike_recorder_descriptor : spike_recorder_descriptors) {
		spike_recordings.push_back(dynamic_cast<SpikeRecorder::Results const&>(
		                               results.ports.get({spike_recorder_descriptor, 0}))
		                               .spikes);
	}
	return spike_recordings;
};

auto assert_on_spike_recordings_in_chain =
    [](std::vector<grenade::vx::network::abstract::SpikeRecorder::Results::Spikes> const&
           recordings,
       double spike_count_leeway,
       size_t initial_spike_count) {
	    for (size_t neuron = 0; neuron < recordings.at(0).at(0).size(); neuron++) {
		    if (recordings.at(0).at(0).at(neuron).size() <
		            initial_spike_count * (1 - spike_count_leeway) ||
		        recordings.at(0).at(0).at(neuron).size() >
		            initial_spike_count * (1 + spike_count_leeway)) {
			    return false;
		    }
	    }

	    for (size_t pop = 1; pop < recordings.size(); pop++) {
		    for (size_t batch = 0; batch < recordings.at(pop).size(); batch++) {
			    for (size_t neuron = 0; neuron < recordings.at(pop).at(batch).size(); neuron++) {
				    if (recordings.at(pop).at(batch).at(neuron).size() <
				            recordings.at(pop - 1).at(batch).at(neuron).size() *
				                (1 - spike_count_leeway) ||
				        recordings.at(pop).at(batch).at(neuron).size() >
				            recordings.at(pop - 1).at(batch).at(neuron).size() *
				                (1 + spike_count_leeway)) {
					    return false;
				    }
			    }
		    }
	    }
	    return true;
    };

auto assert_on_spike_recordings_spike_count =
    [](std::vector<grenade::vx::network::abstract::SpikeRecorder::Results::Spikes> const&
           recordings,
       double spike_count_leeway,
       std::vector<size_t> expected_spike_counts) {
	    assert(recordings.size() == expected_spike_counts.size());

	    for (size_t i = 0; i < recordings.size(); i++) {
		    for (auto const& neuron_spikes : recordings.at(i).at(0)) {
			    if (neuron_spikes.size() < expected_spike_counts.at(i) * (1 - spike_count_leeway) ||
			        neuron_spikes.size() > expected_spike_counts.at(i) * (1 + spike_count_leeway)) {
				    return false;
			    }
		    }
	    }
	    return true;
    };

TEST(InterChipRouting, ChainFullChips)
{
	constexpr size_t num_spikes = 100;
	for (auto const& number_pops : {2, 3, 4}) {
		auto spike_recordings =
		    test_chain(halco::hicann_dls::vx::v3::AtomicNeuronOnDLS::size, number_pops, num_spikes);
		EXPECT_TRUE(assert_on_spike_recordings_in_chain(spike_recordings, 0.2, num_spikes));
	}
}

TEST(InterChipRouting, ChainHalfFilledChips)
{
	constexpr size_t num_spikes = 10;
	constexpr size_t number_pops = 8;
	for (size_t run = 0; run < 5; run++) {
		auto spike_recordings = test_chain(
		    halco::hicann_dls::vx::v3::AtomicNeuronOnDLS::size / 2, number_pops, num_spikes);
		EXPECT_TRUE(assert_on_spike_recordings_in_chain(spike_recordings, 0.2, num_spikes));
	}
}

TEST(InterChipRouting, ConnectionListNoConnection)
{
	constexpr size_t population_size = 256;
	constexpr size_t population_count = 8;
	std::vector<size_t> num_spikes(population_count, 20);

	auto spike_recordings =
	    test_network_from_connection_list(population_size, population_count, num_spikes, {});
	EXPECT_TRUE(assert_on_spike_recordings_spike_count(spike_recordings, 0.2, num_spikes));
}

TEST(InterChipRouting, ConnectionListSingleChip)
{
	constexpr size_t population_size = 129;
	constexpr size_t population_count = 3;
	std::vector<size_t> num_spikes{100, 50, 0};
	std::vector<size_t> num_expected_spikes{100, 50, 150};
	std::vector<std::pair<size_t, size_t>> connections{{0, 2}, {1, 2}};

	auto spike_recordings = test_network_from_connection_list(
	    population_size, population_count, num_spikes, connections);
	EXPECT_TRUE(assert_on_spike_recordings_spike_count(spike_recordings, 0.2, num_expected_spikes));
}

TEST(InterChipRouting, ConnectionListFourPopulations)
{
	constexpr size_t population_size = 129;
	constexpr size_t population_count = 4;
	std::vector<size_t> num_spikes{100, 30, 0, 0};
	std::vector<size_t> num_expected_spikes{100, 30, 100, 130};
	std::vector<std::pair<size_t, size_t>> connections{{0, 2}, {0, 3}, {1, 3}};

	auto spike_recordings = test_network_from_connection_list(
	    population_size, population_count, num_spikes, connections);
	EXPECT_TRUE(assert_on_spike_recordings_spike_count(spike_recordings, 0.2, num_expected_spikes));
}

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

auto test_multichip_routing = [](size_t internal_population_size,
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

auto assert_on_spike_recordings =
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


TEST(InterChipRouting, RoutingChainFullChips)
{
	constexpr size_t num_spikes = 100;
	for (auto const& number_pops : {2, 3, 4}) {
		auto spike_recordings = test_multichip_routing(
		    halco::hicann_dls::vx::v3::AtomicNeuronOnDLS::size, number_pops, num_spikes);
		EXPECT_TRUE(assert_on_spike_recordings(spike_recordings, 0.1, num_spikes));
	}
}

TEST(InterChipRouting, RoutingChainHalfFilledChips)
{
	constexpr size_t num_spikes = 100;
	for (auto const& number_pops : {2, 3, 4, 5, 6, 7, 8}) {
		auto spike_recordings = test_multichip_routing(
		    halco::hicann_dls::vx::v3::AtomicNeuronOnDLS::size / 2, number_pops, num_spikes);
		EXPECT_TRUE(assert_on_spike_recordings(spike_recordings, 0.1, num_spikes));
	}
}
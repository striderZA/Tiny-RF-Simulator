// Network Analyzer v3 — engine + widget tests (Task 3 rewrite).
//
// The v3 engine is a singleton instrument panel, not an IComponentEngine: it
// is constructed directly with (NodeGraphEngine&, IMeasurementChainHost&) and
// measures a chain of REAL graph components on a private, throwaway clone
// chain ("cheat" mode — the real simulation is never read for signal purposes
// and never written to; see network_analyzer_engine.h). These tests build
// small real DUT chains (plain engines + NodeGraphEngine links), inject a
// test-local IMeasurementChainHost, and verify runner and analyzer measurement semantics.
#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "circulator_engine.h"
#include "combiner4_engine.h"
#include "combiner_engine.h"
#include "common.h"
#include "ideal_filter_engine.h"
#include "measurement_chain_runner.h"
#include "mixer_engine.h"
#include "network_analyzer_engine.h"
#include "network_analyzer_widget.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_3to1_engine.h"
#include "rf_switch_4to1_engine.h"
#include "rf_switch_engine.h"
#include "signal_generator_engine.h"
#include "spectrum.h"
#include "splitter_engine.h"
#include "sweep_response.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <string_view>
#include <tuple>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

// Test-local implementation of the engine's injected lookups (see
// network_analyzer_engine.h). componentForNode resolves a real graph node to
// the live test engine; beginScratchPass hands out a throwaway scratch graph
// whose createClone builds a fresh engine of the requested type (params are
// applied afterwards via deserialize()). Hand-rolled here because the
// app-layer adapter (RfSimulatorApp::NaHost) is a private nested class that
// cannot be reused without dragging the whole app into this standalone target.
class TestNaScratch final : public IMeasurementChainScratch {
  public:
    IComponentEngine *createClone(std::string_view type, int id) override {
        if (type == "generator")
            return make<SignalGeneratorEngine>(id);
        if (type == "attenuator")
            return make<AttenuatorEngine>(id);
        if (type == "amplifier")
            return make<AmplifierEngine>(id);
        if (type == "mixer")
            return make<MixerEngine>(id);
        if (type == "splitter")
            return make<SplitterEngine>(id);
        if (type == "combiner")
            return make<CombinerEngine>(id);
        if (type == "combiner_4to1")
            return make<Combiner4Engine>(id);
        if (type == "circulator")
            return make<CirculatorEngine>(id);
        if (type == "filter")
            return make<IdealFilterEngine>(id);
        if (type == "rf_switch_spdt_2to1")
            return make<RFSwitch2to1Engine>(id);
        if (type == "rf_switch_sp3t_3to1")
            return make<RFSwitch3to1Engine>(id);
        if (type == "rf_switch_sp4t_4to1")
            return make<RFSwitch4to1Engine>(id);
        if (type == "rf_switch_spdt")
            return make<RFSwitchEngine>(id);
        return nullptr;
    }

  private:
    NodeGraphEngine m_graph;
    std::vector<std::unique_ptr<IComponentEngine>> m_owned;

    template <typename T> IComponentEngine *make(int id) {
        auto ptr = std::make_unique<T>(id, m_graph);
        IComponentEngine *raw = ptr.get();
        m_owned.push_back(std::move(ptr));
        return raw;
    }
};

class TestNaHost final : public IMeasurementChainHost {
  public:
    explicit TestNaHost(std::vector<IComponentEngine *> chain) {
        for (auto *comp : chain)
            m_by_node[comp->graphNodeId()] = comp;
    }

    IComponentEngine *componentForNode(int graph_node_id) const override {
        auto it = m_by_node.find(graph_node_id);
        return it == m_by_node.end() ? nullptr : it->second;
    }

    std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const override {
        return std::make_unique<TestNaScratch>();
    }

  private:
    std::map<int, IComponentEngine *> m_by_node;
};

// Issue #169's switched filter bank: a 1:2 switch fans out to two parallel
// branches that rejoin at a 2:1 switch. Attenuators stand in for the filters
// so expected values are exact; both switches keep their 0.5 dB insertion
// loss and 40 dB isolation unless a test changes them.
struct FilterBank_test_network_analyzer {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen{1, graph};
    RFSwitchEngine fan_out{2, graph};    // COM -> T1/T2
    AttenuatorEngine branch_1{3, graph}; // on T1
    AttenuatorEngine branch_2{4, graph}; // on T2
    RFSwitch2to1Engine fan_in{5, graph}; // T1/T2 -> COM
    TestNaHost host{{&gen, &fan_out, &branch_1, &branch_2, &fan_in}};

    FilterBank_test_network_analyzer() {
        branch_1.setAttenuation(3.0);
        branch_2.setAttenuation(10.0);
        graph.addLink(gen.outputPinId(), fan_out.inputPinId(0));
        graph.addLink(fan_out.outputPinId(0), branch_1.inputPinId());
        graph.addLink(fan_out.outputPinId(1), branch_2.inputPinId());
        graph.addLink(branch_1.outputPinId(), fan_in.inputPinId(0));
        graph.addLink(branch_2.outputPinId(), fan_in.inputPinId(1));
    }

    void setThrows(int fan_out_throw, int fan_in_throw) {
        fan_out.setActiveThrow(fan_out_throw);
        fan_in.setActiveThrow(fan_in_throw);
    }

    void setIsolation(double dB) {
        fan_out.setIsolation_dB(dB);
        fan_in.setIsolation_dB(dB);
    }
};
namespace {
// Local copies of NonlinearModel's dBm<->linear unit helpers (detail::).
double dbmToW(double dBm) { return std::pow(10.0, dBm / 10.0) * 0.001; }
double dbmToV(double dBm) { return std::sqrt(dbmToW(dBm) * 50.0); }
double vToDbm(double V) { return 10.0 * std::log10((V * V / 50.0) / 0.001); }
} // namespace

} // namespace

TEST_CASE("MeasurementChainRunner: one prepared chain accepts successive stimuli",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    atten.setAttenuation(10.0);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});

    auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), atten.outputPinId());
    REQUIRE(path.has_value());
    IsolatedChainRunner runner(host);
    REQUIRE(runner.prepare(*path));

    Spectrum first;
    first.tones.push_back({1e9, -20.0, 0.0});
    Spectrum second;
    second.tones.push_back({1e9, -35.0, 0.0});
    const Spectrum *first_result = runner.run(first);
    REQUIRE(first_result != nullptr);
    REQUIRE(first_result->tones.size() == 1);
    REQUIRE_THAT(first_result->tones[0].power_dBm, WithinAbs(-30.0, 0.05));
    const Spectrum *second_result = runner.run(second);
    REQUIRE(second_result != nullptr);
    REQUIRE(second_result->tones.size() == 1);
    REQUIRE_THAT(second_result->tones[0].power_dBm, WithinAbs(-45.0, 0.05));
}

TEST_CASE("MeasurementChainRunner: path preserves exact multi-output ports",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    SplitterEngine splitter(2, graph);
    AttenuatorEngine atten(3, graph);
    graph.addLink(gen.outputPinId(), splitter.inputPinId());
    graph.addLink(splitter.outputPinId(1), atten.inputPinId());
    TestNaHost host({&gen, &splitter, &atten});
    auto point_b_path =
        findMeasurementChainPath(graph, host, gen.outputPinId(), splitter.outputPinId(1));
    REQUIRE(point_b_path.has_value());
    REQUIRE(point_b_path->edges.size() == 1);
    REQUIRE(point_b_path->edges[0].output_port == 0);
    REQUIRE(point_b_path->point_b_output_port == 1);
    IsolatedChainRunner point_b_runner(host);
    REQUIRE(point_b_runner.prepare(*point_b_path));
    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    const Spectrum *point_b_result = point_b_runner.run(stimulus);
    REQUIRE(point_b_result != nullptr);
    REQUIRE(point_b_result->tones.size() == 1);
    REQUIRE_THAT(point_b_result->tones[0].power_dBm, WithinAbs(-23.0103, 0.05));

    auto edge_path = findMeasurementChainPath(graph, host, gen.outputPinId(), atten.outputPinId());
    REQUIRE(edge_path.has_value());
    REQUIRE(edge_path->edges.size() == 2);
    REQUIRE(edge_path->edges[1].output_port == 1);
    IsolatedChainRunner edge_runner(host);
    REQUIRE(edge_runner.prepare(*edge_path));
    const Spectrum *edge_result = edge_runner.run(stimulus);
    REQUIRE(edge_result != nullptr);
    REQUIRE_THAT(edge_result->tones[0].power_dBm, WithinAbs(-23.0103, 0.05));
}

TEST_CASE("Network Analyzer rejects an unconnected Point A output", "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SplitterEngine splitter(1, graph);
    AmplifierEngine amplifier(2, graph);
    amplifier.setGain_dB(10.0);
    graph.addLink(splitter.outputPinId(0), amplifier.inputPinId());
    TestNaHost host({&splitter, &amplifier});
    NetworkAnalyzerEngine analyzer(graph, host);
    analyzer.setStartFrequency(5.0e6);
    analyzer.setStopFrequency(10.0e6);
    analyzer.setPoints(2);
    analyzer.setPointA(splitter.outputPinId(0));
    analyzer.setPointB(amplifier.outputPinId());
    analyzer.update();
    REQUIRE_THAT(analyzer.gainDb()[0], WithinAbs(10.0, 0.1));

    analyzer.setPointA(splitter.outputPinId(1));
    analyzer.update();
    CHECK_FALSE(
        findMeasurementChainPath(graph, host, splitter.outputPinId(1), amplifier.outputPinId()));
    CHECK(std::isnan(analyzer.gainDb()[0]));
    CHECK(std::isnan(analyzer.noiseFigureDb()[0]));
    CHECK_FALSE(
        findMeasurementChainPath(graph, host, splitter.inputPinId(), amplifier.outputPinId()));

    analyzer.setPointA(splitter.outputPinId(0));
    analyzer.update();
    CHECK_THAT(analyzer.gainDb()[0], WithinAbs(10.0, 0.1));
}

TEST_CASE("MeasurementChainRunner: singly fed RF switch path is supported",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    RFSwitch2to1Engine sw(2, graph);
    sw.setActiveThrow(1);
    graph.addLink(gen.outputPinId(), sw.inputPinId(1));
    TestNaHost host({&gen, &sw});
    auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), sw.outputPinId());
    REQUIRE(path.has_value());
    REQUIRE(path->edges.size() == 1);
    REQUIRE(path->edges[0].input_port == 1);
    IsolatedChainRunner runner(host);
    REQUIRE(runner.prepare(*path));
    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    const Spectrum *result = runner.run(stimulus);
    REQUIRE(result != nullptr);
    REQUIRE(result->tones.size() == 1);
    REQUIRE_THAT(result->tones[0].power_dBm, WithinAbs(-20.5, 0.05));
}

TEST_CASE("MeasurementChainRunner: selected 3:1 throw wins coincident tone leakage",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    RFSwitch3to1Engine sw(2, graph);
    for (int port = 0; port < 3; ++port)
        graph.addLink(gen.outputPinId(), sw.inputPinId(port));
    TestNaHost host({&gen, &sw});

    const auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), sw.outputPinId());
    REQUIRE(path.has_value());
    REQUIRE(path->edges.size() == 3);

    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    for (int selected = 0; selected < 3; ++selected) {
        sw.setActiveThrow(selected);
        IsolatedChainRunner runner(host);
        REQUIRE(runner.prepare(*path));
        const Spectrum *result = runner.run(stimulus);
        REQUIRE(result != nullptr);
        REQUIRE(result->tones.size() == 3);
        const auto points = readSweepResponse({1e9}, *result);
        REQUIRE(points.size() == 1);
        REQUIRE(points[0].tone_dBm.has_value());
        CHECK_THAT(*points[0].tone_dBm, WithinAbs(-20.5, 0.05));
    }
}
TEST_CASE("MeasurementChainRunner: combiners resolve when every input traces to Point A",
          "[network_analyzer][runner]") {
    SECTION("single fed combiner input") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        CombinerEngine combiner(2, graph);
        AttenuatorEngine end(3, graph);
        graph.addLink(gen.outputPinId(), combiner.inputPinId(0));
        graph.addLink(combiner.outputPinId(), end.inputPinId());
        TestNaHost host({&gen, &combiner, &end});
        auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), end.outputPinId());
        REQUIRE(path.has_value());
        REQUIRE(path->components == std::vector<IComponentEngine *>{&gen, &combiner, &end});
        IsolatedChainRunner runner(host);
        REQUIRE(runner.prepare(*path));
        Spectrum stimulus;
        stimulus.tones.push_back({1e9, -20.0, 0.0});
        const Spectrum *result = runner.run(stimulus);
        REQUIRE(result != nullptr);
        REQUIRE(result->tones.size() == 1);
        REQUIRE_THAT(result->tones[0].power_dBm, WithinAbs(-23.0103, 0.01));
    }
    SECTION("fan-out rejoining at a combiner keeps both branches") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        SplitterEngine splitter(2, graph);
        AttenuatorEngine branch_a(3, graph);
        AttenuatorEngine branch_b(4, graph);
        CombinerEngine combiner(5, graph);
        graph.addLink(gen.outputPinId(), splitter.inputPinId());
        graph.addLink(splitter.outputPinId(0), branch_a.inputPinId());
        graph.addLink(splitter.outputPinId(1), branch_b.inputPinId());
        graph.addLink(branch_a.outputPinId(), combiner.inputPinId(0));
        graph.addLink(branch_b.outputPinId(), combiner.inputPinId(1));
        TestNaHost host({&gen, &splitter, &branch_a, &branch_b, &combiner});
        auto path =
            findMeasurementChainPath(graph, host, gen.outputPinId(), combiner.outputPinId());
        REQUIRE(path.has_value());
        REQUIRE(path->components ==
                std::vector<IComponentEngine *>{&gen, &splitter, &branch_a, &branch_b, &combiner});
        REQUIRE(path->edges.size() == 5);
        IsolatedChainRunner runner(host);
        REQUIRE(runner.prepare(*path));
        Spectrum stimulus;
        stimulus.tones.push_back({1e9, -20.0, 0.0});
        const Spectrum *result = runner.run(stimulus);
        REQUIRE(result != nullptr);
        REQUIRE(result->tones.size() == 2);
        for (const auto &tone : result->tones)
            REQUIRE_THAT(tone.power_dBm, WithinAbs(-20.0 - 3.0103 - 3.0103, 0.01));
    }
    SECTION("four-way combiner fed from one input") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        Combiner4Engine combiner(2, graph);
        AttenuatorEngine end(3, graph);
        graph.addLink(gen.outputPinId(), combiner.inputPinId(2));
        graph.addLink(combiner.outputPinId(), end.inputPinId());
        TestNaHost host({&gen, &combiner, &end});
        auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), end.outputPinId());
        REQUIRE(path.has_value());
        IsolatedChainRunner runner(host);
        REQUIRE(runner.prepare(*path));
        Spectrum stimulus;
        stimulus.tones.push_back({1e9, -20.0, 0.0});
        const Spectrum *result = runner.run(stimulus);
        REQUIRE(result != nullptr);
        REQUIRE(result->tones.size() == 1);
        REQUIRE_THAT(result->tones[0].power_dBm, WithinAbs(-20.0 - 6.0206, 0.01));
    }
    SECTION("combiner input fed by a second live source is rejected") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen_a(1, graph);
        SignalGeneratorEngine gen_b(2, graph);
        CombinerEngine combiner(3, graph);
        AttenuatorEngine end(4, graph);
        graph.addLink(gen_a.outputPinId(), combiner.inputPinId(0));
        graph.addLink(gen_b.outputPinId(), combiner.inputPinId(1));
        graph.addLink(combiner.outputPinId(), end.inputPinId());
        TestNaHost host({&gen_a, &gen_b, &combiner, &end});
        REQUIRE_FALSE(
            findMeasurementChainPath(graph, host, gen_a.outputPinId(), end.outputPinId()));
    }
    SECTION("multi-port passive path uses the wired input and output ports") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        CirculatorEngine circulator(2, graph);
        AttenuatorEngine end(3, graph);
        graph.addLink(gen.outputPinId(), circulator.inputPinId(0));
        graph.addLink(circulator.outputPinId(1), end.inputPinId());
        TestNaHost host({&gen, &circulator, &end});
        auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), end.outputPinId());
        REQUIRE(path.has_value());
        REQUIRE(path->edges.size() == 2);
        REQUIRE(path->edges[0].input_port == 0);
        REQUIRE(path->edges[1].output_port == 1);
        IsolatedChainRunner runner(host);
        REQUIRE(runner.prepare(*path));
        Spectrum stimulus;
        stimulus.tones.push_back({1e9, -20.0, 0.0});
        const Spectrum *result = runner.run(stimulus);
        REQUIRE(result != nullptr);
        REQUIRE(result->tones.size() == 1);
        REQUIRE_THAT(result->tones[0].power_dBm, WithinAbs(-20.5, 0.01));
    }
}

TEST_CASE("MeasurementChainRunner: unsupported circuits are rejected",
          "[network_analyzer][runner]") {
    SECTION("switch throw fed from outside the circuit") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen_a(1, graph);
        SignalGeneratorEngine gen_b(2, graph);
        RFSwitch2to1Engine sw(3, graph);
        graph.addLink(gen_a.outputPinId(), sw.inputPinId(0));
        graph.addLink(gen_b.outputPinId(), sw.inputPinId(1));
        TestNaHost host({&gen_a, &gen_b, &sw});
        REQUIRE_FALSE(findMeasurementChainPath(graph, host, gen_a.outputPinId(), sw.outputPinId()));
    }
    SECTION("two links into one input") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        SplitterEngine splitter(2, graph);
        AttenuatorEngine branch_a(3, graph);
        AttenuatorEngine branch_b(4, graph);
        AttenuatorEngine end(5, graph);
        graph.addLink(gen.outputPinId(), splitter.inputPinId());
        graph.addLink(splitter.outputPinId(0), branch_a.inputPinId());
        graph.addLink(splitter.outputPinId(1), branch_b.inputPinId());
        graph.addLink(branch_a.outputPinId(), end.inputPinId());
        graph.addLink(branch_b.outputPinId(), end.inputPinId());
        TestNaHost host({&gen, &splitter, &branch_a, &branch_b, &end});
        REQUIRE_FALSE(findMeasurementChainPath(graph, host, gen.outputPinId(), end.outputPinId()));
    }
    SECTION("cycle") {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        RFSwitch2to1Engine sw(2, graph);
        AttenuatorEngine feedback(3, graph);
        graph.addLink(gen.outputPinId(), sw.inputPinId(0));
        graph.addLink(sw.outputPinId(), feedback.inputPinId());
        graph.addLink(feedback.outputPinId(), sw.inputPinId(1));
        TestNaHost host({&gen, &sw, &feedback});
        REQUIRE_FALSE(
            findMeasurementChainPath(graph, host, gen.outputPinId(), feedback.outputPinId()));
    }
}

TEST_CASE("MeasurementChainRunner: switched filter bank runs both branches",
          "[network_analyzer][runner][issue169]") {
    FilterBank_test_network_analyzer bank;
    bank.setThrows(0, 0);
    auto path = findMeasurementChainPath(bank.graph, bank.host, bank.gen.outputPinId(),
                                         bank.fan_in.outputPinId());
    REQUIRE(path.has_value());
    // Topological order with ties broken by graph order: Point A's generator,
    // the fan-out, both branches, then Point B's switch.
    const std::vector<IComponentEngine *> expected_order{&bank.gen, &bank.fan_out, &bank.branch_1,
                                                         &bank.branch_2, &bank.fan_in};
    REQUIRE(path->components == expected_order);
    // Every link keeps its exact ports, so both 2:1 throws get their own
    // branch: (from, output port, to, input port) in components[] indices.
    using Wire = std::tuple<size_t, int, size_t, int>;
    std::vector<Wire> wires;
    for (const auto &edge : path->edges)
        wires.emplace_back(edge.from, edge.output_port, edge.to, edge.input_port);
    const std::vector<Wire> expected_wires{
        {0, 0, 1, 0}, {1, 0, 2, 0}, {1, 1, 3, 0}, {2, 0, 4, 0}, {3, 0, 4, 1}};
    REQUIRE(wires == expected_wires);

    IsolatedChainRunner runner(bank.host);
    REQUIRE(runner.prepare(*path));
    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    const Spectrum *result = runner.run(stimulus);
    REQUIRE(result != nullptr);
    // The selected T1 branch at insertion loss comes first, then the T2
    // branch leaking through both switches' isolation.
    REQUIRE(result->tones.size() == 2);
    REQUIRE_THAT(result->tones[0].power_dBm, WithinAbs(-20.0 - 0.5 - 3.0 - 0.5, 1e-9));
    REQUIRE_THAT(result->tones[1].power_dBm, WithinAbs(-20.0 - 40.0 - 10.0 - 40.0, 1e-9));
}

TEST_CASE("MeasurementChainRunner: SP4T 4:1 uses the active T4 input",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    RFSwitch4to1Engine sw(2, graph);
    AttenuatorEngine atten(3, graph);
    sw.setActiveThrow(3);
    graph.addLink(gen.outputPinId(), sw.inputPinId(3));
    graph.addLink(sw.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &sw, &atten});
    auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), atten.outputPinId());
    REQUIRE(path.has_value());
    IsolatedChainRunner runner(host);
    REQUIRE(runner.prepare(*path));
    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    const Spectrum *result = runner.run(stimulus);
    REQUIRE(result != nullptr);
    REQUIRE(result->tones.size() == 1);
    CHECK_THAT(result->tones[0].power_dBm, WithinAbs(-20.5, 1e-9));
}

TEST_CASE("MeasurementChainRunner: Point A feeds the measured circuit through one output",
          "[network_analyzer][runner][issue169]") {
    FilterBank_test_network_analyzer bank;
    // The branch is reachable only from its selected fan-out output.
    REQUIRE_FALSE(findMeasurementChainPath(bank.graph, bank.host, bank.fan_out.outputPinId(1),
                                           bank.branch_1.outputPinId()));
    const auto one_branch = findMeasurementChainPath(
        bank.graph, bank.host, bank.fan_out.outputPinId(0), bank.branch_1.outputPinId());
    REQUIRE(one_branch.has_value());
    REQUIRE(one_branch->edges.size() == 1);
    REQUIRE(one_branch->edges[0].output_port == 0);
    // Both fan-out outputs feed the 2:1 switch. The stimulus would replace
    // both alike and ignore the fan-out's own throw, so there is no faithful
    // measurement from there.
    REQUIRE_FALSE(findMeasurementChainPath(bank.graph, bank.host, bank.fan_out.outputPinId(0),
                                           bank.fan_in.outputPinId()));
}

TEST_CASE("MeasurementChainRunner: prepare refuses a path it cannot wire faithfully",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine first(2, graph);
    RFSwitch2to1Engine sw(3, graph);
    TestNaHost host({&gen, &first, &sw});
    using Edge = MeasurementChainPath::Edge;
    // Baseline: the stimulus feeds `first`, which feeds the switch's T1.
    MeasurementChainPath path;
    path.components = {&gen, &first, &sw};
    path.edges = {Edge{0, 0, 1, 0}, Edge{1, 0, 2, 0}};
    IsolatedChainRunner runner(host);
    REQUIRE(runner.prepare(path));

    SECTION("an edge into Point A's component") {
        path.edges.push_back(Edge{1, 0, 0, 0});
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("an input port the clone does not have") {
        path.edges[1].input_port = 2;
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("an output port the clone does not have") {
        path.edges[1].output_port = 1;
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("an edge running against the clone order") {
        // The stimulus feeds the switch, whose output feeds `first`, listed
        // before it: `first` would run on the switch's stale output.
        path.edges = {Edge{0, 0, 2, 0}, Edge{2, 0, 1, 0}};
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("two edges into one input") {
        path.edges.push_back(Edge{0, 0, 2, 0});
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("no edge carrying the stimulus") {
        path.edges.erase(path.edges.begin());
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("a stimulus edge from an output Point A does not have") {
        path.edges[0].output_port = 1;
        REQUIRE_FALSE(runner.prepare(path));
        path.edges[0].output_port = -1;
        REQUIRE_FALSE(runner.prepare(path));
    }
    SECTION("no Point A component") {
        path.components[0] = nullptr;
        REQUIRE_FALSE(runner.prepare(path));
    }
}

TEST_CASE("MeasurementChainRunner: scratch run does not mutate live engine state",
          "[network_analyzer][runner]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    gen.addTone(1e9, -20.0);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    gen.update(0.0);
    atten.node().inputs[0] = &gen.node().outputs[0];
    atten.update(0.0);
    TestNaHost host({&gen, &atten});
    const auto gen_state = gen.serialize();
    const auto atten_state = atten.serialize();
    const Spectrum gen_output_before = gen.node().outputs[0];
    const Spectrum atten_output_before = atten.node().outputs[0];
    const Spectrum *const live_input_before = atten.node().inputs[0];
    const size_t link_count_before = graph.links().size();
    auto path = findMeasurementChainPath(graph, host, gen.outputPinId(), atten.outputPinId());
    REQUIRE(path.has_value());
    IsolatedChainRunner runner(host);
    REQUIRE(runner.prepare(*path));
    Spectrum stimulus;
    stimulus.tones.push_back({1e9, -20.0, 0.0});
    REQUIRE(runner.run(stimulus) != nullptr);
    REQUIRE(gen.serialize() == gen_state);
    REQUIRE(atten.serialize() == atten_state);
    REQUIRE(atten.node().inputs[0] == live_input_before);
    REQUIRE(graph.links().size() == link_count_before);
    REQUIRE(gen.node().outputs[0].tones.size() == gen_output_before.tones.size());
    REQUIRE(atten.node().outputs[0].tones.size() == atten_output_before.tones.size());
    REQUIRE(gen.node().outputs[0].tones[0].power_dBm == gen_output_before.tones[0].power_dBm);
    REQUIRE(atten.node().outputs[0].tones[0].power_dBm == atten_output_before.tones[0].power_dBm);
}

// ---------------------------------------------------------------------------
// 1. Stimulus correctness — points() frequencies, evenly spaced start->stop.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: sweep frequencies are evenly spaced start to stop",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.update();

    const auto &freqs = na.sweepFrequencies();
    REQUIRE(freqs.size() == 21);
    REQUIRE_THAT(freqs.front(), WithinAbs(1e9, 1.0));
    REQUIRE_THAT(freqs.back(), WithinAbs(2e9, 1.0));
    const double step = (2e9 - 1e9) / 20.0;
    for (size_t i = 1; i < freqs.size(); ++i)
        REQUIRE_THAT(freqs[i] - freqs[i - 1], WithinAbs(step, 1.0));
}

TEST_CASE("Nonlinear third harmonic is 9.54 dB below equal-power IM3",
          "[network_analyzer][nonlinear]") {
    NonlinearModel model;
    model.setEnabled(true);
    model.setOIP3_dBm(20.0);
    const NonlinearModel::GainFn unit_gain = [](double) { return 1.0; };

    const auto h3 = model.process({{1.0e9, -10.0, 0.0}}, unit_gain);
    const auto im3 = model.process({{1.0e9, -10.0, 0.0}, {1.1e9, -10.0, 0.0}}, unit_gain);
    const auto product_power = [](const NonlinearModel::Result &result, double frequency) {
        for (const auto &tone : result.extra_tones) {
            if (std::abs(tone.freq_Hz - frequency) < 1.0)
                return tone.power_dBm;
        }
        return std::numeric_limits<double>::quiet_NaN();
    };

    const double h3_dBm = product_power(h3, 3.0e9);
    const double im3_dBm = product_power(im3, 0.9e9);
    REQUIRE(std::isfinite(h3_dBm));
    REQUIRE(std::isfinite(im3_dBm));
    CHECK_THAT(h3_dBm - im3_dBm, WithinAbs(-9.54, 0.05));
}

TEST_CASE("NetworkAnalyzer: configured stimulus power reaches the isolated chain",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine amp(2, graph);
    amp.setGain_dB(20.0);
    amp.setNF_dB(0.0);
    amp.setEnableNonlinear(true);
    amp.setOIP3_dBm(0.0); // OIP2 stays at the 100 dBm default
    graph.addLink(gen.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(2);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());

    // Closed form for the two equal tones (1 and 2 GHz) at output power Pout, OIP3 = 0 dBm,
    // OIP2 = 100 dBm (its products are below -100 dBm, so they are dropped). Each tone is
    // compressed by 20*log10(1 - Pout/OIP3), so the gain is 20 dB plus that compression.
    const auto expected_gain_dB = [](double stim_dBm) {
        const double ratio = dbmToW(stim_dBm + 20.0) / dbmToW(0.0); // Pout / OIP3, linear
        return 20.0 + 20.0 * std::log10(1.0 - ratio);
    };
    const auto check_gain = [&](double stim_dBm) {
        na.setStimulusPower(stim_dBm);
        na.update();
        REQUIRE(na.gainDb().size() == 2);
        for (double g : na.gainDb())
            REQUIRE_THAT(g, WithinAbs(expected_gain_dB(stim_dBm), 0.01));
        return expected_gain_dB(stim_dBm);
    };

    // -40 dBm: Pout is -20 dBm, ratio 0.01, so the compression is 20*log10(0.99) = -0.087 dB.
    const double near_linear = check_gain(-40.0);
    REQUIRE_THAT(near_linear, WithinAbs(19.913, 0.01));
    // -30 dBm: compressed, measured gain matches the closed form and is lower.
    const double compressed = check_gain(-30.0);
    REQUIRE(compressed < near_linear);

    // Deeply into compression the output saturates at half the linear output: the fundamental
    // sits 3.01 dB below the linear 50 dBm, so the gain is 20 dB - 3.01 dB.
    na.setStimulusPower(30.0);
    na.update();
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(20.0 + 10.0 * std::log10(0.5), 0.01));
}

// ---------------------------------------------------------------------------
// 2. Gain accuracy — Generator -> Attenuator(10 dB), A/B on their real output
//    pins, real link between them: gainDb == -10 dB across the sweep.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: gain accuracy against a real attenuator chain", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    atten.setAttenuation(10.0);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 21);
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(-10.0, 0.05));
    // A passive pad's noise figure equals its attenuation.
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(10.0, 0.1));
}

// ---------------------------------------------------------------------------
// 3. Y-factor NF — a pad's Y-factor noise figure equals its attenuation, and a
//    pad-plus-amplifier cascade matches Friis. The analyzer switches its
//    synthetic source between 290 K and the hot temperature its ENR names.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: Y-factor noise figure of a 3 dB attenuator", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    atten.setAttenuation(3.0103);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.setSourceEnrDb(15.0);
    na.update();

    REQUIRE(na.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    REQUIRE(na.sourceEnrDb() == 15.0);
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(3.0103, 0.05));
}

// Attenuator (3.0103 dB) -> Amplifier (20 dB, 5 dB NF): F = F1 + (F2 - 1)/G1.
TEST_CASE("NetworkAnalyzer: Y-factor cascade noise figure matches Friis", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine pad(2, graph);
    pad.setAttenuation(3.0103);
    AmplifierEngine amp(3, graph);
    amp.setGain_dB(20.0);
    amp.setNF_dB(5.0);
    graph.addLink(gen.outputPinId(), pad.inputPinId());
    graph.addLink(pad.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &pad, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());
    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.setSourceEnrDb(15.0);
    na.update();

    const double f1 = std::pow(10.0, 3.0103 / 10.0);
    const double f2 = std::pow(10.0, 5.0 / 10.0);
    const double g1 = 1.0 / f1;
    const double expected = 10.0 * std::log10(f1 + (f2 - 1.0) / g1);
    REQUIRE(na.noiseFigureDb().size() == 21);
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(expected, 0.1));
}

// ---------------------------------------------------------------------------
// 3. NF accuracy — Generator -> Amplifier(manual gain/NF), A/B on their
//    outputs: noiseFigureDb == configured NF across the sweep.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: noise figure accuracy against a real amplifier chain",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine amp(2, graph);
    amp.setGain_dB(20.0);
    amp.setNF_dB(5.0);
    graph.addLink(gen.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 21);
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(5.0, 0.1));
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(20.0, 0.05));
}

// A splitter output is a passive -3.01 dB stage: the analyzer reads NF as (noise_out / gain) / kT,
// so a kT input must read kT out over gain 0.5, which is 3.01 dB.
TEST_CASE("NetworkAnalyzer: splitter output reads 3.01 dB noise figure",
          "[network_analyzer][splitter][issue277]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    SplitterEngine splitter(2, graph);
    graph.addLink(gen.outputPinId(), splitter.inputPinId());
    TestNaHost host({&gen, &splitter});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(21);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(splitter.outputPinId(0));
    na.update();

    REQUIRE(na.gainDb().size() == 21);
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(-3.0103, 0.05));
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(3.0103, 0.05));
}

namespace {

// A matched 2-port delay line: S21 = exp(-j*2*pi*f*tau).
std::filesystem::path writeAnalyzerDelayLineS2p(double delay_s) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("na_delay_" + test_temp_paths::processTag() + ".s2p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n";
    for (int i = 0; i < 41; ++i) {
        const double frequency = 0.5e9 + i * 0.05e9;
        const double phase = -2.0 * std::numbers::pi * frequency * delay_s;
        out << frequency << " 0 0 " << std::cos(phase) << ' ' << std::sin(phase) << " 0 0 0 0\n";
    }
    return path;
}

} // namespace

// Group delay is the derivative of the unwrapped response phase: a known 1 ns line must read
// 1 ns across the sweep, with a tone/bin phase that agrees with the S-parameter engines.
TEST_CASE("NetworkAnalyzer: group delay of a known 1 ns delay line reads 1 ns",
          "[network_analyzer][group_delay]") {
    const auto path = writeAnalyzerDelayLineS2p(1e-9);
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine amp(2, graph);
    amp.setSParamFilepath(path.string());
    REQUIRE(amp.sparamLoaded());
    graph.addLink(gen.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(0.8e9);
    na.setStopFrequency(2.2e9);
    na.setPoints(29); // 50 MHz steps, aligned with the file grid so no interpolation error
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());
    na.update();

    REQUIRE(na.groupDelayS().size() == 29);
    for (double delay : na.groupDelayS()) {
        REQUIRE(std::isfinite(delay));
        REQUIRE_THAT(delay, WithinAbs(1e-9, 1e-12));
    }
    std::filesystem::remove(path);
}

// Points outside an S-parameter file's band hold the edge value, so the analyzer must not
// report them as measured gain or NF: they stay NaN. Band of the shipped amp S2P: 10 MHz-26.5 GHz.
TEST_CASE("NetworkAnalyzer: out-of-band S-parameter sweep points read NaN",
          "[network_analyzer][issue285]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine amp(2, graph);
    amp.setSParamFilepath(std::string(PROJECT_SOURCE_DIR) +
                          "/component_data/library/amplifiers/marki/"
                          "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p");
    REQUIRE(amp.sparamLoaded());
    graph.addLink(gen.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(20e9);
    na.setStopFrequency(30e9);
    na.setPoints(11);
    na.setStimulusPower(-30.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    REQUIRE(na.noiseFigureDb().size() == 11);
    for (size_t i = 0; i < 11; ++i) {
        const double f = na.sweepFrequencies()[i];
        if (f <= 26.5e9) {
            REQUIRE(std::isfinite(na.gainDb()[i]));
        } else {
            REQUIRE(std::isnan(na.gainDb()[i]));
            REQUIRE(std::isnan(na.noiseFigureDb()[i]));
        }
    }
}

// ---------------------------------------------------------------------------
// 4. Non-invasiveness — a real second consumer already reads a component's
//    output; probing that same output as Point A leaves the real consumer's
//    measured tones/noise bit-identical before and after the NA runs.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: probing does not perturb a real consumer", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    gen.addTone(1e9, -20.0);
    SplitterEngine splitter(2, graph);
    AttenuatorEngine consumer(3, graph); // real second consumer of splitter OUT1
    AttenuatorEngine branch(4, graph);   // second consumer of splitter OUT1 -> Point B
    graph.addLink(gen.outputPinId(), splitter.inputPinId());
    graph.addLink(splitter.outputPinId(), consumer.inputPinId());
    graph.addLink(splitter.outputPinId(), branch.inputPinId());
    // NodeGraphEngine links are topology-only; wire the real execution paths.
    splitter.node().inputs[0] = &gen.node().outputs[0];
    consumer.node().inputs[0] = &splitter.node().outputs[0];
    branch.node().inputs[0] = &splitter.node().outputs[0];

    TestNaHost host({&gen, &splitter, &consumer, &branch});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);

    const auto run_real_chain = [&]() {
        gen.update(0.0);
        splitter.update(0.0);
        consumer.update(0.0);
        branch.update(0.0);
    };

    // Baseline: the real chain runs with no NA probing anywhere.
    run_real_chain();
    const Spectrum baseline = consumer.node().outputs[0]; // copy snapshot

    // Probe: Point A = splitter OUT1 — the very output the real consumer
    // reads; Point B = branch output (unique path splitter -> branch). The NA
    // must measure on a private clone chain, leaving every real component
    // untouched.
    na.setPointA(splitter.outputPinId());
    na.setPointB(branch.outputPinId());
    na.update();

    // The consumer's output is bit-identical (exact equality, not Approx).
    const Spectrum &after = consumer.node().outputs[0];
    REQUIRE(after.frequencies == baseline.frequencies);
    REQUIRE(after.noise_total_W == baseline.noise_total_W);
    REQUIRE(after.tones.size() == baseline.tones.size());
    for (size_t i = 0; i < baseline.tones.size(); ++i) {
        REQUIRE(after.tones[i].freq_Hz == baseline.tones[i].freq_Hz);
        REQUIRE(after.tones[i].power_dBm == baseline.tones[i].power_dBm);
        REQUIRE(after.tones[i].phase_deg == baseline.tones[i].phase_deg);
    }

    // Re-running the real chain after the NA pass still reproduces the
    // baseline (the NA must not have written into any real input/output).
    run_real_chain();
    const Spectrum &rerun = consumer.node().outputs[0];
    REQUIRE(rerun.tones.size() == baseline.tones.size());
    for (size_t i = 0; i < baseline.tones.size(); ++i)
        REQUIRE(rerun.tones[i].power_dBm == baseline.tones[i].power_dBm);

    // The NA measurement itself is valid on the unique splitter->branch path
    // (the splitter itself is upstream of Point A and excluded from the chain).
    REQUIRE_FALSE(na.gainDb().empty());
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(0.0, 0.05)); // branch attenuator at 0 dB
}

// ---------------------------------------------------------------------------
// 5. No path — Point A/B on disconnected components -> all-NaN.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: disconnected Point B yields all-NaN", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    AttenuatorEngine isolated(3, graph);
    graph.addLink(gen.outputPinId(), atten.inputPinId()); // isolated: no link
    TestNaHost host({&gen, &atten, &isolated});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(isolated.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));
}

// ---------------------------------------------------------------------------
// 6. Two links into one input — a Splitter fans out to two branches that
//    both drive Point B's single input pin. The clones cannot merge two feeds
//    into one pin (the editor's canAddLink() never creates one) -> all-NaN.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: splitter branches rejoining on one input pin yield all-NaN",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    SplitterEngine splitter(2, graph);
    AttenuatorEngine branch_a(3, graph);
    AttenuatorEngine branch_b(4, graph);
    AttenuatorEngine end(5, graph); // Point B, reached via both branches
    graph.addLink(gen.outputPinId(), splitter.inputPinId());
    graph.addLink(splitter.outputPinId(), branch_a.inputPinId());
    graph.addLink(splitter.outputPinId(1), branch_b.inputPinId());
    graph.addLink(branch_a.outputPinId(), end.inputPinId());
    graph.addLink(branch_b.outputPinId(), end.inputPinId());
    TestNaHost host({&gen, &splitter, &branch_a, &branch_b, &end});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(end.outputPinId());
    na.update();

    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));
}

// ---------------------------------------------------------------------------
// 7. Combiner in path — the route from A to B crosses a Combiner fed by one
//    source path, so the chain measures its -3.01 dB split loss and the
//    absent input's 290 K termination noise.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: path through a single-input Combiner reads its loss",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    CombinerEngine combiner(3, graph);
    AttenuatorEngine end(4, graph); // Point B
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    graph.addLink(atten.outputPinId(), combiner.inputPinId());
    graph.addLink(combiner.outputPinId(), end.inputPinId());
    TestNaHost host({&gen, &atten, &combiner, &end});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(end.outputPinId());
    na.update();

    REQUIRE(graph.nodeIdForPin(combiner.outputPinId()) == combiner.graphNodeId());
    REQUIRE(graph.nodeIdForPin(end.inputPinId()) == end.graphNodeId());
    REQUIRE(na.gainDb().size() == 11);
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(-3.0103, 0.05));
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(3.0103, 0.05));
}

// ---------------------------------------------------------------------------
// 8. RF Switch 2:1 in path — the analyzer must preserve the input port used
//    by the discovered graph path, so its stimulus reaches the selected throw
//    even when that is T2.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: path through an RF Switch 2:1 follows the selected throw",
          "[network_analyzer]") {
    const auto measure_through_throw = [](int throw_index, int input_port) {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        RFSwitch2to1Engine sw(2, graph);
        sw.setActiveThrow(throw_index);
        graph.addLink(gen.outputPinId(), sw.inputPinId(input_port));
        TestNaHost host({&gen, &sw});
        NetworkAnalyzerEngine na(graph, host);
        na.setStartFrequency(1e9);
        na.setStopFrequency(2e9);
        na.setPoints(11);
        na.setPointA(gen.outputPinId());
        na.setPointB(sw.outputPinId());
        na.update();

        REQUIRE(graph.nodeIdForPin(sw.outputPinId()) == sw.graphNodeId());
        REQUIRE(graph.nodeIdForPin(gen.outputPinId()) == gen.graphNodeId());
        INFO("entered through input port " << input_port << " with throw " << throw_index);
        REQUIRE(na.gainDb().size() == 11);
        for (double g : na.gainDb()) {
            const double expected_gain = (throw_index == input_port) ? -0.5 : -40.0;
            REQUIRE_THAT(g, WithinAbs(expected_gain, 0.05));
        }
        // The isolation-path NF includes the switch's added-noise term:
        // 10*log10((1 - G_IL) / G_ISO) ~= 30.36 dB for the shipped defaults.
        for (double nf : na.noiseFigureDb()) {
            const double expected_nf = (throw_index == input_port) ? 0.5 : 30.36;
            REQUIRE_THAT(nf, WithinAbs(expected_nf, 0.1));
        }
    };

    measure_through_throw(1, 1);
    measure_through_throw(0, 0);
    measure_through_throw(0, 1);
    measure_through_throw(1, 0);
}

// The other throw is driven by an independent live source outside the
// Point A -> Point B circuit. The private clones cannot reproduce it, so the
// measurement is rejected rather than reported without that signal/noise.
TEST_CASE("NetworkAnalyzer: RF Switch 2:1 throw fed by a second live source yields all-NaN",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine probed_gen(1, graph);
    SignalGeneratorEngine active_gen(2, graph);
    RFSwitch2to1Engine sw(3, graph);
    sw.setActiveThrow(0); // T1 is active; the probed signal arrives on T2.
    AttenuatorEngine end(4, graph);
    graph.addLink(active_gen.outputPinId(), sw.inputPinId(0));
    graph.addLink(probed_gen.outputPinId(), sw.inputPinId(1));
    graph.addLink(sw.outputPinId(), end.inputPinId());
    TestNaHost host({&probed_gen, &active_gen, &sw, &end});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(probed_gen.outputPinId());
    na.setPointB(end.outputPinId());
    na.update();

    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));
}

// ---------------------------------------------------------------------------
// 8b. Switched filter bank (issue #169): both branches are part of the
//     measured circuit, so the clones reproduce the live engines exactly:
//     Gain follows the selected throws (the 2:1 switch emits its selected
//     throw's tone first and the analyzer reads the first tone), and NF
//     includes the unselected branch's noise leaking through isolation.
// ---------------------------------------------------------------------------
namespace {

struct BankMeasurement {
    std::vector<double> gain_dB;
    std::vector<double> nf_dB;
};

BankMeasurement measureFilterBank(FilterBank_test_network_analyzer &bank) {
    NetworkAnalyzerEngine na(bank.graph, bank.host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(bank.gen.outputPinId());
    na.setPointB(bank.fan_in.outputPinId());
    na.update();
    return {na.gainDb(), na.noiseFigureDb()};
}

// Independent reference: drive the LIVE engines with a stimulus identical to
// the analyzer's (same grid, -30 dBm tones, kT noise) and derive Gain/NF from
// the 2:1 switch output the same way the analyzer does (first tone at each
// sweep frequency, NF = noise / (G kT)). Leaving `drop_unselected_branch`
// false wires both throws, as the live circuit is; true leaves the fan-in's
// unselected input open, which is what a selected-path-only clone would see.
BankMeasurement liveReference(FilterBank_test_network_analyzer &bank, bool drop_unselected_branch) {
    Spectrum stim;
    for (int i = 0; i < 11; ++i) {
        const double f = 1e9 + 1e9 * i / 10.0;
        stim.frequencies.push_back(f);
        stim.tones.push_back({f, -30.0, 0.0});
    }
    stim.noise_W.assign(11, k * T);
    stim.noise_added_W.assign(11, 0.0);
    stim.phase_deg.assign(11, 0.0);
    stim.computeTotalNoise();
    stim.bumpGeneration();

    // The live engines borrow pointers to `stim`, a local; clear them on
    // every exit, including a failed REQUIRE below, so nothing dangles.
    struct ClearInputs {
        FilterBank_test_network_analyzer &bank;
        ~ClearInputs() {
            for (IComponentEngine *engine : std::initializer_list<IComponentEngine *>{
                     &bank.fan_out, &bank.branch_1, &bank.branch_2, &bank.fan_in})
                std::fill(engine->node().inputs.begin(), engine->node().inputs.end(), nullptr);
        }
    } clear_inputs{bank};
    bank.fan_out.node().inputs[0] = &stim;
    bank.branch_1.node().inputs[0] = &bank.fan_out.node().outputs[0];
    bank.branch_2.node().inputs[0] = &bank.fan_out.node().outputs[1];
    bank.fan_in.node().inputs[0] = &bank.branch_1.node().outputs[0];
    bank.fan_in.node().inputs[1] = &bank.branch_2.node().outputs[0];
    if (drop_unselected_branch)
        bank.fan_in.node().inputs[1 - bank.fan_in.activeThrow()] = nullptr;
    for (IComponentEngine *engine : std::initializer_list<IComponentEngine *>{
             &bank.fan_out, &bank.branch_1, &bank.branch_2, &bank.fan_in})
        engine->update(0.0);

    const Spectrum &out = bank.fan_in.node().outputs[0];
    BankMeasurement ref;
    for (size_t i = 0; i < stim.frequencies.size(); ++i) {
        const double f = stim.frequencies[i];
        const auto tone = std::find_if(out.tones.begin(), out.tones.end(), [&](const auto &t) {
            return std::abs(t.freq_Hz - f) <= 1.0;
        });
        REQUIRE(tone != out.tones.end());
        const double gain_dB = tone->power_dBm + 30.0;
        ref.gain_dB.push_back(gain_dB);
        ref.nf_dB.push_back(10.0 *
                            std::log10(out.noise_total_W[i] / dbToLinear(gain_dB) / (k * T)));
    }
    return ref;
}

void requireMatchesLive(FilterBank_test_network_analyzer &bank, double expected_gain_dB) {
    const BankMeasurement na = measureFilterBank(bank);
    const BankMeasurement live = liveReference(bank, false);
    REQUIRE(na.gain_dB.size() == 11);
    for (size_t i = 0; i < na.gain_dB.size(); ++i) {
        REQUIRE_THAT(na.gain_dB[i], WithinAbs(expected_gain_dB, 1e-9));
        REQUIRE_THAT(na.gain_dB[i], WithinAbs(live.gain_dB[i], 1e-9));
        REQUIRE_THAT(na.nf_dB[i], WithinAbs(live.nf_dB[i], 1e-9));
    }
}

} // namespace

TEST_CASE("NetworkAnalyzer: switched filter bank measures through the selected throws",
          "[network_analyzer][issue169]") {
    FilterBank_test_network_analyzer bank;

    SECTION("both switches on T1 measure the T1 branch") {
        bank.setThrows(0, 0);
        requireMatchesLive(bank, -0.5 - 3.0 - 0.5);
    }
    SECTION("both switches on T2 measure the T2 branch") {
        bank.setThrows(1, 1);
        requireMatchesLive(bank, -0.5 - 10.0 - 0.5);
    }
    SECTION("mismatched throws report the selected fan-in throw at isolation") {
        // Fan-out on T1, fan-in on T2: the fan-in's selected input carries
        // the T2 branch, which the fan-out only feeds at isolation. The
        // stronger T1-branch leakage (-0.5 - 3 - 40 = -43.5 dB) arrives at
        // the same frequency on the unselected throw and is not summed into
        // Gain (first-match), but its noise is in the NF numerator.
        bank.setThrows(0, 1);
        requireMatchesLive(bank, -40.0 - 10.0 - 0.5);
    }
}

TEST_CASE("NetworkAnalyzer: switched filter bank NF includes unselected-branch noise",
          "[network_analyzer][issue169]") {
    FilterBank_test_network_analyzer bank;
    bank.setThrows(0, 0);
    // Low isolation makes the unselected branch's noise contribution
    // measurable: a selected-path-only clone would under-report NF.
    bank.setIsolation(10.0);

    const BankMeasurement na = measureFilterBank(bank);
    const BankMeasurement full = liveReference(bank, false);
    const BankMeasurement selected_only = liveReference(bank, true);
    REQUIRE(na.nf_dB.size() == 11);
    for (size_t i = 0; i < na.nf_dB.size(); ++i) {
        REQUIRE_THAT(na.nf_dB[i], WithinAbs(full.nf_dB[i], 1e-9));
        REQUIRE(na.nf_dB[i] - selected_only.nf_dB[i] > 0.05);
    }
}

TEST_CASE("NetworkAnalyzer: ideal-filter bank reads the leakage in the selected stopband",
          "[network_analyzer][issue169]") {
    // The issue's circuit with real filters: a low-pass branch on T1 and a
    // high-pass branch on T2, split at 1.45 GHz between two sweep points. A
    // non-S-parameter IdealFilter drops out-of-passband tones, so in the
    // selected filter's stopband the selected throw carries no tone and the
    // first tone is the other branch's leakage through both isolations.
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    RFSwitchEngine fan_out(2, graph);
    IdealFilterEngine low_pass(3, graph);
    IdealFilterEngine high_pass(4, graph);
    RFSwitch2to1Engine fan_in(5, graph);
    constexpr double kCutoff_Hz = 1.45e9;
    low_pass.setFilterType(FilterType::LPF);
    low_pass.setCutoff_Hz(kCutoff_Hz);
    high_pass.setFilterType(FilterType::HPF);
    high_pass.setCutoff_Hz(kCutoff_Hz);
    graph.addLink(gen.outputPinId(), fan_out.inputPinId(0));
    graph.addLink(fan_out.outputPinId(0), low_pass.inputPinId());
    graph.addLink(fan_out.outputPinId(1), high_pass.inputPinId());
    graph.addLink(low_pass.outputPinId(), fan_in.inputPinId(0));
    graph.addLink(high_pass.outputPinId(), fan_in.inputPinId(1));
    TestNaHost host({&gen, &fan_out, &low_pass, &high_pass, &fan_in});

    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(fan_in.outputPinId());

    // Selected passband: both switches' insertion loss. Selected stopband:
    // the other branch through both switches' isolation.
    const auto require_gain = [&](bool low_pass_selected) {
        na.update();
        REQUIRE(na.gainDb().size() == 11);
        for (size_t i = 0; i < na.gainDb().size(); ++i) {
            const bool below_cutoff = na.sweepFrequencies()[i] < kCutoff_Hz;
            const double expected_dB =
                below_cutoff == low_pass_selected ? -0.5 - 0.5 : -40.0 - 40.0;
            REQUIRE_THAT(na.gainDb()[i], WithinAbs(expected_dB, 1e-9));
            REQUIRE(std::isfinite(na.noiseFigureDb()[i]));
        }
    };

    SECTION("both switches on the low-pass branch") {
        fan_out.setActiveThrow(0);
        fan_in.setActiveThrow(0);
        require_gain(true);
    }
    SECTION("both switches on the high-pass branch") {
        fan_out.setActiveThrow(1);
        fan_in.setActiveThrow(1);
        require_gain(false);
    }
}

TEST_CASE("NetworkAnalyzer: switched filter bank fed from outside the measured circuit yields "
          "all-NaN",
          "[network_analyzer][issue169]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    RFSwitchEngine fan_out(2, graph);
    AttenuatorEngine branch(3, graph);
    RFSwitch2to1Engine fan_in(4, graph);
    SignalGeneratorEngine other(5, graph); // a second live source on the fan-in's T2
    graph.addLink(gen.outputPinId(), fan_out.inputPinId(0));
    graph.addLink(fan_out.outputPinId(0), branch.inputPinId());
    graph.addLink(branch.outputPinId(), fan_in.inputPinId(0));
    graph.addLink(other.outputPinId(), fan_in.inputPinId(1));
    TestNaHost host({&gen, &fan_out, &branch, &fan_in, &other});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(fan_in.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));
}

// ---------------------------------------------------------------------------
// 9. Mixer in path — the clone reproduces the configured lo_freq_Hz
//    translation (LO is a parameter copied by deserialize(), not a live wired
//    signal). With LO == exactly one grid step, every sweep tone's upper/lower
//    sideband lands back on the grid, so every point is matched at the
//    conversion gain; a misaligned LO leaves every point unmatched -> all-NaN.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: mixer LO translation is reproduced on the clone chain",
          "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(100e6); // == the 100 MHz grid step below
    mixer.setConversionGain_dB(0.0);
    mixer.setNF_dB(3.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11); // grid step = (2e9-1e9)/10 = 100 MHz, exact in doubles
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(0.0, 0.05));
    const auto &nf = na.noiseFigureDb();
    for (size_t i = 0; i < nf.size(); ++i) {
        // The sweep endpoints lack one RF image; interior points receive both.
        const double expected_nf_dB = (i == 0 || i + 1 == nf.size()) ? 3.0 : 10.0 * std::log10(3.0);
        REQUIRE_THAT(nf[i], WithinAbs(expected_nf_dB, 0.1));
    }

    // Misaligned LO: translated tones land between grid points -> no match.
    mixer.setLoFreq_Hz(99e6);
    na.update();
    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));
}

// The single-source Y-factor formula assumes one input temperature per output point. A mixer's
// double-sideband image summation violates that: at an interior point both RF images carry the
// source excess, so the hot/cold ratio doubles against the same cold floor and Y-factor reads
// 10*log10(2) below the kT figure. An endpoint has one image, so the two modes agree there.
TEST_CASE("NetworkAnalyzer: Y-factor and kT diverge at a DSB mixer's image-summed points",
          "[network_analyzer][mixer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(100e6); // == the 100 MHz grid step below
    mixer.setConversionGain_dB(0.0);
    mixer.setNF_dB(3.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());

    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::kT);
    na.update();
    const std::vector<double> kt_nf = na.noiseFigureDb();
    REQUIRE(kt_nf.size() == 11);
    for (double nf : kt_nf)
        REQUIRE(std::isfinite(nf));

    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.setSourceEnrDb(15.0);
    na.update();
    const auto &y_nf = na.noiseFigureDb();
    REQUIRE(y_nf.size() == kt_nf.size());
    for (size_t i = 0; i < y_nf.size(); ++i) {
        REQUIRE(std::isfinite(y_nf[i]));
        const bool endpoint = i == 0 || i + 1 == y_nf.size();
        const double expected = kt_nf[i] - (endpoint ? 0.0 : 10.0 * std::log10(2.0));
        REQUIRE_THAT(y_nf[i], WithinAbs(expected, 0.1));
    }
}

// A same-frequency readback takes the output tone at each sweep frequency. It never follows a
// product to the IF it was translated to: here every sum and difference product misses the grid,
// so every point reads absent, although the mixer does emit its IF tone at |f - LO|.
TEST_CASE("NetworkAnalyzer: mixer products off the sweep grid read absent, not IF-tracked",
          "[network_analyzer][mixer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(1.5e9);
    mixer.setConversionGain_dB(0.0);
    mixer.setNF_dB(3.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    for (double g : na.gainDb())
        REQUIRE(std::isnan(g));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isnan(nf));

    // Non-vacuous: the same mixer emits the IF product at |1.0 GHz - 1.5 GHz| = 0.5 GHz, which a
    // tracking readback would have found, while no product sits on any sweep frequency.
    const Spectrum stimulus = sweepStimulus(linearSweepFrequencies(1e9, 2e9, 11), -30.0);
    mixer.node().inputs[0] = &stimulus;
    mixer.update(0.0);
    const auto &products = mixer.node().outputs[0].tones;
    const bool has_if_product =
        std::any_of(products.begin(), products.end(),
                    [](const Spectrum::Tone &t) { return std::abs(t.freq_Hz - 0.5e9) < 1.0; });
    mixer.node().inputs[0] = nullptr;
    REQUIRE(has_if_product);
}

// Two comb inputs land on one output frequency: with LO 100 MHz, the RF 1.4 GHz upper sideband and
// the RF 1.6 GHz lower sideband both mix onto grid point 1.5 GHz. The readback takes the
// lowest-index tone at that frequency, so the second product does not contribute to its gain.
TEST_CASE("NetworkAnalyzer: mixer output shared by two comb inputs reads one product, not the sum",
          "[network_analyzer][mixer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(100e6); // == the 100 MHz grid step below
    mixer.setConversionGain_dB(0.0);
    mixer.setNF_dB(3.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.update();

    // Non-vacuous: at the interior grid point 1.5 GHz two mixer tones coincide.
    const Spectrum stimulus = sweepStimulus(linearSweepFrequencies(1e9, 2e9, 11), -30.0);
    mixer.node().inputs[0] = &stimulus;
    mixer.update(0.0);
    const auto &products = mixer.node().outputs[0].tones;
    const auto coincident =
        std::count_if(products.begin(), products.end(),
                      [](const Spectrum::Tone &t) { return std::abs(t.freq_Hz - 1.5e9) < 1.0; });
    mixer.node().inputs[0] = nullptr;
    REQUIRE(coincident == 2);

    const auto &gain = na.gainDb();
    REQUIRE(gain.size() == 11);
    for (double g : gain)
        REQUIRE_THAT(g, WithinAbs(0.0, 0.05));
}

TEST_CASE("NetworkAnalyzer: isolated conversion separates RF images at the same IF",
          "[network_analyzer][conversion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    IdealFilterEngine filter(2, graph);
    MixerEngine mixer(3, graph);
    mixer.setLoFreq_Hz(150e6);
    mixer.setConversionGain_dB(-6.0);
    mixer.setNF_dB(3.0);
    filter.setCutoffs_Hz(160e6, 160e6);
    graph.addLink(gen.outputPinId(), filter.inputPinId());
    graph.addLink(filter.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &filter, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.setStartFrequency(100e6);
    na.setStopFrequency(200e6);
    na.setPoints(2);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    na.setMeasurementMode(Mode::SingleConversion);
    na.update();

    REQUIRE(na.convertedFrequencies() == std::vector<double>{50e6, 50e6});
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(-6.0, 1e-9));
    REQUIRE(std::isnan(na.gainDb()[1])); // The other RF image is blocked, not inherited.

    Spectrum direct = sweepStimulus(gen.node().outputs[0].frequencies, -30.0);
    direct.tones = {{100e6, -30.0, 0.0}};
    filter.node().inputs[0] = &direct;
    filter.update(0.0);
    mixer.node().inputs[0] = &filter.node().outputs[0];
    mixer.update(0.0);
    const auto &output = mixer.node().outputs[0];
    const auto bin = std::find(output.frequencies.begin(), output.frequencies.end(), 50e6);
    REQUIRE(bin != output.frequencies.end());
    REQUIRE(output.tones[0].freq_Hz == 50e6);
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(output.tones[0].power_dBm + 30.0, 1e-9));
    const double noise = output.noise_total_W[bin - output.frequencies.begin()];
    REQUIRE_THAT(na.noiseFigureDb()[0],
                 WithinAbs(10.0 * std::log10(noise / (k * T * std::pow(10.0, -0.6))), 1e-9));

    na.setConversionProduct(Product::Sum);
    na.update();
    REQUIRE(na.convertedFrequencies() == std::vector<double>{250e6, 350e6});
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(-6.0, 1e-9));
    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.update();
    REQUIRE(std::isnan(na.noiseFigureDb()[0]));
    REQUIRE_FALSE(na.conversionNoiseIssue(0).empty());

    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::kT);
    mixer.setLoFreq_Hz(20e9);
    na.update();
    REQUIRE(na.convertedFrequencies()[0] == 20.1e9);
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(-6.0, 1e-9));
    REQUIRE(std::isnan(na.noiseFigureDb()[0]));
    REQUIRE_FALSE(na.conversionNoiseIssue(0).empty());

    mixer.setLoFreq_Hz(0);
    na.update();
    REQUIRE(std::isnan(na.gainDb()[0]));
    REQUIRE_FALSE(na.conversionGainIssue(0).empty());
}

TEST_CASE("NetworkAnalyzer: single conversion follows the plane map through two mixers",
          "[network_analyzer][conversion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine first(2, graph);
    MixerEngine second(3, graph);
    first.setLoFreq_Hz(100e6);
    first.setConversionGain_dB(-6.0);
    first.setNF_dB(3.0);
    second.setLoFreq_Hz(200e6);
    second.setConversionGain_dB(-6.0);
    second.setNF_dB(3.0);
    graph.addLink(gen.outputPinId(), first.inputPinId());
    graph.addLink(first.outputPinId(), second.inputPinId());
    TestNaHost host({&gen, &first, &second});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(second.outputPinId());
    na.setStartFrequency(1.0e9);
    na.setStopFrequency(1.2e9);
    na.setPoints(3);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    na.setMeasurementMode(Mode::SingleConversion);
    na.update();

    REQUIRE(na.convertedFrequencies() == std::vector<double>{700e6, 800e6, 900e6});
    REQUIRE(na.gainDb().size() == 3);
    for (double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(-12.0, 1e-9));

    // Reference: drive the live two-mixer chain with the same source grid and kT noise.
    Spectrum grid;
    grid.frequencies = gen.node().outputs[0].frequencies;
    grid.noise_W.assign(grid.frequencies.size(), k * T);
    grid.noise_added_W.assign(grid.frequencies.size(), 0.0);
    grid.computeTotalNoise();
    first.node().inputs[0] = &grid;
    second.node().inputs[0] = &first.node().outputs[0];
    first.update(0.0);
    second.update(0.0);
    const auto &output = second.node().outputs[0];
    const double total_gain = std::pow(10.0, -12.0 / 10.0);
    for (std::size_t i = 0; i < na.convertedFrequencies().size(); ++i) {
        const double if_Hz = na.convertedFrequencies()[i];
        const auto it =
            std::lower_bound(output.frequencies.begin(), output.frequencies.end(), if_Hz);
        REQUIRE(it != output.frequencies.end());
        REQUIRE(*it == if_Hz);
        const std::size_t bin = static_cast<std::size_t>(it - output.frequencies.begin());
        REQUIRE_THAT(
            na.noiseFigureDb()[i],
            WithinAbs(10.0 * std::log10(output.noise_total_W[bin] / (total_gain * k * T)), 1e-9));
    }
    first.node().inputs[0] = nullptr;
    second.node().inputs[0] = nullptr;

    na.setConversionProduct(Product::Sum);
    na.update();
    REQUIRE(na.convertedFrequencies() == std::vector<double>{1300e6, 1400e6, 1500e6});
    for (double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(-12.0, 1e-9));
}

TEST_CASE("NetworkAnalyzer: single conversion refuses a branch that bypasses a mixer",
          "[network_analyzer][conversion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    SplitterEngine split(2, graph);
    MixerEngine mixer(3, graph);
    AttenuatorEngine bypass(4, graph);
    CombinerEngine combiner(5, graph);
    mixer.setLoFreq_Hz(100e6);
    graph.addLink(gen.outputPinId(), split.inputPinId());
    graph.addLink(split.outputPinId(0), mixer.inputPinId());
    graph.addLink(split.outputPinId(1), bypass.inputPinId());
    graph.addLink(mixer.outputPinId(), combiner.inputPinId(0));
    graph.addLink(bypass.outputPinId(), combiner.inputPinId(1));
    TestNaHost host({&gen, &split, &mixer, &bypass, &combiner});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(combiner.outputPinId());
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.setPoints(2);
    na.update();
    REQUIRE(na.gainDb().size() == 2);
    REQUIRE(std::isnan(na.gainDb()[0]));
    REQUIRE(na.conversionGainIssue(0).find("bypasses") != std::string_view::npos);
}

TEST_CASE("NetworkAnalyzer: single conversion sums combiner branches coherently",
          "[network_analyzer][conversion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    SplitterEngine split(3, graph);
    AttenuatorEngine branch_a(4, graph);
    AttenuatorEngine branch_b(5, graph);
    CombinerEngine combiner(6, graph);
    mixer.setLoFreq_Hz(100e6);
    mixer.setConversionGain_dB(-6.0);
    mixer.setNF_dB(3.0);
    branch_a.setAttenuation(0.0);
    branch_b.setAttenuation(6.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    graph.addLink(mixer.outputPinId(), split.inputPinId());
    graph.addLink(split.outputPinId(0), branch_a.inputPinId());
    graph.addLink(split.outputPinId(1), branch_b.inputPinId());
    graph.addLink(branch_a.outputPinId(), combiner.inputPinId(0));
    graph.addLink(branch_b.outputPinId(), combiner.inputPinId(1));
    TestNaHost host({&gen, &mixer, &split, &branch_a, &branch_b, &combiner});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(combiner.outputPinId());
    na.setStartFrequency(1.0e9);
    na.setStopFrequency(1.01e9);
    na.setPoints(2);
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.update();

    const double expected =
        20.0 *
        std::log10(std::pow(10.0, (-6.0 - 3.010299956639812 - 3.010299956639812) / 20.0) +
                   std::pow(10.0, (-6.0 - 3.010299956639812 - 6.0 - 3.010299956639812) / 20.0));
    REQUIRE(na.gainDb().size() == 2);
    for (double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(expected, 1e-9));
    for (double nf : na.noiseFigureDb())
        REQUIRE(std::isfinite(nf));
}

TEST_CASE("NetworkAnalyzer: converted group delay reads a delay line through conversion",
          "[network_analyzer][conversion][group_delay]") {
    const auto path = writeAnalyzerDelayLineS2p(1e-9);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    const auto measure = [&](double lo_Hz, bool two_mixers) {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        AmplifierEngine delay(2, graph);
        MixerEngine first(3, graph);
        MixerEngine second(4, graph);
        delay.setSParamFilepath(path.string());
        REQUIRE(delay.sparamLoaded());
        first.setLoFreq_Hz(lo_Hz);
        first.setConversionGain_dB(0.0);
        first.setNF_dB(0.0);
        graph.addLink(gen.outputPinId(), delay.inputPinId());
        graph.addLink(delay.outputPinId(), first.inputPinId());
        MixerEngine *last = &first;
        if (two_mixers) {
            second.setLoFreq_Hz(100e6);
            second.setConversionGain_dB(0.0);
            second.setNF_dB(0.0);
            graph.addLink(first.outputPinId(), second.inputPinId());
            last = &second;
        }
        TestNaHost host({&gen, &delay, &first, &second});
        NetworkAnalyzerEngine na(graph, host);
        na.setStartFrequency(0.8e9);
        na.setStopFrequency(2.2e9);
        na.setPoints(29);
        na.setStimulusPower(-30.0);
        na.setPointA(gen.outputPinId());
        na.setPointB(last->outputPinId());
        na.setMeasurementMode(Mode::SingleConversion);
        na.update();
        REQUIRE(na.groupDelayS().size() == 29);
        for (double delay_s : na.groupDelayS()) {
            REQUIRE(std::isfinite(delay_s));
            REQUIRE_THAT(delay_s, WithinAbs(1e-9, 1e-12));
        }
        return na.convertedFrequencies();
    };
    SECTION("difference product above the LO") { REQUIRE(measure(100e6, false).front() == 0.7e9); }
    SECTION("conjugating difference product below the LO") {
        REQUIRE(measure(4.0e9, false).front() == 3.2e9);
    }
    SECTION("two mixers in series") { REQUIRE(measure(100e6, true).front() == 0.6e9); }
    std::filesystem::remove(path);
}

TEST_CASE("NetworkAnalyzer: converted group delay masks a difference LO fold",
          "[network_analyzer][conversion][group_delay]") {
    const auto path = writeAnalyzerDelayLineS2p(1e-9);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    const auto measure = [&](double lo_Hz, double start_Hz, double stop_Hz, int points) {
        NodeGraphEngine graph;
        SignalGeneratorEngine gen(1, graph);
        AmplifierEngine delay(2, graph);
        MixerEngine mixer(3, graph);
        delay.setSParamFilepath(path.string());
        REQUIRE(delay.sparamLoaded());
        mixer.setLoFreq_Hz(lo_Hz);
        mixer.setConversionGain_dB(0.0);
        mixer.setNF_dB(0.0);
        graph.addLink(gen.outputPinId(), delay.inputPinId());
        graph.addLink(delay.outputPinId(), mixer.inputPinId());
        TestNaHost host({&gen, &delay, &mixer});
        NetworkAnalyzerEngine na(graph, host);
        na.setStartFrequency(start_Hz);
        na.setStopFrequency(stop_Hz);
        na.setPoints(points);
        na.setStimulusPower(-30.0);
        na.setPointA(gen.outputPinId());
        na.setPointB(mixer.outputPinId());
        na.setMeasurementMode(Mode::SingleConversion);
        na.update();
        return std::pair{na.convertedFrequencies(), na.groupDelayS()};
    };
    SECTION("sweep ends exactly at the LO") {
        const auto [frequencies, delays] = measure(1.05e9, 0.8e9, 1.05e9, 5);
        REQUIRE(frequencies.size() == 5);
        REQUIRE(frequencies.back() == 0.0);
        for (std::size_t i = 0; i + 1 < delays.size(); ++i) {
            REQUIRE(std::isfinite(delays[i]));
            REQUIRE_THAT(delays[i], WithinAbs(1e-9, 1e-11));
        }
        REQUIRE(std::isnan(delays.back()));
    }
    SECTION("sweep starts exactly at the LO") {
        const auto [frequencies, delays] = measure(1.05e9, 1.05e9, 1.3e9, 5);
        REQUIRE(frequencies.size() == 5);
        REQUIRE(frequencies.front() == 0.0);
        REQUIRE(std::isnan(delays.front()));
        for (std::size_t i = 1; i < delays.size(); ++i) {
            REQUIRE(std::isfinite(delays[i]));
            REQUIRE_THAT(delays[i], WithinAbs(1e-9, 1e-11));
        }
    }
    SECTION("sweep crosses the LO at a sample") {
        const auto [frequencies, delays] = measure(1.05e9, 0.8e9, 1.3e9, 11);
        REQUIRE(frequencies.size() == 11);
        REQUIRE(frequencies[5] == 0.0);
        for (std::size_t i = 0; i < delays.size(); ++i) {
            if (i == 5) {
                REQUIRE(std::isnan(delays[i]));
                continue;
            }
            REQUIRE(std::isfinite(delays[i]));
            REQUIRE_THAT(delays[i], WithinAbs(1e-9, 1e-11));
        }
    }
    SECTION("sweep crosses the LO between samples") {
        const auto [frequencies, delays] = measure(1.025e9, 0.8e9, 1.3e9, 11);
        REQUIRE(frequencies.size() == 11);
        for (double delay_s : delays) {
            REQUIRE(std::isfinite(delay_s));
            REQUIRE_THAT(delay_s, WithinAbs(1e-9, 1e-11));
        }
    }
    SECTION("fold lies between the last two samples") {
        const auto [frequencies, delays] = measure(0.98e9, 0.8e9, 1.0e9, 6);
        REQUIRE(frequencies.size() == 6);
        for (std::size_t i = 0; i + 1 < delays.size(); ++i) {
            REQUIRE(std::isfinite(delays[i]));
            REQUIRE_THAT(delays[i], WithinAbs(1e-9, 1e-11));
        }
        REQUIRE(std::isnan(delays.back()));
    }
    SECTION("fold lies between the first two samples") {
        const auto [frequencies, delays] = measure(1.02e9, 1.0e9, 1.3e9, 7);
        REQUIRE(frequencies.size() == 7);
        REQUIRE(std::isnan(delays.front()));
        for (std::size_t i = 1; i < delays.size(); ++i) {
            REQUIRE(std::isfinite(delays[i]));
            REQUIRE_THAT(delays[i], WithinAbs(1e-9, 1e-11));
        }
    }
    std::filesystem::remove(path);
}

TEST_CASE("NetworkAnalyzer: switch copies of one RF stimulus add coherently",
          "[network_analyzer][conversion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    SplitterEngine split(2, graph);
    RFSwitch2to1Engine merge(3, graph);
    MixerEngine mixer(4, graph);
    graph.addLink(gen.outputPinId(), split.inputPinId());
    graph.addLink(split.outputPinId(0), merge.inputPinId(0));
    graph.addLink(split.outputPinId(1), merge.inputPinId(1));
    graph.addLink(merge.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &split, &merge, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.setPoints(2);
    na.update();
    REQUIRE(na.convertedFrequencies().size() == 2);
    // The 1:2 splitter feeds both throws. The selected and leakage copies have the same phase.
    const double gain =
        -6.0 + 20.0 * std::log10(std::sqrt(0.5) * (std::pow(10.0, -0.5 / 20.0) + 0.01));
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(gain, 1e-9));
}

TEST_CASE("NetworkAnalyzer: a switch cannot hide an uncovered mixer noise image",
          "[network_analyzer][conversion]") {
    const auto path = writeAnalyzerDelayLineS2p(0.0); // 0.5 to 2.5 GHz
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine amp(2, graph);
    RFSwitch2to1Engine merge(3, graph);
    MixerEngine mixer(4, graph);
    amp.setSParamFilepath(path.string());
    REQUIRE(amp.sparamLoaded());
    mixer.setLoFreq_Hz(600e6);
    graph.addLink(gen.outputPinId(), amp.inputPinId());
    graph.addLink(amp.outputPinId(), merge.inputPinId(0));
    graph.addLink(merge.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &amp, &merge, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.setStartFrequency(800e6); // IF 200 MHz, image 400 MHz is outside the file.
    na.setStopFrequency(900e6);  // IF 300 MHz, image 300 MHz is also outside the file.
    na.setPoints(2);
    na.update();
    std::filesystem::remove(path);
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(-6.5, 1e-9));
    REQUIRE(std::isnan(na.noiseFigureDb()[0]));
    REQUIRE_FALSE(na.conversionNoiseIssue(0).empty());
}

TEST_CASE("NetworkAnalyzer: RF intermodulation is not converted as wanted gain",
          "[network_analyzer][conversion][distortion]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AmplifierEngine first(2, graph), second(3, graph);
    MixerEngine mixer(4, graph);
    first.setGain_dB(20.0);
    second.setGain_dB(10.0);
    for (auto *amp : {&first, &second}) {
        amp->setEnableNonlinear(true);
        amp->setOIP2_dBm(10.0);
        amp->setOIP3_dBm(20.0);
    }
    mixer.setLoFreq_Hz(100e6);
    graph.addLink(gen.outputPinId(), first.inputPinId());
    graph.addLink(first.outputPinId(), second.inputPinId());
    graph.addLink(second.outputPinId(), mixer.inputPinId());
    TestNaHost host({&gen, &first, &second, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.setStartFrequency(1e9);
    na.setStopFrequency(1.01e9);
    na.setStimulusPower(-20.0);
    na.setPoints(2);
    na.update();

    gen.addTone(1e9, -20.0);
    gen.update(0.0);
    first.node().inputs[0] = &gen.node().outputs[0];
    first.update(0.0);
    second.node().inputs[0] = &first.node().outputs[0];
    second.update(0.0);
    const auto &tones = second.node().outputs[0].tones;
    REQUIRE(tones.front().freq_Hz == 1e9);
    REQUIRE(std::count_if(tones.begin(), tones.end(),
                          [](const auto &t) { return t.freq_Hz == 1e9; }) > 1);
    const double gain = tones.front().power_dBm + mixer.conversionGain_dB() + 20.0;
    REQUIRE_THAT(na.gainDb()[0], WithinAbs(gain, 1e-9));
}

TEST_CASE("NetworkAnalyzer: IF intermodulation cannot replace a cancelled carrier",
          "[network_analyzer][conversion][distortion]") {
    const auto path = writeAnalyzerDelayLineS2p(0.5 / 900e6);
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    SplitterEngine split(3, graph);
    AmplifierEngine delay(4, graph), amp(6, graph);
    RFSwitch2to1Engine merge(5, graph);
    mixer.setLoFreq_Hz(100e6);
    delay.setSParamFilepath(path.string());
    REQUIRE(delay.sparamLoaded());
    merge.setIsolation_dB(merge.insertionLoss_dB());
    amp.setGain_dB(30.0);
    amp.setOIP3_dBm(10.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());
    graph.addLink(mixer.outputPinId(), split.inputPinId());
    graph.addLink(split.outputPinId(0), merge.inputPinId(0));
    graph.addLink(split.outputPinId(1), delay.inputPinId());
    graph.addLink(delay.outputPinId(), merge.inputPinId(1));
    graph.addLink(merge.outputPinId(), amp.inputPinId());
    TestNaHost host({&gen, &mixer, &split, &delay, &merge, &amp});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(amp.outputPinId());
    na.setMeasurementMode(NetworkAnalyzerEngine::MeasurementMode::SingleConversion);
    na.setStartFrequency(1e9);
    na.setStopFrequency(1.01e9);
    na.setStimulusPower(-20.0);
    na.setPoints(2);
    na.update();
    REQUIRE(std::isnan(na.gainDb()[0])); // Equal IF branches, 180 degrees apart.
    amp.setEnableNonlinear(true);
    na.update();
    REQUIRE(std::isnan(na.gainDb()[0]));
    REQUIRE(std::isnan(na.noiseFigureDb()[0]));
    REQUIRE(na.conversionGainIssue(0).find("cancels") != std::string_view::npos);
    std::filesystem::remove(path);
}

// ---------------------------------------------------------------------------
// Engine state basics.
// ---------------------------------------------------------------------------
TEST_CASE("NetworkAnalyzer: points clamped to [2, 2001]", "[network_analyzer]") {
    NodeGraphEngine graph;
    TestNaHost host({});
    NetworkAnalyzerEngine na(graph, host);

    na.setPoints(1);
    REQUIRE(na.points() == 2);

    na.setPoints(5000);
    REQUIRE(na.points() == 2001);

    na.setPoints(201);
    REQUIRE(na.points() == 201);
}

TEST_CASE("NetworkAnalyzer: engine serialize/deserialize round-trip", "[network_analyzer]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(2.4e9);
    na.setStopFrequency(2.5e9);
    na.setPoints(51);
    na.setStimulusPower(-15.0);
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.setNoiseFigureMode(NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    na.setSourceEnrDb(12.5);

    const auto j = na.serialize();

    NetworkAnalyzerEngine restored(graph, host);
    restored.deserialize(j);
    REQUIRE(restored.startFrequency() == 2.4e9);
    REQUIRE(restored.stopFrequency() == 2.5e9);
    REQUIRE(restored.points() == 51);
    REQUIRE(restored.stimulusPower() == -15.0);
    REQUIRE(restored.pointAPin() == gen.outputPinId());
    REQUIRE(restored.pointBPin() == atten.outputPinId());
    REQUIRE(restored.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor);
    REQUIRE(restored.sourceEnrDb() == 12.5);
}

// ---------------------------------------------------------------------------
// Widget smoke test — RAII ImGui/ImPlot contexts (DestroyContext on every
// path, including assertion failures: the fixture destructor always runs).
// ---------------------------------------------------------------------------
#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
// The axis ranges ImPlot settles on are only observable through its internals
// (the pinned implot commit makes that stable).
#include "implot_internal.h"
namespace {
struct ImGuiFixture_test_network_analyzer {
    ImGuiFixture_test_network_analyzer() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        // A bare ImGui context starts with a (-1,-1) DisplaySize sentinel and a
        // default imgui.ini path; give the widget a real frame to draw into and
        // keep the test run pristine (CWD is the repo root).
        ImGui::GetIO().DisplaySize = ImVec2(1920, 1080);
        ImGui::GetIO().IniFilename = nullptr;
        // No renderer backend here, so the font atlas must be built explicitly
        // (NewFrame() asserts TexIsBuilt when RendererHasTextures is not set).
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_network_analyzer() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};
} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_network_analyzer,
                 "NetworkAnalyzer: app scratch adapter measures switch COM output",
                 "[network_analyzer][app]") {
    RfSimulatorApp app;
    auto &gen = static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    auto &sw =
        static_cast<RFSwitch2to1Engine &>(*app.testCreateComponent("rf_switch_spdt_2to1", 10002));
    REQUIRE(app.testConnectLink(gen.outputPinId(), sw.inputPinId(0)).has_value());

    auto &na = app.testNetworkAnalyzerEngine();
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(sw.outputPinId());
    na.update();

    REQUIRE(na.gainDb().size() == 11);
    for (double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(-0.5, 0.05));
    for (double nf : na.noiseFigureDb())
        REQUIRE_THAT(nf, WithinAbs(0.5, 0.1));
}

// Issue #169 through the production clone factory: both switch types and
// both branches are cloned by the app's ComponentTypeRegistry-backed scratch.
TEST_CASE_METHOD(ImGuiFixture_test_network_analyzer,
                 "NetworkAnalyzer: app measures a switched filter bank",
                 "[network_analyzer][app][issue169]") {
    RfSimulatorApp app;
    auto &gen = static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 10001));
    auto &fan_out =
        static_cast<RFSwitchEngine &>(*app.testCreateComponent("rf_switch_spdt", 10002));
    auto &branch_1 = static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 10003));
    auto &branch_2 = static_cast<AttenuatorEngine &>(*app.testCreateComponent("attenuator", 10004));
    auto &fan_in =
        static_cast<RFSwitch2to1Engine &>(*app.testCreateComponent("rf_switch_spdt_2to1", 10005));
    branch_1.setAttenuation(3.0);
    branch_2.setAttenuation(10.0);
    REQUIRE(app.testConnectLink(gen.outputPinId(), fan_out.inputPinId(0)).has_value());
    REQUIRE(app.testConnectLink(fan_out.outputPinId(0), branch_1.inputPinId()).has_value());
    REQUIRE(app.testConnectLink(fan_out.outputPinId(1), branch_2.inputPinId()).has_value());
    REQUIRE(app.testConnectLink(branch_1.outputPinId(), fan_in.inputPinId(0)).has_value());
    REQUIRE(app.testConnectLink(branch_2.outputPinId(), fan_in.inputPinId(1)).has_value());

    auto &na = app.testNetworkAnalyzerEngine();
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(fan_in.outputPinId());

    const auto require_gain = [&](double expected_dB) {
        na.update();
        REQUIRE(na.gainDb().size() == 11);
        for (double gain : na.gainDb())
            REQUIRE_THAT(gain, WithinAbs(expected_dB, 1e-9));
        for (double nf : na.noiseFigureDb())
            REQUIRE(std::isfinite(nf));
    };

    fan_out.setActiveThrow(0);
    fan_in.setActiveThrow(0);
    require_gain(-0.5 - 3.0 - 0.5);

    // Flipping both throws must invalidate the cached signature and
    // re-measure through the other branch.
    fan_out.setActiveThrow(1);
    fan_in.setActiveThrow(1);
    require_gain(-0.5 - 10.0 - 0.5);
}

TEST_CASE_METHOD(ImGuiFixture_test_network_analyzer,
                 "NetworkAnalyzer: widget draws with and without probe points",
                 "[network_analyzer][widget]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    atten.setAttenuation(10.0);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.update();

    NetworkAnalyzerWidget widget(na, graph);
    bool open = true;
    ImGui::NewFrame();
    widget.draw("Network Analyzer Test", &open);
    REQUIRE(open);
    ImGui::EndFrame();

    // Unset points: the pickers fall back to "(none)", the plot draws all-NaN.
    na.setPointA(-1);
    na.setPointB(-1);
    na.update();
    ImGui::NewFrame();
    widget.draw("Network Analyzer Test", &open);
    REQUIRE(open);
    ImGui::EndFrame();
}

namespace {
// The plot object lives in the window that owns the plot id, so re-enter that
// window for the lookup.
ImPlotRange plotAxisRange(const char *window, const char *plot, ImAxis axis) {
    ImGui::Begin(window);
    ImPlotPlot *p = ImPlot::GetPlot(plot);
    REQUIRE(p != nullptr);
    const ImPlotRange range = p->Axes[axis].Range;
    ImGui::End();
    return range;
}
} // namespace

// ImPlot only auto-fits a plot on the frame it is first drawn and never
// again, so the gain/NF traces used to stay pinned to whatever range happened
// to be current then -- including ImPlot's 0..1 default when the panel was
// opened before any probe point was selected, which squeezed the measured
// data into a corner of the plot.
TEST_CASE_METHOD(ImGuiFixture_test_network_analyzer,
                 "NetworkAnalyzer: gain/NF plot scales to the measured sweep",
                 "[network_analyzer][widget]") {
    constexpr const char *kWindow = "Network Analyzer Scaling Test";
    constexpr const char *kPlot = "Gain / Noise Figure vs Frequency";

    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    AttenuatorEngine atten(2, graph);
    atten.setAttenuation(10.0);
    graph.addLink(gen.outputPinId(), atten.inputPinId());
    TestNaHost host({&gen, &atten});
    NetworkAnalyzerEngine na(graph, host);
    na.setStartFrequency(1e9);
    na.setStopFrequency(2e9);
    na.setPoints(11);

    NetworkAnalyzerWidget widget(na, graph);
    bool open = true;

    // Frame 1: the panel is opened before any probe point is selected, so the
    // plot is created with no data to fit. The size is pinned because a
    // freshly created auto-sized window leaves the plot no rect to draw into.
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(900, 700), ImGuiCond_Always);
    widget.draw(kWindow, &open);
    ImGui::EndFrame();
    REQUIRE(open);

    // Frame 2: probing a 1-2 GHz sweep with a 10 dB pad must frame that sweep
    // on X and the -10 dB gain/NF traces on Y.
    na.setPointA(gen.outputPinId());
    na.setPointB(atten.outputPinId());
    na.update();
    ImGui::NewFrame();
    widget.draw(kWindow, &open);
    const ImPlotRange x = plotAxisRange(kWindow, kPlot, ImAxis_X1);
    const ImPlotRange y = plotAxisRange(kWindow, kPlot, ImAxis_Y1);
    ImGui::EndFrame();

    REQUIRE(x.Min < 1e9);
    REQUIRE(x.Max > 2e9);
    REQUIRE(x.Max - x.Min < 1.1e9);
    REQUIRE(y.Min <= -10.0);
    REQUIRE(y.Max >= -10.0);
    REQUIRE(y.Max - y.Min < 100.0); // framed on the data, not a stale wide range

    // Frame 3: changing the sweep re-frames the plot -- the stale-range half
    // of the same bug.
    na.setStartFrequency(2.4e9);
    na.setStopFrequency(2.5e9);
    na.update();
    ImGui::NewFrame();
    widget.draw(kWindow, &open);
    const ImPlotRange moved = plotAxisRange(kWindow, kPlot, ImAxis_X1);
    ImGui::EndFrame();

    REQUIRE(moved.Min < 2.4e9);
    REQUIRE(moved.Max > 2.5e9);
    REQUIRE(moved.Max - moved.Min < 0.11e9);

    // Frame 4: a flat trace (0 dB pad -- constant gain and NF) still gets a
    // readable dB window rather than a zero-height axis.
    atten.setAttenuation(0.0);
    na.update();
    REQUIRE_FALSE(na.gainDb().empty());
    for (double g : na.gainDb())
        REQUIRE_THAT(g, WithinAbs(na.gainDb().front(), 1e-9)); // constant across the sweep
    ImGui::NewFrame();
    widget.draw(kWindow, &open);
    const ImPlotRange flat = plotAxisRange(kWindow, kPlot, ImAxis_Y1);
    ImGui::EndFrame();

    REQUIRE(flat.Min <= 0.0);
    REQUIRE(flat.Max >= 0.0);
    REQUIRE(flat.Max - flat.Min >= 10.0); // never a degenerate dB axis
}

TEST_CASE("NetworkAnalyzerEngine: finite extreme sweep bounds generate a finite grid",
          "[network_analyzer][engine]") {
    NodeGraphEngine graph;
    TestNaHost host(std::vector<IComponentEngine *>{});
    NetworkAnalyzerEngine analyzer(graph, host);
    const double largest = std::numeric_limits<double>::max();
    analyzer.setStartFrequency(-largest);
    analyzer.setStopFrequency(largest);
    analyzer.setPoints(3);
    analyzer.update();

    const auto &frequencies = analyzer.sweepFrequencies();
    REQUIRE(frequencies.size() == 3);
    CHECK(std::all_of(frequencies.begin(), frequencies.end(),
                      [](double frequency) { return std::isfinite(frequency); }));
    CHECK(frequencies[0] == -largest);
    CHECK(frequencies[1] == 0.0);
    CHECK(frequencies[2] == largest);
}

TEST_CASE("NonlinearModel: 0.01 dB sweep across deep compression stays finite and bounded",
          "[nonlinear][issue274]") {
    NonlinearModel model;
    model.setOIP3_dBm(20.0);
    model.setEnabled(true);
    const NonlinearModel::GainFn unity = [](double) { return 1.0; };
    double prev_fund_dBm = 0.0;
    for (int i = 0; i <= 700; ++i) { // 19.00 .. 26.00 dBm: crosses the old sentinel near 24.8 dBm
        const double in_dBm = 19.0 + 0.01 * i;
        const auto r = model.process({{1e9, in_dBm, 0.0}}, unity);
        const double fund_dBm = in_dBm + r.tone_compression_dB[0];
        REQUIRE(std::isfinite(fund_dBm));
        REQUIRE(fund_dBm > -174.0);
        if (i > 0)
            REQUIRE(std::abs(fund_dBm - prev_fund_dBm) <= 3.0);
        double spur_mW = 0.0;
        for (const auto &tone : r.extra_tones)
            spur_mW += std::pow(10.0, tone.power_dBm / 10.0);
        REQUIRE(spur_mW <= std::pow(10.0, fund_dBm / 10.0) * (1.0 + 1e-9));
        prev_fund_dBm = fund_dBm;
    }
}

TEST_CASE("NetworkAnalyzer: single conversion ignores distortion-flagged mixer spurs and "
          "leakage",
          "[network_analyzer][conversion][mixer][spur]") {
    NodeGraphEngine graph;
    SignalGeneratorEngine gen(1, graph);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(100e6);
    mixer.setConversionGain_dB(-6.0);
    mixer.setNF_dB(3.0);
    mixer.setSpurMode(true);
    mixer.setSpurOrderLimit(5);
    mixer.setImageRejection_dB(20.0);
    mixer.setSideband(0);
    mixer.setLoIfIsolation_dB(20.0);
    mixer.setRfIfIsolation_dB(25.0);
    graph.addLink(gen.outputPinId(), mixer.inputPinId());

    // The live mixer emits extra distortion products besides the two primary tones.
    Spectrum direct;
    direct.frequencies = {150e6, 1.1e9};
    direct.tones = {{1.0e9, -30.0, 0.0}};
    direct.bumpGeneration();
    mixer.node().inputs[0] = &direct;
    mixer.update(0.0);
    REQUIRE(mixer.node().outputs[0].tones.size() > 2);
    mixer.node().inputs[0] = nullptr;

    TestNaHost host({&gen, &mixer});
    NetworkAnalyzerEngine na(graph, host);
    na.setPointA(gen.outputPinId());
    na.setPointB(mixer.outputPinId());
    na.setStartFrequency(1.0e9);
    na.setStopFrequency(1.01e9);
    na.setPoints(2);
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    na.setMeasurementMode(Mode::SingleConversion);
    na.update();
    REQUIRE(na.gainDb().size() == 2);
    for (const double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(-6.0, 1e-9));

    na.setConversionProduct(Product::Sum);
    na.update();
    REQUIRE(na.gainDb().size() == 2);
    for (const double gain : na.gainDb())
        REQUIRE_THAT(gain, WithinAbs(-6.0, 1e-9));
}

#include "component_interface.h"
#include "flow_boundary.h"
#include "flow_monte_carlo.h"
#include "flow_runner.h"
#include "node_graph_engine.h"
#include "signal_node.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

class GainEngine final : public IComponentEngine {
  public:
    GainEngine(int id, NodeGraphEngine &graph) : m_id(id), m_graph(&graph) {
        m_graph_node_id = graph.addNode("Gain", &m_node, 0, 1);
        m_node.outputs.resize(1);
        m_node.inputs.resize(1);
    }
    int id() const override { return m_id; }
    int graphNodeId() const override { return m_graph_node_id; }
    int outputPinId() const override { return m_graph->outputPinId(m_graph_node_id); }
    std::string hoverSummary() const override { return "Gain"; }
    SignalNode &node() override { return m_node; }
    const SignalNode &node() const override { return m_node; }
    void update(double) override {
        Spectrum &output = m_node.outputs[0];
        output.frequencies = {1.0e9};
        output.tones = {{1.0e9, gain_dB, 0.0}};
        output.noise_W = {0.0};
        output.noise_added_W = {0.0};
        output.noise_total_W = {0.0};
        output.bumpGeneration();
    }
    std::string_view type_name() const override { return "gain"; }
    nlohmann::json serialize() const override { return {{"gain_dB", gain_dB}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        gain_dB = snapshot.at("gain_dB").get<double>();
    }

    double gain_dB = 0.0;

  private:
    int m_id;
    int m_graph_node_id = -1;
    SignalNode m_node;
    NodeGraphEngine *m_graph = nullptr;
};

FlowSpec monteCarloSpec(int component, std::size_t samples, std::uint64_t seed, bool checks) {
    FlowSpec spec;
    spec.name = "mc runner";
    spec.monte_carlo = {true, samples, seed, MonteCarloSampling::Random};
    Condition condition;
    condition.component = component;
    condition.path = "gain_dB";
    condition.distribution.kind = DistributionKind::Gaussian;
    condition.distribution.mean = 20.0;
    condition.distribution.sigma = 1.0;
    spec.conditions.push_back(condition);
    spec.measure.push_back(Measurement{component, 0, "peak_power_dBm"});
    if (checks)
        spec.checks.push_back(Check{"100:0:peak_power_dBm", true, 21.0, false, 0.0});
    return spec;
}

std::vector<IComponentEngine *> one(GainEngine &engine) { return {&engine}; }

std::vector<double> outputsOf(const FlowResult &result) {
    std::vector<double> values;
    for (const FlowRow &row : result.rows)
        values.push_back(row.metrics.front().value);
    return values;
}

} // namespace

TEST_CASE("monte carlo runner: the same seed reproduces every row and the statistics",
          "[monte_carlo][runner]") {
    NodeGraphEngine graph;
    GainEngine engine(100, graph);
    const FlowSpec spec = monteCarloSpec(100, 200, 9, true);

    const FlowResult first = RunFlow(spec, one(engine), graph);
    const FlowResult second = RunFlow(spec, one(engine), graph);
    REQUIRE(first.ok);
    REQUIRE(second.ok);
    REQUIRE(first.rows.size() == 200);
    REQUIRE(first.rows.size() == second.rows.size());
    for (std::size_t i = 0; i < first.rows.size(); ++i) {
        CHECK(first.rows[i].sample == i);
        CHECK(first.rows[i].conditions[0].value == second.rows[i].conditions[0].value);
        CHECK(first.rows[i].metrics[0].value == second.rows[i].metrics[0].value);
    }

    FlowSpec changed_spec = spec;
    changed_spec.monte_carlo.seed = 10;
    const FlowResult changed = RunFlow(changed_spec, one(engine), graph);
    REQUIRE(changed.ok);
    CHECK(outputsOf(first) != outputsOf(changed));
}

TEST_CASE("monte carlo runner: statistics and yield are exported", "[monte_carlo][runner]") {
    NodeGraphEngine graph;
    GainEngine engine(100, graph);
    const FlowSpec spec = monteCarloSpec(100, 100, 3, true);
    const FlowResult result = RunFlow(spec, one(engine), graph);
    REQUIRE(result.ok);

    const nlohmann::json json = nlohmann::json::parse(result.toJson().dump());
    REQUIRE(json.contains("monte_carlo"));
    CHECK(json["monte_carlo"]["samples"] == 100);
    CHECK(json["monte_carlo"]["seed"] == 3);
    REQUIRE(json.contains("statistics"));
    CHECK(json["statistics"]["rows"] == 100);
    CHECK(json["statistics"]["metrics"].size() == 1);
    CHECK(json["statistics"]["metrics"][0]["metric_ref"] == "100:0:peak_power_dBm");

    std::size_t passing = 0;
    for (const FlowRow &row : result.rows)
        if (row.passed())
            ++passing;
    CHECK(json["statistics"]["passed_rows"] == passing);
    CHECK(json["statistics"]["rows_with_checks"] == 100);
    CHECK(json["statistics"]["yield"] == Catch::Approx(static_cast<double>(passing) / 100.0));
    CHECK(json["rows"][0].contains("sample"));
}

TEST_CASE("monte carlo runner: a corner-only result keeps its old JSON shape",
          "[monte_carlo][runner]") {
    NodeGraphEngine graph;
    GainEngine engine(100, graph);
    FlowSpec spec;
    spec.name = "corner";
    Condition condition;
    condition.component = 100;
    condition.path = "gain_dB";
    condition.values = {1.0, 2.0};
    spec.conditions.push_back(condition);
    spec.measure.push_back(Measurement{100, 0, "peak_power_dBm"});

    const FlowResult result = RunFlow(spec, one(engine), graph);
    REQUIRE(result.ok);
    const nlohmann::json json = nlohmann::json::parse(result.toJson().dump());
    CHECK_FALSE(json.contains("monte_carlo"));
    CHECK_FALSE(json.contains("statistics"));
    CHECK_FALSE(json["rows"][0].contains("sample"));
}

TEST_CASE("monte carlo runner: the resumable session matches the one-shot run",
          "[monte_carlo][runner]") {
    NodeGraphEngine graph;
    GainEngine engine(100, graph);
    const FlowSpec spec = monteCarloSpec(100, 50, 5, true);

    const FlowResult one_shot = RunFlow(spec, one(engine), graph);
    REQUIRE(one_shot.ok);

    std::vector<IComponentEngine *> components = one(engine);
    FlowRunSession session(spec, components, graph);
    while (!session.complete()) {
        const bool finished = session.advance(7, std::chrono::milliseconds(100));
        if (!finished)
            continue;
    }
    REQUIRE(session.outcome().status == BoundaryStatus::Completed);
    const FlowResult &sliced = session.outcome().result;
    REQUIRE(sliced.ok);
    REQUIRE(sliced.rows.size() == one_shot.rows.size());
    for (std::size_t i = 0; i < sliced.rows.size(); ++i) {
        CHECK(sliced.rows[i].sample == one_shot.rows[i].sample);
        CHECK(sliced.rows[i].conditions[0].value == one_shot.rows[i].conditions[0].value);
        CHECK(sliced.rows[i].metrics[0].value == one_shot.rows[i].metrics[0].value);
    }
    CHECK(sliced.monte_carlo.enabled);
}

TEST_CASE("monte carlo runner: preparation yields and can be cancelled before the first row",
          "[monte_carlo][runner]") {
    NodeGraphEngine graph;
    GainEngine engine(100, graph);
    FlowSpec spec = monteCarloSpec(100, 10000, 5, false);
    spec.monte_carlo.sampling = MonteCarloSampling::LatinHypercube;
    auto components = one(engine);
    FlowRunSession session(spec, components, graph);
    REQUIRE_FALSE(session.advance(1, std::chrono::steady_clock::duration::zero()));
    REQUIRE(session.outcome().result.rows.empty());
    session.cancel();
    REQUIRE(session.complete());
    REQUIRE(session.outcome().result.rows.empty());
    REQUIRE(engine.gain_dB == 0.0);
}

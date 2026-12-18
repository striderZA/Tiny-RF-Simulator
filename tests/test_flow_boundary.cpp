// Standalone, UI-free coverage for the one-shot flow boundary and resumable session used by the
// Test Flow panel and Agent Server. It pins snapshot/restore, rewiring, row ordering, and yielding;
// a restore failure is never silent.
#include "attenuator_engine.h"
#include "component_engine_base.h"
#include "component_registry.h"
#include "flow_boundary.h"
#include "flow_runner.h"
#include "flow_types.h"
#include "node_graph_engine.h"
#include "rewire.h"
#include "test_temp_paths.h"
#include "view_manager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// A component that accepts a swept value but throws when its own baseline is
// written back, so execution succeeds and only restoration fails.
class BaselineRejectingEngine_test_flow_boundary final : public ComponentEngineBase {
  public:
    BaselineRejectingEngine_test_flow_boundary(int id, NodeGraphEngine &graph, double baseline)
        : ComponentEngineBase(id, graph, "BaselineRejector", 0, 1), m_baseline(baseline),
          m_value(baseline) {}

    std::string_view type_name() const override { return "baseline_rejector"; }
    std::string hoverSummary() const override { return "BaselineRejector"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"value", m_value}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        ++m_deserialize_calls;
        const double value = snapshot.at("value").get<double>();
        if (value == m_baseline)
            throw std::runtime_error("intentional baseline restore failure");
        m_value = value;
    }

    double value() const { return m_value; }
    int deserializeCalls() const { return m_deserialize_calls; }

  private:
    double m_baseline;
    double m_value;
    int m_deserialize_calls = 0;
};

// A well-behaved neighbour, declared after the rejecting engine so its successful
// restoration proves the restore loop continued past the failure.
class TrackingEngine_test_flow_boundary final : public ComponentEngineBase {
  public:
    TrackingEngine_test_flow_boundary(int id, NodeGraphEngine &graph, double initial)
        : ComponentEngineBase(id, graph, "Tracking", 0, 1), m_value(initial) {}

    std::string_view type_name() const override { return "tracking"; }
    std::string hoverSummary() const override { return "Tracking"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"value", m_value}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        ++m_deserialize_calls;
        m_value = snapshot.at("value").get<double>();
    }

    double value() const { return m_value; }
    int deserializeCalls() const { return m_deserialize_calls; }

  private:
    double m_value;
    int m_deserialize_calls = 0;
};

class ThrowingUpdateEngine final : public ComponentEngineBase {
  public:
    ThrowingUpdateEngine(int id, NodeGraphEngine &graph)
        : ComponentEngineBase(id, graph, "ThrowingUpdate", 0, 1) {}
    std::string_view type_name() const override { return "throwing_update"; }
    std::string hoverSummary() const override { return "ThrowingUpdate"; }
    void update(double) override { throw std::runtime_error("update failed"); }
    nlohmann::json serialize() const override { return {{"value", 0.0}}; }
    void deserialize(const nlohmann::json &) override {}
};

class ThrowingSnapshotEngine final : public ComponentEngineBase {
  public:
    ThrowingSnapshotEngine(int id, NodeGraphEngine &graph)
        : ComponentEngineBase(id, graph, "ThrowingSnapshot", 0, 1) {}
    std::string_view type_name() const override { return "throwing_snapshot"; }
    std::string hoverSummary() const override { return "ThrowingSnapshot"; }
    void update(double) override {}
    nlohmann::json serialize() const override { throw std::runtime_error("snapshot failed"); }
    void deserialize(const nlohmann::json &) override {}
};

FlowSpec probeSpec(std::vector<Condition> conditions, int component) {
    FlowSpec spec;
    spec.name = "boundary";
    spec.conditions = std::move(conditions);
    spec.measure = {Measurement{component, 0, "power_dBm"}};
    return spec;
}

} // namespace

TEST_CASE("A flow without conditions measures one row and leaves the circuit as it was",
          "[test_flow][boundary]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(1, graph, 5.0);
    const auto before = tracking.serialize();

    const auto outcome = RunFlowWithinBoundary(probeSpec({}, 1), components.all(), graph);

    REQUIRE(outcome.status == BoundaryStatus::Completed);
    REQUIRE(outcome.result.ok);
    CHECK(outcome.result.rows.size() == 1);
    CHECK(outcome.message.empty());
    CHECK(tracking.serialize() == before);
    CHECK(tracking.deserializeCalls() == 1);
}

TEST_CASE("A restore failure is reported and later engines are still restored",
          "[test_flow][boundary]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &rejecting = components.add<BaselineRejectingEngine_test_flow_boundary>(1, graph, 5.0);
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(2, graph, 5.0);

    const auto outcome = RunFlowWithinBoundary(probeSpec({Condition{1, "value", {2.0}}}, 2),
                                               components.all(), graph);

    REQUIRE(outcome.status == BoundaryStatus::RestoreFailed);
    CHECK(outcome.message.find("component 1:") != std::string::npos);
    CHECK(tracking.deserializeCalls() == 1);
    CHECK(rejecting.value() == 2.0);
}

TEST_CASE("An execution failure is reported and the circuit is still restored",
          "[test_flow][boundary]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    components.add<ThrowingUpdateEngine>(1, graph);
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(2, graph, 5.0);

    const auto outcome = RunFlowWithinBoundary(probeSpec({}, 2), components.all(), graph);

    REQUIRE(outcome.status == BoundaryStatus::ExecutionFailed);
    CHECK(outcome.message == "update failed");
    CHECK(tracking.deserializeCalls() == 1);
}

TEST_CASE("A snapshot failure refuses the run before anything executes", "[test_flow][boundary]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    components.add<ThrowingSnapshotEngine>(1, graph);
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(2, graph, 5.0);

    const auto outcome = RunFlowWithinBoundary(probeSpec({}, 2), components.all(), graph);

    REQUIRE(outcome.status == BoundaryStatus::SnapshotFailed);
    CHECK(outcome.message == "snapshot failed");
    CHECK(tracking.deserializeCalls() == 0);
}

TEST_CASE("Incremental flow sessions restore state between bounded slices",
          "[test_flow][boundary]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(1, graph, 5.0);
    const auto before = tracking.serialize();
    FlowRunSession session(probeSpec({Condition{1, "value", {1.0, 2.0, 3.0}}}, 1), components.all(),
                           graph);

    REQUIRE_FALSE(session.complete());
    CHECK_FALSE(session.advance(1, std::chrono::seconds(1)));
    REQUIRE(session.outcome().result.rows.size() == 1);
    CHECK(session.outcome().result.rows[0].conditions[0].value == 1.0);
    CHECK(tracking.serialize() == before);

    CHECK_FALSE(session.advance(1, std::chrono::seconds(1)));
    REQUIRE(session.outcome().result.rows.size() == 2);
    CHECK(session.outcome().result.rows[1].conditions[0].value == 2.0);
    CHECK(tracking.serialize() == before);

    CHECK(session.advance(1, std::chrono::seconds(1)));
    REQUIRE(session.complete());
    REQUIRE(session.outcome().status == BoundaryStatus::Completed);
    REQUIRE(session.outcome().result.ok);
    REQUIRE(session.outcome().result.rows.size() == 3);
    CHECK(session.outcome().result.rows[2].conditions[0].value == 3.0);
    CHECK(tracking.serialize() == before);
}

TEST_CASE("A bounded flow session keeps each row's checks across slices",
          "[test_flow][boundary][checks]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(1, graph, 5.0);
    const auto before = tracking.serialize();

    FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0}}}, 1);
    spec.checks.push_back(Check{metricRef(1, 0, "power_dBm"), false, 0.0, true, 0.0});
    FlowRunSession session(spec, components.all(), graph);

    REQUIRE_FALSE(session.advance(1, std::chrono::seconds(1)));
    REQUIRE(session.outcome().result.rows.size() == 1);
    REQUIRE(session.outcome().result.rows[0].checks.size() == 1);
    CHECK(session.outcome().result.rows[0].checks[0].metric_ref == metricRef(1, 0, "power_dBm"));

    CHECK_FALSE(session.advance(1, std::chrono::seconds(1)));
    CHECK(session.advance(1, std::chrono::seconds(1)));
    REQUIRE(session.complete());
    REQUIRE(session.outcome().status == BoundaryStatus::Completed);
    REQUIRE(session.outcome().result.rows.size() == 3);
    for (const FlowRow &row : session.outcome().result.rows) {
        REQUIRE(row.checks.size() == 1);
        CHECK(row.checks[0].metric_ref == metricRef(1, 0, "power_dBm"));
        CHECK(row.hasChecks());
    }
    CHECK(tracking.serialize() == before);
}

namespace {

// Writes a two-port Touchstone file whose S21 is a flat real gain, so the loaded magnitude
// identifies which version of the file an engine holds.
std::filesystem::path writeFlatS2p(const std::string &name, double s21_linear) {
    const auto path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::trunc);
    out << "# Hz S RI R 50\n";
    out << "1e9 0 0 " << s21_linear << " 0 0 0 0 0\n";
    out << "2e9 0 0 " << s21_linear << " 0 0 0 0 0\n";
    return path;
}

constexpr int kS21Index = 2; // row 1, column 0 of a two-port matrix

FlowSpec attenuationSweepSpec(int component) {
    FlowSpec spec;
    spec.name = "touchstone-boundary";
    spec.conditions = {Condition{component, "atten_dB", {1.0, 2.0}}};
    spec.measure = {Measurement{component, 0, "power_dBm"}};
    return spec;
}

} // namespace

TEST_CASE("A session restores the Touchstone data it captured after the file is rewritten",
          "[test_flow][boundary][touchstone]") {
    const auto path = writeFlatS2p("test_flow_boundary_session.s2p", 0.5);
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &atten = components.add<AttenuatorEngine>(1, graph);
    atten.setSParamFilepath(path.string());
    REQUIRE(atten.sparamMode());

    FlowRunSession session(attenuationSweepSpec(1), components.all(), graph);
    writeFlatS2p(path.filename().string(), 0.9);
    REQUIRE(session.advance(2, std::chrono::seconds(1)));
    REQUIRE(session.outcome().status == BoundaryStatus::Completed);
    REQUIRE(session.outcome().result.rows.size() == 2);

    CHECK(atten.sparamMode());
    REQUIRE(atten.sparamLoaded());
    CHECK(std::abs(atten.sparamData().interpolate(1.5e9, kS21Index)) == Catch::Approx(0.5));
    std::filesystem::remove(path);
}

TEST_CASE("A cancelled session restores the Touchstone data it captured",
          "[test_flow][boundary][touchstone]") {
    const auto path = writeFlatS2p("test_flow_boundary_cancel.s2p", 0.5);
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &atten = components.add<AttenuatorEngine>(1, graph);
    atten.setSParamFilepath(path.string());

    FlowRunSession session(attenuationSweepSpec(1), components.all(), graph);
    REQUIRE_FALSE(session.advance(1, std::chrono::seconds(1)));
    writeFlatS2p(path.filename().string(), 0.9);
    session.cancel();

    REQUIRE(session.complete());
    CHECK(session.outcome().status == BoundaryStatus::ExecutionFailed);
    CHECK(atten.sparamMode());
    CHECK(std::abs(atten.sparamData().interpolate(1.5e9, kS21Index)) == Catch::Approx(0.5));
    std::filesystem::remove(path);
}

TEST_CASE("A one-shot run keeps Touchstone data when the file is gone afterwards",
          "[test_flow][boundary][touchstone]") {
    const auto path = writeFlatS2p("test_flow_boundary_missing.s2p", 0.5);
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &atten = components.add<AttenuatorEngine>(1, graph);
    atten.setSParamFilepath(path.string());
    std::filesystem::remove(path);

    const auto outcome = RunFlowWithinBoundary(attenuationSweepSpec(1), components.all(), graph);

    CHECK(outcome.status == BoundaryStatus::Completed);
    CHECK(atten.sparamMode());
    REQUIRE(atten.sparamLoaded());
    CHECK(std::abs(atten.sparamData().interpolate(1.5e9, kS21Index)) == Catch::Approx(0.5));
}

namespace {

// Accepts every value except one it rejects while it is being swept. Its baseline is
// accepted, so only the row that writes `rejected_value` fails.
class RejectsSweptValueEngine_test_flow_boundary final : public ComponentEngineBase {
  public:
    RejectsSweptValueEngine_test_flow_boundary(int id, NodeGraphEngine &graph, double initial,
                                               double rejected_value)
        : ComponentEngineBase(id, graph, "RejectsSweptValue", 0, 1), m_value(initial),
          m_rejected(rejected_value) {}

    std::string_view type_name() const override { return "rejects_swept_value"; }
    std::string hoverSummary() const override { return "RejectsSweptValue"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"value", m_value}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        const double value = snapshot.at("value").get<double>();
        if (value == m_rejected)
            throw std::runtime_error("intentional swept-value rejection");
        m_value = value;
    }

    double value() const { return m_value; }

  private:
    double m_value;
    double m_rejected;
};

// Drives a session one row per slice to completion, as the Test Flow panel does
// across frames, and returns its final outcome.
BoundaryOutcome runSessionOneRowAtATime(const FlowSpec &spec,
                                        std::span<IComponentEngine *const> components,
                                        const NodeGraphEngine &graph) {
    FlowRunSession session(spec, components, graph);
    for (int slice = 0; slice < 10000 && !session.complete(); ++slice)
        session.advance(1, std::chrono::seconds(1));
    REQUIRE(session.complete());
    return session.takeOutcome();
}

void requireSameOutcome(const BoundaryOutcome &incremental, const BoundaryOutcome &direct) {
    CHECK(incremental.status == direct.status);
    CHECK(incremental.message == direct.message);
    CHECK(incremental.result.toJson() == direct.result.toJson());
}

} // namespace

TEST_CASE("An incremental session matches a one-shot run row for row across two components",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &first = components.add<TrackingEngine_test_flow_boundary>(1, graph, 5.0);
    auto &second = components.add<TrackingEngine_test_flow_boundary>(2, graph, 7.0);
    const auto first_before = first.serialize();
    const auto second_before = second.serialize();
    const std::size_t links_before = graph.links().size();

    FlowSpec spec;
    spec.name = "parity";
    spec.conditions = {Condition{1, "value", {1.0, 2.0, 3.0}}, Condition{2, "value", {4.0, 8.0}}};
    spec.measure = {Measurement{1, 0, "power_dBm"}, Measurement{2, 0, "power_dBm"}};
    spec.checks = {Check{metricRef(2, 0, "power_dBm"), true, -1000.0, false, 0.0}};

    const auto direct = RunFlowWithinBoundary(spec, components.all(), graph);
    const auto incremental = runSessionOneRowAtATime(spec, components.all(), graph);

    REQUIRE(direct.status == BoundaryStatus::Completed);
    REQUIRE(direct.result.ok);
    REQUIRE(direct.result.rows.size() == 6);
    requireSameOutcome(incremental, direct);
    CHECK(first.serialize() == first_before);
    CHECK(second.serialize() == second_before);
    CHECK(graph.links().size() == links_before);
}

TEST_CASE("An incremental session matches a one-shot run for a Monte Carlo sweep",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(1, graph, 5.0);
    const auto before = tracking.serialize();

    FlowSpec spec = probeSpec({}, 1);
    Condition sampled;
    sampled.component = 1;
    sampled.path = "value";
    sampled.distribution = Distribution{DistributionKind::Uniform, 0.0, 0.0, true, 0.0, true, 10.0};
    spec.conditions = {sampled};
    spec.monte_carlo = MonteCarloConfig{true, 5, 7, MonteCarloSampling::Random};

    const auto direct = RunFlowWithinBoundary(spec, components.all(), graph);
    const auto incremental = runSessionOneRowAtATime(spec, components.all(), graph);

    REQUIRE(direct.status == BoundaryStatus::Completed);
    REQUIRE(direct.result.rows.size() == 5);
    for (std::size_t row = 0; row < direct.result.rows.size(); ++row)
        CHECK(direct.result.rows[row].sample == row);
    requireSameOutcome(incremental, direct);
    CHECK(tracking.serialize() == before);
}

TEST_CASE("An incremental session reports the same mid-sweep failure as a one-shot run",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &rejecting =
        components.add<RejectsSweptValueEngine_test_flow_boundary>(1, graph, 5.0, 3.0);
    auto &tracking = components.add<TrackingEngine_test_flow_boundary>(2, graph, 5.0);
    const auto rejecting_before = rejecting.serialize();
    const auto tracking_before = tracking.serialize();

    FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0, 4.0}}}, 2);

    const auto direct = RunFlowWithinBoundary(spec, components.all(), graph);
    const auto incremental = runSessionOneRowAtATime(spec, components.all(), graph);

    REQUIRE(direct.status == BoundaryStatus::Completed);
    CHECK_FALSE(direct.result.ok);
    CHECK(direct.result.error.code == FlowErrorCode::DeserializeFailed);
    CHECK(direct.result.rows.empty());
    requireSameOutcome(incremental, direct);
    CHECK(rejecting.serialize() == rejecting_before);
    CHECK(tracking.serialize() == tracking_before);
}

namespace {

// One input, one output, value state. deserialize() clears the input pointers
// the way an engine that rebuilds its node would, so only the rewire pass that
// restoration runs can bring them back to the graph's wiring. update() throws
// when the swept value equals `throw_on`.
class LinkedResetEngine_test_flow_boundary final : public ComponentEngineBase {
  public:
    LinkedResetEngine_test_flow_boundary(int id, NodeGraphEngine &graph, double initial,
                                         double throw_on = -1e300, double reject_on = -1e300)
        : ComponentEngineBase(id, graph, "LinkedReset", 1, 1), m_value(initial),
          m_throw_on(throw_on), m_reject_on(reject_on) {}

    std::string_view type_name() const override { return "linked_reset"; }
    std::string hoverSummary() const override { return "LinkedReset"; }
    void update(double) override {
        if (m_value == m_throw_on)
            throw std::runtime_error("intentional mid-sweep update failure");
    }

    nlohmann::json serialize() const override { return {{"value", m_value}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        std::fill(node().inputs.begin(), node().inputs.end(), nullptr);
        const double value = snapshot.at("value").get<double>();
        if (value == m_reject_on)
            throw std::runtime_error("intentional deserialize rejection");
        m_value = value;
    }

    double value() const { return m_value; }

  private:
    double m_value;
    double m_throw_on;
    double m_reject_on;
};

// Not swept, so no row touches it. Its state is the poison value, which its
// deserialize() rejects, so only restoration can fail.
class RestoreOnlyRejectsEngine_test_flow_boundary final : public ComponentEngineBase {
  public:
    RestoreOnlyRejectsEngine_test_flow_boundary(int id, NodeGraphEngine &graph)
        : ComponentEngineBase(id, graph, "RestoreOnlyRejects", 0, 1) {}

    std::string_view type_name() const override { return "restore_only_rejects"; }
    std::string hoverSummary() const override { return "RestoreOnlyRejects"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"value", kPoison}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        if (snapshot.at("value").get<double>() == kPoison)
            throw std::runtime_error("intentional restore-only failure");
    }

  private:
    static constexpr double kPoison = 424242.0;
};

} // namespace

TEST_CASE("Incremental and direct runs restore input wiring of a linked component",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    SignalNode external_source;
    external_source.outputs.resize(1);
    graph.addNode("External source", &external_source, 0, 1);
    LinkedResetEngine_test_flow_boundary engine(1, graph, 5.0);
    graph.addLink(graph.nodes()[0].output_pin_ids[0], engine.inputPinId());
    IComponentEngine *components[] = {&engine};
    const std::size_t links_before = graph.links().size();
    rewireComponentInputs(components, graph);
    const auto state_before = engine.serialize();
    REQUIRE(engine.node().inputs[0] == &external_source.outputs[0]);

    const FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0}}}, 1);

    const auto direct = RunFlowWithinBoundary(spec, components, graph);
    REQUIRE(direct.status == BoundaryStatus::Completed);
    CHECK(engine.node().inputs[0] == &external_source.outputs[0]);
    CHECK(engine.serialize() == state_before);
    CHECK(graph.links().size() == links_before);

    const auto incremental = runSessionOneRowAtATime(spec, components, graph);
    requireSameOutcome(incremental, direct);
    CHECK(engine.node().inputs[0] == &external_source.outputs[0]);
    CHECK(engine.serialize() == state_before);
    CHECK(graph.links().size() == links_before);
}

TEST_CASE("A one-shot run rewires a linked component after a failed row's rollback",
          "[test_flow][runner][parity]") {
    NodeGraphEngine graph;
    SignalNode external_source;
    external_source.outputs.resize(1);
    graph.addNode("External source", &external_source, 0, 1);
    LinkedResetEngine_test_flow_boundary engine(1, graph, 5.0, -1e300, 2.0);
    graph.addLink(graph.nodes()[0].output_pin_ids[0], engine.inputPinId());
    IComponentEngine *components[] = {&engine};
    rewireComponentInputs(components, graph);
    const auto state_before = engine.serialize();
    const FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0}}}, 1);

    const FlowResult result = RunFlow(spec, components, graph);
    REQUIRE_FALSE(result.ok);
    CHECK(result.error.code == FlowErrorCode::DeserializeFailed);
    CHECK(engine.serialize() == state_before);
    CHECK(engine.node().inputs[0] == &external_source.outputs[0]);
}

TEST_CASE("A mid-sweep update failure gives the same outcome and state as a one-shot run",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    LinkedResetEngine_test_flow_boundary engine(1, graph, 5.0, 2.0);
    IComponentEngine *components[] = {&engine};
    const auto state_before = engine.serialize();
    const FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0}}}, 1);

    const auto direct = RunFlowWithinBoundary(spec, components, graph);
    REQUIRE(direct.status == BoundaryStatus::ExecutionFailed);
    CHECK(direct.message.find("intentional mid-sweep update failure") != std::string::npos);
    CHECK(engine.serialize() == state_before);

    const auto incremental = runSessionOneRowAtATime(spec, components, graph);
    requireSameOutcome(incremental, direct);
    CHECK(engine.serialize() == state_before);
}

TEST_CASE("A cancelled session restores every component and the wiring",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    SignalNode external_source;
    external_source.outputs.resize(1);
    graph.addNode("External source", &external_source, 0, 1);
    LinkedResetEngine_test_flow_boundary engine(1, graph, 5.0);
    graph.addLink(graph.nodes()[0].output_pin_ids[0], engine.inputPinId());
    IComponentEngine *components[] = {&engine};
    const auto state_before = engine.serialize();
    const std::size_t links_before = graph.links().size();
    const FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0, 3.0, 4.0}}}, 1);

    FlowRunSession session(spec, components, graph);
    session.advance(2, std::chrono::seconds(1));
    REQUIRE_FALSE(session.complete());
    session.cancel();

    REQUIRE(session.complete());
    CHECK(session.outcome().status == BoundaryStatus::ExecutionFailed);
    CHECK(session.outcome().message == "flow run cancelled");
    CHECK(engine.serialize() == state_before);
    CHECK(engine.node().inputs[0] == &external_source.outputs[0]);
    CHECK(graph.links().size() == links_before);
}

TEST_CASE("A restore failure gives the same outcome for a one-shot run and a session",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    LinkedResetEngine_test_flow_boundary swept(1, graph, 5.0);
    RestoreOnlyRejectsEngine_test_flow_boundary rejecting(2, graph);
    IComponentEngine *components[] = {&swept, &rejecting};
    const FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0}}}, 1);

    const auto direct = RunFlowWithinBoundary(spec, components, graph);
    REQUIRE(direct.status == BoundaryStatus::RestoreFailed);
    CHECK(direct.result.rows.empty());
    CHECK(direct.message.find("intentional restore-only failure") != std::string::npos);

    const auto incremental = runSessionOneRowAtATime(spec, components, graph);
    requireSameOutcome(incremental, direct);
}

TEST_CASE("A cyclic Monte Carlo session still exports its monte_carlo block",
          "[test_flow][boundary][parity]") {
    NodeGraphEngine graph;
    LinkedResetEngine_test_flow_boundary first(1, graph, 5.0);
    LinkedResetEngine_test_flow_boundary second(2, graph, 7.0);
    graph.addLink(first.outputPinId(), second.inputPinId());
    graph.addLink(second.outputPinId(), first.inputPinId());
    REQUIRE(graph.links().size() == 2);
    IComponentEngine *components[] = {&first, &second};

    FlowSpec spec = probeSpec({Condition{1, "value", {1.0, 2.0}}}, 2);
    spec.monte_carlo = MonteCarloConfig{true, 4, 7, MonteCarloSampling::Random};

    FlowRunSession session(spec, components, graph);
    session.advance(10, std::chrono::seconds(1));
    REQUIRE(session.complete());
    const auto &result = session.outcome().result;
    CHECK_FALSE(result.ok);
    CHECK(result.error.code == FlowErrorCode::CyclicGraph);
    REQUIRE(result.toJson().contains("monte_carlo"));
    CHECK(result.toJson()["monte_carlo"]["samples"] == 4);
}

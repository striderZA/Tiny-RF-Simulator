// Standalone, UI-free coverage for the one-shot flow boundary and resumable session used by the
// Test Flow panel and Agent Server. It pins snapshot/restore, rewiring, row ordering, and yielding;
// a restore failure is never silent.
#include "attenuator_engine.h"
#include "component_engine_base.h"
#include "component_registry.h"
#include "digital_step_attenuator_engine.h"
#include "flow_boundary.h"
#include "flow_types.h"
#include "node_graph_engine.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"
#include "view_manager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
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

TEST_CASE("A step attenuator sweep uses each captured state response",
          "[test_flow][boundary][touchstone][digital_step_attenuator]") {
    const auto three = writeFlatS2p("flow_dsa_three.s2p", 0.7);
    const auto six = writeFlatS2p("flow_dsa_six.s2p", 0.4);
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components{graph, view};
    auto &gen = components.add<SignalGeneratorEngine>(1, graph);
    auto &dsa = components.add<DigitalStepAttenuatorEngine>(2, graph);
    gen.addTone(1e9, -10.0, 0.0);
    dsa.deserialize({{"code", 6},
                     {"sparam_states",
                      nlohmann::json::array({{{"code", 6}, {"sparam_filepath", three.string()}},
                                             {{"code", 12}, {"sparam_filepath", six.string()}}})}});
    graph.addLink(gen.outputPinId(), dsa.inputPinId());
    FlowSpec spec;
    spec.conditions = {Condition{2, "code", {6.0, 12.0}}};
    spec.measure = {Measurement{2, 0, "peak_power_dBm"}};
    FlowRunSession session(spec, components.all(), graph);
    writeFlatS2p(six.filename().string(), 0.9);
    REQUIRE(session.advance(2, std::chrono::seconds(1)));
    REQUIRE(session.outcome().status == BoundaryStatus::Completed);
    const auto &rows = session.outcome().result.rows;
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[0].metrics[0].valid);
    REQUIRE(rows[1].metrics[0].valid);
    CHECK(rows[0].metrics[0].value == Catch::Approx(-10.0 + 20 * std::log10(0.7)).margin(1e-8));
    CHECK(rows[1].metrics[0].value == Catch::Approx(-10.0 + 20 * std::log10(0.4)).margin(1e-8));
    CHECK(dsa.code() == 6);
}

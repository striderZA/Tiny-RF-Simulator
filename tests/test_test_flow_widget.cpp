// Standalone regression coverage for the app-owned Test Flow runner panel.
//
// The flow runner drives the *live* circuit: RunFlow() deserializes each swept
// value into the real engines. The widget's contract is that a run is invisible
// to the project afterwards — every component's serialize() output, every graph
// link, and the project dirty flag must be exactly what they were before the
// run — and that a restoration failure is a latched, recoverable error instead
// of a silently corrupted circuit.
//
// This lives in the test_flow_app group (not `test_engine/ui_tests.cpp`) because the
// ImGui Test Engine registers all of its cases unconditionally with no argv
// filter, so a failure there cannot be run in isolation; the group produces one
// CTest entry that runs on every CI leg. See tests/AGENTS.md.
#include "adc_engine.h"
#include "amplifier_engine.h"
#include "app.h"
#include "component_engine_base.h"
#include "component_registry.h"
#include "file_dialog_service.h"
#include "flow_author.h"
#include "flow_runner.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"
#include "sha256.h"
#include "signal_generator_engine.h"
#include "test_flow_widget.h"
#include "test_temp_paths.h"
#include "view_manager.h"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct ImGuiFixture_test_test_flow_widget {
    ImGuiFixture_test_test_flow_widget() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        // draw() runs real headless frames in the panel tests: a bare context
        // has a (-1,-1) DisplaySize sentinel and an imgui.ini path, and needs an
        // explicitly built font atlas because there is no renderer backend
        // (NewFrame() asserts TexIsBuilt when RendererHasTextures is not set).
        ImGui::GetIO().DisplaySize = ImVec2(1920, 1080);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_test_test_flow_widget() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

namespace {

namespace fs = std::filesystem;

// One component's observable state. `component_id` is the flow-facing
// IComponentEngine::id(); `node_id` is the graph node id, which a flow must
// never be written against.
struct ComponentState {
    int node_id = -1;
    int component_id = -1;
    nlohmann::json state;
};

std::vector<ComponentState> snapshotComponents(const ComponentRegistry &components) {
    std::vector<ComponentState> out;
    for (IComponentEngine *component : components.all()) {
        if (!component)
            continue;
        out.push_back({component->graphNodeId(), component->id(), component->serialize()});
    }
    return out;
}

std::vector<std::array<int, 3>> snapshotLinks(const NodeGraphEngine &graph) {
    std::vector<std::array<int, 3>> out;
    for (const GraphLink &link : graph.links())
        out.push_back({link.link_id, link.start_pin_id, link.end_pin_id});
    return out;
}

fs::path uniqueTempPath(const std::string &tag) {
    return fs::temp_directory_path() /
           ("rfsim_test_flow_widget_" + tag + "_" + test_temp_paths::processTag() + ".json");
}

void writeText(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << text;
}

struct ScopedRemove_test_test_flow_widget {
    fs::path path;
    ~ScopedRemove_test_test_flow_widget() {
        std::error_code error;
        fs::remove(path, error);
    }
};

// Owns a unique temp directory: the project container, its sidecar, and the
// flow files a persistence test keeps beside it. uniqueTempPath() owns one
// file; a project tree uses this.
struct ScopedTempDir_test_test_flow_widget {
    fs::path dir;
    explicit ScopedTempDir_test_test_flow_widget(const std::string &tag) {
        dir = fs::temp_directory_path() /
              ("rfsim_test_flow_dir_" + tag + "_" + test_temp_paths::processTag());
        std::error_code error;
        fs::remove_all(dir, error);
        fs::create_directories(dir, error);
    }
    ~ScopedTempDir_test_test_flow_widget() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
    fs::path file(const std::string &name) const { return dir / name; }
};

// A `tones[0].power_dBm` sweep on the generator measured at the amplifier's
// output — the canonical flow shape, with `component` values that are engine
// ids (never graph node ids).
std::string sweepFlowJson(int generator_id, int amplifier_id, int sweeps = 3) {
    nlohmann::json values = nlohmann::json::array();
    for (int i = 0; i < sweeps; ++i)
        values.push_back(-30.0 + 10.0 * static_cast<double>(i));
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "widget sweep"},
        {"conditions",
         nlohmann::json::array({nlohmann::json{
             {"component", generator_id}, {"path", "tones[0].power_dBm"}, {"values", values}}})},
        {"measure", nlohmann::json::array({nlohmann::json{
                        {"component", amplifier_id}, {"port", 0}, {"metric", "power_dBm"}}})}};
    return flow.dump(2);
}

// A sweep of one component's `value` key, measured on a second component.
std::string singleValueFlowJson(int swept_component, int measured_component, double value) {
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "restore probe"},
        {"conditions",
         nlohmann::json::array({nlohmann::json{
             {"component", swept_component}, {"path", "value"}, {"values", {value}}}})},
        {"measure",
         nlohmann::json::array({nlohmann::json{
             {"component", measured_component}, {"port", 0}, {"metric", "power_dBm"}}})}};
    return flow.dump(2);
}

// A component that accepts a swept value but throws when its own baseline is
// written back — i.e. execution succeeds and only restoration fails, which is
// the case the widget must survive without corrupting the circuit silently.
class BaselineRejectingEngine_test_test_flow_widget final : public ComponentEngineBase {
  public:
    BaselineRejectingEngine_test_test_flow_widget(int id, NodeGraphEngine &graph, double baseline)
        : ComponentEngineBase(id, graph, "BaselineRejector", 0, 1), m_baseline(baseline),
          m_value(baseline) {}

    std::string_view type_name() const override { return "baseline_rejector"; }
    std::string hoverSummary() const override { return "BaselineRejector"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"value", m_value}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        ++m_deserialize_calls;
        const double value = snapshot.at("value").get<double>();
        if (value == m_baseline) {
            m_value = value + 1.0;
            throw std::runtime_error("intentional baseline restore failure");
        }
        m_value = value;
    }

    double value() const { return m_value; }
    int deserializeCalls() const { return m_deserialize_calls; }

  private:
    double m_baseline;
    double m_value;
    int m_deserialize_calls = 0;
};

// A well-behaved neighbour, declared *after* the rejecting engine so its
// successful restoration proves the restore loop continued past the failure.
class TrackingEngine_test_test_flow_widget final : public ComponentEngineBase {
  public:
    TrackingEngine_test_test_flow_widget(int id, NodeGraphEngine &graph, double initial)
        : ComponentEngineBase(id, graph, "Tracking", 0, 1), m_value(initial) {}

    std::string_view type_name() const override { return "tracking"; }
    std::string hoverSummary() const override { return "Tracking"; }
    void update(double) override {}

    nlohmann::json serialize() const override {
        if (fail_snapshot)
            throw std::runtime_error("intentional snapshot failure");
        return {{"value", m_value}};
    }
    void deserialize(const nlohmann::json &snapshot) override {
        ++m_deserialize_calls;
        m_value = snapshot.at("value").get<double>();
    }

    double value() const { return m_value; }
    int deserializeCalls() const { return m_deserialize_calls; }
    bool fail_snapshot = false;

  private:
    double m_value;
    int m_deserialize_calls = 0;
};

} // namespace

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a sweep leaves every component, link, and dirty flag unchanged",
                 "[test_flow][widget]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    // Flow files address engines by IComponentEngine::id(); a graph node id
    // would resolve to nothing. Pin that here so the fixture cannot silently
    // start writing node ids.
    REQUIRE(generator.id() != generator.graphNodeId());
    REQUIRE(amplifier.id() != amplifier.graphNodeId());

    const fs::path path = uniqueTempPath("sweep");
    writeText(path, sweepFlowJson(generator.id(), amplifier.id()));
    ScopedRemove_test_test_flow_widget cleanup{path};

    const std::vector<ComponentState> components_before = snapshotComponents(app.testComponents());
    const std::vector<std::array<int, 3>> links_before = snapshotLinks(app.testGraphEngine());
    // The fixture's own setup (testConnectLink) is a real project edit, so the
    // baseline may already be dirty; an unchanged revision is what proves the
    // run itself recorded no edit.
    const std::uint64_t revision_before = app.projectRevision();
    REQUIRE(components_before.size() == 2);

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());

    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);
    REQUIRE(widget.result()->rows.size() == 3);
    REQUIRE(widget.result()->rows[0].conditions[0].value == Catch::Approx(-30.0));
    REQUIRE(widget.result()->rows[2].conditions[0].value == Catch::Approx(-10.0));
    REQUIRE_FALSE(widget.restoreFailed());

    // The run swept the live generator and rewired the live amplifier; both
    // must be back exactly as they were.
    const std::vector<ComponentState> components_after = snapshotComponents(app.testComponents());
    REQUIRE(components_after.size() == components_before.size());
    for (size_t i = 0; i < components_before.size(); ++i) {
        REQUIRE(components_after[i].node_id == components_before[i].node_id);
        REQUIRE(components_after[i].component_id == components_before[i].component_id);
        REQUIRE(components_after[i].state == components_before[i].state);
    }
    REQUIRE(snapshotLinks(app.testGraphEngine()) == links_before);
    REQUIRE(app.projectRevision() == revision_before);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow resumable runs discard cancelled sweep and Monte Carlo results",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    auto &widget = app.testTestFlowWidget();
    const auto path = uniqueTempPath("resumable");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 200));
    REQUIRE(widget.loadFlow(path.string()));
    const auto baseline = snapshotComponents(app.testComponents());
    const auto links = snapshotLinks(app.testGraphEngine());
    const auto revision = app.projectRevision();
    for (bool monte_carlo : {false, true}) {
        if (monte_carlo) {
            REQUIRE(widget.loadFlow(path.string()));
            REQUIRE(widget.setMonteCarlo(true, 2, 77, MonteCarloSampling::Random));
        }
        REQUIRE(widget.startRun());
        REQUIRE(widget.completedRows() == 0);
        widget.advanceRun();
        REQUIRE(widget.runActive());
        REQUIRE(widget.completedRows() > 0);
        REQUIRE(widget.completedRows() <= 64);
        REQUIRE_FALSE(widget.result().has_value());
        widget.cancelRun();
        REQUIRE_FALSE(widget.runActive());
        REQUIRE_FALSE(widget.result().has_value());
        REQUIRE(widget.statusMessage().find("cancelled") != std::string::npos);
        REQUIRE_FALSE(widget.exportResult(uniqueTempPath("cancelled_export").string()));
        const auto after = snapshotComponents(app.testComponents());
        REQUIRE(after.size() == baseline.size());
        for (size_t i = 0; i < after.size(); ++i)
            REQUIRE(after[i].state == baseline[i].state);
        REQUIRE(snapshotLinks(app.testGraphEngine()) == links);
        REQUIRE(app.projectRevision() == revision);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow resumable runs finish and reject stale circuit state",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    auto &widget = app.testTestFlowWidget();
    const auto path = uniqueTempPath("resumable_complete");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    REQUIRE(widget.loadFlow(path.string()));
    const auto baseline = snapshotComponents(app.testComponents());
    const auto links = snapshotLinks(app.testGraphEngine());
    const auto revision = app.projectRevision();
    for (bool monte_carlo : {false, true}) {
        if (monte_carlo)
            REQUIRE(widget.setMonteCarlo(true, 3, 77, MonteCarloSampling::Random));
        REQUIRE(widget.startRun());
        while (widget.runActive())
            widget.advanceRun();
        REQUIRE(widget.result());
        REQUIRE(widget.result()->ok);
        REQUIRE(widget.result()->rows.size() == (monte_carlo ? 9 : 3));
        const auto after = snapshotComponents(app.testComponents());
        for (size_t i = 0; i < after.size(); ++i)
            REQUIRE(after[i].state == baseline[i].state);
        REQUIRE(snapshotLinks(app.testGraphEngine()) == links);
        REQUIRE(app.projectRevision() == revision);
    }
    REQUIRE(app.addGraph("other"));
    REQUIRE(widget.startRun());
    REQUIRE_FALSE(app.switchGraph(1));
    app.newProject();
    REQUIRE_FALSE(widget.runActive());
    REQUIRE_FALSE(widget.result());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow resumable restore failure latches without publishing rows",
                 "[test_flow][widget][progress]") {
    for (bool monte_carlo : {false, true}) {
        for (bool cancel : {false, true}) {
            NodeGraphEngine graph;
            ViewManager view;
            ComponentRegistry components(graph, view);
            components.add<BaselineRejectingEngine_test_test_flow_widget>(700, graph, 1.0);
            auto &tracking = components.add<TrackingEngine_test_test_flow_widget>(701, graph, 5.0);
            const auto path = uniqueTempPath("resumable_restore_failure");
            ScopedRemove_test_test_flow_widget cleanup{path};
            writeText(path, singleValueFlowJson(700, 701, 2.0));
            TestFlowWidget widget(components, graph);
            REQUIRE(widget.loadFlow(path.string()));
            if (monte_carlo)
                REQUIRE(widget.setMonteCarlo(true, 2, 77, MonteCarloSampling::Random));
            REQUIRE(widget.startRun());
            if (cancel)
                widget.cancelRun();
            else
                widget.advanceRun();
            REQUIRE_FALSE(widget.runActive());
            REQUIRE(widget.restoreFailed());
            REQUIRE_FALSE(widget.result());
            REQUIRE(tracking.value() == Catch::Approx(5.0));
            REQUIRE_FALSE(widget.startRun());
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow reports constructor snapshot and restore failures",
                 "[test_flow][widget][progress]") {
    for (bool cancel : {false, true}) {
        NodeGraphEngine graph;
        ViewManager view;
        ComponentRegistry components(graph, view);
        components.add<BaselineRejectingEngine_test_test_flow_widget>(700, graph, 1.0);
        components.add<TrackingEngine_test_test_flow_widget>(701, graph, 5.0);
        const auto path = uniqueTempPath("constructor_restore");
        ScopedRemove_test_test_flow_widget cleanup{path};
        writeText(path, singleValueFlowJson(999, 701, 2.0));
        TestFlowWidget widget(components, graph);
        REQUIRE(widget.loadFlow(path.string()));
        REQUIRE(widget.startRun());
        if (cancel)
            widget.cancelRun();
        else
            widget.advanceRun();
        REQUIRE(widget.restoreFailed());
        REQUIRE_FALSE(widget.result());
    }
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    auto &tracking = components.add<TrackingEngine_test_test_flow_widget>(701, graph, 5.0);
    const auto path = uniqueTempPath("constructor_snapshot");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, singleValueFlowJson(701, 701, 2.0));
    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    tracking.fail_snapshot = true;
    REQUIRE_FALSE(widget.startRun());
    REQUIRE_FALSE(widget.runActive());
    REQUIRE(widget.statusMessage().find("snapshot") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow resumable validation failures restore and publish no result",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    auto &widget = app.testTestFlowWidget();
    const auto path = uniqueTempPath("resumable_invalid");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(987654, amplifier.id(), 3));
    REQUIRE(widget.loadFlow(path.string()));
    const auto baseline = snapshotComponents(app.testComponents());
    const auto links = snapshotLinks(app.testGraphEngine());
    const auto revision = app.projectRevision();
    for (bool monte_carlo : {false, true}) {
        if (monte_carlo)
            REQUIRE(widget.setMonteCarlo(true, 2, 77, MonteCarloSampling::Random));
        REQUIRE(widget.startRun());
        widget.advanceRun();
        REQUIRE_FALSE(widget.runActive());
        REQUIRE_FALSE(widget.result());
        REQUIRE_FALSE(widget.restoreFailed());
        REQUIRE_FALSE(widget.statusMessage().empty());
        const auto after = snapshotComponents(app.testComponents());
        for (size_t i = 0; i < after.size(); ++i)
            REQUIRE(after[i].state == baseline[i].state);
        REQUIRE(snapshotLinks(app.testGraphEngine()) == links);
        REQUIRE(app.projectRevision() == revision);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow stops without undoing an intervening circuit deletion",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    const int amplifier_node = amplifier.graphNodeId();
    const auto path = uniqueTempPath("resumable_changed");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 200));
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.startRun());
    widget.advanceRun();
    REQUIRE(widget.runActive());
    REQUIRE(app.testRemoveComponent(amplifier_node));
    widget.advanceRun();
    REQUIRE_FALSE(widget.runActive());
    REQUIRE_FALSE(widget.result());
    REQUIRE(app.componentCount() == 1);
    REQUIRE(widget.statusMessage().find("changed") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow yields between expensive PFB sweep rows",
                 "[test_flow][widget][progress]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    auto &generator = components.add<SignalGeneratorEngine>(800, graph);
    auto &adc = components.add<AdcEngine>(801, graph);
    auto &pfb = components.add<PFBChannelizerEngine>(802, graph);
    generator.addTone(10e6, -30.0);
    generator.setFs_Hz(400e6);
    adc.setFs_Hz(400e6);
    pfb.setChannelCount(2048);
    pfb.setTapsPerBranch(8);
    graph.addLink(generator.outputPinId(), adc.inputPinId());
    graph.addLink(adc.outputPinId(), pfb.inputPinId());
    const auto path = uniqueTempPath("resumable_expensive");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), pfb.id(), 200));
    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.startRun());
    const auto start = std::chrono::steady_clock::now();
    widget.advanceRun();
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    WARN("PFB M=2048 K=8 first slice: " << elapsed << " us, " << widget.completedRows()
                                        << " of 200 rows; " << widget.statusMessage());
    REQUIRE(widget.runActive());
    REQUIRE(widget.completedRows() > 0);
    REQUIRE(widget.completedRows() < 200);
    widget.cancelRun();
    REQUIRE_FALSE(widget.result());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: an unresolvable flow fails with zero rows and stays runnable",
                 "[test_flow][widget][failure]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    TestFlowWidget &widget = app.testTestFlowWidget();

    // A successful run first, so the failed one below can prove it replaced the
    // rows instead of leaving them on screen.
    const fs::path good_path = uniqueTempPath("good");
    writeText(good_path, sweepFlowJson(generator.id(), amplifier.id()));
    ScopedRemove_test_test_flow_widget good_cleanup{good_path};
    REQUIRE(widget.loadFlow(good_path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);

    const std::vector<ComponentState> components_before = snapshotComponents(app.testComponents());
    const std::vector<std::array<int, 3>> links_before = snapshotLinks(app.testGraphEngine());
    const std::uint64_t revision_before = app.projectRevision();

    // Well-formed JSON whose condition targets an engine id that does not exist
    // in this circuit: the failure can only come from resolution.
    const fs::path missing_path = uniqueTempPath("missing");
    writeText(missing_path, sweepFlowJson(987654, amplifier.id()));
    ScopedRemove_test_test_flow_widget missing_cleanup{missing_path};

    REQUIRE(widget.loadFlow(missing_path.string()));
    // Selecting a flow clears the previous run's rows before parsing.
    REQUIRE_FALSE(widget.result().has_value());

    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE_FALSE(widget.result()->ok);
    REQUIRE(widget.result()->error.code == FlowErrorCode::ComponentNotFound);
    REQUIRE(widget.result()->rows.empty());
    REQUIRE_FALSE(widget.restoreFailed());

    const std::vector<ComponentState> components_after = snapshotComponents(app.testComponents());
    REQUIRE(components_after.size() == components_before.size());
    for (size_t i = 0; i < components_before.size(); ++i)
        REQUIRE(components_after[i].state == components_before[i].state);
    REQUIRE(snapshotLinks(app.testGraphEngine()) == links_before);
    REQUIRE(app.projectRevision() == revision_before);

    // An ordinary failure must not poison the widget: the next valid run works.
    REQUIRE(widget.loadFlow(good_path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: malformed flow JSON is rejected and cannot run",
                 "[test_flow][widget][failure]") {
    RfSimulatorApp app;
    TestFlowWidget &widget = app.testTestFlowWidget();

    const fs::path path = uniqueTempPath("malformed");
    writeText(path, "{\n  \"version\": 1,\n  \"measure\": [\n");
    ScopedRemove_test_test_flow_widget cleanup{path};

    REQUIRE_FALSE(widget.loadFlow(path.string()));
    REQUIRE_FALSE(widget.loadState().ok);
    REQUIRE(widget.loadState().error.code == FlowErrorCode::InvalidJson);
    REQUIRE_FALSE(widget.loadState().error.message.empty());

    REQUIRE_FALSE(widget.run());
    REQUIRE_FALSE(widget.result().has_value());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a failed restoration latches and refuses later runs",
                 "[test_flow][widget][restore]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);

    constexpr double kRejectedBaseline = 1.0;
    constexpr int kRejectingId = 700;
    constexpr int kTrackingId = 701;
    auto &rejecting = components.add<BaselineRejectingEngine_test_test_flow_widget>(
        kRejectingId, graph, kRejectedBaseline);
    auto &tracking = components.add<TrackingEngine_test_test_flow_widget>(kTrackingId, graph, 5.0);

    const fs::path path = uniqueTempPath("restore");
    // The sweep value is accepted, so execution itself succeeds and the only
    // failure is the restoration of the rejecting component's baseline.
    writeText(path, singleValueFlowJson(kRejectingId, kTrackingId, 2.0));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE_FALSE(widget.run());

    REQUIRE(widget.restoreFailed());
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE(widget.statusMessage().find("Restore failed") == 0);
    // The rejecting engine was swept, so the failure is a restoration failure
    // rather than a refused run.
    REQUIRE(rejecting.deserializeCalls() >= 1);
    // One component's failure did not strand the components after it.
    REQUIRE(tracking.deserializeCalls() >= 1);
    REQUIRE(tracking.value() == Catch::Approx(5.0));

    // Later runs are refused, not attempted.
    const int rejecting_calls = rejecting.deserializeCalls();
    const int tracking_calls = tracking.deserializeCalls();
    REQUIRE_FALSE(widget.run());
    REQUIRE(rejecting.deserializeCalls() == rejecting_calls);
    REQUIRE(tracking.deserializeCalls() == tracking_calls);

    // Selecting another flow must not hide why the panel is blocked: the latch
    // outranks the new selection, so the restore-failure notice — and the
    // reload requirement — stay in the status.
    const fs::path second_path = uniqueTempPath("restore_second");
    writeText(second_path, singleValueFlowJson(kRejectingId, kTrackingId, 3.0));
    ScopedRemove_test_test_flow_widget second_cleanup{second_path};
    REQUIRE(widget.loadFlow(second_path.string()));
    REQUIRE(widget.selectedPath() == second_path.string());
    REQUIRE(widget.loadState().ok);
    REQUIRE(widget.restoreFailed());
    REQUIRE(widget.statusMessage().find("Restore failed") != std::string::npos);
    REQUIRE(widget.statusMessage().find("reload the circuit") != std::string::npos);

    // The fresh flow resolves against the live circuit; the latched failure —
    // not the flow — is what keeps Run disabled.
    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.loaded);
    REQUIRE(preview.issues.empty());
    REQUIRE_FALSE(preview.runnable);

    // A run is still refused by the latch alone, with no further deserialize.
    REQUIRE_FALSE(widget.run());
    REQUIRE(rejecting.deserializeCalls() == rejecting_calls);
    REQUIRE(tracking.deserializeCalls() == tracking_calls);

    // An invalid selection reports its own parse error *and* the latched
    // notice: the user must see both why the file failed and why the panel is
    // still blocked.
    const fs::path invalid_path = uniqueTempPath("restore_invalid");
    writeText(invalid_path, "{ this is not a flow");
    ScopedRemove_test_test_flow_widget invalid_cleanup{invalid_path};
    REQUIRE_FALSE(widget.loadFlow(invalid_path.string()));
    REQUIRE_FALSE(widget.loadState().ok);
    REQUIRE(widget.statusMessage().find(widget.loadState().error.message) != std::string::npos);
    REQUIRE(widget.statusMessage().find("reload the circuit") != std::string::npos);

    // Only the documented circuit-reload recovery clears the latch.
    widget.resetAfterCircuitReload();
    REQUIRE_FALSE(widget.restoreFailed());
    REQUIRE_FALSE(widget.result().has_value());
    // ... and with it the notice: no other path may clear either.
    REQUIRE(widget.statusMessage().empty());

    // The next selection loads under ordinary status semantics again.
    REQUIRE(widget.loadFlow(second_path.string()));
    REQUIRE(widget.statusMessage().empty());
}

// ===========================================================================
// Panel rendering / preview / export states
//
// These drive the model the panel renders (preview, row count, cell text) plus
// real headless ImGui frames for the button/callback contract. Everything here
// uses the seeded app circuit unless a case builds its own registry.
// ===========================================================================
namespace {

nlohmann::json measureJson(int component, int port, const std::string &metric) {
    return nlohmann::json{{"component", component}, {"port", port}, {"metric", metric}};
}

// A flow with no conditions at all: exactly one row, measured at `component`.
std::string noConditionFlowJson(int component, int port = 0) {
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "no conditions"},
        {"measure", nlohmann::json::array({measureJson(component, port, "power_dBm")})}};
    return flow.dump(2);
}

// Two conditions with 3 and 4 values: the expected row count is their product.
std::string twoConditionFlowJson(int generator_id, int amplifier_id) {
    nlohmann::json conditions = nlohmann::json::array();
    conditions.push_back(nlohmann::json{{"component", generator_id},
                                        {"path", "tones[0].power_dBm"},
                                        {"values", {-30.0, -20.0, -10.0}}});
    conditions.push_back(nlohmann::json{
        {"component", amplifier_id}, {"path", "gain_dB"}, {"values", {0.0, 5.0, 10.0, 15.0}}});
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "two conditions"},
        {"conditions", conditions},
        {"measure", nlohmann::json::array({measureJson(amplifier_id, 0, "power_dBm")})}};
    return flow.dump(2);
}

// A path whose parent directory does not exist, so ofstream cannot open it.
fs::path uniqueMissingDirectoryPath(const std::string &tag) {
    return fs::temp_directory_path() /
           ("rfsim_test_flow_widget_dir_" + tag + "_" + test_temp_paths::processTag()) /
           "results.json";
}

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// One headless frame of the panel. `open` is null so the window always renders.
// The window geometry is pinned so a rect read from one frame stays valid in the
// next: a fresh ImGui window auto-fits as its content grows, which would
// otherwise move the buttons between reading their rects and clicking them.
// `save_dialog` is optional: the panel's Save Flow button simply has nothing to
// invoke without one.
void drawFrame(TestFlowWidget &widget, const std::function<void()> &open_dialog,
               const std::function<void()> &export_dialog,
               const std::function<void()> &save_dialog = {}) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(760.0f, 620.0f), ImGuiCond_Always);
    widget.draw("Test Flow", nullptr, open_dialog, export_dialog, save_dialog);
    ImGui::Render();
}

// A real click on a button: press on one frame, release on the next, with the
// pointer parked at the centre of the rect draw() recorded. ImGui has no
// public label-based item lookup without the Test Engine, which this target
// deliberately does not link. The pointer is parked on the canvas corner and a
// frame is rendered first, so two clicks in a row are never merged into one
// double-click by ImGui's click-count heuristic.
void clickButton(TestFlowWidget &widget, const float rect[4],
                 const std::function<void()> &open_dialog,
                 const std::function<void()> &export_dialog,
                 const std::function<void()> &save_dialog = {}) {
    const ImVec2 centre((rect[0] + rect[2]) * 0.5f, (rect[1] + rect[3]) * 0.5f);
    ImGui::GetIO().AddMousePosEvent(2.0f, 2.0f);
    drawFrame(widget, open_dialog, export_dialog, save_dialog);

    ImGui::GetIO().AddMousePosEvent(centre.x, centre.y);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawFrame(widget, open_dialog, export_dialog, save_dialog);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawFrame(widget, open_dialog, export_dialog, save_dialog);
}

// Lets the window settle (its auto-fit size is only known after one frame) and
// then returns the button rects the next frame will use.
TestFlowWidget::ButtonRects warmUpAndReadRects(TestFlowWidget &widget,
                                               const std::function<void()> &open_dialog,
                                               const std::function<void()> &export_dialog,
                                               const std::function<void()> &save_dialog = {}) {
    drawFrame(widget, open_dialog, export_dialog, save_dialog);
    drawFrame(widget, open_dialog, export_dialog, save_dialog);
    return widget.lastButtonRects();
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow panel cancel button discards an active run",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    const auto path = uniqueTempPath("cancel_button");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 200));
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    const auto noop = [] {};
    auto rects = warmUpAndReadRects(widget, noop, noop);
    clickButton(widget, rects.run, noop, noop);
    REQUIRE(widget.runActive());
    widget.advanceRun();
    REQUIRE(widget.completedRows() > 0);
    rects = warmUpAndReadRects(widget, noop, noop);
    REQUIRE(rects.cancel_run[2] > rects.cancel_run[0]);
    clickButton(widget, rects.cancel_run, noop, noop);
    REQUIRE_FALSE(widget.runActive());
    REQUIRE_FALSE(widget.result());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the preview resolves flow ids to live components and ports",
                 "[test_flow][widget][panel]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    const fs::path path = uniqueTempPath("preview");
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));

    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.loaded);
    REQUIRE(preview.name == "widget sweep");
    REQUIRE(preview.runnable);
    REQUIRE(preview.issues.empty());
    REQUIRE(preview.expected_rows == 3);

    REQUIRE(preview.conditions.size() == 1);
    const TestFlowWidget::ConditionEntry &condition = preview.conditions[0];
    REQUIRE(condition.component == generator.id());
    REQUIRE(condition.path == "tones[0].power_dBm");
    REQUIRE(condition.resolved);
    REQUIRE_FALSE(condition.component_label.empty());
    REQUIRE(condition.value_count == 3);
    REQUIRE(condition.values.size() == 3);
    REQUIRE(condition.values[0] == Catch::Approx(-30.0));
    REQUIRE(condition.values[2] == Catch::Approx(-10.0));

    REQUIRE(preview.measurements.size() == 1);
    const TestFlowWidget::MeasurementEntry &measurement = preview.measurements[0];
    REQUIRE(measurement.component == amplifier.id());
    REQUIRE(measurement.port == 0);
    REQUIRE(measurement.component_resolved);
    REQUIRE(measurement.port_resolved);
    REQUIRE(measurement.output_ports == amplifier.node().outputs.size());
    REQUIRE(measurement.metric == "power_dBm");
    REQUIRE_FALSE(measurement.component_label.empty());

    // The table is one row per FlowRow, and the preview is what predicts it.
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->rows.size() == preview.expected_rows);
    REQUIRE(widget.result()->rows[0].conditions[0].component == generator.id());
    REQUIRE(widget.result()->rows[0].metrics[0].component == amplifier.id());

    // A flow with no conditions has exactly one row, not zero.
    const fs::path single_path = uniqueTempPath("no_condition");
    writeText(single_path, noConditionFlowJson(amplifier.id()));
    ScopedRemove_test_test_flow_widget single_cleanup{single_path};
    REQUIRE(widget.loadFlow(single_path.string()));
    REQUIRE(widget.preview().conditions.empty());
    REQUIRE(widget.preview().expected_rows == 1);
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 1);

    // Two conditions multiply: the table gets 3 x 4 = 12 rows, and the preview
    // predicts exactly that before the run.
    const fs::path two_path = uniqueTempPath("two_conditions");
    writeText(two_path, twoConditionFlowJson(generator.id(), amplifier.id()));
    ScopedRemove_test_test_flow_widget two_cleanup{two_path};
    REQUIRE(widget.loadFlow(two_path.string()));
    const TestFlowWidget::FlowPreview two = widget.preview();
    REQUIRE(two.conditions.size() == 2);
    REQUIRE(two.conditions[0].value_count == 3);
    REQUIRE(two.conditions[1].value_count == 4);
    REQUIRE(two.conditions[1].path == "gain_dB");
    REQUIRE(two.expected_rows == 12);
    REQUIRE(two.runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 12);
    REQUIRE(widget.result()->rows.size() == two.expected_rows);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the preview reports unresolvable ids and ports as not runnable",
                 "[test_flow][widget][panel][failure]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    TestFlowWidget &widget = app.testTestFlowWidget();

    // (1) A component id that exists nowhere in the circuit.
    const fs::path unknown_path = uniqueTempPath("preview_unknown");
    writeText(unknown_path, sweepFlowJson(987654, amplifier.id()));
    ScopedRemove_test_test_flow_widget unknown_cleanup{unknown_path};
    REQUIRE(widget.loadFlow(unknown_path.string()));
    const TestFlowWidget::FlowPreview unknown = widget.preview();
    REQUIRE(unknown.loaded);
    REQUIRE_FALSE(unknown.runnable);
    REQUIRE_FALSE(unknown.conditions[0].resolved);
    REQUIRE(unknown.conditions[0].component_label.empty());
    REQUIRE_FALSE(unknown.issues.empty());
    REQUIRE(unknown.issues[0].find("987654") != std::string::npos);

    // (2) The graph-node id is NOT the flow id. A flow written against a node id
    //     must stay unresolved, which is exactly what ComponentRegistry::find()
    //     (graph-node keyed) would get wrong.
    REQUIRE(generator.graphNodeId() != generator.id());
    const fs::path node_path = uniqueTempPath("preview_node_id");
    writeText(node_path, sweepFlowJson(generator.graphNodeId(), amplifier.id()));
    ScopedRemove_test_test_flow_widget node_cleanup{node_path};
    REQUIRE(widget.loadFlow(node_path.string()));
    REQUIRE_FALSE(widget.preview().runnable);
    REQUIRE_FALSE(widget.preview().conditions[0].resolved);

    // (3) An output port the component does not have.
    const fs::path port_path = uniqueTempPath("preview_port");
    writeText(port_path, sweepFlowJson(generator.id(), amplifier.id()));
    ScopedRemove_test_test_flow_widget port_cleanup{port_path};
    REQUIRE(widget.loadFlow(port_path.string()));
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.preview().measurements[0].port_resolved);

    const fs::path bad_port_path = uniqueTempPath("preview_bad_port");
    {
        const nlohmann::json flow = {
            {"version", 1},
            {"name", "bad port"},
            {"conditions", nlohmann::json::array({nlohmann::json{{"component", generator.id()},
                                                                 {"path", "tones[0].power_dBm"},
                                                                 {"values", {-30.0}}}})},
            {"measure", nlohmann::json::array({measureJson(amplifier.id(), 7, "power_dBm")})}};
        writeText(bad_port_path, flow.dump(2));
    }
    ScopedRemove_test_test_flow_widget bad_port_cleanup{bad_port_path};
    REQUIRE(widget.loadFlow(bad_port_path.string()));
    const TestFlowWidget::FlowPreview bad_port = widget.preview();
    REQUIRE_FALSE(bad_port.runnable);
    REQUIRE(bad_port.measurements[0].component_resolved);
    REQUIRE_FALSE(bad_port.measurements[0].port_resolved);
    REQUIRE(bad_port.measurements[0].output_ports == amplifier.node().outputs.size());
    REQUIRE_FALSE(bad_port.issues.empty());
    // The unrun flow never produced rows, and an unresolved panel must not run.
    REQUIRE(widget.result().has_value() == false);
}

// ---------------------------------------------------------------------------
TEST_CASE("TestFlowWidget: the expected row count is a saturating product",
          "[test_flow][widget][panel]") {
    REQUIRE(TestFlowWidget::saturatingMultiply(0, 5) == 0);
    REQUIRE(TestFlowWidget::saturatingMultiply(3, 4) == 12);
    REQUIRE(TestFlowWidget::saturatingMultiply(1, 7) == 7);
    REQUIRE(TestFlowWidget::saturatingMultiply(std::numeric_limits<size_t>::max(), 2) ==
            std::numeric_limits<size_t>::max());
    REQUIRE(TestFlowWidget::saturatingMultiply(std::numeric_limits<size_t>::max() / 2, 3) ==
            std::numeric_limits<size_t>::max());
    REQUIRE(TestFlowWidget::saturatingMultiply(std::numeric_limits<size_t>::max() / 2, 2) ==
            std::numeric_limits<size_t>::max() - 1);

    FlowSpec none;
    REQUIRE(TestFlowWidget::expectedRowCount(none) == 1);

    FlowSpec two;
    two.conditions = {Condition{1, "a", {-1.0, 0.0, 1.0}}, Condition{2, "b", {0.0, 1.0, 2.0, 3.0}}};
    REQUIRE(TestFlowWidget::expectedRowCount(two) == 12);

    FlowSpec one;
    one.conditions = {Condition{1, "a", {-1.0}}};
    REQUIRE(TestFlowWidget::expectedRowCount(one) == 1);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: invalid and non-finite measurements render as N/A and stay null",
                 "[test_flow][widget][panel]") {
    MetricSample sample;
    sample.name = "power_dBm";
    sample.component = 1;
    sample.port = 0;
    sample.unit = "dBm";

    // An unusable reading renders as N/A whatever the value field holds.
    sample.valid = false;
    REQUIRE(TestFlowWidget::formatMetricValue(sample) == "N/A");

    sample.valid = true;
    sample.value = std::numeric_limits<double>::quiet_NaN();
    REQUIRE(TestFlowWidget::formatMetricValue(sample) == "N/A");
    sample.value = std::numeric_limits<double>::infinity();
    REQUIRE(TestFlowWidget::formatMetricValue(sample) == "N/A");
    sample.value = -std::numeric_limits<double>::infinity();
    REQUIRE(TestFlowWidget::formatMetricValue(sample) == "N/A");

    sample.value = 12.5;
    const std::string rendered = TestFlowWidget::formatMetricValue(sample);
    REQUIRE(rendered.find("12.5") != std::string::npos);
    REQUIRE(rendered.find("dBm") != std::string::npos);

    // A real measurement with no data behind it: a circuit whose probe has no
    // spectrum at all, so the reading is invalid and the exported JSON encodes
    // its value as null (never NaN). These engines are local to the test, so the
    // expected validity cannot drift with a DSP engine's default output.
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSweptId = 810;
    constexpr int kProbeId = 811;
    auto &swept = components.add<TrackingEngine_test_test_flow_widget>(kSweptId, graph, 1.0);
    auto &probe = components.add<TrackingEngine_test_test_flow_widget>(kProbeId, graph, 2.0);
    graph.addLink(swept.outputPinId(), probe.inputPinId());

    const fs::path path = uniqueTempPath("invalid_metric");
    writeText(path, singleValueFlowJson(kSweptId, kProbeId, 2.0));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);

    const FlowRow &row = widget.result()->rows[0];
    REQUIRE(row.metrics.size() == 1);
    REQUIRE_FALSE(row.metrics[0].valid);
    REQUIRE(TestFlowWidget::formatMetricValue(row.metrics[0]) == "N/A");

    const nlohmann::json json = widget.result()->toJson();
    const std::string key = std::to_string(kProbeId) + ":0:power_dBm";
    REQUIRE(json["rows"][0]["metrics"].contains(key));
    REQUIRE(json["rows"][0]["metrics"][key]["value"].is_null());
    REQUIRE(json["rows"][0]["metrics"][key]["valid"] == false);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: export writes pretty JSON with a trailing newline",
                 "[test_flow][widget][panel][export]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    const fs::path path = uniqueTempPath("export_flow");
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    ScopedRemove_test_test_flow_widget flow_cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();

    // Not run yet: nothing to export, and no file may be created.
    const fs::path early_path = uniqueTempPath("export_early");
    ScopedRemove_test_test_flow_widget early_cleanup{early_path};
    REQUIRE_FALSE(widget.exportResult(early_path.string()));
    REQUIRE_FALSE(fs::exists(early_path));

    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());

    const std::vector<ComponentState> components_before = snapshotComponents(app.testComponents());
    const std::vector<std::array<int, 3>> links_before = snapshotLinks(app.testGraphEngine());
    const std::uint64_t revision_before = app.projectRevision();

    const fs::path export_path = uniqueTempPath("export_results");
    ScopedRemove_test_test_flow_widget export_cleanup{export_path};
    REQUIRE(widget.exportResult(export_path.string()));
    REQUIRE(fs::exists(export_path));
    REQUIRE(readText(export_path) == widget.result()->toJson().dump(2) + "\n");

    // Exactly the pretty form the JSON encoder produces, still parseable.
    const nlohmann::json reloaded = nlohmann::json::parse(readText(export_path));
    REQUIRE(reloaded == widget.result()->toJson());
    REQUIRE(reloaded["rows"].size() == widget.result()->rows.size());

    // Exporting is a read of the in-memory result, never a project mutation.
    const std::vector<ComponentState> components_after = snapshotComponents(app.testComponents());
    REQUIRE(components_after.size() == components_before.size());
    for (size_t i = 0; i < components_before.size(); ++i)
        REQUIRE(components_after[i].state == components_before[i].state);
    REQUIRE(snapshotLinks(app.testGraphEngine()) == links_before);
    REQUIRE(app.projectRevision() == revision_before);
    REQUIRE(widget.result().has_value());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a failed export keeps the result and reports the failure",
                 "[test_flow][widget][panel][export][failure]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    const fs::path path = uniqueTempPath("export_failure_flow");
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);

    const fs::path bad_path = uniqueMissingDirectoryPath("export");
    REQUIRE_FALSE(widget.exportResult(bad_path.string()));
    // The in-memory result survives a failed write, so the user can retry.
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);
    REQUIRE(widget.result()->rows.size() == 3);
    REQUIRE(widget.statusMessage().find("Export failed") == 0);

    // The retry against a writable path still succeeds.
    const fs::path good_path = uniqueTempPath("export_retry");
    ScopedRemove_test_test_flow_widget retry_cleanup{good_path};
    REQUIRE(widget.exportResult(good_path.string()));
    REQUIRE(readText(good_path) == widget.result()->toJson().dump(2) + "\n");
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a circuit reload revalidates the selection it retains",
                 "[test_flow][widget][panel][restore]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    const fs::path path = uniqueTempPath("reload");
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);

    const std::string retained = widget.selectedPath();

    // newProject() replaces every engine, so the app resets the panel: the latch
    // and the stale result go, the selection stays.
    app.newProject();
    REQUIRE(widget.selectedPath() == retained);
    REQUIRE_FALSE(widget.restoreFailed());
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE(widget.statusMessage().empty());

    // The retained selection is revalidated against the new circuit before it is
    // allowed to run again: the swept component is gone.
    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.loaded);
    REQUIRE_FALSE(preview.runnable);
    REQUIRE_FALSE(preview.conditions[0].resolved);
    REQUIRE_FALSE(preview.issues.empty());

    // Running anyway cannot touch the destroyed circuit — it just reports it.
    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE_FALSE(widget.result()->ok);
    REQUIRE(widget.result()->error.code == FlowErrorCode::ComponentNotFound);
    REQUIRE(widget.result()->rows.empty());

    // A successful project load is the other reset point. The replacement
    // circuit needs its own components and a flow that addresses them — the
    // original engine ids are gone for good.
    const fs::path second_flow = uniqueTempPath("reload_second_flow");
    const fs::path project_path = uniqueTempPath("reload_project");
    ScopedRemove_test_test_flow_widget second_flow_cleanup{second_flow};
    ScopedRemove_test_test_flow_widget project_cleanup{project_path};

    auto &second_generator =
        static_cast<SignalGeneratorEngine &>(*app.testCreateComponent("generator", 900));
    second_generator.addTone(100e6, -20.0);
    auto &second_amplifier =
        static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", 901));
    REQUIRE(app.testConnectLink(second_generator.outputPinId(), second_amplifier.inputPinId())
                .has_value());
    writeText(second_flow, sweepFlowJson(900, 901, 3));

    REQUIRE(widget.loadFlow(second_flow.string()));
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);
    app.saveProject(project_path.string());

    app.loadProject(project_path.string());
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE_FALSE(widget.restoreFailed());
    // The retained selection is revalidated against the reloaded circuit rather
    // than assumed valid — and this is what "revalidated" means in practice:
    // a flow's `component` is an IComponentEngine::id(), and a load re-creates
    // components in saved order from the counter's base of 100
    // (ProjectSerializer::reset()), so these hand-assigned 900/901 come back as
    // 100/101 and the flow above no longer resolves. Ids are positional: a save
    // followed by a load reproduces ids that were assigned in save order, while
    // any deletion or reorder shifts every later one — which is why a stale flow
    // reference can silently address a different component instead of failing
    // (see test_flow/AGENTS.md's addressing contract).
    REQUIRE(widget.preview().loaded);
    REQUIRE_FALSE(widget.preview().runnable);
    REQUIRE(app.testComponents().size() == 2);
    REQUIRE(app.testComponents().byType<SignalGeneratorEngine>().front()->id() == 100);
    REQUIRE(app.testComponents().byType<AmplifierEngine>().front()->id() == 101);

    // A failed load that leaves the circuit intact is not a reset: only a load
    // that replaced the circuit (a successful one, or a failure that reset it)
    // clears the panel's latch and result.
    SignalGeneratorEngine &restored_generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &restored_amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    writeText(second_flow, sweepFlowJson(restored_generator.id(), restored_amplifier.id(), 3));
    REQUIRE(widget.loadFlow(second_flow.string()));
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    const fs::path missing_project = uniqueTempPath("reload_missing_project");
    app.loadProject(missing_project.string());
    REQUIRE(widget.result().has_value());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a failed load only clears the latch when it resets the circuit",
                 "[test_flow][widget][panel][restore]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    TestFlowWidget &widget = app.testTestFlowWidget();
    const fs::path flow_path = uniqueTempPath("failed_load_flow");
    const fs::path project_path = uniqueTempPath("failed_load_project");
    ScopedRemove_test_test_flow_widget flow_cleanup{flow_path};
    ScopedRemove_test_test_flow_widget project_cleanup{project_path};
    writeText(flow_path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    REQUIRE(widget.loadFlow(flow_path.string()));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 3);
    const std::string retained = widget.selectedPath();

    // A save gives the app a current project path, which makes the two
    // failed-load branches observable: the one that leaves the circuit intact
    // must keep it (issue #113's contract is the other half of this switch).
    app.saveProject(project_path.string());
    REQUIRE(app.m_current_project_path == project_path.string());

    // A field-level shape failure is rejected before the live circuit is touched
    // (`lastLoadReset() == false`). Nothing was replaced, so the stale result,
    // the selection, and the save target all survive.
    const fs::path pre_reset_path = uniqueTempPath("failed_load_pre_reset");
    ScopedRemove_test_test_flow_widget pre_reset_cleanup{pre_reset_path};
    writeText(pre_reset_path, R"({"window_state": {"log": 5}})");
    const size_t live_components = app.testComponents().size();

    app.loadProject(pre_reset_path.string());
    REQUIRE(app.m_current_project_path == project_path.string());
    REQUIRE(app.testComponents().size() == live_components);
    REQUIRE_FALSE(widget.restoreFailed());
    REQUIRE(widget.selectedPath() == retained);
    REQUIRE(widget.result().has_value());

    // Latch a restoration failure on the live app: a component that rejects its
    // own baseline makes execution succeed and only restoration fail.
    constexpr double kRejectedBaseline = 1.0;
    constexpr int kRejectingId = 950;
    constexpr int kMeasuredId = 951;
    auto &rejecting =
        static_cast<BaselineRejectingEngine_test_test_flow_widget &>(*app.testCreateComponent(
            [kRejectedBaseline](ComponentRegistry &components, NodeGraphEngine &graph, int id) {
                return static_cast<IComponentEngine *>(
                    &components.add<BaselineRejectingEngine_test_test_flow_widget>(
                        id, graph, kRejectedBaseline));
            },
            kRejectingId));
    AmplifierEngine &measured =
        static_cast<AmplifierEngine &>(*app.testCreateComponent("amplifier", kMeasuredId));
    REQUIRE(app.testConnectLink(rejecting.outputPinId(), measured.inputPinId()).has_value());

    const fs::path rejecting_flow = uniqueTempPath("failed_load_rejecting_flow");
    ScopedRemove_test_test_flow_widget rejecting_cleanup{rejecting_flow};
    writeText(rejecting_flow, singleValueFlowJson(kRejectingId, kMeasuredId, 2.0));
    REQUIRE(widget.loadFlow(rejecting_flow.string()));
    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.restoreFailed());
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE(widget.statusMessage().find("Restore failed") == 0);
    const std::string latched_selection = widget.selectedPath();

    // The same non-resetting failure must not clear the latch or its notice.
    app.loadProject(pre_reset_path.string());
    REQUIRE(app.m_current_project_path == project_path.string());
    REQUIRE(widget.restoreFailed());
    REQUIRE(widget.statusMessage().find("Restore failed") == 0);
    REQUIRE(widget.selectedPath() == latched_selection);

    // A wrong top-level shape destroys the live project and leaves an empty one
    // (`lastLoadReset() == true`). That *is* a circuit reload, so the latch and
    // its notice go with the circuit they describe.
    const fs::path reset_path = uniqueTempPath("failed_load_reset");
    ScopedRemove_test_test_flow_widget reset_cleanup{reset_path};
    writeText(reset_path, R"({"components": 5})");

    app.loadProject(reset_path.string());
    REQUIRE(app.m_current_project_path.empty());
    REQUIRE(app.testComponents().size() == 0);
    REQUIRE_FALSE(widget.restoreFailed());
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE(widget.statusMessage().empty());

    // The selection survives the reload and is revalidated against the emptied
    // circuit, so the panel stays disabled without discarding the user's choice.
    REQUIRE(widget.selectedPath() == latched_selection);
    REQUIRE(widget.preview().loaded);
    REQUIRE_FALSE(widget.preview().runnable);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: draw only invokes a callback for its clicked button",
                 "[test_flow][widget][panel][draw]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    TestFlowWidget &widget = app.testTestFlowWidget();

    int open_calls = 0;
    int export_calls = 0;
    const auto open_dialog = [&open_calls]() { ++open_calls; };
    const auto export_dialog = [&export_calls]() { ++export_calls; };

    // Merely drawing the panel opens no dialog: a canceled native dialog is
    // therefore a no-op, and nothing about the selection changes.
    const TestFlowWidget::ButtonRects rects =
        warmUpAndReadRects(widget, open_dialog, export_dialog);
    REQUIRE(open_calls == 0);
    REQUIRE(export_calls == 0);
    REQUIRE(widget.selectedPath().empty());

    // Export is disabled until a successful run, so clicking it does nothing.
    clickButton(widget, rects.export_button, open_dialog, export_dialog);
    REQUIRE(export_calls == 0);

    // Open always works and invokes only its own callback.
    clickButton(widget, rects.open, open_dialog, export_dialog);
    REQUIRE(open_calls == 1);
    REQUIRE(export_calls == 0);

    // An unresolved flow disables Run, so a click cannot even reach the runner
    // (an enabled click would have produced the ComponentNotFound result).
    const fs::path unknown_path = uniqueTempPath("draw_unknown");
    writeText(unknown_path, sweepFlowJson(987654, amplifier.id()));
    ScopedRemove_test_test_flow_widget unknown_cleanup{unknown_path};
    REQUIRE(widget.loadFlow(unknown_path.string()));
    REQUIRE_FALSE(widget.preview().runnable);
    const TestFlowWidget::ButtonRects unresolved_rects =
        warmUpAndReadRects(widget, open_dialog, export_dialog);
    clickButton(widget, unresolved_rects.run, open_dialog, export_dialog);
    REQUIRE_FALSE(widget.result().has_value());

    // With a successful run the Export button is enabled and invokes the export
    // callback; Run itself stays wired to the model.
    const fs::path good_path = uniqueTempPath("draw_good");
    writeText(good_path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    ScopedRemove_test_test_flow_widget good_cleanup{good_path};
    REQUIRE(widget.loadFlow(good_path.string()));
    const TestFlowWidget::ButtonRects runnable_rects =
        warmUpAndReadRects(widget, open_dialog, export_dialog);
    clickButton(widget, runnable_rects.run, open_dialog, export_dialog);
    while (widget.runActive())
        widget.advanceRun();
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);

    const TestFlowWidget::ButtonRects result_rects =
        warmUpAndReadRects(widget, open_dialog, export_dialog);
    clickButton(widget, result_rects.export_button, open_dialog, export_dialog);
    REQUIRE(export_calls == 1);
    REQUIRE(open_calls == 1);
}

// ===========================================================================
// Pre-flight validation (ValidateFlow) and the panel's run budget
// ===========================================================================

// Mean microseconds one frame of the panel costs over `frames` frames.
long long frameCost(TestFlowWidget &widget, int frames) {
    const auto noop = []() {};
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        ImGui::NewFrame();
        widget.draw("Test Flow", nullptr, noop, noop);
        ImGui::Render();
    }
    const auto stop = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::microseconds>(stop - start).count() / frames;
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the pre-flight rejects a condition path the circuit cannot apply",
                 "[test_flow][widget][panel][failure]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    // `path` addresses the engine's serialize() keys, never an inspector label:
    // a mistyped key is the likeliest hand-authoring mistake, and the panel must
    // catch it before Run is enabled rather than after the click.
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "bad path"},
        {"conditions",
         nlohmann::json::array({nlohmann::json{
             {"component", generator.id()}, {"path", "no_such_key"}, {"values", {-30.0}}}})},
        {"measure", nlohmann::json::array({measureJson(amplifier.id(), 0, "power_dBm")})}};
    const fs::path path = uniqueTempPath("preflight_bad_path");
    writeText(path, flow.dump(2));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));

    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.loaded);
    REQUIRE(preview.conditions[0].resolved); // the component resolves ...
    REQUIRE_FALSE(preview.runnable);         // ... its path does not
    REQUIRE(preview.issues.size() == 1);
    REQUIRE(preview.issues[0].find("no_such_key") != std::string::npos);

    // Run is refused by the harness's own verdict, and — because the pre-flight
    // is a read — the circuit is untouched by the refusal.
    const std::vector<ComponentState> components_before = snapshotComponents(app.testComponents());
    const std::vector<std::array<int, 3>> links_before = snapshotLinks(app.testGraphEngine());
    const std::uint64_t revision_before = app.projectRevision();

    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE_FALSE(widget.result()->ok);
    REQUIRE(widget.result()->error.code == FlowErrorCode::PathNotApplicable);
    REQUIRE(widget.result()->rows.empty());
    REQUIRE_FALSE(widget.restoreFailed());

    const std::vector<ComponentState> components_after = snapshotComponents(app.testComponents());
    REQUIRE(components_after.size() == components_before.size());
    for (size_t i = 0; i < components_before.size(); ++i)
        REQUIRE(components_after[i].state == components_before[i].state);
    REQUIRE(snapshotLinks(app.testGraphEngine()) == links_before);
    REQUIRE(app.projectRevision() == revision_before);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the pre-flight checks every value of a condition",
                 "[test_flow][widget][panel][failure]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kAdcId = 820;
    constexpr int kProbeId = 821;
    components.add<AdcEngine>(kAdcId, graph);
    components.add<TrackingEngine_test_test_flow_widget>(kProbeId, graph, 1.0);

    // The ADC's `decimation` slot is an integer, and the fractional value sits
    // between two acceptable ones: only a pre-flight that scans the whole list
    // catches this before the click.
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "fractional middle"},
        {"conditions", nlohmann::json::array({nlohmann::json{
                           {"component", kAdcId}, {"path", "bits"}, {"values", {1.0, 2.5, 2.0}}}})},
        {"measure", nlohmann::json::array({measureJson(kProbeId, 0, "power_dBm")})}};
    const fs::path path = uniqueTempPath("preflight_middle");
    writeText(path, flow.dump(2));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.conditions[0].resolved);
    REQUIRE(preview.conditions[0].value_count == 3);
    REQUIRE_FALSE(preview.runnable);
    REQUIRE(preview.issues.size() == 1);
    REQUIRE(preview.issues[0].find("bits") != std::string::npos);
    REQUIRE(preview.issues[0].find("not integral") != std::string::npos);

    // Nothing was swept to find that out: the pre-flight only reads.
    REQUIRE(widget.result().has_value() == false);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a sweep above the row limit is refused before it runs",
                 "[test_flow][widget][panel][failure]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kFirstId = 830;
    constexpr int kSecondId = 831;
    auto &first = components.add<TrackingEngine_test_test_flow_widget>(kFirstId, graph, 1.0);
    auto &second = components.add<TrackingEngine_test_test_flow_widget>(kSecondId, graph, 2.0);
    graph.addLink(first.outputPinId(), second.inputPinId());

    // 150 x 150 = 22500 rows, above the panel's budget: the cartesian product
    // runs on the UI thread, so this must be refused rather than attempted.
    nlohmann::json values = nlohmann::json::array();
    for (int i = 0; i < 150; ++i)
        values.push_back(1.0 + 0.001 * i);
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "oversized"},
        {"conditions",
         nlohmann::json::array(
             {nlohmann::json{{"component", kFirstId}, {"path", "value"}, {"values", values}},
              nlohmann::json{{"component", kSecondId}, {"path", "value"}, {"values", values}}})},
        {"measure", nlohmann::json::array({measureJson(kSecondId, 0, "power_dBm")})}};
    const fs::path path = uniqueTempPath("preflight_oversized");
    writeText(path, flow.dump(2));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));

    const TestFlowWidget::FlowPreview preview = widget.preview();
    REQUIRE(preview.loaded);
    REQUIRE(preview.expected_rows == 150 * 150);
    REQUIRE_FALSE(preview.runnable);
    REQUIRE(preview.issues.size() == 1);
    REQUIRE(preview.issues[0].find(std::to_string(TestFlowWidget::kMaxRunRows)) !=
            std::string::npos);

    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.statusMessage().find("row limit") != std::string::npos);
    REQUIRE_FALSE(widget.result().has_value());
    // Refused before the first row: no engine was swept, so nothing had to be
    // restored either.
    REQUIRE(first.deserializeCalls() == 0);
    REQUIRE(second.deserializeCalls() == 0);
    REQUIRE(first.value() == Catch::Approx(1.0));
    REQUIRE(second.value() == Catch::Approx(2.0));

    // At the limit the same flow shape runs: the refusal is the budget, not a
    // mistake in the flow.
    nlohmann::json small = nlohmann::json::array();
    for (int i = 0; i < 100; ++i)
        small.push_back(1.0 + 0.001 * i);
    const nlohmann::json ok_flow = {
        {"version", 1},
        {"name", "at the limit"},
        {"conditions",
         nlohmann::json::array(
             {nlohmann::json{{"component", kFirstId}, {"path", "value"}, {"values", small}},
              nlohmann::json{{"component", kSecondId}, {"path", "value"}, {"values", small}}})},
        {"measure", nlohmann::json::array({measureJson(kSecondId, 0, "power_dBm")})}};
    const fs::path ok_path = uniqueTempPath("preflight_at_limit");
    writeText(ok_path, ok_flow.dump(2));
    ScopedRemove_test_test_flow_widget ok_cleanup{ok_path};
    REQUIRE(widget.loadFlow(ok_path.string()));
    REQUIRE(widget.preview().expected_rows == 100 * 100);
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 10000);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the exhaustive pre-flight stays cheap enough to run per frame",
                 "[test_flow][widget][panel][draw]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kFirstId = 850;
    constexpr int kSecondId = 851;
    components.add<TrackingEngine_test_test_flow_widget>(kFirstId, graph, 1.0);
    components.add<TrackingEngine_test_test_flow_widget>(kSecondId, graph, 2.0);

    // The largest sweep the run budget allows: one condition, 10000 values. The
    // pre-flight checks every one of them on every frame it is drawn, which is
    // only affordable because the path is resolved once per condition.
    nlohmann::json values = nlohmann::json::array();
    for (int i = 0; i < 10000; ++i)
        values.push_back(1.0 + 0.0001 * i);
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "10000 values"},
        {"conditions", nlohmann::json::array({nlohmann::json{
                           {"component", kFirstId}, {"path", "value"}, {"values", values}}})},
        {"measure", nlohmann::json::array({measureJson(kSecondId, 0, "power_dBm")})}};
    const fs::path path = uniqueTempPath("preflight_cost");
    writeText(path, flow.dump(2));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    const long long idle_us = frameCost(widget, 10);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.preview().runnable);
    const long long validating_us = frameCost(widget, 10);
    WARN("frame cost with a 10000-value flow loaded: " << idle_us / 1000.0 << " ms -> "
                                                       << validating_us / 1000.0 << " ms");
    // The delta is the whole pre-flight: measured 0.10 ms for 10000 values, so
    // this allows a 20x regression. That is deliberately below the ~5-10 ms a
    // per-value path re-parse would cost (the reason a sampled pre-flight was
    // once considered) and far below the ~147 ms of a serialize-and-patch per
    // value, so the discarded design cannot come back unnoticed.
    REQUIRE(validating_us - idle_us < 2000);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the results table stays bounded as the result grows",
                 "[test_flow][widget][panel][draw]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kFirstId = 840;
    constexpr int kSecondId = 841;
    auto &first = components.add<TrackingEngine_test_test_flow_widget>(kFirstId, graph, 1.0);
    auto &second = components.add<TrackingEngine_test_test_flow_widget>(kSecondId, graph, 2.0);
    graph.addLink(first.outputPinId(), second.inputPinId());

    // 100 x 100 = 10000 rows, the panel's whole budget. Cheap engines keep the
    // run itself fast; the cost under test is the *drawing* of the result.
    const auto values = [] {
        nlohmann::json out = nlohmann::json::array();
        for (int i = 0; i < 100; ++i)
            out.push_back(1.0 + 0.001 * i);
        return out;
    };
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "10000 rows"},
        {"conditions",
         nlohmann::json::array(
             {nlohmann::json{{"component", kFirstId}, {"path", "value"}, {"values", values()}},
              nlohmann::json{{"component", kSecondId}, {"path", "value"}, {"values", values()}}})},
        {"measure", nlohmann::json::array({measureJson(kSecondId, 0, "power_dBm")})}};
    const fs::path path = uniqueTempPath("table_bound");
    writeText(path, flow.dump(2));
    ScopedRemove_test_test_flow_widget cleanup{path};

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    const long long without_result_us = frameCost(widget, 20);

    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 10000);
    const long long with_result_us = frameCost(widget, 20);
    WARN("frame cost: no result=" << without_result_us / 1000.0
                                  << " ms, 10000-row result=" << with_result_us / 1000.0 << " ms");
    // The table is height-bounded (kResultTableRows) and clipped, so the rows on
    // screen are all that is submitted. What this measures is the bound: with no
    // outer size every row is inside the visible area, ImGui clips nothing, and
    // 10000 rows measured 34 ms per frame here against 0.27 ms bounded (the
    // clipper then trims the off-screen formatting work). The slack absorbs a
    // loaded machine while still failing that.
    REQUIRE(with_result_us < without_result_us * 20 + 2000);
}

// ===========================================================================
// Authoring (issue #155): discovering serialize() keys, scaffolding a flow from
// the circuit, editing conditions in the tool, and reloading the selected file.
// ===========================================================================

namespace {

// One integer slot, so the form's value rule can be checked where it bites: a
// fractional value the loader would happily parse into a list but the slot
// cannot take.
class IntegerSlotEngine final : public ComponentEngineBase {
  public:
    IntegerSlotEngine(int id, NodeGraphEngine &graph)
        : ComponentEngineBase(id, graph, "IntegerSlot", 0, 1) {}

    std::string_view type_name() const override { return "integer_slot"; }
    std::string hoverSummary() const override { return "IntegerSlot"; }
    void update(double) override {}

    nlohmann::json serialize() const override { return {{"count", m_count}}; }
    void deserialize(const nlohmann::json &snapshot) override {
        m_count = snapshot.at("count").get<int>();
    }

    int count() const { return m_count; }

  private:
    int m_count = 3;
};

// A one-condition sweep of the integer slot's only key, measured at its own
// output, as a hand-written flow file would state it.
std::string countFlowJson(int component, const std::vector<double> &values) {
    nlohmann::json list = nlohmann::json::array();
    for (double value : values)
        list.push_back(value);
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "count sweep"},
        {"conditions", nlohmann::json::array({nlohmann::json{
                           {"component", component}, {"path", "count"}, {"values", list}}})},
        {"measure", nlohmann::json::array({measureJson(component, 0, "power_dBm")})}};
    return flow.dump(2);
}

// A flow whose condition names a key the engine does not have.
std::string mistypedKeyFlowJson(int component) {
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "typo"},
        {"conditions", nlohmann::json::array({nlohmann::json{
                           {"component", component}, {"path", "no_such_key"}, {"values", {1.0}}}})},
        {"measure", nlohmann::json::array({measureJson(component, 0, "power_dBm")})}};
    return flow.dump(2);
}

} // namespace

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a flow scaffolded from the circuit saves and loads back",
                 "[test_flow][widget][panel][authoring]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());

    // The scaffold is an unsaved draft, and its one hard requirement came from
    // the live circuit: the first component with an output port, by registry id.
    REQUIRE(widget.draftActive());
    REQUIRE(widget.selectedPath().empty());
    REQUIRE_FALSE(widget.loadState().ok);
    REQUIRE(widget.spec().conditions.empty());
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].component == generator.id());
    REQUIRE(widget.spec().measure[0].port == 0);
    REQUIRE(widget.spec().measure[0].metric == "power_dBm");

    // A flow with no sweep is one row, and it is runnable as it stands — the
    // scaffold is a valid document before a single value is typed.
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.preview().issues.empty());
    REQUIRE(widget.preview().expected_rows == 1);

    // The form is pre-filled from the same discovery the picker lists, with the
    // key's *current* value in the field: "sweep this key from where it is now".
    const int form_component = widget.authoringComponent();
    REQUIRE(form_component >= 0);
    REQUIRE_FALSE(widget.authoringPath().empty());
    double current_value = 0.0;
    bool found_offer = false;
    for (const TestFlowWidget::AuthoringComponent &component : widget.authoringComponents()) {
        for (const TestFlowWidget::AuthoringPath &path : component.paths) {
            if (component.component != form_component || path.path != widget.authoringPath())
                continue;
            REQUIRE(path.numeric);
            current_value = path.value;
            found_offer = true;
        }
    }
    REQUIRE(found_offer);
    std::vector<double> seeded;
    std::string parse_error;
    REQUIRE(parseConditionValues(widget.authoringValuesText(), &seeded, &parse_error));
    REQUIRE(seeded == std::vector<double>{current_value});

    // One Add condition completes the flow the scaffold deliberately left to the
    // author.
    REQUIRE(widget.commitAuthoringForm());
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].component == form_component);
    REQUIRE(widget.spec().conditions[0].path == widget.authoringPath());
    REQUIRE(widget.spec().conditions[0].values == seeded);
    REQUIRE(widget.preview().runnable);

    // Saving writes it and reads it straight back: the panel then holds the
    // file's own contents and the draft is gone.
    const fs::path path = uniqueTempPath("scaffold_save");
    ScopedRemove_test_test_flow_widget cleanup{path};
    REQUIRE(widget.saveFlow(path.string()));
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE(widget.loadState().ok);
    REQUIRE(widget.statusMessage().find("Saved flow") == 0);
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == seeded);
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].component == generator.id());

    // The bytes are a version:1 document, and every id in it is a registry id —
    // never invented.
    const nlohmann::json document = nlohmann::json::parse(readText(path));
    REQUIRE(document["version"] == 1);
    REQUIRE(document["name"] == "from circuit");
    REQUIRE(document["measure"][0]["component"].get<int>() == generator.id());
    bool registered = false;
    for (IComponentEngine *component : app.testComponents().all()) {
        if (component->id() == document["conditions"][0]["component"].get<int>())
            registered = true;
    }
    REQUIRE(registered);
    REQUIRE(document["conditions"][0]["path"].get<std::string>() == widget.authoringPath());

    // The scaffolded-and-saved flow runs, which is the point of scaffolding one.
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);
    REQUIRE(widget.result()->rows.size() == 1);
    REQUIRE(widget.result()->rows[0].metrics.size() == 1);
    REQUIRE(widget.result()->rows[0].metrics[0].component == generator.id());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: an authored condition is refused where the harness would refuse",
                 "[test_flow][widget][panel][authoring][failure]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 860;
    constexpr int kOtherId = 861;
    auto &slot = components.add<IntegerSlotEngine>(kSlotId, graph);
    auto &other = components.add<IntegerSlotEngine>(kOtherId, graph);
    graph.addLink(slot.outputPinId(), other.inputPinId());

    TestFlowWidget widget(components, graph);

    // Nothing to run until a flow exists at all — authored or loaded.
    REQUIRE_FALSE(widget.run());
    REQUIRE(widget.statusMessage().find("Load or author") == 0);

    // A key this component does not have, in the harness's own words, and no
    // draft is created by a refused edit.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "no_such_key", {1.0}));
    REQUIRE(widget.statusMessage().find("no_such_key") != std::string::npos);
    REQUIRE_FALSE(widget.draftActive());

    // A component that is not in the circuit cannot be addressed at all.
    REQUIRE_FALSE(widget.addCondition(9999, "count", {1.0}));
    REQUIRE(widget.statusMessage().find("unknown component 9999") != std::string::npos);
    REQUIRE_FALSE(widget.draftActive());

    // A fractional value for an integer slot: refused at the edit, in the
    // pre-flight's wording, rather than authored into a flow that cannot run.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "count", {2.5}));
    REQUIRE(widget.statusMessage().find("not integral") != std::string::npos);
    REQUIRE_FALSE(widget.draftActive());

    // An empty list is not a sweep.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "count", {}));
    REQUIRE(widget.statusMessage().find("at least one value") != std::string::npos);
    REQUIRE_FALSE(widget.draftActive());

    // Acceptable values create the draft, and validating them touched nothing:
    // the harness resolves the slot without writing it.
    REQUIRE(widget.addCondition(kSlotId, "count", {1.0, 2.0}));
    REQUIRE(widget.draftActive());
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.statusMessage().find("Condition added") == 0);
    REQUIRE(slot.count() == 3);

    // The same target twice is the loader's rule, not ValidateFlow()'s, so the
    // form checks it: a draft the panel runs must also be a file that loads.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "count", {5.0}));
    REQUIRE(widget.statusMessage().find("already sweeps") != std::string::npos);
    REQUIRE(widget.spec().conditions.size() == 1);

    // A second sweep on another component appends; an update replaces in place.
    REQUIRE(widget.addCondition(kOtherId, "count", {7.0}));
    REQUIRE(widget.spec().conditions.size() == 2);
    REQUIRE(widget.updateCondition(1, kOtherId, "count", {7.0, 8.0}));
    REQUIRE(widget.spec().conditions.size() == 2);
    REQUIRE(widget.spec().conditions[1].values == std::vector<double>{7.0, 8.0});
    REQUIRE(widget.statusMessage().find("Condition updated") == 0);
    // A rejected update leaves the draft exactly as it was.
    REQUIRE_FALSE(widget.updateCondition(1, kOtherId, "count", {7.5}));
    REQUIRE(widget.spec().conditions[1].values == std::vector<double>{7.0, 8.0});
    // Updating a row onto another row's target is still a duplicate.
    REQUIRE_FALSE(widget.updateCondition(1, kSlotId, "count", {7.0}));
    REQUIRE(widget.spec().conditions[1].component == kOtherId);

    // Measurements: a valid reading is added; a bad port, an unknown metric and a
    // duplicate reading are refused, each in the harness's own wording.
    REQUIRE(widget.addMeasurement(kOtherId, 0, "power_dBm"));
    REQUIRE(widget.statusMessage().find("Measurement added") == 0);
    REQUIRE_FALSE(widget.addMeasurement(kOtherId, 0, "power_dBm"));
    REQUIRE(widget.statusMessage().find("already reports") != std::string::npos);
    REQUIRE_FALSE(widget.addMeasurement(kOtherId, 4, "power_dBm"));
    REQUIRE(widget.statusMessage().find("has no output port 4") != std::string::npos);
    REQUIRE_FALSE(widget.addMeasurement(kOtherId, 0, "nope"));
    REQUIRE(widget.statusMessage().find("unknown metric 'nope'") != std::string::npos);
    REQUIRE(widget.spec().measure.size() == 1);

    // A draft the form built is a flow the panel runs: 2 x 2 = 4 rows.
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.preview().expected_rows == 4);
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->rows.size() == 4);

    // Removing the row being edited leaves edit mode ...
    REQUIRE(widget.beginEditingCondition(1));
    REQUIRE(widget.authoringEditIndex() == 1);
    REQUIRE(widget.removeCondition(1));
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.authoringEditIndex() == -1);
    // ... and removing the row below an edit target keeps aiming at the same row.
    REQUIRE(widget.addCondition(kOtherId, "count", {7.0}));
    REQUIRE(widget.beginEditingCondition(1));
    REQUIRE(widget.removeCondition(0));
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.authoringEditIndex() == 0);
    REQUIRE(widget.spec().conditions[0].component == kOtherId);

    // Out-of-range indices are refused rather than trusted.
    REQUIRE_FALSE(widget.removeCondition(9));
    REQUIRE_FALSE(widget.removeMeasurement(9));
    REQUIRE_FALSE(widget.updateCondition(9, kSlotId, "count", {1.0}));
    REQUIRE_FALSE(widget.beginEditingCondition(9));

    // A flow with no measurement cannot be saved: the loader would refuse the
    // file, so the panel refuses to write one.
    REQUIRE(widget.removeMeasurement(0));
    const fs::path unsaved = uniqueTempPath("no_measure");
    ScopedRemove_test_test_flow_widget cleanup{unsaved};
    REQUIRE_FALSE(widget.saveFlow(unsaved.string()));
    REQUIRE(widget.statusMessage().find("at least one measurement") != std::string::npos);
    REQUIRE_FALSE(fs::exists(unsaved));
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the form seeds the current value and the draft is what runs",
                 "[test_flow][widget][panel][authoring]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 870;
    auto &slot = components.add<IntegerSlotEngine>(kSlotId, graph);

    TestFlowWidget widget(components, graph);
    widget.setAuthoringComponent(kSlotId);
    REQUIRE(widget.authoringComponent() == kSlotId);
    REQUIRE(widget.authoringPath().empty());

    // Picking a key seeds the field with what the circuit holds right now.
    REQUIRE(widget.setAuthoringPath("count"));
    REQUIRE(widget.authoringValuesText() == "3");

    // A key that is not a key, and a field that is not a value list, are both
    // refused with the field's own message; the text the author typed is kept.
    REQUIRE_FALSE(widget.setAuthoringPath("nope"));
    REQUIRE(widget.authoringError().find("no key 'nope'") != std::string::npos);
    REQUIRE_FALSE(widget.setAuthoringValuesText("abc"));
    REQUIRE(widget.authoringError().find("'abc'") != std::string::npos);
    REQUIRE(widget.authoringValuesText() == "abc");
    REQUIRE_FALSE(widget.commitAuthoringForm());
    REQUIRE(widget.spec().conditions.empty());
    REQUIRE_FALSE(widget.draftActive());

    // A good list commits, in the text's own order ...
    REQUIRE(widget.setAuthoringValuesText("1, 2 3"));
    REQUIRE(widget.authoringError().empty());
    REQUIRE(widget.commitAuthoringForm());
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{1.0, 2.0, 3.0});
    REQUIRE(widget.authoringEditIndex() == -1);

    // ... and editing an existing row loads it back into the form, so a tweak is
    // an Update rather than a second sweep.
    REQUIRE(widget.beginEditingCondition(0));
    REQUIRE(widget.authoringEditIndex() == 0);
    REQUIRE(widget.authoringComponent() == kSlotId);
    REQUIRE(widget.authoringPath() == "count");
    REQUIRE(widget.authoringValuesText() == "1, 2, 3");
    REQUIRE(widget.setAuthoringValuesText("1, 2, 3, 4"));
    REQUIRE(widget.commitAuthoringForm());
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{1.0, 2.0, 3.0, 4.0});
    REQUIRE(widget.authoringEditIndex() == -1);

    // A second sweep of the same key is refused (the loader's own rule); a
    // different key on the same component is what Add is for, and this engine
    // exposes just the one. A measurement then makes the draft a whole flow,
    // which is what the panel runs — there is no file involved.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "count", {9.0, 10.0, 11.0}));
    REQUIRE(widget.statusMessage().find("already sweeps") != std::string::npos);
    REQUIRE(widget.addMeasurement(kSlotId, 0, "power_dBm"));
    const TestFlowWidget::FlowPreview state = widget.preview();
    REQUIRE(state.loaded);
    REQUIRE(state.runnable);
    REQUIRE(state.conditions.size() == 1);
    REQUIRE(state.conditions[0].path_resolved);
    REQUIRE(state.conditions[0].path_hints.empty());
    REQUIRE(state.expected_rows == 4);
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows.size() == 4);
    // The run's boundary restored the swept engine: the draft is a description,
    // not a change to the circuit.
    REQUIRE(slot.count() == 3);

    // Loading a file with a mistyped key shows the row as unresolved *and* lists
    // the keys the engine does expose (issue #155 item 1). The draft this load
    // replaces is unsaved work, and the status says it was discarded.
    const fs::path typo_path = uniqueTempPath("hint_path");
    ScopedRemove_test_test_flow_widget typo_cleanup{typo_path};
    writeText(typo_path, mistypedKeyFlowJson(kSlotId));
    REQUIRE(widget.loadFlow(typo_path.string()));
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE(widget.statusMessage().find("in-tool edits were discarded") != std::string::npos);
    const TestFlowWidget::FlowPreview broken = widget.preview();
    REQUIRE(broken.loaded);
    REQUIRE_FALSE(broken.runnable);
    REQUIRE_FALSE(broken.issues.empty());
    REQUIRE(broken.conditions.size() == 1);
    REQUIRE(broken.conditions[0].resolved);
    REQUIRE_FALSE(broken.conditions[0].path_resolved);
    REQUIRE(broken.conditions[0].path_hints == std::vector<std::string>{"count"});
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: reload re-reads the selected file and drops the draft",
                 "[test_flow][widget][panel][authoring]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 880;
    components.add<IntegerSlotEngine>(kSlotId, graph);

    TestFlowWidget widget(components, graph);
    const fs::path path = uniqueTempPath("reload");
    ScopedRemove_test_test_flow_widget cleanup{path};

    // Nothing selected: reload says so instead of clearing the panel.
    REQUIRE_FALSE(widget.reloadFlow());
    REQUIRE(widget.statusMessage().find("Nothing to reload") == 0);

    writeText(path, countFlowJson(kSlotId, {1.0}));
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.preview().expected_rows == 1);

    // An in-tool edit lives in a draft; the file on disk is still the file.
    REQUIRE(widget.updateCondition(0, kSlotId, "count", {1.0, 2.0, 3.0}));
    REQUIRE(widget.draftActive());
    REQUIRE(widget.preview().expected_rows == 3);

    // A hand edit outside the app is picked up by Reload without re-picking the
    // file, and the draft goes away because the file is the truth again — which
    // the status states, because discarding unsaved edits must not be silent.
    writeText(path, countFlowJson(kSlotId, {4.0, 5.0}));
    REQUIRE(widget.reloadFlow());
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE(widget.loadState().ok);
    REQUIRE(widget.statusMessage().find("in-tool edits were discarded") != std::string::npos);
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{4.0, 5.0});
    REQUIRE(widget.preview().expected_rows == 2);

    // A file that no longer parses is reported, and the selection is kept.
    writeText(path, "{ not json");
    REQUIRE_FALSE(widget.reloadFlow());
    REQUIRE(widget.loadState().error.code == FlowErrorCode::InvalidJson);
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE(widget.statusMessage().find("invalid JSON") != std::string::npos);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a circuit reload keeps the draft and revalidates it",
                 "[test_flow][widget][panel][authoring][restore]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 890;
    auto &slot = components.add<IntegerSlotEngine>(kSlotId, graph);

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.addCondition(kSlotId, "count", {1.0}));
    REQUIRE(widget.addMeasurement(kSlotId, 0, "power_dBm"));
    REQUIRE(widget.preview().runnable);

    // The documented circuit-reload reset clears the latch and the stale result,
    // never the author's work: the draft is revalidated against the replacement
    // circuit by preview(), every frame, on demand.
    widget.resetAfterCircuitReload();
    REQUIRE(widget.draftActive());
    REQUIRE(widget.preview().runnable);

    // Against a circuit that no longer has the component, the same draft is not
    // runnable rather than silently retargeted to a neighbour.
    components.remove(slot.graphNodeId());
    const TestFlowWidget::FlowPreview gone = widget.preview();
    REQUIRE(gone.loaded);
    REQUIRE_FALSE(gone.runnable);
    REQUIRE_FALSE(gone.issues.empty());
    REQUIRE(gone.conditions.size() == 1);
    REQUIRE_FALSE(gone.conditions[0].resolved);
    REQUIRE(widget.draftActive());
    REQUIRE_FALSE(widget.run());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a scaffold needs something to measure",
                 "[test_flow][widget][panel][authoring][failure]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    TestFlowWidget widget(components, graph);

    // An empty circuit has no measurable point, so no draft is created and the
    // refusal names that.
    REQUIRE_FALSE(widget.newFlowFromCircuit());
    REQUIRE(widget.statusMessage().find("nothing to measure") != std::string::npos);
    REQUIRE_FALSE(widget.draftActive());

    // With no flow at all, the flow actions say why rather than doing something.
    REQUIRE_FALSE(widget.run());
    const fs::path path = uniqueTempPath("empty_save");
    ScopedRemove_test_test_flow_widget cleanup{path};
    REQUIRE_FALSE(widget.saveFlow(path.string()));
    REQUIRE(widget.statusMessage().find("no flow to write") != std::string::npos);
    REQUIRE_FALSE(fs::exists(path));
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a refused edit never creates a draft",
                 "[test_flow][widget][panel][authoring][failure]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 900;
    components.add<IntegerSlotEngine>(kSlotId, graph);

    const fs::path path = uniqueTempPath("refusal_no_draft");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, countFlowJson(kSlotId, {1.0, 2.0}));

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE_FALSE(widget.draftActive());

    // Each of these is refused *after* the checks that need no draft, so the
    // refusal must not have created one: draftActive() is the panel's "unsaved
    // edits exist" signal, and a rejected click is not an edit.
    REQUIRE_FALSE(widget.addCondition(kSlotId, "count", {5.0})); // duplicate target
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE_FALSE(widget.addMeasurement(kSlotId, 0, "power_dBm")); // duplicate reading
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE_FALSE(widget.removeCondition(9)); // out of range
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE_FALSE(widget.removeMeasurement(9)); // out of range
    REQUIRE_FALSE(widget.draftActive());
    REQUIRE_FALSE(widget.updateCondition(9, kSlotId, "count", {1.0}));
    REQUIRE_FALSE(widget.draftActive());

    // The flow the file holds is untouched, and a legitimate edit is what creates
    // a draft.
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{1.0, 2.0});
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.updateCondition(0, kSlotId, "count", {1.0, 2.0, 3.0}));
    REQUIRE(widget.draftActive());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a long value list survives the form round trip",
                 "[test_flow][widget][panel][authoring]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int kSlotId = 901;
    components.add<IntegerSlotEngine>(kSlotId, graph);

    const fs::path path = uniqueTempPath("long_values");
    ScopedRemove_test_test_flow_widget cleanup{path};

    // Two hundred values format to ~900 characters. The field renders through a
    // buffer sized from the model text; a fixed 256-byte buffer used to truncate
    // that text on the next keystroke and store the truncation back, silently
    // dropping values from a sweep the harness would then run as if it were
    // complete.
    std::vector<double> values;
    for (int i = 0; i < 200; ++i)
        values.push_back(static_cast<double>(i));
    writeText(path, countFlowJson(kSlotId, values));

    TestFlowWidget widget(components, graph);
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.beginEditingCondition(0));

    // The seeded text is the whole list, and a rendered frame leaves it alone:
    // draw() writes the field back only when ImGui reports an edit.
    const std::string seeded_text = widget.authoringValuesText();
    REQUIRE(seeded_text.size() > 256);
    REQUIRE(seeded_text == formatConditionValues(values));
    drawFrame(widget, []() {}, []() {});
    REQUIRE(widget.authoringValuesText() == seeded_text);

    // Committing it back keeps every value: no truncation, no reordering.
    REQUIRE(widget.commitAuthoringForm());
    REQUIRE(widget.spec().conditions.size() == 1);
    REQUIRE(widget.spec().conditions[0].values == values);
    REQUIRE(widget.authoringEditIndex() == -1);

    // And the result is an honest whole list, not a mangled one that a limit
    // happens to hide: the file's own measurement already makes the draft
    // runnable, with one row per value.
    REQUIRE(widget.preview().runnable);
    REQUIRE(widget.preview().expected_rows == values.size());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: toolbar remains within narrow and scaled windows",
                 "[test_flow][widget][layout]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetIO().FontGlobalScale = scale;
        for (float width : {320.0f, 760.0f}) {
            for (int frame = 0; frame < 3; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width, 1000), ImGuiCond_Always);
                widget.draw("Test Flow", nullptr, [] {}, [] {});
                ImGui::Render();
            }
            const auto &r = widget.lastButtonRects();
            for (const float *rect :
                 {r.open, r.reload, r.new_from_circuit, r.save_flow, r.run, r.export_button}) {
                INFO("width=" << width << " scale=" << scale);
                REQUIRE(rect[0] >= 20.0f);
                REQUIRE(rect[2] <= 20.0f + width);
                REQUIRE(rect[2] > rect[0]);
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: narrow tables expose their clipped columns by scrolling",
                 "[test_flow][widget][layout]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    auto *generator = app.testComponents().byType<SignalGeneratorEngine>().front();
    REQUIRE(widget.addCondition(generator->id(), "tones[0].power_dBm", {-30, -20}));
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(320, 1000), ImGuiCond_Always);
        widget.draw("Test Flow", nullptr, [] {}, [] {});
        ImGui::Render();
    };
    for (int i = 0; i < 5; ++i) {
        frame();
    }
    auto *window = ImGui::FindWindowByName("Test Flow");
    REQUIRE(window);
    for (const char *name : {"conditions", "measurements"}) {
        auto *table = ImGui::TableFindByID(window->GetID(name));
        INFO(name);
        REQUIRE(table);
        REQUIRE(table->InnerWindow != window);
        REQUIRE(table->InnerWindow->ScrollMax.x > 0.0f);
        ImGui::SetScrollX(table->InnerWindow, table->InnerWindow->ScrollMax.x);
        frame();
        frame();
        REQUIRE(table->InnerWindow->Scroll.x > 0.0f);
        const auto &actions = table->Columns[table->ColumnsCount - 1];
        REQUIRE(actions.ClipRect.Min.x <= actions.WorkMinX);
        REQUIRE(actions.ClipRect.Max.x >= actions.WorkMaxX);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: 24px measurement values fit in a 320px panel",
                 "[test_flow][widget][layout]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    const int component = app.testComponents().byType<SignalGeneratorEngine>().front()->id();
    widget.setAuthoringMeasurement(component, 0, "snr_dB");
    REQUIRE(widget.setAuthoringMeasurementSnrBandwidth("1000000"));
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetIO().FontGlobalScale = 24.0f / 13.0f;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(320, 600), ImGuiCond_Always);
        widget.draw("Test Flow", nullptr, [] {}, [] {});
        ImGui::Render();
    };
    frame();
    auto *window = ImGui::FindWindowByName("Test Flow");
    REQUIRE(window);
    ImGui::FocusWindow(window);
    frame();
    for (const auto &entry : {std::pair{"Measure component", "100 generator"},
                              std::pair{"SNR bandwidth (Hz)", "1000000"}}) {
        const ImGuiID target = window->GetID((std::string("##") + entry.first).c_str());
        for (int step = 0; step < 100 && GImGui->NavId != target; ++step) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
            frame();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
            frame();
        }
        REQUIRE(GImGui->NavId == target);
        const ImRect rect = window->NavRectRel[ImGuiNavLayer_Main];
        const float needed =
            ImGui::CalcTextSize(entry.second).x + 2.0f * ImGui::GetStyle().FramePadding.x +
            (std::string(entry.first) == "Measure component" ? ImGui::GetFrameHeight() : 0.0f);
        INFO(entry.first);
        REQUIRE(rect.GetWidth() >= needed);
        REQUIRE(rect.Max.x <= 320.0f);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: adding a missing measurement clears its check refusal",
                 "[test_flow][widget][layout][keyboard]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    const int component = app.testComponents().byType<SignalGeneratorEngine>().front()->id();
    widget.setAuthoringMeasurement(component, 0, "snr_dB");
    REQUIRE(widget.setAuthoringCheckLimits("", "100"));
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(320, 600), ImGuiCond_Always);
        widget.draw("Test Flow", nullptr, [] {}, [] {});
        ImGui::Render();
    };
    frame();
    auto *window = ImGui::FindWindowByName("Test Flow");
    REQUIRE(window);
    ImGui::FocusWindow(window);
    frame();
    const auto activate = [&](const char *name) {
        const ImGuiID target = window->GetID(name);
        for (int step = 0; step < 100 && GImGui->NavId != target; ++step) {
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
            frame();
            ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
            frame();
        }
        REQUIRE(GImGui->NavId == target);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, true);
        frame();
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Space, false);
        frame();
    };
    activate("Add check");
    REQUIRE(widget.statusMessage().find("before checking") != std::string::npos);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(320, 600), ImGuiCond_Always);
    ImGui::LogToBuffer();
    widget.draw("Test Flow", nullptr, [] {}, [] {});
    const std::string refused = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::Render();
    const auto acceptance = refused.find("Acceptance check");
    REQUIRE(acceptance != std::string::npos);
    REQUIRE(refused.find("before checking", acceptance) != std::string::npos);
    activate("Add measurement");
    REQUIRE(widget.spec().measure.size() == 2);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(320, 600), ImGuiCond_Always);
    ImGui::LogToBuffer();
    widget.draw("Test Flow", nullptr, [] {}, [] {});
    const std::string rendered = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::Render();
    REQUIRE(rendered.find("before checking") == std::string::npos);
    activate("Add check");
    REQUIRE(widget.spec().checks.size() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: band controls and validation fit and respond to keyboard",
                 "[test_flow][widget][layout][keyboard]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    const int component = app.testComponents().byType<SignalGeneratorEngine>().front()->id();
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetIO().FontGlobalScale = scale;
        for (float width : {320.0f, 760.0f}) {
            const auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width, 600), ImGuiCond_Always);
                widget.draw("Test Flow", nullptr, [] {}, [] {});
                ImGui::Render();
            };
            for (const auto &case_ : {std::pair{"in_band_noise_dBm", "##Band start (Hz)"},
                                      std::pair{"snr_dB", "##SNR bandwidth (Hz)"}}) {
                widget.setAuthoringMeasurementBand("", "");
                widget.setAuthoringMeasurementSnrBandwidth("");
                widget.setAuthoringMeasurement(component, 0, case_.first);
                frame();
                auto *window = ImGui::FindWindowByName("Test Flow");
                REQUIRE(window);
                ImGui::FocusWindow(window);
                frame();
                const ImGuiID target = window->GetID(case_.second);
                for (int step = 0; step < 100 && GImGui->NavId != target; ++step) {
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
                    frame();
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
                    frame();
                }
                INFO(case_.first << " width=" << width << " scale=" << scale);
                REQUIRE(GImGui->NavId == target);
                const ImRect rect = window->NavRectRel[ImGuiNavLayer_Main];
                REQUIRE(rect.Min.x >= 0.0f);
                REQUIRE(rect.Max.x <= width);
                ImGui::GetIO().AddInputCharactersUTF8(case_.first == std::string("snr_dB") ? "-1"
                                                                                           : "1");
                frame();
                if (case_.first == std::string("snr_dB")) {
                    REQUIRE(widget.authoringMeasurementSnrBandwidthText() == "-1");
                    REQUIRE(widget.statusMessage().find("positive") != std::string::npos);
                } else {
                    REQUIRE(widget.authoringMeasurementBandStartText() == "1");
                    REQUIRE(widget.statusMessage().find("both a start and a stop") !=
                            std::string::npos);
                }
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width, 600), ImGuiCond_Always);
                ImGui::LogToBuffer();
                widget.draw("Test Flow", nullptr, [] {}, [] {});
                const std::string rendered = GImGui->LogBuffer.c_str();
                ImGui::LogFinish();
                ImGui::Render();
                const auto button = rendered.find("Add measurement");
                const auto next = rendered.find("Acceptance check", button);
                const auto error = rendered.find(
                    case_.first == std::string("snr_dB") ? "positive" : "both a start and a stop",
                    button);
                REQUIRE(button != std::string::npos);
                REQUIRE(error != std::string::npos);
                REQUIRE(next != std::string::npos);
                REQUIRE(error < next);
                if (case_.first == std::string("in_band_noise_dBm")) {
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
                    frame();
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
                    frame();
                    REQUIRE(GImGui->NavId == window->GetID("##Band stop (Hz)"));
                    const ImRect stop = window->NavRectRel[ImGuiNavLayer_Main];
                    REQUIRE(stop.Min.x >= 0.0f);
                    REQUIRE(stop.Max.x <= width);
                    ImGui::GetIO().AddInputCharactersUTF8("2");
                    frame();
                    REQUIRE(widget.authoringMeasurementBandStopText() == "2");
                }
                const ImGuiID metric = window->GetID("Metric");
                for (int step = 0; step < 100 && GImGui->NavId != metric; ++step) {
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
                    frame();
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
                    frame();
                }
                REQUIRE(GImGui->NavId == metric);
            }
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: named controls are reachable by tab in narrow windows",
                 "[test_flow][widget][layout][keyboard]") {
    RfSimulatorApp app;
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    REQUIRE(widget.run());
    widget.setAuthoringMeasurement(
        app.testComponents().byType<SignalGeneratorEngine>().front()->id(), 0, "power_dBm");
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    for (float scale : {1.0f, 1.5f}) {
        ImGui::GetIO().FontGlobalScale = scale;
        for (float width : {320.0f, 760.0f}) {
            const auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(width, 600), ImGuiCond_Always);
                widget.draw("Test Flow", nullptr, [] {}, [] {});
                ImGui::Render();
            };
            frame();
            auto *window = ImGui::FindWindowByName("Test Flow");
            REQUIRE(window);
            ImGui::FocusWindow(window);
            frame();
            for (const char *name :
                 {"Open Flow...", "New from Circuit", "Run", "Export...", "Component", "Key",
                  "Values", "Add condition", "##Measure component", "Port", "Metric",
                  "Add measurement", "Check min", "Check max", "Add check"}) {
                const ImGuiID target = window->GetID(name);
                for (int step = 0; step < 100 && GImGui->NavId != target; ++step) {
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, true);
                    frame();
                    ImGui::GetIO().AddKeyEvent(ImGuiKey_Tab, false);
                    frame();
                }
                INFO("target=" << name << " width=" << width << " scale=" << scale);
                REQUIRE(GImGui->NavId == target);
                const ImRect rect = window->NavRectRel[ImGuiNavLayer_Main];
                REQUIRE(rect.Min.x >= 0.0f);
                REQUIRE(rect.Max.x <= width);
            }
        }
    }
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the authoring buttons drive their own actions",
                 "[test_flow][widget][panel][authoring][draw]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    TestFlowWidget &widget = app.testTestFlowWidget();

    const auto noop = []() {};
    int save_calls = 0;
    int open_calls = 0;
    const auto save_dialog = [&save_calls]() { ++save_calls; };
    const auto open_dialog = [&open_calls]() { ++open_calls; };

    // New from Circuit needs no dialog: it seeds the draft from the live circuit.
    TestFlowWidget::ButtonRects rects = warmUpAndReadRects(widget, open_dialog, noop, save_dialog);
    clickButton(widget, rects.new_from_circuit, open_dialog, noop, save_dialog);
    REQUIRE(widget.draftActive());
    REQUIRE(widget.statusMessage().find("in-tool edits were replaced") == std::string::npos);
    REQUIRE(save_calls == 0);
    REQUIRE(open_calls == 0);

    // A second scaffold asks before replacing unsaved work.
    rects = warmUpAndReadRects(widget, open_dialog, noop, save_dialog);
    clickButton(widget, rects.new_from_circuit, open_dialog, noop, save_dialog);
    drawFrame(widget, open_dialog, noop, save_dialog);
    drawFrame(widget, open_dialog, noop, save_dialog);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_discard, open_dialog, noop, save_dialog);
    REQUIRE(widget.statusMessage().find("previous in-tool edits were replaced") !=
            std::string::npos);
    REQUIRE(save_calls == 0);

    // Save Flow invokes only its own callback.
    rects = warmUpAndReadRects(widget, open_dialog, noop, save_dialog);
    clickButton(widget, rects.save_flow, open_dialog, noop, save_dialog);
    REQUIRE(save_calls == 1);
    REQUIRE(open_calls == 0);

    // Reload re-reads the selected file: a hand edit is picked up by the click
    // alone, with no open dialog and no re-picking.
    const fs::path path = uniqueTempPath("authoring_reload");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 3));
    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.preview().expected_rows == 3);
    writeText(path, sweepFlowJson(generator.id(), amplifier.id(), 2));
    rects = warmUpAndReadRects(widget, open_dialog, noop, save_dialog);
    clickButton(widget, rects.reload, open_dialog, noop, save_dialog);
    REQUIRE(widget.preview().expected_rows == 2);
    REQUIRE(open_calls == 0);
    REQUIRE(save_calls == 1);

    // Run reaches the runner from the panel and Export stays disabled until it
    // has: the run's result decides the second click.
    rects = warmUpAndReadRects(widget, open_dialog, noop, save_dialog);
    clickButton(widget, rects.run, open_dialog, noop, save_dialog);
    while (widget.runActive())
        widget.advanceRun();
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->ok);
    REQUIRE(widget.result()->rows.size() == 2);
    REQUIRE(save_calls == 1);
    REQUIRE(open_calls == 0);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: replacement confirmation preserves unsaved drafts",
                 "[test_flow][widget][guard]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int id = 880;
    components.add<IntegerSlotEngine>(id, graph);
    TestFlowWidget widget(components, graph);
    const fs::path path = uniqueTempPath("guard_source");
    const fs::path saved = uniqueTempPath("guard_saved");
    ScopedRemove_test_test_flow_widget cleanup{path};
    ScopedRemove_test_test_flow_widget cleanup_saved{saved};
    writeText(path, countFlowJson(id, {1.0}));
    const auto noop = [] {};
    int opens = 0;
    int saves = 0;
    const auto open = [&] { ++opens; };
    const auto save = [&] { ++saves; };

    REQUIRE(widget.newFlowFromCircuit());
    REQUIRE(widget.addCondition(id, "count", {2.0, 3.0}));
    auto rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, rects.open, open, noop, save);
    REQUIRE(opens == 0);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_cancel, open, noop, save);
    REQUIRE(widget.selectedPath().empty());
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{2.0, 3.0});

    rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, rects.open, open, noop, save);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_save, open, noop, save);
    REQUIRE(saves == 1);
    widget.finishReplacementSave(false);
    drawFrame(widget, open, noop, save);
    REQUIRE(opens == 0);
    REQUIRE(widget.draftActive());
    REQUIRE(widget.selectedPath().empty());

    REQUIRE(widget.loadFlow(path.string()));
    REQUIRE(widget.updateCondition(0, id, "count", {4.0, 5.0}));
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20, 20), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(760, 620), ImGuiCond_Always);
    ImGui::LogToBuffer();
    widget.draw("Test Flow", nullptr, open, noop, save);
    const std::string selection = GImGui->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::Render();
    REQUIRE(selection.find(path.string()) != std::string::npos);
    REQUIRE(selection.find("(unsaved)") != std::string::npos);
    rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, rects.reload, open, noop, save);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_save, open, noop, save);
    REQUIRE_FALSE(widget.saveFlow(uniqueMissingDirectoryPath("guard").string()));
    widget.finishReplacementSave(false);
    drawFrame(widget, open, noop, save);
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{4.0, 5.0});

    rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, rects.reload, open, noop, save);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_save, open, noop, save);
    REQUIRE(widget.saveFlow(saved.string()));
    widget.finishReplacementSave(true);
    drawFrame(widget, open, noop, save);
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{1.0});
    REQUIRE_FALSE(widget.draftActive());

    rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, rects.open, open, noop, save);
    REQUIRE(opens == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: unchanged file-backed drafts reload without confirmation",
                 "[test_flow][widget][guard]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    constexpr int id = 880;
    components.add<IntegerSlotEngine>(id, graph);
    TestFlowWidget widget(components, graph);
    const fs::path path = uniqueTempPath("guard_unchanged");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, countFlowJson(id, {1.0}));
    REQUIRE(widget.loadFlow(path.string()));
    SECTION("reapply the same value") { REQUIRE(widget.updateCondition(0, id, "count", {1.0})); }
    SECTION("restore the original value") {
        REQUIRE(widget.updateCondition(0, id, "count", {2.0}));
        REQUIRE(widget.draftActive());
        REQUIRE(widget.updateCondition(0, id, "count", {1.0}));
    }
    REQUIRE_FALSE(widget.draftActive());
    writeText(path, countFlowJson(id, {3.0}));
    const auto noop = [] {};
    auto rects = warmUpAndReadRects(widget, noop, noop);
    clickButton(widget, rects.reload, noop, noop);
    REQUIRE(widget.spec().conditions[0].values == std::vector<double>{3.0});
    REQUIRE(widget.lastButtonRects().guard_cancel[2] == 0.0f);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: pending save cannot be redirected by another action",
                 "[test_flow][widget][guard]") {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry components(graph, view);
    components.add<IntegerSlotEngine>(880, graph);
    TestFlowWidget widget(components, graph);
    const fs::path path = uniqueTempPath("guard_pending");
    ScopedRemove_test_test_flow_widget cleanup{path};
    REQUIRE(widget.newFlowFromCircuit());
    int opens = 0;
    const auto open = [&] { ++opens; };
    const auto noop = [] {};
    auto rects = warmUpAndReadRects(widget, open, noop, noop);
    clickButton(widget, rects.open, open, noop, noop);
    drawFrame(widget, open, noop, noop);
    drawFrame(widget, open, noop, noop);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_save, open, noop, noop);
    rects = warmUpAndReadRects(widget, open, noop, noop);
    clickButton(widget, rects.new_from_circuit, open, noop, noop);
    REQUIRE(widget.saveFlow(path.string()));
    widget.finishReplacementSave(true);
    drawFrame(widget, open, noop, noop);
    REQUIRE(opens == 1);
    REQUIRE(widget.selectedPath() == path.string());
    REQUIRE_FALSE(widget.draftActive());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: app dialog completion resumes guarded replacement",
                 "[test_flow][widget][guard][dialog]") {
    class Backend : public FileDialogBackend {
      public:
        std::vector<std::string> save_result;
        std::vector<std::string> open_result;
        std::vector<std::string> openFile(const std::string &,
                                          const std::vector<std::string> &) override {
            return open_result;
        }
        std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                          const std::string &) override {
            return save_result;
        }
        std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
            return {};
        }
    };
    const fs::path source = uniqueTempPath("async_source");
    const fs::path saved = uniqueTempPath("async_saved");
    const fs::path replacement = uniqueTempPath("async_replacement");
    ScopedRemove_test_test_flow_widget remove_source{source};
    ScopedRemove_test_test_flow_widget remove_saved{saved};
    ScopedRemove_test_test_flow_widget remove_replacement{replacement};
    auto backend = std::make_unique<Backend>();
    Backend *raw = backend.get();
    auto service = std::make_unique<FileDialogService>(std::move(backend));
    FileDialogService *dialogs = service.get();
    RfSimulatorApp app(std::move(service));
    TestFlowWidget &widget = app.testTestFlowWidget();
    auto *generator = app.testComponents().byType<SignalGeneratorEngine>().front();
    auto *amplifier = app.testComponents().byType<AmplifierEngine>().front();
    writeText(source, sweepFlowJson(generator->id(), amplifier->id(), 1));
    writeText(replacement, sweepFlowJson(generator->id(), amplifier->id(), 3));
    REQUIRE(widget.loadFlow(source.string()));
    REQUIRE(widget.updateCondition(0, generator->id(), "tones[0].power_dBm", {-10, -20}));
    const auto open = [&] { app.openTestFlowDialog(); };
    const auto save = [&] { app.saveTestFlowDialog(); };
    const auto noop = [] {};
    const auto pump = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (dialogs->busy() && std::chrono::steady_clock::now() < deadline) {
            dialogs->pump();
            std::this_thread::yield();
        }
        REQUIRE_FALSE(dialogs->busy());
    };
    bool replace_with_open = false;
    bool expect_save = false;
    SECTION("cancelled save keeps file-backed draft") { raw->save_result = {}; }
    SECTION("failed save keeps file-backed draft") {
        raw->save_result = {uniqueMissingDirectoryPath("async_guard").string()};
    }
    SECTION("successful save resumes New") {
        raw->save_result = {saved.string()};
        expect_save = true;
    }
    SECTION("successful save resumes Open") {
        raw->save_result = {saved.string()};
        raw->open_result = {replacement.string()};
        expect_save = true;
        replace_with_open = true;
    }
    auto rects = warmUpAndReadRects(widget, open, noop, save);
    clickButton(widget, replace_with_open ? rects.open : rects.new_from_circuit, open, noop, save);
    drawFrame(widget, open, noop, save);
    drawFrame(widget, open, noop, save);
    rects = widget.lastButtonRects();
    clickButton(widget, rects.guard_save, open, noop, save);
    REQUIRE(dialogs->busy());
    pump();
    drawFrame(widget, open, noop, save);
    INFO(widget.statusMessage());
    if (replace_with_open) {
        pump();
        drawFrame(widget, open, noop, save);
        REQUIRE(widget.selectedPath() == replacement.string());
        REQUIRE(widget.preview().expected_rows == 3);
    } else if (expect_save) {
        REQUIRE(widget.selectedPath().empty());
        REQUIRE(widget.spec().name == "from circuit");
        REQUIRE(fs::exists(saved));
    } else {
        REQUIRE(widget.selectedPath() == source.string());
        REQUIRE(widget.draftActive());
        REQUIRE(widget.preview().expected_rows == 2);
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: ordinary save cannot answer a later replacement confirmation",
                 "[test_flow][widget][guard][dialog]") {
    class Backend : public FileDialogBackend {
      public:
        std::vector<std::string> save_result;
        std::vector<std::string> openFile(const std::string &,
                                          const std::vector<std::string> &) override {
            return {};
        }
        std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                          const std::string &) override {
            return save_result;
        }
        std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
            return {};
        }
    };
    const fs::path source = uniqueTempPath("ordinary_save_source");
    const fs::path saved = uniqueTempPath("ordinary_save_target");
    ScopedRemove_test_test_flow_widget remove_source{source};
    ScopedRemove_test_test_flow_widget remove_saved{saved};
    auto backend = std::make_unique<Backend>();
    Backend *raw = backend.get();
    auto service = std::make_unique<FileDialogService>(std::move(backend));
    FileDialogService *dialogs = service.get();
    RfSimulatorApp app(std::move(service));
    TestFlowWidget &widget = app.testTestFlowWidget();
    auto *generator = app.testComponents().byType<SignalGeneratorEngine>().front();
    auto *amplifier = app.testComponents().byType<AmplifierEngine>().front();
    writeText(source, sweepFlowJson(generator->id(), amplifier->id(), 1));
    REQUIRE(widget.loadFlow(source.string()));
    REQUIRE(widget.updateCondition(0, generator->id(), "tones[0].power_dBm", {-10, -20}));
    bool cancelled = false;
    SECTION("successful ordinary save then Cancel") { raw->save_result = {saved.string()}; }
    SECTION("cancelled ordinary save then Discard") { cancelled = true; }
    const auto noop = [] {};
    const auto save = [&] { app.saveTestFlowDialog(); };
    auto rects = warmUpAndReadRects(widget, noop, noop, save);
    clickButton(widget, rects.save_flow, noop, noop, save);
    REQUIRE(dialogs->busy());
    rects = widget.lastButtonRects();
    clickButton(widget, rects.reload, noop, noop, save);
    drawFrame(widget, noop, noop, save);
    drawFrame(widget, noop, noop, save);
    rects = widget.lastButtonRects();
    REQUIRE(rects.guard_cancel[2] > rects.guard_cancel[0]);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (dialogs->busy() && std::chrono::steady_clock::now() < deadline) {
        dialogs->pump();
        std::this_thread::yield();
    }
    REQUIRE_FALSE(dialogs->busy());
    drawFrame(widget, noop, noop, save);
    REQUIRE(widget.preview().expected_rows == 2);
    REQUIRE(widget.selectedPath() == (cancelled ? source.string() : saved.string()));
    rects = widget.lastButtonRects();
    clickButton(widget, cancelled ? rects.guard_discard : rects.guard_cancel, noop, noop, save);
    REQUIRE(widget.selectedPath() == (cancelled ? source.string() : saved.string()));
    REQUIRE(widget.preview().expected_rows == (cancelled ? 1 : 2));
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: banded measurements and checks author, save, and reload",
                 "[test_flow][widget][panel][authoring][checks]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();

    // A band is carried with the measurement and reaches the file.
    REQUIRE(widget.addMeasurement(amplifier.id(), 0, "in_band_noise_dBm", 1.0e9, 2.0e9));
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].has_band);
    REQUIRE(widget.spec().measure[0].band_start_Hz == 1.0e9);
    REQUIRE(widget.spec().measure[0].band_stop_Hz == 2.0e9);

    REQUIRE(widget.addMeasurement(amplifier.id(), 0, "snr_dB", std::nullopt, std::nullopt, 40.0e6));
    REQUIRE(widget.spec().measure.size() == 2);
    REQUIRE(widget.spec().measure[1].has_snr_bandwidth);
    REQUIRE(widget.spec().measure[1].snr_bandwidth_Hz == 40.0e6);

    // A metric that ignores a band is refused, and the refusal creates no draft.
    TestFlowWidget other(app.testComponents(), app.testGraphEngine());
    REQUIRE_FALSE(other.addMeasurement(amplifier.id(), 0, "power_dBm", 1.0e9, 2.0e9));
    REQUIRE_FALSE(other.draftActive());

    // Half a band is refused.
    REQUIRE_FALSE(
        widget.addMeasurement(amplifier.id(), 0, "in_band_noise_dBm", 1.0e9, std::nullopt));

    REQUIRE(widget.addCheck(amplifier.id(), 0, "in_band_noise_dBm", std::nullopt, -100.0));
    REQUIRE(widget.spec().checks.size() == 1);
    REQUIRE(widget.spec().checks[0].metric_ref ==
            metricRef(amplifier.id(), 0, "in_band_noise_dBm"));
    REQUIRE(widget.spec().checks[0].has_max);
    REQUIRE(widget.preview().runnable);

    const fs::path path = uniqueTempPath("band_check_round_trip");
    ScopedRemove_test_test_flow_widget cleanup{path};
    REQUIRE(widget.saveFlow(path.string()));
    REQUIRE(widget.spec().measure[1].has_snr_bandwidth);
    REQUIRE(widget.spec().measure[1].snr_bandwidth_Hz == 40.0e6);
    REQUIRE(widget.spec().measure[0].has_band);
    REQUIRE(widget.spec().checks.size() == 1);

    // Removing the measurement removes its check too, so the flow stays valid.
    REQUIRE(widget.removeMeasurement(0));
    REQUIRE(widget.spec().checks.empty());
    REQUIRE(widget.preview().runnable);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a checked run reports per-row verdicts and exports them",
                 "[test_flow][widget][checks]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());

    const fs::path flow_path = uniqueTempPath("checked_sweep");
    const fs::path export_path = uniqueTempPath("checked_export");
    ScopedRemove_test_test_flow_widget flow_cleanup{flow_path};
    ScopedRemove_test_test_flow_widget export_cleanup{export_path};
    writeText(flow_path, sweepFlowJson(generator.id(), amplifier.id()));

    TestFlowWidget &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(flow_path.string()));

    // A generous maximum passes every row.
    REQUIRE(widget.addCheck(amplifier.id(), 0, "power_dBm", std::nullopt, 1000.0));
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    REQUIRE(widget.result()->rows.size() == 3);
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE(row.hasChecks());
        REQUIRE(row.passed());
        REQUIRE(row.firstFailedCheck() == nullptr);
    }

    // Replacing the check with an impossible maximum fails every row and names
    // the first failed check.
    REQUIRE(widget.addCheck(amplifier.id(), 0, "power_dBm", std::nullopt, -1000.0));
    REQUIRE_FALSE(widget.result().has_value());
    REQUIRE_FALSE(widget.exportResult(export_path.string()));
    REQUIRE(widget.spec().checks.size() == 1);
    REQUIRE(widget.run());
    REQUIRE(widget.result().has_value());
    for (const FlowRow &row : widget.result()->rows) {
        REQUIRE_FALSE(row.passed());
        REQUIRE(row.firstFailedCheck() != nullptr);
        REQUIRE(row.firstFailedCheck()->metric_ref == metricRef(amplifier.id(), 0, "power_dBm"));
    }

    REQUIRE(widget.exportResult(export_path.string()));
    std::ifstream in(export_path, std::ios::binary);
    REQUIRE(in.is_open());
    const nlohmann::json exported = nlohmann::json::parse(in);
    REQUIRE(exported["check_summary"]["passed"] == 0);
    REQUIRE(exported["check_summary"]["failed"] == 3);
    REQUIRE(exported["rows"][0]["passed"] == false);
    REQUIRE(exported["rows"][0]["first_failure"] == metricRef(amplifier.id(), 0, "power_dBm"));
    REQUIRE(exported["rows"][0]["checks"][0]["max"] == -1000.0);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: effective changes invalidate results but form state does not",
                 "[test_flow][widget][freshness]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.newFlowFromCircuit());
    REQUIRE(widget.addCondition(generator.id(), "tones[0].power_dBm", {-20.0}));
    REQUIRE(widget.run());

    SECTION("uncommitted form and probe changes") {
        widget.setAuthoringComponent(generator.id());
        REQUIRE(widget.setAuthoringPath("tones[0].power_dBm"));
        REQUIRE(widget.setAuthoringValuesText("-10"));
        REQUIRE(app.testAddProbePin(generator.outputPinId()));
        REQUIRE(widget.result().has_value());
    }
    SECTION("unchanged definition") {
        REQUIRE(widget.updateCondition(0, generator.id(), "tones[0].power_dBm", {-20.0}));
        REQUIRE(widget.result().has_value());
    }
    SECTION("topology") {
        auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
        REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
        const fs::path path = uniqueTempPath("stale_link_export");
        ScopedRemove_test_test_flow_widget cleanup{path};
        REQUIRE_FALSE(widget.exportResult(path.string()));
        REQUIRE_FALSE(widget.result().has_value());
    }
    SECTION("condition") {
        REQUIRE(widget.updateCondition(0, generator.id(), "tones[0].power_dBm", {-10.0}));
        REQUIRE_FALSE(widget.result().has_value());
    }
    SECTION("measurement") {
        REQUIRE(widget.addMeasurement(generator.id(), 0, "peak_freq_Hz"));
        REQUIRE_FALSE(widget.result().has_value());
    }
    SECTION("Monte Carlo") {
        REQUIRE(widget.setMonteCarlo(true, 5, 1, MonteCarloSampling::Random));
        REQUIRE_FALSE(widget.result().has_value());
    }
    SECTION("circuit parameters") {
        auto state = generator.serialize();
        state["noise_temperature_K"] = 400.0;
        generator.deserialize(state);
        REQUIRE_FALSE(widget.result().has_value());
        const fs::path path = uniqueTempPath("stale_circuit_export");
        ScopedRemove_test_test_flow_widget cleanup{path};
        REQUIRE_FALSE(widget.exportResult(path.string()));
        REQUIRE(widget.run());
        REQUIRE(widget.result().has_value());
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow prepares a large Latin hypercube without blocking start",
                 "[test_flow][widget][progress]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    nlohmann::json conditions = nlohmann::json::array();
    for (int i = 0; i < 128; ++i) {
        if (i >= static_cast<int>(generator.toneCount()))
            generator.addTone(1e9 + i * 1e6, -30.0);
        conditions.push_back({{"component", generator.id()},
                              {"path", "tones[" + std::to_string(i) + "].power_dBm"},
                              {"distribution", "gaussian"},
                              {"mean", -30.0},
                              {"sigma", 1.0}});
    }
    nlohmann::json flow = {
        {"version", 1},
        {"name", "large LHS"},
        {"conditions", conditions},
        {"measure", nlohmann::json::array({nlohmann::json{
                        {"component", amplifier.id()}, {"port", 0}, {"metric", "power_dBm"}}})},
        {"monte_carlo", {{"samples", 10000}, {"seed", 77}, {"sampling", "latin_hypercube"}}}};
    const auto path = uniqueTempPath("large_lhs");
    ScopedRemove_test_test_flow_widget cleanup{path};
    writeText(path, flow.dump());
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(path.string()));
    const auto start = std::chrono::steady_clock::now();
    REQUIRE(widget.startRun());
    const auto started = std::chrono::steady_clock::now();
    widget.advanceRun();
    const auto finished = std::chrono::steady_clock::now();
    WARN("128-dimension LHS start "
         << std::chrono::duration_cast<std::chrono::microseconds>(started - start).count()
         << " us; first tick "
         << std::chrono::duration_cast<std::chrono::microseconds>(finished - started).count()
         << " us");
    REQUIRE(widget.runActive());
    REQUIRE(widget.completedRows() == 0);
    widget.cancelRun();
    REQUIRE_FALSE(widget.runActive());
    REQUIRE_FALSE(widget.result());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Test Flow preserves loaded Touchstone after external changes between slices",
                 "[test_flow][widget][sparam][progress]") {
    for (bool monte_carlo : {false, true}) {
        for (bool cancel : {false, true}) {
            RfSimulatorApp app;
            auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
            auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
            REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()));
            ScopedTempDir_test_test_flow_widget temp("external_sparam");
            const auto sparam = temp.file("gain.s2p");
            const auto flow = temp.file("flow.json");
            const std::string original =
                "# Hz S RI R 50\n1e9 0 0 0.5 0 0 0 0 0\n2e9 0 0 0.5 0 0 0 0 0\n";
            const std::string changed =
                "# Hz S RI R 50\n1e9 0 0 0.1 0 0 0 0 0\n2e9 0 0 0.1 0 0 0 0 0\n";
            writeText(sparam, original);
            amplifier.setSParamFilepath(sparam.string());
            REQUIRE(amplifier.sparamMode());
            writeText(flow, sweepFlowJson(generator.id(), amplifier.id(), monte_carlo ? 1 : 400));
            auto &widget = app.testTestFlowWidget();
            REQUIRE(widget.loadFlow(flow.string()));
            if (monte_carlo) {
                REQUIRE(widget.setMonteCarlo(true, 400, 77, MonteCarloSampling::LatinHypercube));
                Distribution distribution;
                distribution.kind = DistributionKind::Gaussian;
                distribution.mean = -30;
                distribution.sigma = 1.0;
                REQUIRE(widget.updateDistributionCondition(0, generator.id(), "tones[0].power_dBm",
                                                           distribution));
            }
            REQUIRE(widget.startRun());
            for (int tick = 0; tick < 1000 && widget.runActive() && widget.completedRows() == 0;
                 ++tick)
                widget.advanceRun();
            REQUIRE(widget.runActive());
            REQUIRE(widget.completedRows() > 0);
            writeText(sparam, changed);
            if (cancel)
                widget.cancelRun();
            else
                widget.advanceRun();
            REQUIRE(amplifier.sparamData().interpolate(1e9, 2).real() == Catch::Approx(0.5));
            if (widget.runActive())
                widget.cancelRun();
            REQUIRE_FALSE(widget.result());
        }
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: reloading changed S-parameters invalidates a passing run",
                 "[test_flow][widget][freshness][sparam]") {
    RfSimulatorApp app;
    auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
    ScopedTempDir_test_test_flow_widget temp("reload_sparam");
    const auto sparam = temp.file("gain.s2p");
    const auto flow = temp.file("flow.json");
    const auto json = temp.file("result.json");
    const auto report = temp.file("report.html");
    const std::string low = "# Hz S RI R 50\n1e9 0 0 1 0 0 0 0 0\n2e9 0 0 1 0 0 0 0 0\n";
    const std::string high = "# Hz S RI R 50\n1e9 0 0 100 0 0 0 0 0\n2e9 0 0 100 0 0 0 0 0\n";
    writeText(sparam, low);
    amplifier.setSParamFilepath(sparam.string());
    REQUIRE(amplifier.sparamMode());
    writeText(flow, sweepFlowJson(generator.id(), amplifier.id(), 1));
    auto &widget = app.testTestFlowWidget();
    REQUIRE(widget.loadFlow(flow.string()));
    REQUIRE(widget.addCheck(amplifier.id(), 0, "power_dBm", std::nullopt, -10.0));
    REQUIRE(widget.run());
    REQUIRE(widget.result()->rows[0].passed());
    amplifier.setSParamFilepath(sparam.string());
    REQUIRE(widget.result().has_value());
    writeText(sparam, high);
    REQUIRE(widget.result().has_value()); // disk alone is not the loaded circuit
    amplifier.setSParamFilepath(sparam.string());
    SECTION("panel") {
        drawFrame(widget, [] {}, [] {});
        REQUIRE_FALSE(widget.result().has_value());
    }
    SECTION("JSON export") {
        REQUIRE_FALSE(widget.exportResult(json.string()));
        REQUIRE_FALSE(fs::exists(json));
    }
    SECTION("design report") {
        std::string error;
        REQUIRE(app.exportDesignReport(report.string(), error));
        std::ifstream input(report);
        const std::string html((std::istreambuf_iterator<char>(input)), {});
        REQUIRE(html.find("No test-flow result is available") != std::string::npos);
        REQUIRE(html.find("No saved project") != std::string::npos);
        REQUIRE(html.find("Out of project root") != std::string::npos);
        REQUIRE(fs::exists(temp.file("report.dependencies.json")));
    }
    REQUIRE(widget.run());
    REQUIRE_FALSE(widget.result()->rows[0].passed());
    REQUIRE(widget.exportResult(json.string()));
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Design dependency handoff reopens and reruns using only inventoried files",
                 "[test_flow][handoff]") {
    ScopedTempDir_test_test_flow_widget source("handoff_source"), copy("handoff_copy");
    const std::string project = "receiver.rfsim";
    const std::string pack = "rf-sim-extensions/handoff/";
    const std::string definition = pack + "library/ReviewLna.json";
    const std::string dataset = pack + "library/gain.s2p";
    const std::string budget_dataset = pack + "library/budget-gain.s2p";
    const auto read = [](const fs::path &path) {
        std::ifstream stream(path, std::ios::binary);
        REQUIRE(stream.good());
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    fs::create_directories(source.file(definition).parent_path());
    writeText(
        source.file(pack + "plugin.json"),
        R"({"schema_version":1,"id":"handoff","name":"Review LNA","version":"1","kind":"data-pack","library_roots":["library"]})");
    writeText(source.file(definition), R"({"schema_version":1,"type":"amplifier",
      "part_number":"HandoffReviewLna","parameters":{"gain_dB":10,"nf_dB":2},
      "data_files":[{"type":"s_parameters","path":"budget-gain.s2p"}]})");
    writeText(source.file(dataset), "! RF Simulator provenance: synthetic placeholder\n"
                                    "# Hz S RI R 50\n1e9 0 0 3 0 0 0 0 0\n"
                                    "2e9 0 0 3 0 0 0 0 0\n");
    writeText(source.file(budget_dataset), read(source.file(dataset)));
    {
        RfSimulatorApp app;
        auto &generator = *app.testComponents().byType<SignalGeneratorEngine>().front();
        auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
        while (generator.toneCount() > 1)
            generator.removeTone(generator.toneCount() - 1);
        generator.updateTone(0, 1e9, -30.0);
        REQUIRE(app.testConnectLink(generator.outputPinId(), amplifier.inputPinId()).has_value());
        amplifier.setSParamFilepath(source.file(dataset).string());
        REQUIRE(amplifier.sparamMode());
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1e9;
        config.band_stop_Hz = 1.001e9;
        config.gain = ReceiverGainLimits{8.0, 12.0};
        config.snr = ReceiverSNRLimit{10.0, 1e6};
        config.measurement_conditions.input_level_dBm = -30.0;
        app.testSetSingleModeRequirements(config);
        auto &analyzer = app.testNetworkAnalyzerEngine();
        analyzer.setStartFrequency(config.band_start_Hz);
        analyzer.setStopFrequency(config.band_stop_Hz);
        analyzer.setPointA(generator.outputPinId());
        analyzer.setPointB(amplifier.outputPinId());
        analyzer.setPoints(2);
        auto &budget = app.testRfBudget();
        budget.point_count = 2;
        budget.stages = {{"LNA",
                          "amplifier",
                          RfBudgetStageSource::Library,
                          "HandoffReviewLna",
                          nlohmann::ordered_json::object(),
                          {RfBudgetFeed{std::nullopt, 0}}}};
        budget.outputs = {{"RX", "LNA", 0}};
        budget.modes = {{1, {}}};
        writeText(source.file("receiver-flow.json"), sweepFlowJson(generator.id(), amplifier.id()));
        REQUIRE(app.testTestFlowWidget().loadFlow(source.file("receiver-flow.json").string()));
        REQUIRE(app.saveProject(source.file(project).string()));
        REQUIRE(app.loadProject(source.file(project).string()));
        REQUIRE(app.testTestFlowWidget().run());
        REQUIRE(app.testTestFlowWidget().exportResult(source.file("flow-result.json").string()));
        std::string error;
        REQUIRE(app.exportDesignReport(source.file("review.html").string(), error));
        const auto original = read(source.file(dataset));
        writeText(source.file(dataset), "# Hz S RI R 50\n1e9 0 0 1 0 0 0 0 0\n");
        REQUIRE(app.exportDesignReport(source.file("stale.html").string(), error));
        CHECK(read(source.file("stale.html")).find("Component data changed on disk: " + dataset) !=
              std::string::npos);
        const auto stale = nlohmann::json::parse(read(source.file("stale.dependencies.json")));
        bool found_mismatch = false;
        for (const auto &file : stale.at("files")) {
            if (file.at("path") == dataset && file.contains("loaded_sha256")) {
                found_mismatch = true;
                CHECK(file.at("loaded_sha256") == simulator::sha256::hex(original));
                CHECK(file.at("loaded_sha256") != file.at("sha256"));
            }
        }
        CHECK(found_mismatch);
        writeText(source.file(dataset), original);

        // Only the budget uses this copy; placed engine and library revision stay unchanged.
        writeText(source.file(budget_dataset),
                  "# Hz S RI R 50\n1e9 0 0 1 0 0 0 0 0\n2e9 0 0 1 0 0 0 0 0\n");
        REQUIRE(app.exportDesignReport(source.file("changed-budget.html").string(), error));
        const auto changed = read(source.file("changed-budget.csv"));
        CHECK(changed.find(",Gain,Fail,") != std::string::npos);
        CHECK(changed.find(",Gain,Pass,") != std::string::npos);
        writeText(source.file(budget_dataset), original);
    }
    const auto manifest = nlohmann::json::parse(read(source.file("review.dependencies.json")));
    INFO(manifest.dump(2));
    REQUIRE(manifest.at("warnings").empty());
    bool found_definition = false;
    bool found_dataset = false;
    bool found_pack = false;
    for (const auto &file : manifest.at("files")) {
        const auto path = file.at("path").get<std::string>();
        REQUIRE_FALSE(file.at("out_of_root").get<bool>());
        REQUIRE(file.at("status") == "hashed");
        REQUIRE(file.at("sha256").get<std::string>().size() == 64);
        found_definition |= path == definition;
        found_pack |= path == pack + "plugin.json";
        if (path == dataset) {
            found_dataset = true;
            CHECK(file.at("sha256") ==
                  "8b6cc27cd59b3851697ce70c61218ef6f1d0cf7b6606b03704aac905736be654");
        }
        fs::create_directories(copy.file(path).parent_path());
        fs::copy_file(source.file(path), copy.file(path), fs::copy_options::overwrite_existing);
    }
    REQUIRE(found_definition);
    REQUIRE(found_dataset);
    REQUIRE(found_pack);
    const auto expected = read(source.file("flow-result.json"));
    const auto rows = nlohmann::json::parse(expected).at("rows");
    REQUIRE(rows.size() == 3);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto &metrics = rows.at(i).at("metrics");
        REQUIRE(metrics.size() == 1);
        const auto &metric = metrics.begin().value();
        REQUIRE(metric.at("valid") == true);
        // Whole-grid band power also integrates the thermal floor.
        CHECK(metric.at("value").get<double>() ==
              Catch::Approx(-20.457575 + 10.0 * i).margin(0.002));
    }
    fs::remove_all(source.dir);
    RfSimulatorApp reopened;
    REQUIRE(reopened.loadProject(copy.file(project).string()));
    REQUIRE(reopened.testTestFlowWidget().run());
    REQUIRE(reopened.testTestFlowWidget().exportResult(copy.file("flow-result.json").string()));
    CHECK(read(copy.file("flow-result.json")) == expected);
    std::string error;
    REQUIRE(reopened.exportDesignReport(copy.file("review.html").string(), error));
    CHECK(nlohmann::json::parse(read(copy.file("review.dependencies.json"))) == manifest);
    const auto csv = read(copy.file("review.csv"));
    CHECK(csv.find(",Gain,Pass,") != std::string::npos);
    const auto measured_section = csv.find("# Live measured Receiver Requirements\n");
    REQUIRE(measured_section != std::string::npos);
    CHECK(csv.substr(0, measured_section).find(",SNR,Pass,") != std::string::npos);
    CHECK(csv.substr(measured_section).find(",SNR,Pass,") != std::string::npos);
    CHECK(csv.substr(measured_section).find(",SNR,Not measured,") == std::string::npos);
    CHECK(csv.find(",Measured Overall,Pass,") != std::string::npos);

    // Pre-split containers read graph states and budget from the document part.
    auto disk_project = nlohmann::json::parse(read(copy.file(project)));
    const auto document = copy.file(disk_project.at("document").at("file").get<std::string>());
    const auto original_document = read(document);
    auto inline_document = nlohmann::json::parse(original_document);
    const auto budget_part = copy.file(disk_project.at("rf_budget").at("file").get<std::string>());
    inline_document["rf_budget"] = nlohmann::json::parse(read(budget_part)).at("payload");
    inline_document["graphs"][0]["state"]["components"][0]["params"]["sparam_filepath"] =
        "inactive-only.s2p";
    const auto bytes = inline_document.dump();
    const auto original_project = read(copy.file(project));
    disk_project.erase("rf_budget");
    disk_project["document"]["sha256"] = simulator::sha256::hex(bytes);
    writeText(document, bytes);
    writeText(copy.file(project), disk_project.dump());
    REQUIRE(reopened.exportDesignReport(copy.file("inline.html").string(), error));
    CHECK(read(copy.file("inline.html")).find("Missing component data: inactive-only.s2p") !=
          std::string::npos);
    writeText(document, original_document);
    writeText(copy.file(project), original_project);

    // A hard-link alias is not the path the project will reopen.
    fs::create_hard_link(copy.file("receiver-flow.json"), copy.file("alias-flow.json"));
    REQUIRE(reopened.testTestFlowWidget().loadFlow(copy.file("alias-flow.json").string()));
    REQUIRE(reopened.exportDesignReport(copy.file("alias.html").string(), error));
    const auto alias = nlohmann::json::parse(read(copy.file("alias.dependencies.json")));
    bool found_saved_flow = false, found_selected_flow = false;
    for (const auto &file : alias.at("files")) {
        if (file.at("role") != "test flow")
            continue;
        found_saved_flow |= file.at("path") == "receiver-flow.json";
        found_selected_flow |= file.at("path") == "alias-flow.json";
    }
    CHECK(found_saved_flow);
    CHECK(found_selected_flow);
    REQUIRE(reopened.testTestFlowWidget().loadFlow(copy.file("receiver-flow.json").string()));

    REQUIRE(fs::remove(copy.file(dataset)));
    REQUIRE(reopened.exportDesignReport(copy.file("missing.html").string(), error));
    CHECK(read(copy.file("missing.html")).find("Missing component data: " + dataset) !=
          std::string::npos);

    // The loaded definition and the edited disk definition can refer to different files.
    const std::string replacement = pack + "library/replacement.s2p";
    auto edited_definition = nlohmann::json::parse(read(copy.file(definition)));
    edited_definition["data_files"][0]["path"] = "replacement.s2p";
    writeText(copy.file(definition), edited_definition.dump());
    writeText(copy.file("receiver-flow.json"), "{\"version\":1}");
    REQUIRE(reopened.exportDesignReport(copy.file("edited.html").string(), error));
    const auto edited = read(copy.file("edited.html"));
    CHECK(edited.find("Component definition changed on disk") != std::string::npos);
    CHECK(edited.find("Missing component data: " + replacement) != std::string::npos);
    CHECK(edited.find("Cannot load test flow") != std::string::npos);
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "Report identifies replaced amplifier intercept files used by cached flows",
                 "[test_flow][handoff]") {
    const bool ampf = GENERATE(true, false);
    ScopedTempDir_test_test_flow_widget temp(ampf ? "ampf_drift" : "amp_drift");
    const std::string model = ampf ? "gain.ampf" : "gain.amp";
    const auto text = [ampf](const std::string &oip3) {
        if (ampf)
            return "# amp-f v1\nDEVICE TEST\n# COLUMNS: OIP3_dBm\nBEGIN\n1000 " + oip3 + "\n1300 " +
                   oip3 + "\nEND\n";
        return "S RI R 50\nFREQ GHZ\n1.0 0.5 0.0 2.0 0.0 0.0 0.0 0.3 0.0\n"
               "OIP3 dBm\nFREQ GHZ\n" +
               oip3 + "\n";
    };
    RfSimulatorApp app;
    auto &gen = *app.testComponents().byType<SignalGeneratorEngine>().front();
    auto &amp = *app.testComponents().byType<AmplifierEngine>().front();
    while (gen.toneCount() > 1)
        gen.removeTone(gen.toneCount() - 1);
    gen.updateTone(0, 1e9, -30.0);
    amp.setGain_dB(10.0);
    amp.setEnableNonlinear(true);
    writeText(temp.file(model), text("40"));
    if (ampf)
        amp.setAmpfFilepath(temp.file(model).string());
    else
        amp.setAmpFilepath(temp.file(model).string());
    REQUIRE(app.testConnectLink(gen.outputPinId(), amp.inputPinId()).has_value());
    writeText(temp.file("flow.json"), sweepFlowJson(gen.id(), amp.id()));
    REQUIRE(app.testTestFlowWidget().loadFlow(temp.file("flow.json").string()));
    REQUIRE(app.saveProject(temp.file("receiver.rfsim").string()));
    REQUIRE(app.loadProject(temp.file("receiver.rfsim").string()));
    auto &flow = app.testTestFlowWidget();
    REQUIRE(flow.run());
    const auto before = flow.result()->rows.back().metrics.front().value;
    writeText(temp.file(model), text("3"));
    std::string error;
    REQUIRE(app.exportDesignReport(temp.file("review.html").string(), error));
    std::ifstream stream(temp.file("review.dependencies.json"));
    const auto manifest = nlohmann::json::parse(stream);
    bool matched = false;
    for (const auto &file : manifest.at("files")) {
        if (file.at("path") == model && file.contains("loaded_sha256")) {
            matched = true;
            CHECK(file.at("loaded_sha256") == simulator::sha256::hex(text("40")));
            CHECK(file.at("sha256") == simulator::sha256::hex(text("3")));
        }
    }
    CHECK(matched);
    std::ifstream html_file(temp.file("review.html"));
    const std::string html(std::istreambuf_iterator<char>(html_file), {});
    CHECK(html.find("Component data changed on disk: " + model) != std::string::npos);
    REQUIRE(app.loadProject(temp.file("receiver.rfsim").string()));
    REQUIRE(flow.run());
    CHECK(std::abs(flow.result()->rows.back().metrics.front().value - before) > 2.0);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a distribution condition and Monte Carlo settings run",
                 "[test_flow][widget][monte_carlo]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();

    REQUIRE(widget.newFlowFromCircuit());
    REQUIRE(widget.setMonteCarlo(true, 25, 77, MonteCarloSampling::LatinHypercube));
    CHECK(widget.monteCarlo().enabled);
    CHECK(widget.monteCarlo().samples == 25);
    CHECK(widget.monteCarlo().seed == 77);

    Distribution distribution;
    distribution.kind = DistributionKind::Gaussian;
    distribution.mean = -20.0;
    distribution.sigma = 1.0;
    widget.setAuthoringComponent(generator.id());
    REQUIRE(widget.setAuthoringPath("tones[0].power_dBm"));
    REQUIRE(widget.setAuthoringDistribution(DistributionKind::Gaussian, "-20", "1", "", ""));
    // The values field is empty for a distribution, so the form must not try to
    // parse it as a value list.
    REQUIRE(widget.commitAuthoringForm());

    const TestFlowWidget::FlowPreview state = widget.preview();
    REQUIRE(state.loaded);
    REQUIRE(state.conditions.size() == 1);
    CHECK(state.conditions[0].sampled);
    CHECK(state.expected_rows == 25);
    CHECK(state.issues.empty());

    REQUIRE(widget.run());
    const std::optional<FlowResult> &result = widget.result();
    REQUIRE(result.has_value());
    REQUIRE(result->ok);
    REQUIRE(result->rows.size() == 25);
    for (size_t i = 0; i < result->rows.size(); ++i)
        CHECK(result->rows[i].sample == i);
    const nlohmann::json json = result->toJson();
    REQUIRE(json.contains("statistics"));
    CHECK(json["statistics"]["rows"] == 25);
    CHECK(json["rows"][0].contains("sample"));

    // The result view draws a summary table, histograms, and the scatter plot.
    drawFrame(widget, [] {}, [] {});
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: Monte Carlo settings refuse invalid transitions",
                 "[test_flow][widget][monte_carlo]") {
    RfSimulatorApp app;
    SignalGeneratorEngine &generator =
        *app.testComponents().byType<SignalGeneratorEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();

    REQUIRE(widget.newFlowFromCircuit());
    Distribution distribution;
    distribution.kind = DistributionKind::Uniform;
    distribution.has_min = true;
    distribution.min = -21.0;
    distribution.has_max = true;
    distribution.max = -19.0;

    // A distribution cannot be authored before the flow is sampled; the refusal
    // is the harness's own explanation, not a second rule.
    CHECK_FALSE(
        widget.addDistributionCondition(generator.id(), "tones[0].power_dBm", distribution));
    CHECK(widget.statusMessage().find("monte_carlo") != std::string::npos);

    REQUIRE(widget.setMonteCarlo(true, 0, 1, MonteCarloSampling::Random));
    CHECK(widget.monteCarlo().samples == 1); // clamped into the valid range
    REQUIRE(widget.addDistributionCondition(generator.id(), "tones[0].power_dBm", distribution));
    CHECK_FALSE(widget.setMonteCarlo(false, 0, 0, MonteCarloSampling::Random));
    CHECK(widget.monteCarlo().enabled);

    // The authoring form's distribution text rejects an incomplete Gaussian.
    widget.setAuthoringComponent(generator.id());
    REQUIRE(widget.setAuthoringPath("tones[0].power_dBm"));
    CHECK_FALSE(widget.setAuthoringDistribution(DistributionKind::Gaussian, "", "1.0", "", ""));
    CHECK(widget.authoringDistributionKind() == DistributionKind::Gaussian);
}

// ---------------------------------------------------------------------------
// The container's flow selection (TRS-99 follow-up 7): a project saved with
// a selected flow restores that selection on reopen — in a fresh app, so the
// selection can only have come from the container — resolved against the
// project's current folder. A project that saved no flows leaves the panel's
// selection alone (the retention contract resetAfterCircuitReload documents).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: reopening a project restores its selected flow",
                 "[test_flow][widget][persistence]") {
    ScopedTempDir_test_test_flow_widget tree("restore");
    const auto flow_dir = tree.file("flows");
    std::error_code ec;
    fs::create_directories(flow_dir, ec);
    REQUIRE_FALSE(ec);
    const auto flow = flow_dir / "sweep.json";
    const auto project = tree.file("p.rfsim");

    RfSimulatorApp app1;
    const auto generators = app1.testComponents().byType<SignalGeneratorEngine>();
    const auto amplifiers = app1.testComponents().byType<AmplifierEngine>();
    REQUIRE_FALSE(generators.empty());
    REQUIRE_FALSE(amplifiers.empty());
    writeText(flow, sweepFlowJson(generators.front()->id(), amplifiers.front()->id()));
    REQUIRE(app1.testTestFlowWidget().loadFlow(flow.string()));
    REQUIRE(app1.saveProject(project.string()));

    // The saved manifest carries the panel's selection as a project-relative
    // path — the app-level push from the widget.
    const auto manifest = nlohmann::json::parse(readText(project));
    REQUIRE(manifest.contains("flows"));
    REQUIRE(manifest["flows"].is_array());
    REQUIRE(manifest["flows"].size() == 1);
    CHECK(manifest["flows"][0]["file"].get<std::string>() == "flows/sweep.json");
    CHECK_FALSE(manifest["flows"][0].contains("non_portable"));

    // A fresh app starts with no selection: what the load leaves selected
    // can only have come from the container.
    RfSimulatorApp app2;
    REQUIRE(app2.testTestFlowWidget().selectedPath().empty());
    REQUIRE(app2.loadProject(project.string()));
    TestFlowWidget &restored = app2.testTestFlowWidget();
    CHECK(fs::equivalent(fs::path(restored.selectedPath()), flow));
    CHECK(restored.loadState().ok);

    SECTION("a selection made in the panel is replaced by the stored one") {
        const auto other = tree.file("other.json");
        writeText(other, sweepFlowJson(generators.front()->id(), amplifiers.front()->id()));
        REQUIRE(restored.loadFlow(other.string()));
        REQUIRE(fs::equivalent(fs::path(restored.selectedPath()), other));
        REQUIRE(app2.loadProject(project.string()));
        CHECK(fs::equivalent(fs::path(restored.selectedPath()), flow));
    }

    SECTION("a relocated project resolves its stored flow in the new folder") {
        // The stored path is relative: copying manifest, sidecar, and flow
        // to a new folder must resolve the selection there — an unresolved
        // or old-absolute stored path would still find the old file.
        ScopedTempDir_test_test_flow_widget moved("restore_moved");
        const auto moved_project = moved.file("p.rfsim");
        fs::copy(project, moved_project);
        fs::copy(tree.file("p.rfsim.parts"), moved.file("p.rfsim.parts"),
                 fs::copy_options::recursive);
        fs::copy(flow_dir, moved.file("flows"), fs::copy_options::recursive);
        const fs::path moved_flow = moved.file("flows") / "sweep.json";
        REQUIRE(fs::exists(moved_flow));

        RfSimulatorApp app3;
        REQUIRE(app3.loadProject(moved_project.string()));
        TestFlowWidget &relocated = app3.testTestFlowWidget();
        CHECK(fs::equivalent(fs::path(relocated.selectedPath()), moved_flow));
        CHECK_FALSE(fs::equivalent(fs::path(relocated.selectedPath()), flow));
        CHECK(relocated.loadState().ok);
    }

    SECTION("a project that saved no flows keeps the panel's selection") {
        ScopedTempDir_test_test_flow_widget plain("restore_plain");
        const auto plain_project = plain.file("q.rfsim");
        RfSimulatorApp app3;
        REQUIRE(app3.saveProject(plain_project.string()));
        CHECK_FALSE(nlohmann::json::parse(readText(plain_project)).contains("flows"));
        REQUIRE(app3.testTestFlowWidget().loadFlow(flow.string()));
        REQUIRE(app3.loadProject(plain_project.string()));
        CHECK(fs::equivalent(fs::path(app3.testTestFlowWidget().selectedPath()), flow));
    }
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a restored selection survives a missing flow file and states "
                 "the error",
                 "[test_flow][widget][persistence]") {
    ScopedTempDir_test_test_flow_widget tree("restore_missing");
    const auto flow = tree.file("sweep.json");
    const auto project = tree.file("p.rfsim");

    RfSimulatorApp app1;
    const auto generators = app1.testComponents().byType<SignalGeneratorEngine>();
    const auto amplifiers = app1.testComponents().byType<AmplifierEngine>();
    REQUIRE_FALSE(generators.empty());
    REQUIRE_FALSE(amplifiers.empty());
    writeText(flow, sweepFlowJson(generators.front()->id(), amplifiers.front()->id()));
    REQUIRE(app1.testTestFlowWidget().loadFlow(flow.string()));
    REQUIRE(app1.saveProject(project.string()));
    REQUIRE(fs::exists(flow));
    std::error_code ec;
    fs::remove(flow, ec);
    REQUIRE_FALSE(ec);

    // The selection is restored even when the file has moved away: the
    // panel states the load failure instead of silently dropping it.
    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(project.string()));
    TestFlowWidget &widget = app2.testTestFlowWidget();
    CHECK(widget.selectedPath() == flow.string());
    CHECK_FALSE(widget.loadState().ok);
    CHECK_FALSE(widget.statusMessage().empty());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: restoring a flow selection does not dirty the project or enter "
                 "checkpoints",
                 "[test_flow][widget][persistence]") {
    ScopedTempDir_test_test_flow_widget tree("restore_clean");
    const auto flow = tree.file("sweep.json");
    const auto project = tree.file("p.rfsim");

    RfSimulatorApp app1;
    const auto generators = app1.testComponents().byType<SignalGeneratorEngine>();
    const auto amplifiers = app1.testComponents().byType<AmplifierEngine>();
    REQUIRE_FALSE(generators.empty());
    REQUIRE_FALSE(amplifiers.empty());
    writeText(flow, sweepFlowJson(generators.front()->id(), amplifiers.front()->id()));
    REQUIRE(app1.testTestFlowWidget().loadFlow(flow.string()));
    REQUIRE(app1.saveProject(project.string()));

    RfSimulatorApp app2;
    REQUIRE(app2.loadProject(project.string()));
    CHECK_FALSE(app2.isDirty());
    // The selection is storage state: the logical document — and every agent
    // checkpoint built from the same toJson() — carries no flows key.
    CHECK_FALSE(app2.testProjectSerializer().toJson({std::nullopt, false}).contains("flows"));
}

// ---------------------------------------------------------------------------
TEST_CASE("TestFlowWidget: flowPortabilityNote names an outside flow and stays silent inside",
          "[test_flow][widget]") {
    ScopedTempDir_test_test_flow_widget tree("portability");
    ScopedTempDir_test_test_flow_widget outside("portability_out");
    const std::string project = tree.file("p.rfsim").string();
    const std::string inside_flow = (tree.file("flows") / "sweep.json").string();
    const std::string outside_flow = outside.file("sweep.json").string();

    // Nothing to judge without both paths.
    CHECK(flowPortabilityNote("", outside_flow).empty());
    CHECK(flowPortabilityNote(project, "").empty());

    // Inside the project folder: no note.
    CHECK(flowPortabilityNote(project, inside_flow).empty());

    // Outside: the note names the file and the relocatability consequence.
    const std::string note = flowPortabilityNote(project, outside_flow);
    CHECK_FALSE(note.empty());
    CHECK(note.find(outside_flow) != std::string::npos);
    CHECK(note.find("not relocatable") != std::string::npos);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a band edit replaces the row in place and keeps its check",
                 "[test_flow][widget][panel][authoring][measurement][edit]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();
    const std::string ref = metricRef(id, 0, "in_band_noise_dBm");

    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", std::nullopt, -100.0));

    // Same metric reference: the target is unchanged, so the check is not lost.
    REQUIRE_FALSE(widget.checkLossForMeasurementEdit(0, id, 0, "in_band_noise_dBm").has_value());
    REQUIRE(widget.updateMeasurement(0, id, 0, "in_band_noise_dBm", 1.5e9, 2.5e9, std::nullopt));
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].band_start_Hz == 1.5e9);
    REQUIRE(widget.spec().measure[0].band_stop_Hz == 2.5e9);
    REQUIRE(widget.spec().checks.size() == 1);
    REQUIRE(widget.spec().checks[0].metric_ref == ref);
    REQUIRE(widget.spec().checks[0].max == -100.0);
    REQUIRE(widget.preview().runnable);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: a target change that would drop a check needs confirmation",
                 "[test_flow][widget][panel][authoring][measurement][edit]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();
    const std::string ref = metricRef(id, 0, "in_band_noise_dBm");

    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", std::nullopt, -100.0));

    // The loss is named before anything is written.
    REQUIRE(widget.checkLossForMeasurementEdit(0, id, 0, "power_dBm") == ref);
    REQUIRE_FALSE(
        widget.updateMeasurement(0, id, 0, "power_dBm", std::nullopt, std::nullopt, std::nullopt));
    REQUIRE(widget.spec().measure[0].metric == "in_band_noise_dBm");
    REQUIRE(widget.spec().checks.size() == 1);

    // Confirmed, the row and its check change together.
    REQUIRE(widget.updateMeasurement(0, id, 0, "power_dBm", std::nullopt, std::nullopt,
                                     std::nullopt, true));
    REQUIRE(widget.spec().measure[0].metric == "power_dBm");
    REQUIRE(widget.spec().checks.empty());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(
    ImGuiFixture_test_test_flow_widget,
    "TestFlowWidget: an edit onto another row's reading is refused, its own target is not",
    "[test_flow][widget][panel][authoring][measurement][edit][failure]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();

    REQUIRE(widget.addMeasurement(id, 0, "power_dBm"));
    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));

    REQUIRE_FALSE(
        widget.updateMeasurement(1, id, 0, "power_dBm", std::nullopt, std::nullopt, std::nullopt));
    REQUIRE(widget.spec().measure[1].metric == "in_band_noise_dBm");
    REQUIRE(widget.spec().measure[1].band_start_Hz == 1.0e9);

    // Keeping its own reading while moving the band is not a duplicate.
    REQUIRE(widget.updateMeasurement(1, id, 0, "in_band_noise_dBm", 3.0e9, 4.0e9, std::nullopt));
    REQUIRE(widget.spec().measure[1].band_start_Hz == 3.0e9);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(
    ImGuiFixture_test_test_flow_widget,
    "TestFlowWidget: the measurement form prefills a row exactly and commits it in place",
    "[test_flow][widget][panel][authoring][measurement][edit]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();

    // Awkward values: the form must reproduce them bit for bit on an unchanged commit.
    const double start = 1.2345678901e9;
    const double stop = 2.0e9 + 0.1234;
    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", start, stop));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", -100.5, std::nullopt));

    REQUIRE(widget.beginEditingMeasurement(0));
    REQUIRE(widget.authoringMeasurementEditIndex() == 0);
    REQUIRE(std::stod(widget.authoringMeasurementBandStartText()) == start);
    REQUIRE(widget.authoringCheckMinText() == "-100.5");
    REQUIRE(widget.authoringCheckMaxText().empty());
    REQUIRE(widget.setAuthoringCheckLimits("-95.25", "-80"));
    REQUIRE(widget.commitAuthoringCheck());
    REQUIRE(widget.spec().checks.size() == 1);
    REQUIRE(widget.spec().checks[0].metric_ref == metricRef(id, 0, "in_band_noise_dBm"));
    REQUIRE(widget.spec().checks[0].min == -95.25);
    REQUIRE(widget.spec().checks[0].max == -80.0);

    REQUIRE(widget.commitAuthoringMeasurement());
    REQUIRE(widget.authoringMeasurementEditIndex() == -1);
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].band_start_Hz == start);
    REQUIRE(widget.spec().measure[0].band_stop_Hz == stop);
    REQUIRE(widget.spec().checks.size() == 1);
    REQUIRE(widget.spec().checks[0].min == -95.25);

    // A band typed into the form lands on the same row, with its check.
    REQUIRE(widget.beginEditingMeasurement(0));
    REQUIRE(widget.setAuthoringMeasurementBand("3.0e9", "4.0e9"));
    REQUIRE(widget.commitAuthoringMeasurement());
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].band_start_Hz == 3.0e9);
    REQUIRE(widget.spec().checks.size() == 1);
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the form holds a target-changing edit until the author confirms",
                 "[test_flow][widget][panel][authoring][measurement][edit][failure]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();

    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", std::nullopt, -100.0));

    REQUIRE(widget.beginEditingMeasurement(0));
    widget.setAuthoringMeasurement(id, 0, "power_dBm");
    REQUIRE(widget.setAuthoringMeasurementBand("", ""));
    REQUIRE_FALSE(widget.commitAuthoringMeasurement());
    REQUIRE(widget.authoringMeasurementEditIndex() == 0);
    REQUIRE(widget.spec().measure[0].metric == "in_band_noise_dBm");
    REQUIRE(widget.spec().checks.size() == 1);

    REQUIRE(widget.commitAuthoringMeasurement(true));
    REQUIRE(widget.authoringMeasurementEditIndex() == -1);
    REQUIRE(widget.spec().measure[0].metric == "power_dBm");
    REQUIRE(widget.spec().checks.empty());
}

// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: the edit follows its row when an earlier row is removed",
                 "[test_flow][widget][panel][authoring][measurement][edit]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();

    REQUIRE(widget.addMeasurement(id, 0, "power_dBm"));
    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));

    REQUIRE(widget.beginEditingMeasurement(1));
    REQUIRE(widget.removeMeasurement(0));
    REQUIRE(widget.authoringMeasurementEditIndex() == 0);
    REQUIRE(widget.setAuthoringMeasurementBand("3.0e9", "4.0e9"));
    REQUIRE(widget.commitAuthoringMeasurement());
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().measure[0].metric == "in_band_noise_dBm");
    REQUIRE(widget.spec().measure[0].band_start_Hz == 3.0e9);

    // Removing the edited row itself ends the edit.
    REQUIRE(widget.beginEditingMeasurement(0));
    REQUIRE(widget.removeMeasurement(0));
    REQUIRE(widget.authoringMeasurementEditIndex() == -1);
}
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: removing a checked measurement waits for confirmation",
                 "[test_flow][widget][panel][authoring][measurement][delete]") {
    RfSimulatorApp app;
    AmplifierEngine &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    TestFlowWidget &widget = app.testTestFlowWidget();
    const int id = amplifier.id();

    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm", 1.0e9, 2.0e9));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", std::nullopt, -100.0));
    REQUIRE(widget.addMeasurement(id, 0, "power_dBm"));

    // A row without a check goes at once.
    REQUIRE(widget.requestMeasurementRemoval(1));
    REQUIRE_FALSE(widget.measurementRemovalPending());
    REQUIRE(widget.spec().measure.size() == 1);

    // A checked row is only held: nothing changes until the author confirms.
    REQUIRE(widget.requestMeasurementRemoval(0));
    REQUIRE(widget.measurementRemovalPending());
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE(widget.spec().checks.size() == 1);

    widget.cancelMeasurementRemoval();
    REQUIRE_FALSE(widget.measurementRemovalPending());
    REQUIRE(widget.spec().measure.size() == 1);
    REQUIRE_FALSE(widget.confirmMeasurementRemoval());

    REQUIRE(widget.requestMeasurementRemoval(0));
    REQUIRE(widget.confirmMeasurementRemoval());
    REQUIRE(widget.spec().measure.empty());
    REQUIRE(widget.spec().checks.empty());
}

TEST_CASE_METHOD(ImGuiFixture_test_test_flow_widget,
                 "TestFlowWidget: changing a measurement target does not reuse check limits",
                 "[test_flow][widget][measurement][check_target]") {
    RfSimulatorApp app;
    auto &amplifier = *app.testComponents().byType<AmplifierEngine>().front();
    auto &widget = app.testTestFlowWidget();
    const int id = amplifier.id();
    REQUIRE(widget.addMeasurement(id, 0, "in_band_noise_dBm"));
    REQUIRE(widget.addMeasurement(id, 0, "peak_freq_Hz"));
    REQUIRE(widget.addCheck(id, 0, "in_band_noise_dBm", std::nullopt, -100.0));
    REQUIRE(widget.addCheck(id, 0, "peak_freq_Hz", 1e9, std::nullopt));
    REQUIRE(widget.beginEditingMeasurement(0));
    REQUIRE(widget.authoringCheckMaxText() == "-100");
    widget.setAuthoringMeasurement(id, 0, "peak_freq_Hz");
    CHECK(widget.authoringCheckMinText().empty());
    CHECK(widget.authoringCheckMaxText().empty());
    CHECK_FALSE(widget.commitAuthoringCheck());
    REQUIRE(widget.spec().checks.size() == 2);
    CHECK(widget.spec().checks[1].min == 1e9);
    CHECK_FALSE(widget.spec().checks[1].has_max);
    CHECK(widget.spec().checks[0].max == -100.0);
}

#include "agent_endpoint.h"
#include "agent_host.h"
#include "agent_panel_widget.h"
#include "agent_server.h"
#include "amplifier_engine.h"
#include "app.h"
#include "app_agent_host.h"
#include "circuit_runtime.h"
#include "component_type_registry.h"
#include "design_report.h"
#include "file_dialog_service.h"
#include "graph_editor_actions.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "node_graph_widget.h"
#include "signal_generator_engine.h"
#include "splitter4_engine.h"
#include "test_temp_paths.h"

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using nlohmann::json;
using nlohmann::ordered_json;
namespace fs = std::filesystem;

namespace {

// -----------------------------------------------------------------------
// ImGuiFixture_test_agent_app — bare ImGui/ImPlot/ImNodes context with font atlas built
// and a usable 1200×800 display.
// -----------------------------------------------------------------------
struct ImGuiFixture_test_agent_app {
    ImGuiFixture_test_agent_app() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int w = 0, h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    }
    ~ImGuiFixture_test_agent_app() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// -----------------------------------------------------------------------
// runFrame — one headless ImGui frame: NewFrame, callback, Render.
// -----------------------------------------------------------------------
void runFrame(const std::function<void()> &fn) {
    ImGui::NewFrame();
    fn();
    ImGui::Render();
}

// -----------------------------------------------------------------------
// logCount — number of log entries at |level| whose message contains
// |substr|.  Convenience for asserting log output.
// -----------------------------------------------------------------------
std::size_t logCount(Level level, const std::string &substr) {
    std::size_t n = 0;
    for (const auto &e : LoggerCore::instance().entries())
        if (e.level == level && e.message.find(substr) != std::string::npos)
            ++n;
    return n;
}

// -----------------------------------------------------------------------
// AgentFixture — shared fixture for app-level agent tests.
//
// Provides a live CircuitRuntime, a NodeGraphWidget that draws over it,
// and an AppAgentHost wired to both.  Log is cleared on construction so
// every test starts with a clean slate.
// -----------------------------------------------------------------------
struct AgentFixture : ImGuiFixture_test_agent_app {
    CircuitRuntime runtime;
    NodeGraphWidget widget;
    AppAgentHost host;

    AgentFixture()
        : widget(runtime.graph(), NodeGraphWidgetActions{}),
          host(widget, {[]() -> json { return json::object(); },
                        []() -> std::optional<std::string> { return "test"; }}) {
        LoggerCore::instance().clear();
    }

    // addComponent — convenience: create a component through the runtime
    // and return its graph node id.
    int addComponent(std::string_view type) {
        const auto *desc = ComponentTypeRegistry::instance().find(type);
        REQUIRE(desc != nullptr);
        auto *comp = runtime.createComponent(desc->create);
        REQUIRE(comp != nullptr);
        return comp->graphNodeId();
    }
};

// -----------------------------------------------------------------------
// AppFixture_test_agent_app — shared fixture for app-level RfSimulatorApp agent tests.
//
// Provides a temp directory per process for scratch files, a canned
// short-timeout AgentServerConfig, and a shared-fake-clock helper.
// -----------------------------------------------------------------------
struct AppFixture_test_agent_app : ImGuiFixture_test_agent_app {
    RfSimulatorApp app;
    fs::path temp_dir;

    // Fake clock for deterministic timing.
    struct FakeClock {
        std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
        void advance(std::chrono::milliseconds ms) { t += ms; }
    };
    std::shared_ptr<FakeClock> clock;

    AppFixture_test_agent_app()
        : temp_dir(fs::temp_directory_path() / ("agent_app_" + test_temp_paths::processTag())) {
        fs::create_directories(temp_dir);
        std::string error;
        if (!ensurePrivateDirectory(temp_dir / "private", &error))
            throw std::runtime_error("Failed to ensure private agent endpoint directory: " + error);
        clock = std::make_shared<FakeClock>();
        LoggerCore::instance().clear();
    }

    ~AppFixture_test_agent_app() {
        if (auto *server = app.testAgentServer())
            server->stop();
        std::error_code ec;
        fs::remove_all(temp_dir, ec);
    }

    fs::path makePath(const std::string &name) const { return temp_dir / name; }

    // Endpoint path for a test agent server.
    fs::path endpointPath() const { return makePath("private") / "agent_endpoint.json"; }

    // Server config with the fake clock and conservative timeouts.
    AgentServerConfig serverConfig() const {
        AgentServerConfig cfg;
        cfg.endpoint_file = endpointPath();
        cfg.app_version = "test";
        cfg.pump_budget = std::chrono::milliseconds(8);
        cfg.park_timeout = std::chrono::milliseconds(50);
        cfg.hello_timeout = std::chrono::milliseconds(100);
        return cfg;
    }

    // Server config with fake clock injected for deterministic timing.
    AgentServerConfig timedConfig() {
        auto c = serverConfig();
        auto shared = clock;
        c.now = [shared]() { return shared->t; };
        return c;
    }

    void writeText(const fs::path &path, const std::string &text) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }
};

bool waitFor(const std::function<bool()> &predicate,
             std::chrono::milliseconds timeout = std::chrono::milliseconds(2000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

// A blocking-op backend standing in for a native dialog: the op returns the
// chosen paths immediately, so service.busy() holds from the request until
// the delivering pump() runs, all on this thread.
class ImmediateFileDialogBackend : public FileDialogBackend {
  public:
    std::vector<std::string> chosen{"picked.rfsim"};

    std::vector<std::string> openFile(const std::string &,
                                      const std::vector<std::string> &) override {
        return chosen;
    }
    std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                      const std::string &) override {
        return {};
    }
    std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
        return {};
    }
};

} // namespace
TEST_CASE("Issue report environment summary contains only version and build metadata",
          "[issue_report]") {
    const std::string summary = RfSimulatorApp::testIssueEnvironmentSummary();
    CHECK(summary.find("TRS version: " + appVersion()) != std::string::npos);
#ifdef _WIN32
    CHECK(summary.find("OS: Windows") != std::string::npos);
#elif defined(__APPLE__)
    CHECK(summary.find("OS: macOS") != std::string::npos);
#else
    CHECK(summary.find("OS: Linux") != std::string::npos);
#endif
    const std::string build_config = APP_BUILD_CONFIG;
    if (build_config.empty()) {
        CHECK(summary.find("Build config: ") == std::string::npos);
    } else {
        CHECK(summary.find("Build config: " + build_config) != std::string::npos);
    }
    CHECK(summary.find("Compiler: ") != std::string::npos);
    CHECK(std::count(summary.begin(), summary.end(), '\n') == (build_config.empty() ? 3 : 4));
}

TEST_CASE("AppAgentHost::appModalOpen() reports a native file dialog", "[agent_app]") {
    AgentFixture fixture;
    ImmediateFileDialogBackend backend;
    FileDialogService service(std::make_unique<ImmediateFileDialogBackend>());
    fixture.host.setFileDialogService(&service);

    CHECK_FALSE(fixture.host.appModalOpen());
    CHECK(service.requestOpenFile("Open Project", {"*.rfsim"}, [](std::vector<std::string>) {}));
    CHECK(service.busy());
    // The dialog is open: the host reports modal before any pump delivers.
    CHECK(fixture.host.appModalOpen());

    // Delivery clears both states. The immediate op may not have finished
    // when the first pump runs, so pump until the result is delivered.
    REQUIRE(waitFor([&] {
        service.pump();
        return !service.busy();
    }));
    CHECK_FALSE(service.busy());
    CHECK_FALSE(fixture.host.appModalOpen());
}

TEST_CASE("Inspector Browse completion applies the picked path to the right component",
          "[agent_app][file_dialog]") {
    // Two new components so the component id (100+) and the graph node id
    // (1+) diverge: the completion must re-resolve through the graph-node-id
    // space, not the component id space.
    AppFixture_test_agent_app fixture;
    ImmediateFileDialogBackend backend;
    FileDialogService service(std::make_unique<ImmediateFileDialogBackend>());
    fixture.app.testInspectorPanel().setFileDialogService(&service);

    auto amps_before = fixture.app.testComponents().byType<AmplifierEngine>();
    const auto r = fixture.app.testAgentCall(
        "circuit_edit",
        ordered_json{
            {"epoch", fixture.app.testProjectEpoch()},
            {"ops", ordered_json::array({
                        ordered_json{{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}},
                        ordered_json{{"op", "add"}, {"ref", "amp2"}, {"type", "amplifier"}},
                    })}});
    REQUIRE_FALSE(r.is_error);

    auto amps = fixture.app.testComponents().byType<AmplifierEngine>();
    REQUIRE(amps.size() == amps_before.size() + 2);
    auto *amp = amps[amps_before.size()];
    REQUIRE(amp->id() != amp->graphNodeId());

    fixture.app.testInspectorPanel().browseSparamFile(*amp);
    CHECK(service.busy());
    // The worker may not have finished yet; pump until the result delivers.
    REQUIRE(waitFor([&] {
        service.pump();
        return !service.busy();
    }));
    CHECK(amp->sparamFilepath() == "picked.rfsim");
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Splitter4 Browse retries a bad file and ignores stale completions",
                 "[agent_app][file_dialog][splitter4]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto backend = std::make_unique<ImmediateFileDialogBackend>();
    auto *picker = backend.get();
    FileDialogService service(std::move(backend));
    auto &inspector = app.testInspectorPanel();
    inspector.setFileDialogService(&service);
    auto *splitter = dynamic_cast<Splitter4Engine *>(app.testCreateComponent("splitter_1to4", 100));
    REQUIRE(splitter);
    const int node_id = splitter->graphNodeId();
    splitter->setSParamMode(true);

    ImVec2 browse_position;
    const auto draw = [&] {
        runFrame([&] {
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({1100, 300});
            ImGui::Begin("Passive Picker");
            inspector.drawSplitter4Properties(*splitter, 0);
            if (splitter->sparamFilepath().empty()) {
                CHECK(ImGui::GetItemID() == ImGui::GetID("Browse##split4_sparam"));
                browse_position = ImGui::GetItemRectMin();
                browse_position.x += 3;
                browse_position.y += 3;
            }
            ImGui::End();
        });
    };
    const auto clickBrowse = [&] {
        auto &io = ImGui::GetIO();
        io.AddMousePosEvent(browse_position.x, browse_position.y);
        draw();
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMouseButtonEvent(0, false);
        draw();
        REQUIRE(service.busy());
    };
    const auto complete = [&] {
        REQUIRE(waitFor([&] {
            service.pump();
            return !service.busy();
        }));
        app.testFlushWidgetEdit();
    };

    draw();
    const auto initial_undo_count = app.testEditorCommands().undoCount();
    const auto initial_revision = app.projectRevision();
    picker->chosen.clear();
    clickBrowse();
    complete();
    CHECK(app.projectRevision() == initial_revision);

    const auto missing = makePath("missing.s5p").string();
    picker->chosen = {missing};
    clickBrowse();
    complete();
    CHECK(splitter->sparamFilepath() == missing);
    CHECK_FALSE(splitter->sparamMode());
    CHECK(app.testEditorCommands().undoCount() == initial_undo_count + 1);

    const auto wrong_ports = makePath("wrong.s3p");
    writeText(wrong_ports, "# Hz S RI R 50\n1000000 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
    picker->chosen = {wrong_ports.string()};
    clickBrowse();
    complete();
    CHECK(splitter->sparamFilepath() == wrong_ports.string());
    CHECK_FALSE(splitter->sparamMode());
    CHECK(app.testEditorCommands().undoCount() == initial_undo_count + 2);

    const auto valid = makePath("valid.s5p");
    std::string data = "# Hz S RI R 50\n1000000";
    for (int pair = 0; pair < 25; ++pair)
        data += " 0 0";
    writeText(valid, data + "\n");
    picker->chosen = {valid.string()};
    clickBrowse();
    complete();
    CHECK(splitter->sparamLoaded());
    CHECK(app.testEditorCommands().undoCount() == initial_undo_count + 3);
    REQUIRE(app.testEditorCommands().undo());
    splitter = dynamic_cast<Splitter4Engine *>(inspector.resolveEngine(node_id));
    REQUIRE(splitter);
    CHECK(splitter->sparamFilepath() == wrong_ports.string());

    REQUIRE(app.duplicateGraph(0, "Copy"));
    clickBrowse();
    REQUIRE(app.switchGraph(1));
    const auto switched_revision = app.projectRevision();
    complete();
    splitter = dynamic_cast<Splitter4Engine *>(inspector.resolveEngine(node_id));
    REQUIRE(splitter);
    CHECK(splitter->sparamFilepath() == wrong_ports.string());
    CHECK_FALSE(splitter->sparamMode());
    CHECK(app.projectRevision() == switched_revision);

    clickBrowse();
    REQUIRE(app.testRemoveComponent(node_id));
    const auto removed_revision = app.projectRevision();
    complete();
    CHECK(inspector.resolveEngine(node_id) == nullptr);
    CHECK(app.projectRevision() == removed_revision);
}

TEST_CASE("AppAgentHost exposes only the existing component-library roots", "[agent_app]") {
    AgentFixture fixture;

    const auto project_root = fixture.host.componentLibraryRoot("project");
    REQUIRE(project_root.has_value());
    CHECK(fs::path(*project_root) == fs::current_path() / "rf-sim-libraries");

#ifdef _WIN32
    const char *home = std::getenv("USERPROFILE");
#else
    const char *home = std::getenv("HOME");
#endif
    const auto global_root = fixture.host.componentLibraryRoot("global");
    if (home && *home) {
        REQUIRE(global_root.has_value());
        CHECK(fs::path(*global_root) == fs::path(home) / ".rf-sim" / "libraries");
    } else {
        CHECK_FALSE(global_root.has_value());
    }
    CHECK_FALSE(fixture.host.componentLibraryRoot("external").has_value());
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Utility Space host is skipped when docking is disabled",
                 "[agent_app][utility_space]") {
    ImGuiIO &io = ImGui::GetIO();
    app.m_show_tutorial_first_run_prompt = false;
    app.m_show_utility_space = true;
    REQUIRE((io.ConfigFlags & ImGuiConfigFlags_DockingEnable) == 0);

    runFrame([&] { app.draw_ui(); });
    CHECK(ImGui::FindWindowByName("Utility Space") == nullptr);
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Utility Space falls back to an in-window dock host without viewports",
                 "[agent_app][utility_space]") {
    ImGuiIO &io = ImGui::GetIO();
    // Enable docking before the first NewFrame; enabling it later trips
    // ImGui's "set it before the first frame" sanity check.
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    app.m_show_tutorial_first_run_prompt = false;
    app.m_show_utility_space = true;
    app.m_show_help = true;
    REQUIRE((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) == 0);

    const auto draw_frame = [&] {
        ImGui::DockSpaceOverViewport(ImGui::GetID("MainDockSpace"), nullptr,
                                     ImGuiDockNodeFlags_PassthruCentralNode);
        app.draw_ui();
    };

    // Viewports disabled, docking enabled: the host is a normal window in the
    // main viewport, but still owns its utility dockspace.
    runFrame(draw_frame);
    runFrame(draw_frame);
    ImGuiWindow *space = ImGui::FindWindowByName("Utility Space");
    REQUIRE(space != nullptr);
    CHECK(space->Active);
    CHECK(space->Viewport == ImGui::GetMainViewport());
    CHECK(space->DockNode == nullptr);
    CHECK((space->Flags & ImGuiWindowFlags_NoDocking) != 0);
    // The host always asks for a decorated platform viewport; with no
    // platform viewport the ImGui title bar, move handle and close button
    // stay, so NoTitleBar must not be set here.
    CHECK((space->WindowClass.ViewportFlagsOverrideSet & ImGuiViewportFlags_NoAutoMerge) != 0);
    CHECK((space->WindowClass.ViewportFlagsOverrideClear & ImGuiViewportFlags_NoDecoration) != 0);
    CHECK(space->WindowClass.ParentViewportId == 0);
    CHECK((space->Flags & ImGuiWindowFlags_NoTitleBar) == 0);
    ImGuiWindow *help = ImGui::FindWindowByName("How to Use");
    REQUIRE(help != nullptr);
    CHECK(help->Active);

    // Closing the group hides the host and its docked views; their open state
    // stays in the visibility flags for the group to show again.
    app.m_show_utility_space = false;
    runFrame(draw_frame);
    runFrame(draw_frame);
    space = ImGui::FindWindowByName("Utility Space");
    CHECK_FALSE((space != nullptr && space->Active));
    help = ImGui::FindWindowByName("How to Use");
    CHECK_FALSE((help != nullptr && help->Active));
}

// ======================================================================
// Test: Checkpoint lifetime and removal
// ======================================================================
//
// 21 checkpoints → only 20 survive the trim.  removeCheckpointsFrom(id)
// removes that id and all newer ones, returning their summaries.
// ======================================================================
TEST_CASE("Checkpoints keep the newest 20 and removal returns the undone summaries",
          "[agent_app]") {
    AgentFixture f;

    // The checkpoint deque starts empty.
    REQUIRE(f.host.checkpoints().empty());

    // Create 21 checkpoints with sequential IDs 1..21.
    for (int i = 1; i <= 21; ++i) {
        AgentCall call;
        call.tool = "tool_" + std::to_string(i);
        call.client = "test";
        f.host.beginCheckpoint(call);
        f.host.commitCheckpoint("summary_" + std::to_string(i));
    }

    // Only the newest 20 are kept — ID 1 was dropped.
    REQUIRE(f.host.checkpoints().size() == 20);
    CHECK(f.host.findCheckpoint(1) == nullptr);
    CHECK(f.host.findCheckpoint(21) != nullptr);

    // removeCheckpointsFrom(15) removes IDs 15 through 21 (7 items)
    // and returns their summaries in chronological order.
    const std::vector<std::string> removed = f.host.removeCheckpointsFrom(15);
    REQUIRE(removed.size() == 7);
    CHECK(removed[0] == "summary_15");
    CHECK(removed[1] == "summary_16");
    CHECK(removed[2] == "summary_17");
    CHECK(removed[3] == "summary_18");
    CHECK(removed[4] == "summary_19");
    CHECK(removed[5] == "summary_20");
    CHECK(removed[6] == "summary_21");

    // Remaining: IDs 2 through 14 (13 items).
    REQUIRE(f.host.checkpoints().size() == 13);
    CHECK(f.host.findCheckpoint(14) != nullptr);
    CHECK(f.host.findCheckpoint(15) == nullptr);
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "An unmeasurable analyzer sweep commits changed settings once", "[agent_app]") {
    app.newProject();
    auto *source = app.testAddComponentAtPosition("generator", ImVec2{0, 0});
    auto *sink = app.testAddComponentAtPosition("amplifier", ImVec2{200, 0});
    REQUIRE(source);
    REQUIRE(sink);
    auto &analyzer = app.testNetworkAnalyzerEngine();
    const auto baseline_points = analyzer.points();
    const auto baseline_a = analyzer.pointAPin();
    const auto baseline_b = analyzer.pointBPin();
    app.testEditorCommands().markClean();
    REQUIRE_FALSE(app.isDirty());
    const auto revision = app.projectRevision();
    const auto epoch = app.testProjectEpoch();
    const auto &checkpoints = app.testAgentHost().checkpoints();
    const auto checkpoint_count = checkpoints.size();
    const auto points = baseline_points == 13 ? 17 : 13;
    const ordered_json args{{"epoch", epoch},
                            {"point_a", {{"component", source->id()}, {"port", 0}}},
                            {"point_b", {{"component", sink->id()}, {"port", 0}}},
                            {"points", points}};
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto result = app.testAgentCall("network_analyzer_sweep", args);
        REQUIRE(result.is_error);
        CHECK(result.structured.at("error").at("code") == "NO_MEASUREMENT");
        CHECK(result.structured.at("error").at("details").at("reason") == "NO_PATH");
        CHECK(analyzer.points() == points);
        CHECK(app.isDirty());
        CHECK(app.projectRevision() == revision + 1);
        REQUIRE(checkpoints.size() == checkpoint_count + 1);
        CHECK(checkpoints.back().summary == "network analyzer settings");
    }
    app.revertAgentCheckpoint(checkpoints.back().id);
    CHECK(app.testProjectEpoch() == epoch + 1);
    CHECK(analyzer.points() == baseline_points);
    CHECK(analyzer.pointAPin() == baseline_a);
    CHECK(analyzer.pointBPin() == baseline_b);
    CHECK(checkpoints.size() == checkpoint_count);
}

TEST_CASE("A checkpoint begun over an open one commits the interrupted snapshot", "[agent_app]") {
    AgentFixture f;
    int captures = 0;
    AppAgentHost host(f.widget, {[&captures]() -> json { return json{{"capture", ++captures}}; }});

    AgentCall first;
    first.tool = "circuit_edit";
    first.client = "test";
    host.beginCheckpoint(first);

    AgentCall second;
    second.tool = "measure_port";
    second.client = "test";
    host.beginCheckpoint(second);
    host.commitCheckpoint("second summary");

    REQUIRE(host.checkpoints().size() == 2);
    CHECK(host.checkpoints()[0].tool == "circuit_edit");
    CHECK(host.checkpoints()[0].summary == "interrupted: circuit_edit");
    CHECK(host.checkpoints()[0].snapshot == json{{"capture", 1}});
    CHECK(host.checkpoints()[1].tool == "measure_port");
    CHECK(host.checkpoints()[1].summary == "second summary");
    CHECK(host.checkpoints()[1].snapshot == json{{"capture", 2}});
}

// ======================================================================
// Test: Auto-layout placement
// ======================================================================
//
// The first automatic node on an empty canvas starts at the origin.  Later
// automatic placement must be based on existing canvas bounds, not on the
// new node's logical column alone, and must not move existing nodes.
// ======================================================================
TEST_CASE("New components land right of existing nodes, which never move", "[agent_app]") {
    AgentFixture f;

    const int node1 = f.addComponent("generator");
    std::vector<AgentPlacement> first;
    first.push_back({.graph_node_id = node1, .position = std::nullopt, .column = 0, .row = 0});
    f.host.placeComponents(first);

    runFrame([&]() { f.widget.draw("test"); });

    const ImVec2 origin = f.widget.nodeEditorPosition(node1);
    CHECK(origin.x == 0.0f);
    CHECK(origin.y == 0.0f);

    const int existing_node = f.addComponent("amplifier");
    std::vector<AgentPlacement> existing_placement;
    existing_placement.push_back(
        {.graph_node_id = existing_node, .position = {{1000.0f, 0.0f}}, .column = 0, .row = 0});
    f.host.placeComponents(existing_placement);

    runFrame([&]() { f.widget.draw("test"); });

    const ImVec2 existing_before = f.widget.nodeEditorPosition(existing_node);
    CHECK(existing_before.x == 1000.0f);
    CHECK(existing_before.y == 0.0f);
    const ImVec2 existing_dimensions = ImNodes::GetNodeDimensions(existing_node);

    const int new_node = f.addComponent("amplifier");
    std::vector<AgentPlacement> automatic_placement;
    automatic_placement.push_back(
        {.graph_node_id = new_node, .position = std::nullopt, .column = 0, .row = 0});
    f.host.placeComponents(automatic_placement);

    runFrame([&]() { f.widget.draw("test"); });

    const ImVec2 new_position = f.widget.nodeEditorPosition(new_node);
    CHECK(new_position.x >= existing_before.x + existing_dimensions.x);
    const ImVec2 existing_after = f.widget.nodeEditorPosition(existing_node);
    CHECK(existing_after.x == existing_before.x);
    CHECK(existing_after.y == existing_before.y);
    const ImVec2 origin_after = f.widget.nodeEditorPosition(node1);
    CHECK(origin_after.x == origin.x);
    CHECK(origin_after.y == origin.y);
}

TEST_CASE("Automatic placement respects collapsed-group bounds and preserves members",
          "[agent_app][placement]") {
    AgentFixture f;
    GraphEditorActions graph_actions(f.runtime);

    const int member_a = f.addComponent("generator");
    const int member_b = f.addComponent("amplifier");
    std::vector<AgentPlacement> member_placements;
    member_placements.push_back(
        {.graph_node_id = member_a, .position = {{0.0f, 0.0f}}, .column = 0, .row = 0});
    member_placements.push_back(
        {.graph_node_id = member_b, .position = {{220.0f, 0.0f}}, .column = 0, .row = 0});
    f.host.placeComponents(member_placements);

    runFrame([&]() { f.widget.draw("test"); });

    const ImVec2 member_a_before = f.widget.nodeEditorPosition(member_a);
    const ImVec2 member_b_before = f.widget.nodeEditorPosition(member_b);
    REQUIRE(member_a_before.x == 0.0f);
    REQUIRE(member_a_before.y == 0.0f);
    REQUIRE(member_b_before.x == 220.0f);
    REQUIRE(member_b_before.y == 0.0f);
    ImNodes::EditorContextSet(f.widget.context());
    const ImVec2 member_a_dimensions = ImNodes::GetNodeDimensions(member_a);
    const ImVec2 member_b_dimensions = ImNodes::GetNodeDimensions(member_b);
    REQUIRE(member_a_dimensions.x > 0.0f);
    REQUIRE(member_b_dimensions.x > 0.0f);
    const float members_right = std::max(member_a_before.x + member_a_dimensions.x,
                                         member_b_before.x + member_b_dimensions.x);

    const std::string group_title =
        "Collapsed group title deliberately wider than its component members for placement";
    const int group_id = graph_actions.createGroup(group_title, {member_a, member_b});
    REQUIRE(graph_actions.setGroupCollapsed(group_id, true));

    runFrame([&]() { f.widget.draw("test"); });

    REQUIRE(f.widget.collapsedGroupBlockRendered(group_id));
    ImNodes::EditorContextSet(f.widget.context());
    const ImVec2 collapsed_position = ImNodes::GetNodeEditorSpacePos(group_id);
    const ImVec2 collapsed_dimensions = ImNodes::GetNodeDimensions(group_id);
    REQUIRE(collapsed_dimensions.x > 0.0f);
    REQUIRE(collapsed_position.x + collapsed_dimensions.x > members_right);

    const int new_node = f.addComponent("amplifier");
    std::vector<AgentPlacement> automatic_placement;
    automatic_placement.push_back(
        {.graph_node_id = new_node, .position = std::nullopt, .column = 0, .row = 0});
    f.host.placeComponents(automatic_placement);

    runFrame([&]() { f.widget.draw("test"); });

    REQUIRE(f.widget.collapsedGroupBlockRendered(group_id));
    ImNodes::EditorContextSet(f.widget.context());
    const ImVec2 block_position_after_placement = ImNodes::GetNodeEditorSpacePos(group_id);
    const ImVec2 block_dimensions_after_placement = ImNodes::GetNodeDimensions(group_id);
    const float block_right_after_placement =
        block_position_after_placement.x + block_dimensions_after_placement.x;
    const ImVec2 new_node_position = f.widget.nodeEditorPosition(new_node);
    const ImVec2 member_a_after = f.widget.nodeEditorPosition(member_a);
    const ImVec2 member_b_after = f.widget.nodeEditorPosition(member_b);
    CHECK(member_a_after.x == member_a_before.x);
    CHECK(member_a_after.y == member_a_before.y);
    CHECK(member_b_after.x == member_b_before.x);
    CHECK(member_b_after.y == member_b_before.y);
    CHECK(new_node_position.x >= block_right_after_placement);
}

// ======================================================================
// Test: Explicit positions override auto-layout
// ======================================================================
//
// When an AgentPlacement carries a non-nullopt position, that position
// must be used instead of the column/row auto-layout.
// ======================================================================
TEST_CASE("Explicit positions win over the layout", "[agent_app]") {
    AgentFixture f;

    const int node1 = f.addComponent("generator");
    const int node2 = f.addComponent("amplifier");

    // Both at column 0, row 0 — the auto-layout would put both at (0, 0),
    // but node2 has an explicit position that must override it.
    std::vector<AgentPlacement> placements;
    placements.push_back({.graph_node_id = node1, .position = std::nullopt, .column = 0, .row = 0});
    placements.push_back(
        {.graph_node_id = node2, .position = {{999.0f, 555.0f}}, .column = 0, .row = 0});
    f.host.placeComponents(placements);

    runFrame([&]() { f.widget.draw("test"); });

    const ImVec2 p2 = f.widget.nodeEditorPosition(node2);
    CHECK(p2.x == 999.0f);
    CHECK(p2.y == 555.0f);

    // If node1 was placed before node2, it should still show the column
    // position (0, 0) — the explicit position on node2 does not affect
    // node1.  (Node1 might also be at 0,0 if it was placed first, but
    // we only assert it is somewhere — the exact position depends on
    // the auto-layout implementation, which is tested above.)
    const ImVec2 p1 = f.widget.nodeEditorPosition(node1);
    CHECK(p1.x >= 0.0f);
    CHECK(p1.y >= 0.0f);
}

// ======================================================================
// Test: Activity log and capacity
// ======================================================================
//
// 51 activities → only the newest 50 survive the trim.  Each call,
// including the evicting 51st, produces exactly one "Agent:" log line.
// ======================================================================
TEST_CASE("Activity keeps the newest 50 calls and logs one line per call", "[agent_app]") {
    AgentFixture f;

    // Record 51 activities.
    for (int i = 1; i <= 51; ++i) {
        AgentActivity act;
        act.time = std::chrono::system_clock::now();
        act.tool = "tool_" + std::to_string(i);
        act.client = "test";
        act.summary = "ran step " + std::to_string(i);
        act.ok = true;
        act.duration_ms = 1.0;
        f.host.recordActivity(act);
    }

    // The oldest call is evicted and the newest, evicting call is retained.
    REQUIRE(f.host.activity().size() == 50);
    CHECK(f.host.activity().front().tool == "tool_2");
    CHECK(f.host.activity().back().tool == "tool_51");

    // Logging records every call even when its panel record survives only by
    // displacing the oldest retained entry.
    const std::size_t agent_lines = logCount(Level::Info, "Agent:");
    CHECK(agent_lines == 51);
    const auto activity_log_entries = LoggerCore::instance().entries();
    for (int i = 1; i <= 51; ++i) {
        const std::string expected_prefix =
            "Agent: tool_" + std::to_string(i) + " ran step " + std::to_string(i);
        const auto matching_lines = std::count_if(
            activity_log_entries.begin(), activity_log_entries.end(),
            [&expected_prefix](const LogEntry &entry) {
                return entry.level == Level::Info && entry.message.find(expected_prefix) == 0;
            });
        CHECK(matching_lines == 1);
    }
}

// ======================================================================
// Test: The agent pump runs before the DSP update
//
// Submit a circuit_edit that adds a 1 GHz generator tone through the
// server queue, then call update_dsp once.  The pump() inside update_dsp
// must process the call before the DSP simulation runs, so the generator
// appears in the circuit and its tone is non-empty.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "The agent pump runs before the DSP update",
                 "[agent_app]") {
    app.newProject();
    std::string error;
    const bool started = app.testStartAgentServer(serverConfig(), &error);
    CAPTURE(error);
    CAPTURE(app.testAgentServer()->status().error);
    REQUIRE(started);

    // Enqueue a circuit_edit that adds a generator with a 1 GHz tone.
    AgentCall call;
    call.tool = "circuit_edit";
    call.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"ops",
         ordered_json::array(
             {{{"op", "add"},
               {"ref", "gen"},
               {"type", "generator"},
               {"params",
                {{"tones", {{{"freq_Hz", 1.0e9}, {"power_dBm", -10.0}, {"phase_deg", 0.0}}}}}}}})}};
    call.client = "test";

    bool completed = false;
    AgentToolResult result;
    app.testAgentServer()->submit(call, [&](const AgentToolResult &r) {
        completed = true;
        result = r;
    });

    // No pump yet — generator does not exist.
    CHECK(app.testComponents().byType<SignalGeneratorEngine>().empty());

    // update_dsp starts with pump() → processes the queued call → DSP runs.
    app.update_dsp();

    REQUIRE(completed);
    CHECK_FALSE(result.is_error);

    const auto gens = app.testComponents().byType<SignalGeneratorEngine>();
    REQUIRE(gens.size() == 1);
    CHECK(gens[0]->toneCount() == 1);
    CHECK(gens[0]->tones()[0].freq_Hz == Catch::Approx(1.0e9));
    REQUIRE_FALSE(gens[0]->node().outputs.empty());
    CHECK(gens[0]->node().outputs[0].tones.size() == 1);
}
// ======================================================================
// Test: A large agent test flow yields so the app can render between slices
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "A large agent test flow yields between app frames",
                 "[agent_app][test_flow_run]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto *generator =
        static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 100));
    auto *amplifier = static_cast<AmplifierEngine *>(app.testCreateComponent("amplifier", 101));
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    generator->addTone(100e6, -20.0);
    REQUIRE(app.testConnectLink(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const auto generator_before = generator->serialize();

    std::string error;
    REQUIRE(app.testStartAgentServer(serverConfig(), &error));

    constexpr int flow_rows = 1000;
    ordered_json values = ordered_json::array();
    for (int i = 0; i < flow_rows; ++i)
        values.push_back(-30.0 + static_cast<double>(i) * 0.01);

    AgentCall call;
    call.tool = "test_flow_run";
    call.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"conditions", ordered_json::array({{{"component", generator->id()},
                                             {"path", "tones[0].power_dBm"},
                                             {"values", std::move(values)}}})},
        {"measure", ordered_json::array(
                        {{{"component", amplifier->id()}, {"port", 0}, {"metric", "power_dBm"}}})}};

    // The server holds this callback until the flow finishes, which can outlive a failed REQUIRE.
    // Share the state so the callback never writes to a destroyed stack frame.
    struct FlowOutcome {
        bool completed = false;
        AgentToolResult result;
    };
    auto outcome = std::make_shared<FlowOutcome>();
    app.testAgentServer()->submit(call, [outcome](const AgentToolResult &r) {
        outcome->completed = true;
        outcome->result = r;
    });

    // One application update must advance only a bounded slice; rendering still proceeds before
    // the whole request completes.
    app.update_dsp();
    runFrame([&] { app.draw_ui(); });
    CHECK_FALSE(outcome->completed);
    CHECK(generator->serialize() == generator_before);

    int frames = 1;
    // Keep a finite guard against stalled progress; CHECK_FALSE above verifies that the flow
    // yields.
    while (!outcome->completed && frames <= flow_rows) {
        app.update_dsp();
        runFrame([&] { app.draw_ui(); });
        ++frames;
    }

    REQUIRE(outcome->completed);
    CHECK_FALSE(outcome->result.is_error);
    CHECK(outcome->result.structured.at("row_count") == flow_rows);
    CHECK(outcome->result.structured.at("rows").size() == flow_rows);
    CHECK(generator->serialize() == generator_before);
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "A user edit cancels a pending agent test flow without rollback",
                 "[agent_app][test_flow_run]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto *generator =
        static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 100));
    REQUIRE(generator != nullptr);
    generator->addTone(100e6, -20.0);
    const auto generator_before = generator->serialize();

    std::string error;
    REQUIRE(app.testStartAgentServer(serverConfig(), &error));

    ordered_json values = ordered_json::array();
    for (int i = 0; i < 1000; ++i)
        values.push_back(-30.0 + static_cast<double>(i) * 0.01);
    AgentCall call;
    call.tool = "test_flow_run";
    call.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"conditions", ordered_json::array({{{"component", generator->id()},
                                             {"path", "tones[0].power_dBm"},
                                             {"values", std::move(values)}}})},
        {"measure", ordered_json::array(
                        {{{"component", generator->id()}, {"port", 0}, {"metric", "power_dBm"}}})}};

    bool completed = false;
    AgentToolResult result;
    app.testAgentServer()->submit(call, [&](const AgentToolResult &r) {
        completed = true;
        result = r;
    });
    app.update_dsp();
    CHECK_FALSE(completed);
    CHECK(generator->serialize() == generator_before);

    generator->updateTone(0, 100e6, -10.0);
    app.testMakeDirty();
    const auto edited_state = generator->serialize();
    app.update_dsp();

    REQUIRE(completed);
    REQUIRE(result.is_error);
    CHECK(result.structured.at("error").at("code") == "BUSY");
    CHECK(generator->serialize() == edited_state);
    CHECK(app.isDirty());
}
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Stopped flow activity matches the server's terminal error",
                 "[agent_app][test_flow_run]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto *generator =
        static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 100));
    REQUIRE(generator != nullptr);
    generator->addTone(100e6, -20.0);
    const auto generator_before = generator->serialize();

    std::string error;
    REQUIRE(app.testStartAgentServer(serverConfig(), &error));

    ordered_json values = ordered_json::array();
    for (int i = 0; i < 1000; ++i)
        values.push_back(-30.0 + static_cast<double>(i) * 0.01);

    AgentCall call;
    call.tool = "test_flow_run";
    call.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"conditions", ordered_json::array({{{"component", generator->id()},
                                             {"path", "tones[0].power_dBm"},
                                             {"values", std::move(values)}}})},
        {"measure", ordered_json::array(
                        {{{"component", generator->id()}, {"port", 0}, {"metric", "power_dBm"}}})}};

    const std::size_t previous_activity_count = app.testAgentHost().activity().size();
    bool completed = false;
    AgentToolResult result;
    app.testAgentServer()->submit(call, [&](const AgentToolResult &r) {
        completed = true;
        result = r;
    });
    app.update_dsp();
    REQUIRE_FALSE(completed);

    app.testAgentServer()->stop();

    REQUIRE(completed);
    REQUIRE(result.is_error);
    CHECK(result.structured.at("error").at("code") == "SIMULATOR_UNAVAILABLE");
    const auto &activity = app.testAgentHost().activity();
    REQUIRE(activity.size() == previous_activity_count + 1);
    CHECK(activity.back().error_code ==
          result.structured.at("error").at("code").get<std::string>());
    CHECK(generator->serialize() == generator_before);
}

// ======================================================================
// Test: Agent calls park while an app modal is open
//
// A server-submitted call must not execute while ImGui reports a modal is
// open.  The pump parks, and only after the park_timeout elapses does the
// server complete the call with BUSY.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "Agent calls park while an app modal is open",
                 "[agent_app]") {
    auto cfg = timedConfig();
    cfg.park_timeout = std::chrono::milliseconds(50);
    std::string error;
    const bool started = app.testStartAgentServer(cfg, &error);
    CAPTURE(error);
    CAPTURE(app.testAgentServer()->status().error);
    REQUIRE(started);

    // Enqueue a circuit_edit call.
    AgentCall edit;
    edit.tool = "circuit_edit";
    edit.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"ops", ordered_json::array({{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}};
    edit.client = "test";

    bool completed = false;
    AgentToolResult result;
    app.testAgentServer()->submit(edit, [&](const AgentToolResult &r) {
        completed = true;
        result = r;
    });

    // First pump with a modal open → call is parked.
    runFrame([&]() {
        ImGui::OpenPopup("test_modal");
        REQUIRE(ImGui::BeginPopupModal("test_modal", nullptr, ImGuiWindowFlags_AlwaysAutoResize));
        ImGui::EndPopup();
        app.testAgentServer()->pump();
    });
    CHECK_FALSE(completed);

    // Advance fake clock past park timeout.
    clock->advance(std::chrono::milliseconds(60));

    // Second pump → parked call times out → BUSY.
    runFrame([&]() {
        ImGui::OpenPopup("test_modal");
        if (ImGui::BeginPopupModal("test_modal", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
            ImGui::EndPopup();
        app.testAgentServer()->pump();
    });
    REQUIRE(completed);
    CHECK(result.is_error);

    // The error code is BUSY.  (The structured field is "error"/"code".)
    REQUIRE(result.structured.contains("error"));
    REQUIRE(result.structured["error"].contains("code"));
    CHECK(result.structured["error"]["code"] == "BUSY");
}

// ======================================================================
// Test: A graph switch is refused while an agent test flow run is in
// progress. The resumable FlowRunSession lives across pump frames; a switch
// mid-run would destroy the engines its snapshots point at.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "A graph switch is refused during an agent test flow run",
                 "[agent_app][test_flow_run][switch_graph]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto *generator =
        static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 100));
    auto *amplifier = static_cast<AmplifierEngine *>(app.testCreateComponent("amplifier", 101));
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    generator->addTone(100e6, -20.0);
    REQUIRE(app.testConnectLink(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const auto generator_before = generator->serialize();

    // A second graph record to switch to; the live one starts active. The
    // fromJson reset rebuilds the runtime, so re-resolve both engines before
    // any use (their original pointers dangle past the reset).
    const json live = app.testProjectSerializer().toJson({std::nullopt, false});
    json root;
    root["version"] = 2;
    root["graphs"] = json::array({{{"name", "Main"}, {"state", live}},
                                  {{"name", "Spare"},
                                   {"state",
                                    {{"components", json::array()},
                                     {"links", json::array()},
                                     {"probe_pins", json::array()},
                                     {"groups", json::array()},
                                     {"network_analyzer", json::object()},
                                     {"graph_state", json::object()}}}}});
    root["active_graph"] = 0;
    REQUIRE(app.testProjectSerializer().fromJson(root, {std::nullopt, false}, "checkpoint"));
    REQUIRE(app.testComponents().byType<SignalGeneratorEngine>().size() == 1);
    REQUIRE(app.testComponents().byType<AmplifierEngine>().size() == 1);
    generator = app.testComponents().byType<SignalGeneratorEngine>()[0];
    amplifier = app.testComponents().byType<AmplifierEngine>()[0];

    std::string error;
    REQUIRE(app.testStartAgentServer(serverConfig(), &error));

    ordered_json values = ordered_json::array();
    for (int i = 0; i < 1000; ++i)
        values.push_back(-30.0 + static_cast<double>(i) * 0.01);
    AgentCall call;
    call.tool = "test_flow_run";
    call.arguments = ordered_json{
        {"epoch", app.testProjectEpoch()},
        {"conditions", ordered_json::array({{{"component", generator->id()},
                                             {"path", "tones[0].power_dBm"},
                                             {"values", std::move(values)}}})},
        {"measure", ordered_json::array(
                        {{{"component", amplifier->id()}, {"port", 0}, {"metric", "power_dBm"}}})}};

    bool completed = false;
    AgentToolResult result;
    app.testAgentServer()->submit(call, [&](const AgentToolResult &r) {
        completed = true;
        result = r;
    });
    // One pump starts the run and yields with rows left: the refusal window.
    app.update_dsp();
    REQUIRE_FALSE(completed);
    REQUIRE(app.testAgentApi().flowRunActive());

    // The switch is refused; the live graph and its records are untouched.
    const auto epoch_before = app.testProjectEpoch();
    CHECK_FALSE(app.switchGraph(1));
    CHECK(app.testProjectEpoch() == epoch_before);
    CHECK(app.testProjectSerializer().graphCollection().active == 0);
    CHECK(app.testComponents().byType<SignalGeneratorEngine>().size() == 1);

    // The agent tool reports the refusal as BUSY, with the epoch untouched.
    const auto busy = app.testAgentCall("circuit_switch_graph",
                                        ordered_json{{"epoch", epoch_before}, {"graph", 1}});
    CHECK(busy.structured.at("error").at("code") == "BUSY");
    CHECK(busy.structured.at("epoch") == epoch_before);
    CHECK(app.testProjectSerializer().graphCollection().active == 0);

    // Let the run finish: it never saw the refused switch.
    int frames = 1;
    while (!completed && frames <= 1000) {
        app.update_dsp();
        ++frames;
    }
    REQUIRE(completed);
    CHECK_FALSE(result.is_error);
    CHECK_FALSE(app.testAgentApi().flowRunActive());

    // The same switch succeeds once the run is over. `generator` dangles past
    // this point (the switch destroyed the Main engines), so only counts are
    // asserted after the switch.
    REQUIRE(app.switchGraph(1));
    CHECK(app.testProjectEpoch() == epoch_before + 1);
    CHECK(app.testProjectSerializer().graphCollection().active == 1);
    CHECK(app.testComponents().byType<SignalGeneratorEngine>().empty());
}

// ======================================================================
// Test: Revert restores the checkpoint and tells the agent why
//
// Two circuit_edit calls produce checkpoints.  Reverting the second one
// restores the snapshot from before it was applied, advances the epoch
// by one, trims the reverting checkpoint, marks dirty, and arranges for
// the next stale-epoch result to report cause "reverted" with the undone
// summary.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Revert restores the checkpoint and tells the agent why", "[agent_app]") {
    app.newProject();
    REQUIRE(app.testProjectEpoch() > 0);

    // First edit: add a generator.
    const auto r1 = app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    CHECK_FALSE(r1.is_error);
    const auto epoch_after_first = app.testProjectEpoch();

    // Second edit: add an amplifier.
    const auto r2 = app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}}})}});
    CHECK_FALSE(r2.is_error);
    const auto epoch_after_second = app.testProjectEpoch();
    // Circuit edits advance projectRevision(), never the runtime epoch.
    CHECK(epoch_after_second == epoch_after_first);

    // The agent host has two checkpoints.  The frontier one (id 2) was
    // taken before the second edit was applied, so its snapshot reflects
    // the state *after* the first edit.
    auto &checkpoints = app.testAgentHost().checkpoints();
    REQUIRE(checkpoints.size() == 2);

    // The frontier checkpoint (id 2) was taken before the second edit was
    // applied, so its snapshot reflects the state *after* the first edit.
    const std::uint64_t revert_id = checkpoints[1].id;
    const json checkpoint_snapshot = checkpoints[1].snapshot;

    // Revert the second checkpoint.
    app.revertAgentCheckpoint(revert_id);

    // Epoch advanced by exactly one.
    CHECK(app.testProjectEpoch() == epoch_after_second + 1);

    // Only one checkpoint remains (the first edit's).
    CHECK(app.testAgentHost().checkpoints().size() == 1);

    // toJson now matches the pre-edit-2 snapshot (the restored state).
    const json state_now = app.testProjectSerializer().toJson({std::nullopt, false});
    CHECK(state_now == checkpoint_snapshot);

    // Next call with a stale epoch returns STALE_EPOCH with cause
    // "reverted" and the undone summary.
    const auto stale = app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch() - 1},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "stale"}, {"type", "generator"}}})}});
    REQUIRE(stale.is_error);
    CHECK(stale.structured.at("error").at("code") == "STALE_EPOCH");
    const auto &details = stale.structured.at("error").at("details");
    CHECK(details.at("cause") == "reverted");
    REQUIRE(details.contains("undone"));
    REQUIRE(details["undone"].is_array());
    CHECK(details["undone"].size() == 1);

    // Project is dirty after revert.
    CHECK(app.isDirty());
}

// ======================================================================
// Test: Revert keeps S-parameter data from outside the project folder
//
// Add the AM1143 library amplifier via an agent circuit_edit, which loads
// its S-parameter data from the component_data library (outside any
// project folder).  The checkpoint captures the verbatim external path.
// After reverting the second of two edits, the amplifier must still
// report sparamMode() as true.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "Revert refreshes the budget evaluation",
                 "[agent_app]") {
    app.newProject();
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e6;
    config.band_stop_Hz = 2.0e6;
    config.gain = ReceiverGainLimits{10.0, 20.0};
    app.testSetSingleModeRequirements(config);

    const auto budgetWithGain = [](double gain_dB) {
        RfBudget budget;
        budget.point_count = 5;
        RfBudgetStage stage;
        stage.name = "LNA";
        stage.type = "amplifier";
        stage.params = {{"gain_dB", gain_dB}, {"nf_dB", 2.0}};
        stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
        budget.stages.push_back(std::move(stage));
        budget.outputs = {{"RX", "LNA", 0}};
        budget.modes = {{1, {}}};
        return budget;
    };
    const auto gainStatus = [this]() {
        const auto &modes = app.testRfBudgetEvaluation().modes;
        if (modes.size() != 1 || modes[0].cascades.size() != 1)
            return ReceiverRequirementStatus::NotConfigured;
        return modes[0].cascades[0].verdict.gain.status;
    };

    app.testRfBudget() = budgetWithGain(15.0);
    app.refreshRfBudgetEvaluation();
    REQUIRE(gainStatus() == ReceiverRequirementStatus::Pass);

    const auto edit = app.testAgentCall(
        "budget_edit", ordered_json{{"epoch", app.testProjectEpoch()},
                                    {"budget", rfBudgetToJson(budgetWithGain(5.0))}});
    REQUIRE_FALSE(edit.is_error);
    app.refreshRfBudgetEvaluation();
    REQUIRE(gainStatus() == ReceiverRequirementStatus::Fail);

    app.revertAgentCheckpoint(app.testAgentHost().checkpoints().back().id);
    CHECK(app.testRfBudget() == budgetWithGain(15.0));
    // The revert path must invalidate the cache; this call must not be the only refresh.
    app.refreshRfBudgetEvaluation();
    CHECK(gainStatus() == ReceiverRequirementStatus::Pass);
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Revert keeps S-parameter data from outside the project "
                 "folder",
                 "[agent_app]") {
    // Untitled project (no current path) — all S-param paths are external.
    app.newProject();

    // First edit: add the AM1143 library amplifier.
    const auto r1 = app.testAgentCall(
        "circuit_edit",
        ordered_json{
            {"epoch", app.testProjectEpoch()},
            {"ops", ordered_json::array({{{"op", "add"},
                                          {"ref", "amp"},
                                          {"library_part", {{"part_number", "AM1143"}}}}})}});
    CHECK_FALSE(r1.is_error);

    auto amps = app.testComponents().byType<AmplifierEngine>();
    REQUIRE(amps.size() == 1);
    auto *amp = amps[0];

    // The library part auto-loads S-param data from its data_files path
    // (which lives under component_data/library/ — outside any project).
    CHECK(amp->sparamMode());

    // Make a second edit to create a checkpoint we can revert.
    const auto r2 = app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    CHECK_FALSE(r2.is_error);

    // Revert the second checkpoint (the generator add).
    auto &checkpoints = app.testAgentHost().checkpoints();
    REQUIRE(checkpoints.size() == 2);
    app.revertAgentCheckpoint(checkpoints[1].id);

    // The amplifier's S-param mode is still on after revert.
    const auto restored = app.testComponents().byType<AmplifierEngine>();
    REQUIRE(restored.size() == 1);
    CHECK(restored[0]->sparamMode());

    // No generator remains (the revert removed it).
    CHECK(app.testComponents().byType<SignalGeneratorEngine>().empty());
}

// ======================================================================
// Test: Project replacements advance the epoch and clear checkpoints
//
// Every full replacement (New, resetting load, tutorial start, revert)
// advances the project epoch by exactly one and clears runtime
// checkpoints.  A failed intact load (malformed optional scalar inside
// otherwise-valid top-level structure) leaves the epoch unchanged.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Project replacements advance the epoch and clear "
                 "checkpoints",
                 "[agent_app]") {
    app.newProject();
    const auto initial_epoch = app.testProjectEpoch();

    // Create some agent checkpoints via a circuit edit.
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    REQUIRE(app.testAgentHost().checkpoints().size() == 1);

    // --- New ---
    app.newProject();
    CHECK(app.testProjectEpoch() == initial_epoch + 1);
    CHECK(app.testAgentHost().checkpoints().empty());

    // Re-establish checkpoints for subsequent tests.
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    REQUIRE(app.testAgentHost().checkpoints().size() == 1);

    // --- Resetting load (section-shape failure clears the previous path) ---
    const auto load_reset_path = makePath("load_reset.rfsim");
    writeText(load_reset_path, R"({"components": 5, "window_state": {}, "graph_state": {}})");
    const auto epoch_before_load = app.testProjectEpoch();
    app.loadProject(load_reset_path.string());

    // A section-shape failure resets the project → epoch advances.
    CHECK(app.testProjectEpoch() == epoch_before_load + 1);
    CHECK(app.testAgentHost().checkpoints().empty());

    // Re-establish checkpoints and a valid baseline.
    const auto valid_path = makePath("valid.rfsim");
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    REQUIRE(app.testAgentHost().checkpoints().size() == 1);
    app.saveProject(valid_path.string());

    // Reload the valid project (a full replacement).
    const auto epoch_before_reload = app.testProjectEpoch();
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}}})}});
    app.loadProject(valid_path.string());

    // A valid load advances epoch by exactly one (fromJson → one reset)
    // and clears runtime checkpoints.  The intervening testAgentCall
    // advances the revision, never the epoch.
    CHECK(app.testProjectEpoch() == epoch_before_reload + 1);
    CHECK(app.testAgentHost().checkpoints().empty());

    // --- Tutorial (via planned testStartTutorial accessor) ---
    // startTutorial() runs newProject() (+1 epoch), seeds the tutorial
    // sandbox, then notes Tutorial as the cause.  The total epoch advance
    // is +1 (the reset from newProject).
    //
    // NOTE: RfSimulatorApp::startTutorial() is private; the production
    // task must expose a testStartTutorial() accessor (mirroring the
    // testStartAgentServer pattern) for this sub-case.
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    REQUIRE(app.testAgentHost().checkpoints().size() == 1);
    const auto epoch_before_tutorial = app.testProjectEpoch();
    app.testStartTutorial();
    CHECK(app.testProjectEpoch() == epoch_before_tutorial + 1);
    CHECK(app.testAgentHost().checkpoints().empty());

    // --- Failed intact load (optional scalar wrong type) ---
    // Top-level shapes are valid (components array, window_state object),
    // but an optional scalar inside window_state is a string instead of
    // bool, which the serializer rejects without resetting the project.
    const auto malformed_path = makePath("malformed.rfsim");
    writeText(
        malformed_path,
        R"({"components": [], "window_state": {"spectrum_analyzer": "yes"}, "graph_state": {}})");

    // Establish a baseline with checkpoints in the live project.
    app.testAgentCall(
        "circuit_edit",
        ordered_json{{"epoch", app.testProjectEpoch()},
                     {"ops", ordered_json::array(
                                 {{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}})}});
    const auto epoch_before_malformed = app.testProjectEpoch();
    const auto n_checkpoints = app.testAgentHost().checkpoints().size();

    app.loadProject(malformed_path.string());

    // Epoch unchanged, checkpoints untouched.
    CHECK(app.testProjectEpoch() == epoch_before_malformed);
    CHECK(app.testAgentHost().checkpoints().size() == n_checkpoints);
}

// ======================================================================
// Test: Stopping the server removes the endpoint file
//
// Starting the agent server creates the endpoint file on disk.  Stopping
// the server (via setAgentServerEnabled(false)) removes it.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "Stopping the server removes the endpoint file",
                 "[agent_app]") {
    std::string error;
    const bool started = app.testStartAgentServer(serverConfig(), &error);
    CAPTURE(error);
    CAPTURE(app.testAgentServer()->status().error);
    REQUIRE(started);

    // The endpoint file exists after start.
    CHECK(app.agentServerRunning());
    CHECK(fs::exists(endpointPath()));

    // Stop the server via the public enable toggle.
    app.setAgentServerEnabled(false);

    // The endpoint file is removed and the server is no longer running.
    CHECK_FALSE(fs::exists(endpointPath()));
    CHECK_FALSE(app.agentServerRunning());
}

// ======================================================================
// Test: Agent panel renders every server state and populated history
// ======================================================================
TEST_CASE("The Agent panel renders every server state", "[agent_app]") {
    ImGuiFixture_test_agent_app fixture;
    AgentPanelWidget widget;

    const auto now = std::chrono::system_clock::now();
    std::deque<AgentActivity> activity;
    for (int i = 0; i < 3; ++i) {
        AgentActivity entry;
        entry.time = now - std::chrono::seconds(3 - i);
        entry.tool = i == 0 ? "circuit_get" : "circuit_edit";
        entry.client = "ui-test-client";
        entry.summary = "activity " + std::to_string(i + 1);
        entry.ok = i != 1;
        entry.error_code = i == 1 ? "INVALID_ARGUMENT" : "";
        entry.duration_ms = 1.0 + i;
        activity.push_back(std::move(entry));
    }

    std::deque<AgentCheckpoint> checkpoints;
    for (std::uint64_t id : {41u, 42u}) {
        AgentCheckpoint checkpoint;
        checkpoint.id = id;
        checkpoint.time = now;
        checkpoint.tool = "circuit_edit";
        checkpoint.client = "ui-test-client";
        checkpoint.summary = "checkpoint " + std::to_string(id);
        checkpoint.snapshot = json::object();
        checkpoints.push_back(std::move(checkpoint));
    }

    const auto makeStatus = [](AgentServerState state, std::string client_name = {},
                               std::string client_version = {}, std::string error = {}) {
        AgentServerStatus status;
        status.state = state;
        status.client_name = std::move(client_name);
        status.client_version = std::move(client_version);
        status.error = std::move(error);
        return status;
    };
    struct StateInput {
        AgentServerStatus status;
        bool server_on;
    };
    const std::array<StateInput, 5> states{{
        {makeStatus(AgentServerState::Off), false},
        {makeStatus(AgentServerState::Waiting), true},
        {makeStatus(AgentServerState::Connected, "ui-test-client", "1.2"), true},
        {makeStatus(AgentServerState::Busy, "ui-test-client", "1.2"), true},
        {makeStatus(AgentServerState::Error, {}, {}, "test listener failure"), true},
    }};

    std::array<bool, 5> exercised_states{};
    const std::string bridge_path = "C:\\RF Simulator\\rf-sim-mcp.exe";
    for (const StateInput &state : states) {
        AgentPanelView view;
        view.server_on = state.server_on;
        view.status = state.status;
        view.bridge_path = bridge_path;
        view.activity = &activity;
        view.checkpoints = &checkpoints;

        const auto state_index = static_cast<std::size_t>(view.status.state);
        REQUIRE(state_index < exercised_states.size());
        exercised_states[state_index] = true;

        CHECK(view.server_on == state.server_on);
        switch (view.status.state) {
        case AgentServerState::Off:
            CHECK_FALSE(view.server_on);
            break;
        case AgentServerState::Waiting:
            CHECK(view.server_on);
            break;
        case AgentServerState::Connected:
            CHECK(view.server_on);
            CHECK(view.status.client_name == "ui-test-client");
            CHECK(view.status.client_version == "1.2");
            break;
        case AgentServerState::Busy:
            CHECK(view.server_on);
            CHECK(view.status.client_name == "ui-test-client");
            CHECK(view.status.client_version == "1.2");
            break;
        case AgentServerState::Error:
            CHECK(view.server_on);
            CHECK(view.status.error == "test listener failure");
            break;
        }
        CHECK_FALSE(view.bridge_path.empty());
        REQUIRE(view.activity != nullptr);
        REQUIRE(view.checkpoints != nullptr);
        REQUIRE(view.activity->size() == 3);
        REQUIRE(view.checkpoints->size() == 2);
        for (const AgentActivity &entry : *view.activity) {
            CHECK_FALSE(entry.tool.empty());
            CHECK_FALSE(entry.client.empty());
            CHECK_FALSE(entry.summary.empty());
        }
        for (const AgentCheckpoint &checkpoint : *view.checkpoints) {
            CHECK(checkpoint.id != 0);
            CHECK_FALSE(checkpoint.tool.empty());
            CHECK_FALSE(checkpoint.client.empty());
            CHECK(checkpoint.snapshot.is_object());
            CHECK_FALSE(checkpoint.summary.empty());
        }

        bool open = true;
        runFrame([&]() { widget.draw("Agent", &open, view); });
        CHECK(open);
        CHECK(ImGui::FindWindowByName("Agent") != nullptr);
    }
    CHECK(exercised_states[static_cast<std::size_t>(AgentServerState::Off)]);
    CHECK(exercised_states[static_cast<std::size_t>(AgentServerState::Waiting)]);
    CHECK(exercised_states[static_cast<std::size_t>(AgentServerState::Connected)]);
    CHECK(exercised_states[static_cast<std::size_t>(AgentServerState::Busy)]);
    CHECK(exercised_states[static_cast<std::size_t>(AgentServerState::Error)]);
}

// ======================================================================
// Test: Checkpoints read collapsed-group members from the grid cache
// ======================================================================
//
// Collapsed-group members leave the imnodes pool, so checkpoint capture must
// derive their position from the pan-independent grid cache. The first
// checkpoint is taken with the group collapsed after a pan change; the second
// follows an expansion that has not been redrawn yet. Neither may abort, and
// every stored position is grid space, so the pan change re-bases none of them.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Checkpoints save positions in grid space, unchanged by a pan",
                 "[agent_app][collapsed]") {
    app.newProject();
    const auto addOne = [&](const char *ref, const char *type) {
        return app.testAgentCall(
            "circuit_edit",
            ordered_json{
                {"epoch", app.testProjectEpoch()},
                {"ops", ordered_json::array({{{"op", "add"}, {"ref", ref}, {"type", type}}})}});
    };
    REQUIRE_FALSE(addOne("gen", "generator").is_error);
    REQUIRE_FALSE(addOne("amp", "amplifier").is_error);
    REQUIRE_FALSE(addOne("free", "generator").is_error);

    std::vector<int> node_ids;
    for (auto *component : app.testComponents().all())
        node_ids.push_back(component->graphNodeId());
    REQUIRE(node_ids.size() == 3);
    const int group_id = app.testCreateGroup("Collapsed", {node_ids[0], node_ids[1]});
    REQUIRE(group_id >= 0);
    // New groups start collapsed; expand so the members are drawn before collapsing.
    REQUIRE(app.testSetGroupCollapsed(group_id, false));

    const auto editorPos = [&](int node_id) {
        ImNodes::EditorContextSet(app.testGraphWidget().context());
        return ImNodes::GetNodeEditorSpacePos(node_id);
    };
    const ImVec2 pan_before{120.0f, -40.0f};
    bool open = true;
    ImNodes::EditorContextSet(app.testGraphWidget().context());
    ImNodes::EditorContextResetPanning(pan_before);
    runFrame([&]() { app.testGraphWidget().draw("Node Editor Test", &open); });
    const ImVec2 member0_before = editorPos(node_ids[0]);
    const ImVec2 member1_before = editorPos(node_ids[1]);
    const ImVec2 visible_before = editorPos(node_ids[2]);

    REQUIRE(app.testSetGroupCollapsed(group_id, true));
    runFrame([&]() { app.testGraphWidget().draw("Node Editor Test", &open); });
    REQUIRE(app.testGraphWidget().collapsedGroupBlockRendered(group_id));

    // Move the pan: stored positions are grid space, so none of them re-base.
    ImNodes::EditorContextSet(app.testGraphWidget().context());
    ImNodes::EditorContextResetPanning(ImVec2(-300.0f, 75.0f));
    const ImVec2 grid0{member0_before.x - pan_before.x, member0_before.y - pan_before.y};
    const ImVec2 grid1{member1_before.x - pan_before.x, member1_before.y - pan_before.y};
    const ImVec2 grid2{visible_before.x - pan_before.x, visible_before.y - pan_before.y};

    const auto expectPos = [](const json &snapshot, std::size_t index, ImVec2 expected) {
        const auto &pos = snapshot.at("components").at(index).at("pos");
        CHECK(pos.at("x").get<float>() == Catch::Approx(expected.x).margin(1e-3));
        CHECK(pos.at("y").get<float>() == Catch::Approx(expected.y).margin(1e-3));
    };

    // Checkpoint taken while the group is collapsed: hidden members come from the
    // cache, and the visible node reports its live grid position.
    REQUIRE_FALSE(addOne("late", "amplifier").is_error);
    const json collapsed_snapshot = app.testAgentHost().checkpoints().back().snapshot;
    REQUIRE(collapsed_snapshot.at("components").size() == 3);
    expectPos(collapsed_snapshot, 0, grid0);
    expectPos(collapsed_snapshot, 1, grid1);
    expectPos(collapsed_snapshot, 2, grid2);

    // Expansion without a redraw: the members are still outside the pool.
    REQUIRE(app.testSetGroupCollapsed(group_id, false));
    REQUIRE_FALSE(addOne("later", "amplifier").is_error);
    const json expanded_snapshot = app.testAgentHost().checkpoints().back().snapshot;
    REQUIRE(expanded_snapshot.at("components").size() == 4);
    expectPos(expanded_snapshot, 0, grid0);
    expectPos(expanded_snapshot, 1, grid1);
}
// ======================================================================
// Test: an agent circuit edit is one undo record
//
// The checkpoint group boundaries make the whole tool call (two adds and
// a link) a single record, and undo must not advance the runtime epoch.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "An agent circuit_edit is one undo record and undo keeps the epoch",
                 "[agent_app][undo]") {
    app.newProject();
    REQUIRE_FALSE(app.testEditorCommands().canUndo());
    const std::size_t seed = app.componentCount();
    const std::size_t seed_links = app.testGraphEngine().links().size();

    const AgentToolResult result = app.testAgentCall(
        "circuit_edit",
        ordered_json{
            {"epoch", app.testProjectEpoch()},
            {"ops", ordered_json::array({{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}},
                                         {{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}},
                                         {{"op", "connect"},
                                          {"from", {{"ref", "gen"}, {"port", 0}}},
                                          {"to", {{"ref", "amp"}, {"port", 0}}}}})}});
    REQUIRE_FALSE(result.is_error);
    REQUIRE(app.componentCount() == seed + 2);
    REQUIRE(app.testEditorCommands().undoCount() == 1);
    REQUIRE(app.testEditorCommands().undoLabel() == "Agent: circuit_edit");

    const AgentToolResult read_before = app.testAgentCall("circuit_get", ordered_json::object());
    REQUIRE_FALSE(read_before.is_error);
    const std::uint64_t epoch = read_before.structured.at("epoch").get<std::uint64_t>();
    const std::uint64_t runtime_epoch = app.testProjectEpoch();

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.componentCount() == seed);
    REQUIRE(app.testGraphEngine().links().size() == seed_links);
    const AgentToolResult read_after = app.testAgentCall("circuit_get", ordered_json::object());
    REQUIRE_FALSE(read_after.is_error);
    REQUIRE(read_after.structured.at("epoch").get<std::uint64_t>() == epoch);
    REQUIRE(app.testProjectEpoch() == runtime_epoch);
}

// ======================================================================
// Test: an interrupted agent checkpoint leaves the edit group balanced
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "An interrupted agent checkpoint leaves the edit group balanced",
                 "[agent_app][undo]") {
    app.newProject();
    AgentCall first;
    first.tool = "circuit_edit";
    first.client = "test";
    AgentCall second = first;
    app.testAgentHost().beginCheckpoint(first);
    app.testAgentHost().beginCheckpoint(second);
    app.testAgentHost().commitCheckpoint("done");
    // The interrupted begin committed its own checkpoint.
    REQUIRE(app.testAgentHost().checkpoints().size() == 2);

    IComponentEngine *amplifier = app.testCreateComponent("amplifier", 9401);
    REQUIRE(amplifier != nullptr);
    REQUIRE(app.testEditorCommands().canUndo());
    REQUIRE(app.testEditorCommands().undoLabel().rfind("Add", 0) == 0);
    REQUIRE(app.testEditorCommands().undoCount() == 1);
}

// ======================================================================
// Test: an agent placement belongs to the call's undo record
//
// planAgentPlacement() lays the added nodes out from the existing
// circuit's right edge: on an empty project the origin is (0,0), the
// generator adds no predecessor (column 0, row 0) and the amplifier
// follows it (column 1, row 0), so the expected editor positions are
// (0,0) and (kAgentGridColumnWidth, 0) = (260,0). The fixture never
// pans, so grid and editor space coincide.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app, "An agent placement is part of the call's undo record",
                 "[agent_app][undo]") {
    app.newProject();
    std::vector<int> existing;
    for (const GraphNode &node : app.testGraphEngine().nodes())
        existing.push_back(node.node_id);
    const std::size_t records = app.testEditorCommands().undoCount();

    const AgentToolResult result = app.testAgentCall(
        "circuit_edit",
        ordered_json{
            {"epoch", app.testProjectEpoch()},
            {"ops", ordered_json::array({{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}},
                                         {{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}},
                                         {{"op", "connect"},
                                          {"from", {{"ref", "gen"}, {"port", 0}}},
                                          {"to", {{"ref", "amp"}, {"port", 0}}}}})}});
    REQUIRE_FALSE(result.is_error);

    // (a) The call is one record, labelled by its tool.
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
    REQUIRE(app.testEditorCommands().undoLabel() == "Agent: circuit_edit");

    std::vector<int> added;
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        if (std::find(existing.begin(), existing.end(), node.node_id) == existing.end())
            added.push_back(node.node_id);
    }
    REQUIRE(added.size() == 2);
    NodeGraphWidget &widget = app.testGraphWidget();
    const ImVec2 first = widget.editorPositionForSave(added[0]);
    const ImVec2 second = widget.editorPositionForSave(added[1]);
    REQUIRE(first.x == 0.0f);
    REQUIRE(first.y == 0.0f);
    REQUIRE(second.x == kAgentGridColumnWidth);
    REQUIRE(second.y == 0.0f);

    // (b) The placement is inside the record: nothing is left pending for the next flush.
    app.testNoteWidgetEdit("Probe");
    app.testFlushWidgetEdit();
    REQUIRE(app.testEditorCommands().undoCount() == records + 1);
}

// ======================================================================
// Test: redo restores the positions an agent placement recorded
//
// Runs on its own so the placement-in-the-record check reports its own
// failure: planAgentPlacement() puts the generator at (0,0) and the
// amplifier at (kAgentGridColumnWidth, 0) = (260,0) on the empty project
// newProject() leaves. Without the placement in the record, redo would
// recreate both nodes at the origin.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Redo restores the positions an agent placement recorded", "[agent_app][undo]") {
    app.newProject();
    std::vector<int> existing;
    for (const GraphNode &node : app.testGraphEngine().nodes())
        existing.push_back(node.node_id);

    const AgentToolResult result = app.testAgentCall(
        "circuit_edit",
        ordered_json{
            {"epoch", app.testProjectEpoch()},
            {"ops", ordered_json::array({{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}},
                                         {{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}},
                                         {{"op", "connect"},
                                          {"from", {{"ref", "gen"}, {"port", 0}}},
                                          {"to", {{"ref", "amp"}, {"port", 0}}}}})}});
    REQUIRE_FALSE(result.is_error);

    std::vector<int> added;
    for (const GraphNode &node : app.testGraphEngine().nodes()) {
        if (std::find(existing.begin(), existing.end(), node.node_id) == existing.end())
            added.push_back(node.node_id);
    }
    REQUIRE(added.size() == 2);
    NodeGraphWidget &widget = app.testGraphWidget();
    const ImVec2 first = widget.editorPositionForSave(added[0]);
    const ImVec2 second = widget.editorPositionForSave(added[1]);
    REQUIRE(first.x == 0.0f);
    REQUIRE(first.y == 0.0f);
    REQUIRE(second.x == kAgentGridColumnWidth);
    REQUIRE(second.y == 0.0f);

    REQUIRE(app.testEditorCommands().undo());
    REQUIRE(app.componentCount() == 0);
    REQUIRE(app.testEditorCommands().redo());
    REQUIRE(app.componentCount() == 2);
    const ImVec2 first_after = widget.editorPositionForSave(added[0]);
    const ImVec2 second_after = widget.editorPositionForSave(added[1]);
    REQUIRE(first_after.x == first.x);
    REQUIRE(first_after.y == first.y);
    REQUIRE(second_after.x == second.x);
    REQUIRE(second_after.y == second.y);
}

// ======================================================================
// Test: circuit_get reports the graph records and circuit_switch_graph
// switches the live graph. The switch advances the epoch (with cause
// "switched_graph" for the next stale call) and clears agent checkpoints;
// a switch back restores the first graph's saved state.
// ======================================================================
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "The agent surface reports graphs and switches between them",
                 "[agent_app][switch_graph]") {
    app.newProject();
    app.m_show_tutorial_first_run_prompt = false;
    auto *generator =
        static_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 100));
    REQUIRE(generator != nullptr);
    generator->addTone(100e6, -20.0);
    const json generator_state = generator->serialize();

    // A second, empty graph record to switch to.
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.testProjectSerializer().graphCollection().graphs.size() == 2);

    const AgentToolResult read = app.testAgentCall("circuit_get", ordered_json::object());
    REQUIRE_FALSE(read.is_error);
    CHECK(read.structured.at("graphs") == json{"Main", "Spare"});
    CHECK(read.structured.at("active_graph") == 0);
    const std::uint64_t epoch = read.structured.at("epoch").get<std::uint64_t>();

    // Same index refused before the host is touched.
    auto same =
        app.testAgentCall("circuit_switch_graph", ordered_json{{"epoch", epoch}, {"graph", 0}});
    REQUIRE(same.is_error);
    CHECK(same.structured.at("error").at("code") == "INVALID_ARGUMENT");
    CHECK(app.testProjectSerializer().graphCollection().active == 0);

    // Out-of-range refused.
    auto out =
        app.testAgentCall("circuit_switch_graph", ordered_json{{"epoch", epoch}, {"graph", 2}});
    REQUIRE(out.is_error);
    CHECK(out.structured.at("error").at("code") == "NOT_FOUND");

    // The switch succeeds and advances the epoch.
    const AgentToolResult switched =
        app.testAgentCall("circuit_switch_graph", ordered_json{{"epoch", epoch}, {"graph", 1}});
    REQUIRE_FALSE(switched.is_error);
    CHECK(switched.structured.at("active_graph") == 1);
    CHECK(app.testProjectEpoch() == epoch + 1);
    CHECK(app.testComponents().byType<SignalGeneratorEngine>().empty());
    CHECK(app.testAgentHost().checkpoints().empty());

    // The old epoch now reports STALE_EPOCH with cause switched_graph.
    auto stale =
        app.testAgentCall("circuit_switch_graph", ordered_json{{"epoch", epoch}, {"graph", 0}});
    REQUIRE(stale.is_error);
    CHECK(stale.structured.at("error").at("code") == "STALE_EPOCH");
    CHECK(stale.structured.at("error").at("details").at("cause") == "switched_graph");

    // Switching back restores the saved Main state.
    const AgentToolResult back = app.testAgentCall(
        "circuit_switch_graph", ordered_json{{"epoch", app.testProjectEpoch()}, {"graph", 0}});
    REQUIRE_FALSE(back.is_error);
    CHECK(app.testProjectEpoch() == epoch + 2);
    REQUIRE(app.testComponents().byType<SignalGeneratorEngine>().size() == 1);
    CHECK(app.testComponents().byType<SignalGeneratorEngine>()[0]->serialize() == generator_state);
}

TEST_CASE("placed model provenance distinguishes loaded data and actual fallback",
          "[agent_app][provenance]") {
    AppFixture_test_agent_app f;
    auto &app = f.app;
    auto *amp = dynamic_cast<AmplifierEngine *>(app.testAddLibraryPart("AM1143"));
    REQUIRE(amp);
    const auto report = f.makePath("provenance.html");
    const auto exported = [&](const char *extension) {
        std::string error;
        REQUIRE(app.exportDesignReport(report.string(), error));
        auto path = report;
        path.replace_extension(extension);
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        std::ostringstream content;
        content << in.rdbuf();
        return content.str();
    };

    REQUIRE(amp->sparamMode());
    CHECK(exported(".html").find("Synthetic placeholder") != std::string::npos);
    CHECK(exported(".csv").find("S-parameter model,Synthetic placeholder,AM1143.s2p") !=
          std::string::npos);

    amp->setSParamMode(false);
    CHECK(exported(".csv").find(
              "Idealized model,Synthetic placeholder,AM1143.s2p,\"Loaded but not used in the "
              "current mode. 5 points, 100 MHz to 10 GHz, 2 ports, 50 ohm reference.\"") !=
          std::string::npos);

    const auto replacement = f.makePath("AM1143.s2p");
    std::ofstream(replacement) << "# GHz S RI R 50\n1 0 0 1 0 0 0 0 0\n";
    amp->setSParamFilepath(replacement.string());
    REQUIRE(amp->sparamMode());
    CHECK(exported(".csv").find("S-parameter model,Source not declared,AM1143.s2p") !=
          std::string::npos);

    const auto explicit_source = f.makePath("=1+1.s1p");
    std::ofstream(explicit_source)
        << "! RF Simulator provenance: sourced\n# GHz S RI R 50\n1 0 0\n";
    amp->setSParamFilepath(explicit_source.string());
    REQUIRE_FALSE(amp->sparamMode());
    CHECK(exported(".csv").find(
              "Idealized model,Sourced data (file declaration),'=1+1.s1p,\"Incompatible port "
              "count; S-parameters are not used. 1 point, 1 GHz to 1 GHz, 1 port, 50 ohm "
              "reference.\"") != std::string::npos);
    CHECK(exported(".html").find("<td>=1+1.s1p</td>") != std::string::npos);

    const auto *profile_type = ComponentTypeRegistry::instance().find("s21_profile");
    REQUIRE(app.testEditorCommands().createComponent(profile_type->create));
    CHECK(exported(".csv").find("Unity pass-through,No S21 gain points") != std::string::npos);

    amp->setSParamFilepath(f.makePath("missing.s2p").string());
    REQUIRE_FALSE(amp->sparamMode());
    CHECK(exported(".csv").find("Idealized model,Missing or unreadable data,missing.s2p") !=
          std::string::npos);
    CHECK(exported(".html").find("<td>Idealized model</td><td>Missing or unreadable data</td>"
                                 "<td>missing.s2p</td>") != std::string::npos);

    const auto *filter_type = ComponentTypeRegistry::instance().find("filter");
    auto *filter = app.testEditorCommands().createComponent(filter_type->create);
    REQUIRE(filter);
    const auto manufacturer_file = std::filesystem::path(PROJECT_SOURCE_DIR) /
                                   "component_data/library/filters/marki/"
                                   "MFLP-00033CSP1_SMA_25C_De.s2p";
    REQUIRE(filter_type->load_sparam_file(*filter, manufacturer_file.string()));
    CHECK(exported(".csv").find("S-parameter model,Measured data (file declaration),"
                                "MFLP-00033CSP1_SMA_25C_De.s2p") != std::string::npos);

    const auto calculated = f.makePath("calculated.s2p");
    std::ofstream(calculated) << "! S2P File: Measurements: S11, S21, S12, S22:\n"
                                 "! RF Simulator provenance: calculated\n"
                                 "# GHz S RI R 50\n1 0 0 1 0 0 0 0 0\n";
    auto *calculated_filter = app.testEditorCommands().createComponent(filter_type->create);
    REQUIRE(calculated_filter);
    REQUIRE(filter_type->load_sparam_file(*calculated_filter, calculated.string()));
    CHECK(exported(".csv").find("Calculated data (file declaration),calculated.s2p") !=
          std::string::npos);
    CHECK(exported(".html").find("<td>Calculated data (file declaration)</td>"
                                 "<td>calculated.s2p</td>") != std::string::npos);

    const auto *attenuator_type = ComponentTypeRegistry::instance().find("attenuator");
    auto *attenuator = app.testEditorCommands().createComponent(attenuator_type->create);
    REQUIRE(attenuator);
    const auto analog_devices = std::filesystem::path(PROJECT_SOURCE_DIR) /
                                "component_data/step_attenuators/adrf5703/VDD3p3V_VSSM3p3_P25C/"
                                "AttenuationState30_VDD3p3V_VSSM3p3_P25C.s2p";
    REQUIRE(attenuator_type->load_sparam_file(*attenuator, analog_devices.string()));
    CHECK(exported(".csv").find("Measured data (file declaration),"
                                "AttenuationState30_VDD3p3V_VSSM3p3_P25C.s2p") !=
          std::string::npos);
    CHECK(exported(".html").find("<td>Measured data (file declaration)</td>"
                                 "<td>AttenuationState30_VDD3p3V_VSSM3p3_P25C.s2p</td>") !=
          std::string::npos);

    app.testGraphWidget().syncNodesFromEngine();
    runFrame([&]() { app.testGraphWidget().draw("test"); });
    const auto inspector = [&](int graph_node_id) {
        app.testGraphWidget().selectNode(graph_node_id);
        std::string rendered;
        runFrame([&]() {
            ImGui::LogToBuffer();
            app.testInspectorPanel().draw("test inspector");
            const auto &log = ImGui::GetCurrentContext()->LogBuffer;
            rendered.assign(log.begin(), log.end());
            ImGui::LogFinish();
        });
        return rendered;
    };
    const std::string filter_inspector = inspector(filter->graphNodeId());
    CHECK(filter_inspector.find("Measured data (file declaration)") != std::string::npos);
    CHECK(filter_inspector.find("1000 points, 10 MHz to 40 GHz, 2 ports, 50 ohm reference") !=
          std::string::npos);
    CHECK(filter_inspector.find("Keysight Technologies N5247B") != std::string::npos);
    CHECK(inspector(calculated_filter->graphNodeId()).find("Calculated data (file declaration)") !=
          std::string::npos);
    CHECK(inspector(attenuator->graphNodeId()).find("Measured data (file declaration)") !=
          std::string::npos);
    const auto fallback = inspector(amp->graphNodeId());
    CHECK(fallback.find("Model: Idealized model") != std::string::npos);
    CHECK(fallback.find("Missing or unreadable data") != std::string::npos);
}

TEST_CASE("report distinguishes same-named datasets after project reload",
          "[agent_app][provenance]") {
    AppFixture_test_agent_app f;
    auto &app = f.app;
    const auto *type = ComponentTypeRegistry::instance().find("filter");
    const auto project = f.makePath("variants.rfsim");
    for (const auto &[folder, gain] : {std::pair{"variant-a", 0.5}, std::pair{"variant-b", 0.25}}) {
        const auto path = f.makePath(folder) / "variant.s2p";
        std::filesystem::create_directory(path.parent_path());
        std::ofstream(path) << "! RF Simulator provenance: sourced\n# GHz S RI R 50\n1 0 0 " << gain
                            << " 0 0 0 0 0\n";
        auto *filter = app.testEditorCommands().createComponent(type->create);
        REQUIRE(filter);
        REQUIRE(type->load_sparam_file(*filter, path.string()));
    }
    REQUIRE(app.saveProject(project.string()));
    REQUIRE(app.loadProject(project.string()));

    std::string error;
    REQUIRE(app.exportDesignReport(f.makePath("variants.html").string(), error));
    for (const auto *filename : {"variants.html", "variants.csv"}) {
        std::ifstream in(f.makePath(filename), std::ios::binary);
        REQUIRE(in.good());
        std::ostringstream content;
        content << in.rdbuf();
        CHECK(content.str().find("variant-a/variant.s2p") != std::string::npos);
        CHECK(content.str().find("variant-b/variant.s2p") != std::string::npos);
    }
}

// The schematic snapshot the design report embeds assembles from the widget's
// save-path positions and the registry label rules, end to end.
TEST_CASE("design report snapshot uses widget save positions and registry labels", "[agent_app]") {
    AppFixture_test_agent_app f;
    RfSimulatorApp &app = f.app;

    auto *gen_engine = app.testEditorCommands().createComponent(
        ComponentTypeRegistry::instance().find("generator")->create);
    auto *amp_engine = app.testEditorCommands().createComponent(
        ComponentTypeRegistry::instance().find("amplifier")->create);
    const int gen = gen_engine->graphNodeId();
    const int amp = amp_engine->graphNodeId();
    REQUIRE(app.testEditorCommands().connect(app.testGraphEngine().outputPinId(gen),
                                             app.testGraphEngine().inputPinId(amp)));
    runFrame([&]() { app.testGraphWidget().draw("test"); });
    app.testGraphWidget().setNodeEditorSpacePosition(amp, ImVec2{500.0f, 240.0f});
    // The report embeds grid-space positions: a pan after placement must not
    // move the schematic figure.
    ImNodes::EditorContextSet(app.testGraphWidget().context());
    ImNodes::EditorContextResetPanning(ImVec2{120.0f, -40.0f});

    std::string error;
    const std::filesystem::path report = f.makePath("schematic_e2e.html");
    REQUIRE(app.exportDesignReport(report.string(), error));
    REQUIRE(error.empty());
    std::ifstream in(report, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string html = buffer.str();

    // The registered label rules abbreviated every title ("Amplifier 101" ->
    // "AMP 101"); the ids come from the component counter, not the graph node
    // ids (which run 1.. here). Two extra components come from the fixture's
    // default project setup before ours.
    REQUIRE(app.testGraphEngine().nodes().size() == 4);
    std::string gen_title;
    std::string amp_title;
    for (const auto &node : app.testGraphEngine().nodes()) {
        if (node.node_id == gen)
            gen_title = node.label;
        if (node.node_id == amp)
            amp_title = node.label;
    }
    REQUIRE_FALSE(gen_title.empty());
    REQUIRE_FALSE(amp_title.empty());
    CHECK(html.find("GEN" + gen_title.substr(std::string("Generator").size()) + "</text>") !=
          std::string::npos);
    CHECK(html.find("AMP" + amp_title.substr(std::string("Amplifier").size()) + "</text>") !=
          std::string::npos);
    // The amp node draws at the widget position the save path reports.
    CHECK(html.find("<rect x=\"500\" y=\"240\"") != std::string::npos);
    // Kind accents come from the shared tokens: generator green, amp orange.
    CHECK(html.find("#4ADE80") != std::string::npos);
    CHECK(html.find("#FB923C") != std::string::npos);
}

TEST_CASE_METHOD(AppFixture_test_agent_app, "design report separates live and predicted verdicts",
                 "[agent_app]") {
    app.newProject();
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1'000'000'000;
    config.band_stop_Hz = 1'000'200'000;
    config.gain = ReceiverGainLimits{10.0, 20.0};
    config.snr = ReceiverSNRLimit{10.0, 1e6};
    config.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStop, 1e6, 0.0}};
    config.measurement_conditions.input_level_dBm = -30.0;
    app.testSetSingleModeRequirements(config);
    RfBudget &budget = app.testRfBudget();
    budget.point_count = 2;
    RfBudgetStage stage;
    stage.name = "LNA";
    stage.type = "amplifier";
    stage.params = {{"gain_dB", 10.0}, {"nf_dB", 2.0}};
    stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
    budget.stages.push_back(std::move(stage));
    budget.outputs = {{"RX", "LNA", 0}};
    budget.modes = {{1, {}}};

    const auto report = makePath("receiver-verdicts.html");
    const auto read = [](const std::filesystem::path &path) {
        std::ifstream file(path, std::ios::binary);
        REQUIRE(file.good());
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    };
    std::string error;
    const auto revision = app.projectRevision();
    REQUIRE(app.exportDesignReport(report.string(), error));
    CHECK(app.projectRevision() == revision);
    auto csv_path = report;
    csv_path.replace_extension(".csv");
    CHECK(read(report).find("Select valid Point A and Point B.") != std::string::npos);
    CHECK(read(csv_path).find("Select valid Point A and Point B.") != std::string::npos);

    auto *gen = app.testAddComponentAtPosition("generator", ImVec2{0, 0});
    auto *amp = app.testAddComponentAtPosition("amplifier", ImVec2{200, 0});
    REQUIRE(gen);
    REQUIRE(amp);
    const auto &graph = app.testGraphEngine();
    const int a = graph.outputPinId(gen->graphNodeId());
    const int b = graph.outputPinId(amp->graphNodeId());
    REQUIRE(app.testEditorCommands().connect(a, graph.inputPinId(amp->graphNodeId())));
    auto &analyzer = app.testNetworkAnalyzerEngine();
    analyzer.setStartFrequency(config.band_start_Hz);
    analyzer.setStopFrequency(config.band_stop_Hz);
    analyzer.setPoints(2);
    analyzer.setPointA(a);
    analyzer.setPointB(b);
    REQUIRE(app.exportDesignReport(report.string(), error));
    const auto html = read(report);
    const auto csv = read(csv_path);
    const auto measured = html.find("id=\"measured-requirements\"");
    REQUIRE(measured != std::string::npos);
    CHECK(html.substr(measured, html.find("</section>", measured) - measured)
              .find("<span class=\"status fail\">Fail</span>") != std::string::npos);
    const auto measured_csv = csv.find("# Live measured Receiver Requirements\n");
    REQUIRE(measured_csv != std::string::npos);
    INFO(csv.substr(0, measured_csv));
    CHECK(csv.substr(0, measured_csv).find(",Gain,Pass,") != std::string::npos);
    CHECK(csv.substr(measured_csv).find(",Gain,Fail,") != std::string::npos);
    CHECK(csv.substr(0, measured_csv).find(",Overall,Pass,") != std::string::npos);
    CHECK(csv.substr(measured_csv).find(",Measured Overall,Fail,") != std::string::npos);
    CHECK(csv.substr(measured_csv).find(",SNR,Pass,") != std::string::npos);
    CHECK(csv.substr(measured_csv).find(",Out-of-band suppression,Pass,") != std::string::npos);
    CHECK(csv.find(",Point A,Generator ") != std::string::npos);
    CHECK(csv.find(",Point B,Amplifier ") != std::string::npos);
    CHECK(csv.find("(2 points)") != std::string::npos);
    CHECK(csv.find("Path correspondence unknown") != std::string::npos);

    analyzer.setStopFrequency(1'000'100'000);
    REQUIRE(app.exportDesignReport(report.string(), error));
    const auto partial = read(csv_path);
    CHECK(partial.find("The sweep does not cover the requirements band.") != std::string::npos);
    CHECK(partial.find(",Measured Overall,Fail,") != std::string::npos);
    const auto partial_html = read(report);
    for (const auto *text : {&partial, &partial_html}) {
        CHECK(text->find("1000000000 Hz to 1000100000 Hz (2 points)") != std::string::npos);
        CHECK(text->find("1000000000 Hz to 1000200000 Hz") != std::string::npos);
    }

    analyzer.setPointB(-1);
    REQUIRE(app.exportDesignReport(report.string(), error));
    const auto unavailable = read(csv_path);
    CHECK(unavailable.find("Select valid Point A and Point B.") != std::string::npos);
    CHECK(unavailable.find(",Measured Overall,Incomplete,") != std::string::npos);
    CHECK(unavailable.find(",Gain,Fail,") == std::string::npos);
}

// The overlay's live side reads the same grid frame as the committed file pos,
// so a pan since the last save cannot distort the pairing.
TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Overlay live components report grid positions under a pan",
                 "[agent_app][git_overlay]") {
    app.newProject();
    ImNodes::EditorContextSet(app.testGraphWidget().context());
    ImNodes::EditorContextResetPanning(ImVec2{0.0f, 0.0f});
    IComponentEngine *component =
        app.testAddComponentAtPosition("generator", ImVec2{500.0f, 240.0f});
    REQUIRE(component != nullptr);

    ImNodes::EditorContextResetPanning(ImVec2{120.0f, -40.0f});
    const auto live = app.overlayLiveComponents();
    REQUIRE(live.size() == 1);
    CHECK(live[0].has_pos);
    CHECK(live[0].x == 500.0f);
    CHECK(live[0].y == 240.0f);
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Agent frequency plan tools read and edit the saved planner inputs",
                 "[agent_app][frequency_plan]") {
    app.newProject();
    const auto saved = app.testAgentCall("frequency_plan", ordered_json::object());
    REQUIRE_FALSE(saved.is_error);
    CHECK(saved.structured.at("epoch") == app.testProjectEpoch());
    CHECK(saved.structured.at("valid") == true);
    CHECK(saved.structured.at("plan").at("lo_Hz") == 2.0e9);

    ordered_json plan = saved.structured.at("plan");
    plan["lo_Hz"] = 2.1e9;
    const auto edited = app.testAgentCall(
        "frequency_plan_edit", ordered_json{{"epoch", app.testProjectEpoch()}, {"plan", plan}});
    REQUIRE_FALSE(edited.is_error);
    CHECK(app.testFrequencyPlanWidget().inputs().lo_Hz == 2.1e9);
    CHECK(edited.structured.at("dirty") == true);
    CHECK(app.testEditorCommands().undoLabel() == "Agent: frequency_plan_edit");
    REQUIRE_FALSE(app.testAgentHost().checkpoints().empty());
    CHECK(app.testAgentHost().checkpoints().back().summary == "frequency plan");
    const auto checkpoint_id = app.testAgentHost().checkpoints().back().id;

    const auto evaluated = app.testAgentCall("frequency_plan", ordered_json::object());
    REQUIRE_FALSE(evaluated.is_error);
    CHECK(evaluated.structured.at("plan").at("lo_Hz") == 2.1e9);

    const auto report_path = makePath("planner-tool-report.html");
    const auto report =
        app.testAgentCall("design_report_export", ordered_json{{"path", report_path.string()}});
    REQUIRE_FALSE(report.is_error);
    const auto read = [](const std::filesystem::path &path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream content;
        content << in.rdbuf();
        return content.str();
    };
    const std::string html = read(report_path);
    CHECK(html.find("<section id=\"frequency-plan\">") != std::string::npos);
    CHECK(html.find("<section id=\"phase-noise\">") != std::string::npos);

    app.revertAgentCheckpoint(checkpoint_id);
    CHECK(app.testFrequencyPlanWidget().inputs().lo_Hz == 2.0e9);
}

TEST_CASE_METHOD(AppFixture_test_agent_app, "Agent filter export writes into the project library",
                 "[agent_app][filter_synthesis]") {
    app.newProject();
    const auto project = makePath("filter-tool.rfsim");
    REQUIRE(app.saveProject(project.string()));
    const auto exported = app.testAgentCall(
        "filter_synthesis_export", ordered_json{{"family", "butterworth"},
                                                {"response", "lowpass"},
                                                {"order", 3},
                                                {"cutoff_Hz", 50e6},
                                                {"part_number", "APP-LPF-3"},
                                                {"manufacturer", "AppCo"},
                                                {"description", "Agent-synthesized filter"}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == app.testProjectEpoch());
    CHECK(exported.structured.at("library_path") == "filters/AppCo/APP-LPF-3.json");
    CHECK(exported.structured.at("data_path") == "filters/AppCo/APP-LPF-3.s2p");
    const auto root = makePath("rf-sim-libraries");
    CHECK(std::filesystem::exists(root / "filters/AppCo/APP-LPF-3.json"));
    CHECK(std::filesystem::exists(root / "filters/AppCo/APP-LPF-3.s2p"));
    const auto found = app.testAgentCall("library_search", ordered_json{{"query", "APP-LPF-3"}});
    REQUIRE_FALSE(found.is_error);
    CHECK(found.structured.at("total") == 1);
    CHECK(found.structured.at("parts").at(0).at("type") == "filter");
    CHECK(found.structured.at("parts").at(0).at("has_data_files") == true);
    CHECK_FALSE(app.testEditorCommands().isDirty());

    const auto duplicate =
        app.testAgentCall("filter_synthesis_export",
                          ordered_json{{"part_number", "APP-LPF-3"}, {"manufacturer", "AppCo"}});
    REQUIRE(duplicate.is_error);
    CHECK(duplicate.structured.at("error").at("code") == "INVALID_ARGUMENT");
    CHECK(duplicate.structured.at("error").at("details").at("path") == "/part_number");
}

TEST_CASE_METHOD(AppFixture_test_agent_app,
                 "Agent design report export uses the app export and enforces overwrite",
                 "[agent_app][design_report]") {
    app.newProject();
    const auto report = makePath("agent-report.html");
    const auto exported =
        app.testAgentCall("design_report_export", ordered_json{{"path", report.string()}});
    REQUIRE_FALSE(exported.is_error);
    CHECK(exported.structured.at("epoch") == app.testProjectEpoch());
    CHECK(exported.structured.at("path") == report.lexically_normal().string());
    CHECK(exported.structured.at("csv_path") ==
          makePath("agent-report.csv").lexically_normal().string());
    CHECK(exported.structured.at("dependencies_path") ==
          makePath("agent-report.dependencies.json").lexically_normal().string());
    CHECK(std::filesystem::exists(report));
    CHECK(std::filesystem::exists(makePath("agent-report.csv")));
    CHECK(std::filesystem::exists(makePath("agent-report.dependencies.json")));

    const auto existing =
        app.testAgentCall("design_report_export", ordered_json{{"path", report.string()}});
    REQUIRE(existing.is_error);
    CHECK(existing.structured.at("error").at("code") == "INVALID_ARGUMENT");
    CHECK(existing.structured.at("error").at("details").at("path") == "/overwrite");
    const auto replaced = app.testAgentCall(
        "design_report_export", ordered_json{{"path", report.string()}, {"overwrite", true}});
    REQUIRE_FALSE(replaced.is_error);
    CHECK(app.testAgentHost().checkpoints().empty());
    CHECK_FALSE(app.testEditorCommands().isDirty());
}

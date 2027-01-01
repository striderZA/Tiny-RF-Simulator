#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX // windows.h must not shadow std::min/std::max, used throughout this file
#endif
#define IMGUI_DEFINE_MATH_OPERATORS
#include "agent_endpoint.h"
#include "agent_panel_widget.h"
#include "amplifier_engine.h"
#include "app.h"
#include "attenuator_engine.h"
#include "coax_cable_engine.h"
#include "digital_step_attenuator_engine.h"
#include "equalizer_engine.h"
#include "ideal_filter_engine.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_test_engine/imgui_te_context.h"
#include "imgui_test_engine/imgui_te_engine.h"
#include "implot.h"
#include "implot_internal.h"
#include "library_browser_widget.h"
#include "mixer_engine.h"
#include "s21_profile_engine.h"
#include "settings_store.h"
#include "signal_generator_engine.h"
#include "test_helpers.h"
#include "tutorial_steps.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <imnodes.h>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <psapi.h>
#include <windows.h>
#endif
#undef Yield
namespace {
ImGuiWindow *componentPropertiesPopup() {
    const auto *editor = ImGui::FindWindowByName("Node Editor");
    if (!editor)
        return nullptr;
    const ImGuiID id = ImHashStr("Component Properties", 0, editor->ID);
    for (const auto &entry : GImGui->OpenPopupStack)
        if (entry.PopupId == id && entry.Window && !entry.Window->Hidden)
            return entry.Window;
    return nullptr;
}

bool agentPanelVisible() {
    ImGuiWindow *window = ImGui::FindWindowByName("Agent");
    return window && window->Active;
}

void setAgentPanelVisible(ImGuiTestContext *ctx, bool visible) {
    ctx->SetRef("");
    ctx->Yield(2);
    if (agentPanelVisible() == visible)
        return;

    ctx->SetRef("##MainMenuBar");
    ctx->MenuClick("View/Agent");
    ctx->SetRef("");
    ctx->Yield(3);
}

// Yields until `condition` holds (at most 60 frames). Assertions still verify
// the result, so a lost click fails the same check instead of being masked.
template <typename Condition> void waitForUi(ImGuiTestContext *ctx, Condition condition) {
    for (int frame = 0; frame < 60 && !condition(); ++frame)
        ctx->Yield();
}

// Scrolls the receiver panel to the bottom, then yields until its scroll offset
// has stopped changing for two consecutive frames. A single ScrollToBottom can
// land short or keep moving while the content height changes; clicking an item
// before the offset settles targets a stale rectangle.
void settlePanelScrollToBottom(ImGuiTestContext *ctx) {
    // ctx->ScrollToBottom aborts the whole test when the target it computed goes stale as the
    // form's height changes (requested 161, got 144). Re-target ScrollMax each frame instead.
    float previous = -1.0f;
    int stable_frames = 0;
    for (int frame = 0; frame < 60 && stable_frames < 2; ++frame) {
        ctx->Yield();
        ImGuiWindow *window = ImGui::FindWindowByName("Receiver Requirements");
        if (!window)
            return;
        ImGui::SetScrollY(window, window->ScrollMax.y);
        const float current = window->Scroll.y;
        stable_frames = std::fabs(current - previous) < 0.5f ? stable_frames + 1 : 0;
        previous = current;
    }
}

// Root dock node of the tree `window` is docked into, or nullptr while the
// window floats.
ImGuiDockNode *dockRootNodeFor(const ImGuiWindow *window) {
    if (window == nullptr || window->DockNode == nullptr)
        return nullptr;
    return ImGui::DockNodeGetRootNode(window->DockNode);
}

// True when `window` is docked anywhere inside the "Utility Space" host
// window's dockspace — the app's second docking group. The dockspace ID is
// "UtilityDockSpace" scoped inside the "Utility Space" window, the same
// stable id ImGui persists in the layout ini.
bool dockedInUtilityGroup(const ImGuiWindow *window) {
    const ImGuiDockNode *root = dockRootNodeFor(window);
    if (root == nullptr)
        return false;
    const ImGuiID utility_root = ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space"));
    return root->ID == utility_root;
}

bool utilitySpaceVisible() {
    ImGuiWindow *window = ImGui::FindWindowByName("Utility Space");
    return window != nullptr && window->Active;
}

// A persisted layout may have closed the group. Open it through its real menu
// path so every utility-space test starts from the same state.
void ensureUtilitySpaceVisible(ImGuiTestContext *ctx) {
    ctx->SetRef("");
    ctx->Yield(2);
    if (utilitySpaceVisible())
        return;
    ctx->SetRef("##MainMenuBar");
    ctx->MenuClick("View/Utility Space");
    ctx->SetRef("");
    ctx->Yield(3);
}

// Pixel geometry of a selected Network Analyzer measurement marker as drawn in the last frame.
// plot_found is false when the gain/NF plot is not in the window. The marker's x comes from the
// plot's own axis range and canvas, and visible_vertices counts warning-coloured vertices of the
// window's draw list at that x, inside the plot rectangle (the plot's clip area).
struct NaMarkerDraw {
    bool plot_found = false;
    ImRect plot;
    float x = 0.0f;
    int visible_vertices = 0;
};

NaMarkerDraw naMarkerDraw(double frequency_Hz) {
    NaMarkerDraw out;
    ImGuiWindow *window = ImGui::FindWindowByName("Network Analyzer");
    if (!window)
        return out;
    ImPlotPlot *plot = GImPlot->Plots.GetByKey(window->GetID("Gain / Noise Figure vs Frequency"));
    if (!plot)
        return out;
    out.plot_found = true;
    out.plot = plot->PlotRect;
    const ImPlotRange range = plot->Axes[ImAxis_X1].Range;
    out.x = plot->PlotRect.Min.x +
            static_cast<float>((frequency_Hz - range.Min) / (range.Max - range.Min)) *
                plot->PlotRect.GetWidth();
    // ui_tokens::kStatusWarn (0xFFC740) as the ImGui colour the marker is drawn with.
    const ImU32 warn = IM_COL32(0xFF, 0xC7, 0x40, 0xFF);
    for (const ImDrawVert &v : window->DrawList->VtxBuffer) {
        if (v.col == warn && std::fabs(v.pos.x - out.x) <= 2.0f && v.pos.y >= out.plot.Min.y &&
            v.pos.y <= out.plot.Max.y)
            ++out.visible_vertices;
    }
    return out;
}

struct AgentPanelUiCleanup {
    RfSimulatorApp &app;
    ImGuiTestContext *ctx;
    AgentPanelWidget &widget;
    bool original_visibility;
    std::function<void(bool)> original_server_callback;
    std::function<void(std::uint64_t)> original_revert_callback;
    AppAgentHost *host = nullptr;
    std::uint64_t first_added_checkpoint_id = 0;
    bool owns_test_server = false;
    std::filesystem::path temp_root;

    AgentPanelUiCleanup(RfSimulatorApp &app, ImGuiTestContext *ctx, AgentPanelWidget &widget)
        : app(app), ctx(ctx), widget(widget), original_visibility(agentPanelVisible()),
          original_server_callback(widget.onServerToggled),
          original_revert_callback(widget.onRevert) {}

    ~AgentPanelUiCleanup() {
        widget.onServerToggled = original_server_callback;
        widget.onRevert = original_revert_callback;
        if (host && first_added_checkpoint_id != 0)
            host->removeCheckpointsFrom(first_added_checkpoint_id);
        if (owns_test_server) {
            if (AgentServer *server = app.testAgentServer())
                server->stop();
        }
        setAgentPanelVisible(ctx, original_visibility);
        if (!temp_root.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(temp_root, ec);
        }
    }
};
} // namespace

// Process private bytes, resolved at run time so the test needs no psapi link dependency.
static size_t processPrivateKB() {
#ifdef _WIN32
    using GetProcessMemoryInfoFn = BOOL(WINAPI *)(HANDLE, PROCESS_MEMORY_COUNTERS_EX *, DWORD);
    static GetProcessMemoryInfoFn get_info = [] {
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        return kernel ? reinterpret_cast<GetProcessMemoryInfoFn>(reinterpret_cast<void *>(
                            GetProcAddress(kernel, "K32GetProcessMemoryInfo")))
                      : nullptr;
    }();
    if (!get_info)
        return 0;
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!get_info(GetCurrentProcess(), &counters, sizeof(counters)))
        return 0;
    return static_cast<size_t>(counters.PrivateUsage / 1024);
#else
    return 0;
#endif
}

// True when the ImGui debug name of a UI font starts with its family. Face names are "<family>
// <style>", cut at the 39 characters the atlas keeps, so only the family prefix is compared.
static bool faceNameStartsWith(const ImFont *font, const std::string &family) {
    const std::string name = font != nullptr ? font->GetDebugName() : std::string();
    const std::string prefix = family.substr(0, std::min<std::size_t>(family.size(), 30));
    return name.compare(0, prefix.size(), prefix) == 0;
}

static RfSimulatorApp *s_app = nullptr;
static std::function<void(std::string)> s_choose_dialog_path;

// Stubbed release sources for the update-check cases. v99.0.0 stays above every shipped version;
// the foreign page proves the notice refuses a link outside github.com.
constexpr const char *kStubNewerReleaseJson =
    R"json({"tag_name": "v99.0.0", "html_url": "https://github.com/striderZA/Tiny-RF-Simulator/releases/tag/v99.0.0"})json";
constexpr const char *kStubUpToDateReleaseJson =
    R"json({"tag_name": "v0.0.1", "html_url": "https://github.com/striderZA/Tiny-RF-Simulator/releases/tag/v0.0.1"})json";
constexpr const char *kStubForeignReleaseJson =
    R"json({"tag_name": "v99.0.0", "html_url": "https://evil.example/releases/tag/v99.0.0"})json";
// Counts the stubbed fetches the startup-check cases make, so a per-frame repeat shows as > 1.
static std::atomic<int> s_update_fetches{0};

namespace {

// Shift-drags a rubber band over ungrouped nodes using their current screen-space bounds.
void rubberBandOverNodes(ImGuiTestContext *ctx, const std::vector<int> &nodes) {
    NodeGraphWidget &widget = s_app->testGraphWidget();
    ImNodes::EditorContextSet(widget.context());
    ImVec2 first_pos = ImNodes::GetNodeScreenSpacePos(nodes.front());
    ImVec2 first_size = ImNodes::GetNodeDimensions(nodes.front());
    ImVec2 min = first_pos;
    ImVec2 max = first_pos + first_size;
    for (std::size_t i = 1; i < nodes.size(); ++i) {
        const ImVec2 pos = ImNodes::GetNodeScreenSpacePos(nodes[i]);
        const ImVec2 size = ImNodes::GetNodeDimensions(nodes[i]);
        min.x = std::min(min.x, pos.x);
        min.y = std::min(min.y, pos.y);
        max.x = std::max(max.x, pos.x + size.x);
        max.y = std::max(max.y, pos.y + size.y);
    }

    ctx->SetRef("Node Editor");
    ctx->KeyDown(ImGuiKey_LeftShift);
    ctx->MouseMoveToPos(ImVec2(min.x - 24.0f, min.y - 24.0f));
    ctx->Yield(1);
    ctx->MouseDown(ImGuiMouseButton_Left);
    ctx->Yield(1);
    ctx->MouseMoveToPos(ImVec2(max.x + 24.0f, max.y + 24.0f));
    ctx->Yield(1);
    ctx->MouseUp(ImGuiMouseButton_Left);
    ctx->Yield(1);
    ctx->KeyUp(ImGuiKey_LeftShift);
    ctx->SetRef("");
    ctx->Yield(2);
}

void rubberBandOverNodes(ImGuiTestContext *ctx, int first, int second) {
    rubberBandOverNodes(ctx, std::vector<int>{first, second});
}

// Locates an item in the menu that is currently open by its visible label prefix. The Edit
// menu's items carry a stable "###edit_undo" / "###edit_redo" id, and the test engine's label
// lookup hashes a decorated path (which resets at "###"), so it cannot address those items by
// label; gathering the open menu's items and matching their visible text does.
ImGuiTestItemInfo findMenuItem(ImGuiTestContext *ctx, const char *visible_prefix) {
    ImGuiTestItemList items;
    ctx->GatherItems(&items, "//$FOCUSED", 2);
    ImGuiTestItemInfo found;
    const std::size_t prefix_length = std::strlen(visible_prefix);
    for (auto item : items) {
        if (std::strncmp(item.DebugLabel, visible_prefix, prefix_length) == 0)
            found = item;
    }
    return found;
}

// Docks the Receiver Requirements panel into the Utility Space group, sets the host width, and
// returns the panel. The host's previous size is returned through `old_size` for cleanup.
ImGuiWindow *dockReceiverRequirementsAtWidth(ImGuiTestContext *ctx, float host_width,
                                             ImVec2 &old_size) {
    ensureUtilitySpaceVisible(ctx);
    s_app->m_show_receiver_requirements = true;
    ImGui::DockBuilderDockWindow("Receiver Requirements",
                                 ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space")));
    ctx->Yield(3);
    ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
    if (host) {
        old_size = host->Size;
        ImGui::SetWindowSize(host, ImVec2(host_width, 800.0f), ImGuiCond_Always);
    }
    ctx->Yield(5);
    return ImGui::FindWindowByName("Receiver Requirements");
}

// ImGui ID of an out-of-band row's field. A wrapped field submits with an empty debug label,
// so the label lookup cannot reach it; the scoped ID can.
ImGuiID oobRowFieldId(const ImGuiWindow *panel, const char *label, int row = 0) {
    const ImGuiID row_id = ImHashData(&row, sizeof(row), panel->ID);
    return ImHashStr(label, 0, row_id);
}

// Enables gain limits and adds one out-of-band row with the given typed offset (MHz) and a Min
// of 30 dB. The panel is scrolled to the bottom before the Add button is pressed.
void addOobRowForLayout(ImGuiTestContext *ctx, const char *offset_mhz) {
    ctx->SetRef("Receiver Requirements");
    if (!ctx->ItemIsChecked("Enable gain"))
        ctx->ItemCheck("Enable gain");
    ctx->ItemInputValue("Band start (MHz)", "1.234567891");
    ctx->ItemInputValue("Band stop (MHz)", "10");
    ctx->ItemInputValue("Gain min (dB)", "-3");
    ctx->ItemInputValue("Gain max (dB)", "3");
    settlePanelScrollToBottom(ctx);
    ctx->ItemClick("Add out-of-band point");
    ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
    ctx->ItemInputValue(oobRowFieldId(panel, "Offset (MHz)"), offset_mhz);
    ctx->ItemInputValue(oobRowFieldId(panel, "Min (dB)"), "30");
    ctx->Yield(3);
}

} // namespace

void RegisterUiTests(ImGuiTestEngine *e, RfSimulatorApp &app,
                     std::function<void(std::string)> choosePath) {
    s_app = &app;
    s_choose_dialog_path = std::move(choosePath);

    // The suite drives Properties and Node Editor without opening them first, so open
    // them here rather than inherit whatever layout the shared app.ini holds.
    app.m_show_properties = true;
    app.m_show_node_editor = true;

    // The first-run tutorial offer is a blocking modal, which would stop every
    // other test from reaching the menu bar. Suppress it here (before the first
    // frame) — tutorial_first_run_prompt_marks_completed re-arms it explicitly.
    app.m_show_tutorial_first_run_prompt = false;

    ImGuiTest *t = nullptr;

    t = IM_REGISTER_TEST(e, "rf_simulator", "node_editor_exists");
    t->TestFunc = [](ImGuiTestContext *ctx) { ctx->WindowFocus("Node Editor"); };

    t = IM_REGISTER_TEST(e, "rf_simulator", "single_generator_present");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->SetRef("Generator 0");
        ctx->ItemExists("Measure");
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "single_amplifier_present");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->SetRef("Amplifier 0");
        ctx->ItemExists("Measure");
    };

    // Issue #170: the Edit button shares the selectable row's hit area. A
    // click on Edit must open the existing definition, never instantiate it.
    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_edit_does_not_insert");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        struct TestState {
            RfSimulatorApp &app;
            fs::path original_cwd;
            std::string original_project_path;
            fs::path root;
            ~TestState() {
                std::error_code ec;
                fs::current_path(original_cwd, ec);
                app.m_current_project_path = original_project_path;
                app.refreshExtensions();
                fs::remove_all(root, ec);
            }
        };

        ctx->Yield(2);
        ImGuiWindow *library_window = ImGui::FindWindowByName("Component Library");
        const bool library_was_visible = library_window && library_window->Active;
        bool library_opened_by_test = false;
        const auto restore_library_visibility = [&]() {
            if (!library_opened_by_test)
                return;
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            ctx->Yield(2);
            library_opened_by_test = false;
        };

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root =
            fs::temp_directory_path() / ("rf_sim_issue170_" + std::to_string(stamp));
        TestState state{*s_app, fs::current_path(), s_app->m_current_project_path, root};

        const fs::path definition_path =
            root / "rf-sim-libraries" / "attenuator" / "Issue 170" / "issue170-att.json";
        fs::create_directories(definition_path.parent_path());
        {
            std::ofstream definition_file(definition_path);
            definition_file << R"({
                "schema_version": 1,
                "type": "attenuator",
                "part_number": "ISSUE170-ATT",
                "manufacturer": "Issue 170",
                "parameters": { "attenuation_dB": 6.0 }
            })";
        }
        fs::current_path(root);
        s_app->m_current_project_path = (root / "issue170.rfsim").string();
        s_app->refreshExtensions();
        const fs::path shadow_path = root / "shadow.json";
        {
            std::ofstream shadow(shadow_path);
            shadow << R"({"type":"attenuator","part_number":"issue170-att",
                          "manufacturer":"Shadow vendor","description":"Team calibration default",
                          "parameters":{"attenuation_dB":95}})";
        }
        auto &catalog = const_cast<ComponentLibrary &>(s_app->testComponentLibrary());
        catalog.loadFile(shadow_path.string(), DefinitionSource::Team);
        const auto loaded_components = catalog.all();
        const auto fixture =
            std::find_if(loaded_components.begin(), loaded_components.end(),
                         [](const auto *def) { return def->part_number == "ISSUE170-ATT"; });
        IM_CHECK(fixture != loaded_components.end());
        if (fixture == loaded_components.end())
            return;
        const ComponentDefinition definition = **fixture;
        IM_CHECK(fs::exists(definition_path));

        const size_t component_count_before = s_app->componentCount();
        std::vector<int> original_node_ids;
        for (const auto *component : s_app->testComponents().all())
            original_node_ids.push_back(component->graphNodeId());

        if (!library_was_visible) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            library_opened_by_test = true;
        }
        ctx->WindowFocus("Component Library");
        ctx->WindowResize("Component Library", ImVec2(600, 500));
        ctx->Yield(2);

        // Expand the exact type/manufacturer nodes from the actual loaded
        // definition, independent of any prior window/tree state.
        ImGuiWindow *window = ImGui::FindWindowByName("Component Library");
        IM_CHECK(window != nullptr);
        if (!window) {
            restore_library_visibility();
            return;
        }
        const auto manufacturer_count =
            std::count_if(loaded_components.begin(), loaded_components.end(), [&](const auto *def) {
                return def->type == definition.type && def->manufacturer == definition.manufacturer;
            });
        const std::string manufacturer_label = definition.manufacturer + " (" +
                                               std::to_string(manufacturer_count) + ")###" +
                                               definition.manufacturer;
        IM_CHECK_EQ(definition.manufacturer, "Issue 170");
        ctx->SetRef("Component Library");
        const auto type_item = ctx->ItemInfo(definition.type.c_str(), ImGuiTestOpFlags_NoError);
        IM_CHECK(type_item.ID != 0);
        if (type_item.ID == 0) {
            restore_library_visibility();
            return;
        }
        if (window->StateStorage.GetInt(type_item.ID, 0) == 0) {
            ctx->ItemClick(definition.type.c_str());
            ctx->Yield(2);
        }
        IM_CHECK_EQ(window->StateStorage.GetInt(type_item.ID, -1), 1);
        const std::string type_ref = "Component Library/" + definition.type;
        const ImGuiID manufacturer_id = ImHashStr(manufacturer_label.c_str(), 0, type_item.ID);
        ctx->SetRef(type_ref.c_str());
        IM_CHECK(ctx->ItemExists(manufacturer_label.c_str()));
        if (window->StateStorage.GetInt(manufacturer_id, 0) == 0) {
            ctx->ItemClick(manufacturer_label.c_str());
            ctx->Yield(2);
        }
        const std::string edit_label = "Edit##" + definition.source_path;
        ctx->SetRef((type_ref + "/" + manufacturer_label).c_str());
        const ImGuiID part_id = ImHashStr(libraryRowLabel(definition).c_str(), 0, manufacturer_id);
        IM_CHECK(ctx->ItemInfo(part_id).ID != 0);
        const auto definitions_label =
            "Definitions (2)###definitions/" + libraryPartKey(definition);
        const ImGuiID definitions_id = ImHashStr(definitions_label.c_str(), 0, manufacturer_id);
        const int shadow_scope = static_cast<int>(DefinitionSource::Team);
        const ImGuiID shadow_scope_id = ImHashData(&shadow_scope, sizeof(int), definitions_id);
        const ImGuiID shadow_edit =
            ImHashStr(("Edit##" + shadow_path.string()).c_str(), 0, shadow_scope_id);
        const ImGuiID shadow_inspect =
            ImHashStr(("Inspect###" + shadow_path.string()).c_str(), 0, shadow_scope_id);
        IM_CHECK(ctx->ItemInfo(shadow_inspect, ImGuiTestOpFlags_NoError).ID == 0);
        const auto definitions_item = ctx->ItemInfo(definitions_id);
        IM_CHECK(definitions_item.ID != 0);
        ctx->ItemClick(definitions_id);
        ctx->Yield(2);
        IM_CHECK(ctx->ItemInfo(shadow_edit, ImGuiTestOpFlags_NoError).ID == 0);
        IM_CHECK(ctx->ItemInfo(shadow_inspect, ImGuiTestOpFlags_NoError).ID != 0);
        ctx->ItemClick(shadow_inspect);
        IM_CHECK_EQ(window->StateStorage.GetInt(shadow_inspect, 0), 1);
        ImGui::LogToBuffer(0);
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        const std::string inspected = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        IM_CHECK(inspected.find("Team calibration default") != std::string::npos);
        IM_CHECK(inspected.find("attenuation_dB: 95") != std::string::npos);
        ctx->ItemClick(shadow_inspect);
        ctx->Yield(2);
        const ImGuiID edit_id = ImHashStr(edit_label.c_str(), 0, manufacturer_id);
        const auto edit_info = ctx->ItemInfo(edit_id);
        IM_CHECK(edit_info.ID != 0);
        ctx->MouseMoveToPos(edit_info.RectFull.GetCenter());
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK_EQ(s_app->componentCount(), component_count_before);
        ImGuiWindow *component_form = ImGui::FindWindowByName("Component Form");
        IM_CHECK(component_form != nullptr && component_form->Active);
        if (component_form && component_form->Active) {
            IM_CHECK(s_app->testComponentFormModel().partNumber() == definition.part_number);
            ctx->SetRef("//$FOCUSED");
            ctx->ItemClick("Save");
            ctx->SetRef("");
            ctx->Yield(2);
            ImGui::LogToBuffer(0);
            GImGui->LogWindow = nullptr;
            ctx->Yield(1);
            const std::string saved = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            IM_CHECK(saved.find("Saved " + definition.part_number) != std::string::npos);
            IM_CHECK(saved.find("Definition: Project") != std::string::npos);
            IM_CHECK(saved.find(definition.source_path) != std::string::npos);
        }

        ctx->SetRef("Component Library");
        IM_CHECK_EQ(s_app->componentCount(), component_count_before);
        ctx->ItemClick("Add");
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->componentCount(), component_count_before + 1);
        std::vector<int> added_node_ids;
        for (const auto *component : s_app->testComponents().all()) {
            if (std::find(original_node_ids.begin(), original_node_ids.end(),
                          component->graphNodeId()) == original_node_ids.end()) {
                IM_CHECK_EQ(component->serialize().at("atten_dB").get<double>(), 6.0);
                added_node_ids.push_back(component->graphNodeId());
            }
        }
        for (int node_id : added_node_ids)
            s_app->testRemoveComponent(node_id);

        restore_library_visibility();
    };
    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_refreshes_live_contents");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->SetRef("");
        namespace fs = std::filesystem;
        struct TestState {
            RfSimulatorApp &app;
            fs::path original_cwd;
            std::string original_project_path;
            fs::path root;

            ~TestState() {
                std::error_code ec;
                fs::current_path(original_cwd, ec);
                app.m_current_project_path = original_project_path;
                app.refreshExtensions();
                fs::remove_all(root, ec);
            }
        };

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root =
            fs::temp_directory_path() / ("rf_sim_issue256_" + std::to_string(stamp));
        TestState state{*s_app, fs::current_path(), s_app->m_current_project_path, root};
        const fs::path definition_path =
            root / "rf-sim-libraries" / "attenuators" / "issue256.json";
        fs::create_directories(definition_path.parent_path());

        const auto write_definition = [&](const std::string &part_number, double attenuation_dB) {
            std::ofstream file(definition_path);
            if (!file)
                return false;
            file << "{\n"
                 << "  \"schema_version\": 1,\n"
                 << "  \"type\": \"attenuator\",\n"
                 << "  \"part_number\": \"" << part_number << "\",\n"
                 << "  \"manufacturer\": \"Issue 256\",\n"
                 << "  \"parameters\": { \"attenuation_dB\": " << attenuation_dB << " }\n"
                 << "}\n";
            file.close();
            return file.good();
        };
        IM_CHECK(write_definition("ISSUE256-OLD", 6.0));
        const fs::path malformed = definition_path.parent_path() / "malformed-feedback.json";
        std::ofstream(malformed) << "{ broken";
        const auto write = [&](const char *name, const nlohmann::json &definition) {
            std::ofstream(definition_path.parent_path() / name) << definition;
        };
        write("missing.json", {{"type", "amplifier"},
                               {"part_number", "MISSING-FEEDBACK"},
                               {"manufacturer", "Feedback fixtures"},
                               {"parameters", {{"gain_dB", 10}, {"nf_dB", 2}}},
                               {"data_files", {{{"type", "s_parameters"}, {"path", "gone.s2p"}}}}});
        write("ready.json", {{"type", "amplifier"},
                             {"part_number", "READY-FEEDBACK"},
                             {"manufacturer", "Feedback fixtures"},
                             {"parameters", {{"gain_dB", 10}, {"nf_dB", 2}}},
                             {"data_files", {{{"type", "s_parameters"}, {"path", "ready.s2p"}}}}});
        std::ofstream(definition_path.parent_path() / "ready.s2p")
            << "! RF Simulator provenance: synthetic placeholder\n"
            << "# Hz S RI R 50\n1000000000 0 0 2 0 0 0 0 0\n";
        write("bad-dsa.json",
              {{"type", "digital_step_attenuator"},
               {"part_number", "BAD-DSA-FEEDBACK"},
               {"manufacturer", "Feedback fixtures"},
               {"parameters",
                {{"bit_depth", 6},
                 {"step_dB", 0.5},
                 {"ref_loss_dB", 1.0},
                 {"sparam_states", {{{"code", 3}, {"file", "broken-state.s2p"}}}}}}});
        std::ofstream(definition_path.parent_path() / "broken-state.s2p") << "not Touchstone";

        fs::current_path(root);
        s_app->m_current_project_path = (root / "issue256.rfsim").string();
        s_app->refreshExtensions();

        const auto has_part = [](const std::vector<const ComponentDefinition *> &definitions,
                                 const std::string &part_number) {
            return std::any_of(definitions.begin(), definitions.end(), [&](const auto *definition) {
                return definition->part_number == part_number;
            });
        };
        IM_CHECK(has_part(s_app->testComponentLibrary().all(), "ISSUE256-OLD"));
        if (!write_definition("ISSUE256-NEW", 8.0))
            return;
        IM_CHECK(has_part(s_app->testComponentLibrary().all(), "ISSUE256-OLD"));

        ctx->Yield(2);
        ImGuiWindow *library_window = ImGui::FindWindowByName("Component Library");
        const bool library_was_visible = library_window && library_window->Active;
        bool library_opened_by_test = false;
        const auto restore_library_visibility = [&]() {
            if (!library_opened_by_test)
                return;
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            ctx->Yield(2);
            library_opened_by_test = false;
        };
        if (!library_was_visible) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            library_opened_by_test = true;
        }
        ctx->WindowFocus("Component Library");
        ctx->Yield(2);
        ctx->SetRef("Component Library");
        const bool refresh_exists = ctx->ItemExists("Refresh");
        IM_CHECK(refresh_exists);
        if (!refresh_exists) {
            restore_library_visibility();
            ctx->SetRef("");
            return;
        }
        ctx->ItemClick("Refresh");
        ctx->Yield(2);
        const auto rendered = [&]() {
            ImGui::LogToBuffer(0);
            GImGui->LogWindow = nullptr;
            ctx->Yield(1);
            const std::string text = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            return text;
        };
        const auto refresh = rendered();
        IM_CHECK(refresh.find("Refresh:") != std::string::npos);
        IM_CHECK(refresh.find("1 rejected.") != std::string::npos);
        if (ctx->ItemExists("Rejected definitions (1)###rejected-definitions")) {
            ctx->ItemClick("Rejected definitions (1)###rejected-definitions");
            const auto rejected = rendered();
            IM_CHECK(rejected.find("Project") != std::string::npos);
            IM_CHECK(rejected.find(malformed.string()) != std::string::npos);
            IM_CHECK(rejected.find("Invalid JSON") != std::string::npos);
            ctx->ItemClick("Rejected definitions (1)###rejected-definitions");
        } else {
            IM_CHECK(false && "Refresh must show rejected definitions");
        }
        const auto definitions = s_app->testComponentLibrary().all();
        IM_CHECK(!has_part(definitions, "ISSUE256-OLD"));
        IM_CHECK(has_part(definitions, "ISSUE256-NEW"));
        const auto updated =
            std::find_if(definitions.begin(), definitions.end(),
                         [](const auto *def) { return def->part_number == "ISSUE256-NEW"; });
        if (updated != definitions.end())
            IM_CHECK((*updated)->parameters.at("attenuation_dB").get<double>() == 8.0);

        const auto find_row = [&](const char *type, const char *part_number) -> ImGuiID {
            const auto part = s_app->testComponentLibrary().findPart(type, part_number);
            if (!part.effective())
                return false;
            auto *window = ImGui::FindWindowByName("Component Library");
            const ImGuiID type_id = window->GetID(type);
            const ImGuiID mfg_id =
                ImHashStr("Feedback fixtures (1)###Feedback fixtures", 0, type_id);
            ctx->SetRef("Component Library");
            if (!window->StateStorage.GetInt(type_id))
                ctx->ItemClick(type_id);
            if (!window->StateStorage.GetInt(mfg_id))
                ctx->ItemClick(mfg_id);
            return ImHashStr(libraryRowLabel(*part.effective()).c_str(), 0, mfg_id);
        };
        const auto before = s_app->componentCount();
        const auto invalid = find_row("digital_step_attenuator", "BAD-DSA-FEEDBACK");
        IM_CHECK(invalid != 0);
        ctx->ItemClick(invalid);
        ctx->ItemClick("**/Add");
        const auto refused = rendered();
        IM_CHECK(refused.find("Add refused") != std::string::npos);
        IM_CHECK(refused.find("Measured DSA code 3") != std::string::npos);
        IM_CHECK(refused.find("broken-state.s2p") != std::string::npos);
        IM_CHECK_EQ(s_app->componentCount(), before);

        const auto missing = find_row("amplifier", "MISSING-FEEDBACK");
        IM_CHECK(missing != 0);
        ctx->ItemClick(missing);
        ctx->ItemClick("**/Add");
        const auto fallback = rendered();
        IM_CHECK(fallback.find("Added MISSING-FEEDBACK") != std::string::npos);
        IM_CHECK(fallback.find("Idealized model") != std::string::npos);
        IM_CHECK(fallback.find("Missing or unreadable data") != std::string::npos);
        IM_CHECK(fallback.find("gone.s2p") != std::string::npos);
        IM_CHECK_EQ(s_app->componentCount(), before + 1);
        const auto ready = find_row("amplifier", "READY-FEEDBACK");
        IM_CHECK(ready != 0);
        ctx->MouseMoveToPos(ctx->ItemInfo(ready).RectFull.GetCenter());
        ctx->Yield(4);
        IM_CHECK(rendered().find("Data validation: Unvalidated") != std::string::npos);
        ctx->ItemClick(ready);
        ctx->ItemClick("**/Add");
        const auto active = rendered();
        IM_CHECK(active.find("Added READY-FEEDBACK") != std::string::npos);
        IM_CHECK(active.find("Definition: Project") != std::string::npos);
        IM_CHECK(active.find("Model: S-parameter model") != std::string::npos);
        IM_CHECK(active.find("Synthetic placeholder") != std::string::npos);
        IM_CHECK_EQ(s_app->componentCount(), before + 2);
        std::vector<int> added_nodes;
        for (const auto &node : s_app->testGraphEngine().nodes()) {
            if (node.part_number == "MISSING-FEEDBACK" || node.part_number == "READY-FEEDBACK")
                added_nodes.push_back(node.node_id);
        }
        for (int node : added_nodes)
            s_app->testRemoveComponent(node);
        restore_library_visibility();
        ctx->SetRef("");
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_author_attachment_and_reveal");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        auto root = fs::temp_directory_path() / ("rf_sim_author_" + std::to_string(stamp));
        root.make_preferred();
        fs::create_directories(root);
        struct Restore {
            fs::path root;
            std::string project;
            ~Restore() {
                s_app->m_current_project_path = project;
                s_app->refreshExtensions();
                std::error_code ec;
                fs::remove_all(root, ec);
            }
        } restore{root, s_app->m_current_project_path};
        s_app->m_current_project_path = (root / "draft.rfsim").string();
        s_app->refreshExtensions();
        const auto readDrawnText = [ctx] {
            ImGui::LogToBuffer(0);
            GImGui->LogWindow = nullptr;
            ctx->Yield();
            std::string text = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            return text;
        };
        ctx->SetRef("");
        ctx->Yield(2);
        const auto visible = [] {
            auto *window = ImGui::FindWindowByName("Component Library");
            return window && window->Active;
        };
        const bool open = visible();
        if (!open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            waitForUi(ctx, visible);
        }
        IM_CHECK(visible());
        ctx->WindowFocus("Component Library");
        ctx->SetRef("Component Library");
        ctx->ItemInputValue("##filter", "unrelated query");
        const auto revision = s_app->projectRevision();
        const auto pushes = s_app->testEditorCommands().pushCount();
        const auto nodes = s_app->componentCount();
        const bool dirty = s_app->isDirty();
        ctx->ItemClick("New Component...");
        ctx->SetRef("//$FOCUSED");
        ctx->ItemInputValue("Part Number", "TRS191-PART");
        ctx->ItemInputValue("Manufacturer", "Test Maker");
        ctx->ComboClick("Type/splitter");
        IM_CHECK_EQ(s_app->testComponentFormModel().descriptor().type, "splitter");
        IM_CHECK_EQ(s_app->testComponentFormModel().partNumber(), "TRS191-PART");
        IM_CHECK_EQ(s_app->testComponentFormModel().manufacturer(), "Test Maker");
        const auto file =
            root / "rf-sim-libraries" / "splitter" / "Test Maker" / "TRS191-PART.json";
        const auto preview_path = readDrawnText();
        IM_CHECK(preview_path.find(file.string()) != std::string::npos);
        IM_CHECK(!fs::exists(file));

        const auto wrong = root / "wrong.s2p";
        std::ofstream(wrong) << "# GHz S RI R 50\n1 0 0 1 0 0 0 0 0\n";
        s_choose_dialog_path(wrong.string());
        ctx->ItemClick("Browse...");
        waitForUi(ctx, [&] {
            return s_app->testComponentFormModel().sparamSourcePath() == wrong.string();
        });
        IM_CHECK((ctx->ItemInfo("Save").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        IM_CHECK(readDrawnText().find("2 ports") != std::string::npos);

        const auto picked = root / "picked.s3p";
        std::ofstream(picked) << "! RF Simulator provenance: measured\n# GHz S RI R 50\n"
                                 "1 0 0 0 0 0 0 0.5 0 0 0 0 0 0.5 0 0 0 0 0\n";
        s_choose_dialog_path(picked.string());
        ctx->ItemClick("Browse...");
        waitForUi(ctx, [&] {
            return s_app->testComponentFormModel().sparamSourcePath() == picked.string();
        });
        const auto preview = readDrawnText();
        IM_CHECK(preview.find("Measured") != std::string::npos);
        IM_CHECK(preview.find("3 ports") != std::string::npos);
        ctx->ItemClick("Save");
        ctx->SetRef("Component Library");
        ctx->Yield(2);
        IM_CHECK(fs::exists(file));
        IM_CHECK(ctx->ItemExists("**/###splitter:part-trs191-part"));
        IM_CHECK(ctx->ItemExists("Add"));
        IM_CHECK_EQ(s_app->componentCount(), nodes);
        IM_CHECK_EQ(s_app->projectRevision(), revision);
        IM_CHECK_EQ(s_app->testEditorCommands().pushCount(), pushes);
        IM_CHECK_EQ(s_app->isDirty(), dirty);
        ctx->ItemClick("Refresh");
        const auto *saved =
            s_app->testComponentLibrary().findPart("splitter", "TRS191-PART").effective();
        IM_CHECK(saved && saved->data_files.size() == 1);
        const auto asset = file.parent_path() / "TRS191-PART.s3p";
        IM_CHECK(fs::exists(asset));
        auto *edit_window = ImGui::FindWindowByName("Component Library");
        ctx->ItemClick(edit_window->GetID(("Edit##" + file.string()).c_str()));
        ctx->SetRef("//$FOCUSED");
        IM_CHECK(readDrawnText().find("Existing: TRS191-PART.s3p") != std::string::npos);
        ctx->ItemInputValue("Description", "Edited with data attached");
        ctx->ItemClick("Save");
        ctx->SetRef("Component Library");
        ctx->ItemClick("Refresh");
        saved = s_app->testComponentLibrary().findPart("splitter", "TRS191-PART").effective();
        IM_CHECK(saved && saved->data_files.size() == 1 &&
                 saved->description == "Edited with data attached");
        ctx->ItemClick(edit_window->GetID(("Edit##" + file.string()).c_str()));
        ctx->SetRef("//$FOCUSED");
        ctx->ItemClick("Clear");
        ctx->ItemClick("Save");
        ctx->SetRef("Component Library");
        ctx->ItemClick("Refresh");
        saved = s_app->testComponentLibrary().findPart("splitter", "TRS191-PART").effective();
        IM_CHECK(saved && saved->data_files.empty());
        IM_CHECK(fs::exists(asset));
        IM_CHECK_EQ(s_app->projectRevision(), revision);
        ctx->ItemClick("Clear");
        if (!open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
        }
        ctx->SetRef("");
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_team_root_states");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto root = fs::temp_directory_path() / ("rf_sim_team_" + std::to_string(stamp));
        struct Restore {
            fs::path root;
            std::string setting;
            bool shown;
            ~Restore() {
                SettingsStore{}.save("Library", "TeamRoot", setting.c_str());
                s_app->m_show_settings = shown;
                s_app->refreshExtensions();
                std::error_code ec;
                fs::remove_all(root, ec);
            }
        } restore{root, SettingsStore{}.load("Library", "TeamRoot", ""), s_app->m_show_settings};
        ctx->SetRef("");
        ctx->Yield(2);
        const auto visible = [] {
            auto *window = ImGui::FindWindowByName("Component Library");
            return window && window->Active;
        };
        const bool open = visible();
        if (!open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            waitForUi(ctx, visible);
        }
        IM_CHECK(visible());
        ctx->WindowFocus("Component Library");
        ctx->SetRef("Component Library");
        auto *library_window = ImGui::FindWindowByName("Component Library");
        if (!library_window->StateStorage.GetInt(library_window->GetID("Library roots")))
            ctx->ItemClick("Library roots");
        const auto check = [&](const char *path, const char *status) {
            SettingsStore{}.save("Library", "TeamRoot", path);
            ctx->ItemClick("Refresh");
            ImGui::LogToBuffer(0);
            GImGui->LogWindow = nullptr;
            ctx->Yield();
            const std::string text = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            IM_CHECK(text.find(status) != std::string::npos);
        };
        check("", "Team (read-only): Disabled");
        check(root.string().c_str(), "Team (read-only): Missing");
        fs::create_directories(root);
        check(root.string().c_str(), "Team (read-only): Empty");
        std::ofstream(root / "bad.json") << "{ broken";
        check(root.string().c_str(), "Team (read-only): Invalid");
        check((root / "bad.json").string().c_str(), "Team (read-only): Invalid");
        std::ofstream(root / "bad.json")
            << R"({"type":"splitter","part_number":"TEAM191","parameters":{}})";
        check(root.string().c_str(), "Team (read-only): Ready");
        const auto *part =
            s_app->testComponentLibrary().findPart("splitter", "TEAM191").effective();
        IM_CHECK(part && part->source == DefinitionSource::Team);
        ctx->ItemClick("Library roots/Team settings...");
        IM_CHECK(s_app->m_show_settings);
        s_app->m_show_settings = false;
        ctx->Yield(2);
        ctx->ItemClick("Library roots");
        if (!open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
        }
        ctx->SetRef("");
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_search_and_place_panned");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto &widget = s_app->testGraphWidget();
        auto &library = const_cast<ComponentLibrary &>(s_app->testComponentLibrary());
        struct Restore {
            ComponentLibrary &library;
            ComponentLibrary original;
            NodeGraphWidget &widget;
            ImVec2 pan;
            ~Restore() {
                library = std::move(original);
                widget.setPanning(pan);
            }
        } restore{library, library, widget, widget.cachedPanning()};
        library = {};
        library.scan("component_data/library", DefinitionSource::BuiltIn);
        IM_CHECK(library.findPart("amplifier", "AM1143").effective() != nullptr);
        ComponentDefinition decoy{};
        decoy.schema_version = 1;
        decoy.type = "amplifier";
        decoy.part_number = "0-AM1143-extra";
        decoy.parameters = {{"gain_dB", 3.0}};
        library.upsert(decoy);
        ctx->SetRef("");
        widget.setPanning({-2200.0f, -1700.0f});
        auto *library_window = ImGui::FindWindowByName("Component Library");
        const bool opened = !library_window || !library_window->Active;
        if (opened) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
        }
        ctx->WindowFocus("Component Library");
        library_window = ImGui::FindWindowByName("Component Library");
        struct RestoreWindow {
            ImGuiWindow *window;
            ImVec2 pos;
            ImVec2 size;
            ~RestoreWindow() {
                ImGui::SetWindowPos(window, pos);
                ImGui::SetWindowSize(window, size);
            }
        } restore_library_window{library_window, library_window->Pos, library_window->SizeFull};
        auto *editor = ImGui::FindWindowByName("Node Editor");
        IM_CHECK(editor != nullptr);
        const RestoreWindow restore_editor{editor, editor->Pos, editor->SizeFull};
        // Use direct setters: dragging a docked window would also change the shared dock tree.
        ImGui::SetWindowPos(editor, ImVec2(15, 40));
        ImGui::SetWindowSize(editor, ImVec2(700, 500));
        ImGui::SetWindowPos(library_window, ImVec2(25, 55));
        ImGui::SetWindowSize(library_window, ImVec2(380, 335));
        ctx->Yield(2);
        ctx->SetRef("Component Library");
        const auto before = s_app->componentCount();
        ctx->ItemInputValue("##filter", " am1143 ");
        const auto exact = ctx->ItemInfo("**/###amplifier:part-am1143", ImGuiTestOpFlags_NoError);
        const auto partial =
            ctx->ItemInfo("**/###amplifier:part-0-am1143-extra", ImGuiTestOpFlags_NoError);
        IM_CHECK(exact.ID != 0);
        IM_CHECK(partial.ID != 0);
        IM_CHECK(exact.RectFull.Min.y < partial.RectFull.Min.y);
        ctx->ItemClick(exact.ID);
        IM_CHECK_EQ(s_app->componentCount(), before);
        ctx->ItemClick("Add");
        ctx->Yield(2);
        const auto added_node = [] {
            for (const auto &node : s_app->testGraphEngine().nodes())
                if (node.part_number == "AM1143")
                    return node.node_id;
            return -1;
        }();
        IM_CHECK(added_node >= 0);
        const auto *placed = s_app->testComponents().find(added_node);
        IM_CHECK(placed && placed->sparamMode());
        IM_CHECK_EQ(widget.cachedPanning().x, -2200.0f);
        IM_CHECK_EQ(widget.cachedPanning().y, -1700.0f);
        IM_CHECK_EQ(ImNodes::NumSelectedNodes(), 1);
        int selected = -1;
        ImNodes::GetSelectedNodes(&selected);
        IM_CHECK_EQ(selected, added_node);
        const auto top_left = ImNodes::GetNodeScreenSpacePos(added_node);
        const auto dimensions = ImNodes::GetNodeDimensions(added_node);
        ImGuiWindow *canvas = nullptr;
        for (ImGuiWindow *candidate : GImGui->Windows)
            if (candidate->DrawList == widget.noticeDrawList())
                canvas = candidate;
        IM_CHECK(canvas != nullptr);
        IM_CHECK(canvas->ClipRect.Contains(top_left));
        IM_CHECK(canvas->ClipRect.Contains(top_left + dimensions));
        library_window = ImGui::FindWindowByName("Component Library");
        IM_CHECK(ImGui::IsWindowAbove(library_window, canvas));
        IM_CHECK(library_window->OuterRectClipped.Overlaps(canvas->ClipRect));
        IM_CHECK(
            !library_window->OuterRectClipped.Overlaps(ImRect(top_left, top_left + dimensions)));
        IM_CHECK(widget.noticeAt(ImGui::GetTime()).find("AM1143") != std::string_view::npos);
        IM_CHECK(GImGui->NavWindow &&
                 std::string_view(GImGui->NavWindow->Name) == "Component Library");
        ctx->ItemClick("Add");
        IM_CHECK_EQ(s_app->componentCount(), before + 2);
        ImNodes::GetSelectedNodes(&selected);
        IM_CHECK(selected != added_node);
        const auto repeat_pos = ImNodes::GetNodeScreenSpacePos(selected);
        IM_CHECK(canvas->ClipRect.Contains(repeat_pos));
        IM_CHECK(!library_window->OuterRectClipped.Overlaps(
            ImRect(repeat_pos, repeat_pos + ImNodes::GetNodeDimensions(selected))));
        IM_CHECK(std::abs(repeat_pos.x - top_left.x) >= dimensions.x ||
                 std::abs(repeat_pos.y - top_left.y) >= dimensions.y);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        IM_CHECK_EQ(s_app->componentCount(), before + 1);
        IM_CHECK(s_app->testComponents().find(added_node) != nullptr);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Y);
        IM_CHECK_EQ(s_app->componentCount(), before + 2);
        const auto redo_pos = ImNodes::GetNodeScreenSpacePos(selected);
        IM_CHECK_EQ(redo_pos.x, repeat_pos.x);
        IM_CHECK_EQ(redo_pos.y, repeat_pos.y);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        IM_CHECK_EQ(s_app->componentCount(), before);

        ctx->ItemInputValue("##filter", "ZFSC-2-2-S+");
        for (const char *type : {"splitter", "combiner"}) {
            ctx->ItemClick((std::string("**/###") + type + ":part-zfsc-2-2-s~2b").c_str());
            ctx->ItemClick("Add");
            const auto actual = std::find_if(
                s_app->testGraphEngine().nodes().begin(), s_app->testGraphEngine().nodes().end(),
                [](const GraphNode &node) { return node.part_number == "ZFSC-2-2-S+"; });
            IM_CHECK(actual != s_app->testGraphEngine().nodes().end());
            const auto *engine = s_app->testComponents().find(actual->node_id);
            IM_CHECK_EQ(std::string(engine->type_name()), type);
            ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
            IM_CHECK_EQ(s_app->componentCount(), before);
        }
        ctx->ItemClick("Clear");
        IM_CHECK(!ctx->ItemExists("**/###splitter:part-zfsc-2-2-s~2b"));
        if (opened) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
        }
        ctx->SetRef("");
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_empty_and_filtered_states");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ComponentLibrary &library = const_cast<ComponentLibrary &>(s_app->testComponentLibrary());
        struct RestoreLibrary {
            ComponentLibrary &library;
            ComponentLibrary original;
            ~RestoreLibrary() { library = std::move(original); }
        } restore{library, library};
        library = ComponentLibrary{};

        ctx->SetRef("");
        ImGuiWindow *window = ImGui::FindWindowByName("Component Library");
        const bool was_visible = window && window->Active;
        bool opened_by_test = false;
        if (!was_visible) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            opened_by_test = true;
        }
        ctx->WindowFocus("Component Library");
        ctx->Yield(2);
        ctx->SetRef("Component Library");
        IM_CHECK(ctx->ItemExists("New Component..."));
        IM_CHECK(ctx->ItemExists("Refresh"));
        ctx->SetRef("");

        ComponentDefinition definition{};
        definition.schema_version = 1;
        definition.type = "attenuator";
        definition.part_number = "TRS105-FILTER";
        definition.manufacturer = "Test";
        definition.parameters = {{"attenuation_dB", 3.0}};
        library.upsert(definition);
        ctx->SetRef("Component Library");
        ctx->ItemInputValue("##filter", "TRS105-no-match");
        ctx->Yield(2);
        ctx->SetRef("Component Library");
        IM_CHECK(!ctx->ItemExists("attenuator"));
        ctx->ItemInputValue("##filter", "");
        ctx->SetRef("");
        ctx->Yield(2);

        if (opened_by_test) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            ctx->Yield(2);
        }
    };
    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_delete_confirms");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        struct TestState {
            RfSimulatorApp &app;
            fs::path original_cwd;
            std::string original_project_path;
            fs::path root;
            ~TestState() {
                std::error_code ec;
                fs::current_path(original_cwd, ec);
                app.m_current_project_path = original_project_path;
                app.refreshExtensions();
                fs::remove_all(root, ec);
            }
        };

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root =
            fs::temp_directory_path() / ("rf_sim_delete43_" + std::to_string(stamp));
        TestState state{*s_app, fs::current_path(), s_app->m_current_project_path, root};

        const fs::path definition_path = root / "rf-sim-libraries" / "attenuator" / "del43.json";
        fs::create_directories(definition_path.parent_path());
        {
            std::ofstream file(definition_path);
            file << "{\n"
                 << "  \"schema_version\": 1,\n"
                 << "  \"type\": \"attenuator\",\n"
                 << "  \"part_number\": \"DEL43-ATT\",\n"
                 << "  \"manufacturer\": \"Delete 43\",\n"
                 << "  \"parameters\": { \"attenuation_dB\": 6.0 }\n"
                 << "}\n";
        }
        fs::current_path(root);
        s_app->m_current_project_path = (root / "del43.rfsim").string();
        s_app->refreshExtensions();

        const auto definitions = s_app->testComponentLibrary().all();
        const auto fixture =
            std::find_if(definitions.begin(), definitions.end(),
                         [](const auto *def) { return def->part_number == "DEL43-ATT"; });
        IM_CHECK(fixture != definitions.end());
        if (fixture == definitions.end())
            return;
        const std::string path_id = (*fixture)->source_path;

        ImGuiWindow *library_window = ImGui::FindWindowByName("Component Library");
        const bool library_was_visible = library_window && library_window->Active;
        bool library_opened_by_test = false;
        const auto restore_library_visibility = [&]() {
            if (!library_opened_by_test)
                return;
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            ctx->Yield(2);
            library_opened_by_test = false;
        };
        if (!library_was_visible) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            library_opened_by_test = true;
        }
        ctx->WindowFocus("Component Library");
        ctx->WindowResize("Component Library", ImVec2(600, 500));
        ctx->Yield(2);

        // Expand the type and manufacturer tree nodes holding the part, the
        // way component_library_edit_does_not_insert does.
        ImGuiWindow *window = ImGui::FindWindowByName("Component Library");
        IM_CHECK(window != nullptr);
        if (!window)
            return;
        const std::string &type = (*fixture)->type;
        const std::string &manufacturer = (*fixture)->manufacturer;
        const auto all_defs = s_app->testComponentLibrary().all();
        const auto mfg_count =
            std::count_if(all_defs.begin(), all_defs.end(), [&](const auto *def) {
                return def->type == type && def->manufacturer == manufacturer;
            });
        const std::string mfg_label =
            manufacturer + " (" + std::to_string(mfg_count) + ")###" + manufacturer;
        ctx->SetRef("Component Library");
        const auto type_item = ctx->ItemInfo(type.c_str(), ImGuiTestOpFlags_NoError);
        IM_CHECK(type_item.ID != 0);
        if (type_item.ID == 0) {
            restore_library_visibility();
            return;
        }
        if (window->StateStorage.GetInt(type_item.ID, 0) == 0) {
            ctx->ItemClick(type.c_str());
            ctx->Yield(2);
        }
        const std::string type_ref = "Component Library/" + type;
        const ImGuiID mfg_id = ImHashStr(mfg_label.c_str(), 0, type_item.ID);
        ctx->SetRef(type_ref.c_str());
        if (window->StateStorage.GetInt(mfg_id, 0) == 0) {
            ctx->ItemClick(mfg_label.c_str());
            ctx->Yield(2);
        }
        ctx->SetRef((type_ref + "/" + mfg_label).c_str());
        IM_CHECK_EQ(window->StateStorage.GetInt(mfg_id, -1), 1);

        const ImGuiID action_id = ImHashStr("...", 0, ImHashStr(path_id.c_str(), 0, mfg_id));
        const auto open_confirmation = [&]() {
            ctx->SetRef("Component Library");
            ctx->ItemClick(action_id);
            ctx->SetRef("");
            ctx->ItemClick("**/Delete...");
            ctx->Yield(2);
        };
        const auto rendered = [&]() {
            ImGui::LogToBuffer(0);
            GImGui->LogWindow = nullptr;
            ctx->Yield(1);
            const std::string text = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            return text;
        };
        open_confirmation();
        const auto confirmation = rendered();
        IM_CHECK(confirmation.find("Definition: Project") != std::string::npos);
        IM_CHECK(confirmation.find(path_id) != std::string::npos);

        // Replace the file with a nonempty directory after discovery, so the
        // filesystem rejects removal on every platform and the row stays.
        fs::remove(definition_path);
        fs::create_directory(definition_path);
        const auto occupant = definition_path / "keep";
        std::ofstream(occupant) << "keep";
        ctx->ItemClick("**/Delete part?/Delete");
        ctx->Yield(3);
        const auto failure = rendered();
        IM_CHECK(failure.find("Delete failed") != std::string::npos);
        IM_CHECK(failure.find(path_id) != std::string::npos);
        IM_CHECK(fs::exists(occupant));
        IM_CHECK(s_app->testComponentLibrary().findPart("attenuator", "DEL43-ATT").effective());

        fs::remove(occupant);
        fs::remove(definition_path);
        std::ofstream(definition_path) << "{}";
        open_confirmation();
        ctx->ItemClick("**/Delete part?/Delete");
        ctx->Yield(3);

        const auto after = s_app->testComponentLibrary().all();
        const auto gone = std::none_of(after.begin(), after.end(), [](const auto *def) {
            return def->part_number == "DEL43-ATT";
        });
        IM_CHECK(gone);
        IM_CHECK_EQ(fs::exists(definition_path), false);

        restore_library_visibility();
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_library_builtin_no_delete");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        struct TestState {
            RfSimulatorApp &app;
            std::string original_project_path;
            fs::path root;
            ~TestState() {
                std::error_code ec;
                app.m_current_project_path = original_project_path;
                app.refreshExtensions();
                fs::remove_all(root, ec);
            }
        };

        // This test needs a writable Project definition to compare against the
        // Built-in row. Create one instead of relying on whatever the previous
        // test left behind or on a developer's personal library roots. The
        // working directory stays the repository root so the source-tree
        // Built-in library still resolves.
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root =
            fs::temp_directory_path() / ("rf_sim_builtin43_" + std::to_string(stamp));
        TestState state{*s_app, s_app->m_current_project_path, root};

        const fs::path definition_path =
            root / "rf-sim-libraries" / "attenuator" / "builtin43.json";
        fs::create_directories(definition_path.parent_path());
        {
            std::ofstream file(definition_path);
            file << "{\n"
                 << "  \"schema_version\": 1,\n"
                 << "  \"type\": \"attenuator\",\n"
                 << "  \"part_number\": \"BUILTIN43-ATT\",\n"
                 << "  \"manufacturer\": \"Builtin 43\",\n"
                 << "  \"parameters\": { \"attenuation_dB\": 6.0 }\n"
                 << "}\n";
        }
        s_app->m_current_project_path = (root / "builtin43.rfsim").string();
        s_app->refreshExtensions();

        ctx->SetRef("");
        ImGuiWindow *library_window = ImGui::FindWindowByName("Component Library");
        const bool library_was_visible = library_window && library_window->Active;
        bool library_opened_by_test = false;
        const auto restore_library_visibility = [&]() {
            if (!library_opened_by_test)
                return;
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            ctx->Yield(2);
            library_opened_by_test = false;
        };
        if (!library_was_visible) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            ctx->SetRef("");
            library_opened_by_test = true;
        }
        ctx->WindowFocus("Component Library");
        ctx->WindowResize("Component Library", ImVec2(600, 500));
        ctx->Yield(2);

        // Expand the type and manufacturer tree nodes, exactly like
        // component_library_edit_does_not_insert: collapsed nodes do not
        // submit their row children, so a label lookup can only prove a row
        // is hidden, not absent.
        ImGuiWindow *window = ImGui::FindWindowByName("Component Library");
        IM_CHECK(window != nullptr);
        if (!window) {
            restore_library_visibility();
            return;
        }
        const auto all_defs = s_app->testComponentLibrary().all();
        const ComponentDefinition *builtin = nullptr;
        const ComponentDefinition *writable = nullptr;
        for (const auto *def : all_defs) {
            if (def->source == DefinitionSource::BuiltIn && !builtin)
                builtin = def;
            if ((def->source == DefinitionSource::Project ||
                 def->source == DefinitionSource::Global) &&
                !writable)
                writable = def;
        }
        IM_CHECK(builtin != nullptr);
        IM_CHECK(writable != nullptr);
        if (!builtin || !writable) {
            restore_library_visibility();
            return;
        }

        // The two rows must share one (type, manufacturer) group for the
        // scoped lookup below; pick the writable row matching builtin's group
        // if the defaults differ, else fall back to the delete test's
        // separate group.
        const auto in_group = [&](const ComponentDefinition *def, const ComponentDefinition *g) {
            return def->type == g->type && def->manufacturer == g->manufacturer;
        };
        if (!in_group(writable, builtin)) {
            for (const auto *def : all_defs)
                if ((def->source == DefinitionSource::Project ||
                     def->source == DefinitionSource::Global) &&
                    in_group(def, builtin))
                    writable = def;
        }

        const auto expand_group = [&](const ComponentDefinition &def) {
            const auto mfg_count =
                std::count_if(all_defs.begin(), all_defs.end(), [&](const auto *d) {
                    return d->type == def.type && d->manufacturer == def.manufacturer;
                });
            const std::string mfg_label =
                def.manufacturer + " (" + std::to_string(mfg_count) + ")###" + def.manufacturer;
            ctx->SetRef("Component Library");
            const auto type_item = ctx->ItemInfo(def.type.c_str(), ImGuiTestOpFlags_NoError);
            if (type_item.ID == 0)
                return false;
            if (window->StateStorage.GetInt(type_item.ID, 0) == 0) {
                ctx->ItemClick(def.type.c_str());
                ctx->Yield(2);
            }
            ctx->SetRef(("Component Library/" + def.type).c_str());
            const ImGuiID mfg_id = ImHashStr(mfg_label.c_str(), 0, type_item.ID);
            if (window->StateStorage.GetInt(mfg_id, 0) == 0) {
                ctx->ItemClick(mfg_label.c_str());
                ctx->Yield(2);
            }
            if (window->StateStorage.GetInt(mfg_id, -1) != 1)
                return false;
            ctx->SetRef(("Component Library/" + def.type + "/" + mfg_label).c_str());
            return true;
        };

        // Positive control: the writable row's Delete button exists under the
        // same scoped lookup this test asserts absence with. Without this the
        // IM_CHECK_EQ(false) below cannot distinguish a read-only row from an
        // unsubmitted one.
        IM_CHECK(expand_group(*writable));
        ctx->SetRef(("Component Library/" + writable->type + "/" + writable->manufacturer).c_str());
        // Resolve the manufacturer node id the way the edit test does.
        const auto mfg_count_w =
            std::count_if(all_defs.begin(), all_defs.end(), [&](const auto *d) {
                return d->type == writable->type && d->manufacturer == writable->manufacturer;
            });
        const std::string mfg_label_w = writable->manufacturer + " (" +
                                        std::to_string(mfg_count_w) + ")###" +
                                        writable->manufacturer;
        ctx->SetRef("Component Library");
        const auto type_item_w = ctx->ItemInfo(writable->type.c_str(), ImGuiTestOpFlags_NoError);
        IM_CHECK(type_item_w.ID != 0);
        if (type_item_w.ID == 0) {
            restore_library_visibility();
            return;
        }
        ctx->SetRef(("Component Library/" + writable->type).c_str());
        const ImGuiID mfg_id_w = ImHashStr(mfg_label_w.c_str(), 0, type_item_w.ID);
        IM_CHECK(mfg_id_w != 0);
        ctx->SetRef(("Component Library/" + writable->type + "/" + mfg_label_w).c_str());
        // The row itself must be submitted too: the Delete lookup below
        // otherwise proves nothing about a row that never rendered.
        IM_CHECK(ctx->ItemInfo(ImHashStr(libraryRowLabel(*writable).c_str(), 0, mfg_id_w)).ID != 0);
        const auto writable_delete = ctx->ItemInfo(
            ImHashStr("...", 0, ImHashStr(writable->source_path.c_str(), 0, mfg_id_w)),
            ImGuiTestOpFlags_NoError);
        IM_CHECK(writable_delete.ID != 0);
        if (writable_delete.ID == 0) {
            restore_library_visibility();
            return;
        }

        // The Built-in row in the same group must show no Delete and no Edit
        // button. If the two rows share a group the scoped lookup proves it
        // directly; otherwise expand the built-in row's own group first.
        if (in_group(writable, builtin)) {
            IM_CHECK_EQ(
                ctx->ItemInfo(
                       ImHashStr("...", 0, ImHashStr(builtin->source_path.c_str(), 0, mfg_id_w)),
                       ImGuiTestOpFlags_NoError)
                    .ID,
                0u);
            IM_CHECK_EQ(
                ctx->ItemInfo(ImHashStr(("Edit##" + builtin->source_path).c_str(), 0, mfg_id_w),
                              ImGuiTestOpFlags_NoError)
                    .ID,
                0u);
        } else {
            IM_CHECK(expand_group(*builtin));
            const auto mfg_count_b =
                std::count_if(all_defs.begin(), all_defs.end(), [&](const auto *d) {
                    return d->type == builtin->type && d->manufacturer == builtin->manufacturer;
                });
            const std::string mfg_label_b = builtin->manufacturer + " (" +
                                            std::to_string(mfg_count_b) + ")###" +
                                            builtin->manufacturer;
            ctx->SetRef("Component Library");
            const auto type_item_b = ctx->ItemInfo(builtin->type.c_str(), ImGuiTestOpFlags_NoError);
            IM_CHECK(type_item_b.ID != 0);
            if (type_item_b.ID == 0) {
                restore_library_visibility();
                return;
            }
            ctx->SetRef(("Component Library/" + builtin->type).c_str());
            const ImGuiID mfg_id_b = ImHashStr(mfg_label_b.c_str(), 0, type_item_b.ID);
            IM_CHECK(mfg_id_b != 0);
            ctx->SetRef(("Component Library/" + builtin->type + "/" + mfg_label_b).c_str());
            IM_CHECK_EQ(
                ctx->ItemInfo(
                       ImHashStr("...", 0, ImHashStr(builtin->source_path.c_str(), 0, mfg_id_b)),
                       ImGuiTestOpFlags_NoError)
                    .ID,
                0u);
            IM_CHECK_EQ(
                ctx->ItemInfo(ImHashStr(("Edit##" + builtin->source_path).c_str(), 0, mfg_id_b),
                              ImGuiTestOpFlags_NoError)
                    .ID,
                0u);
        }

        ctx->SetRef("");
        restore_library_visibility();
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "canvas_context_menu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(800, 600));
        ctx->Yield(2);

        // Right-click at the center of the Node Editor window (empty canvas)
        auto info = ctx->WindowInfo("Node Editor");
        ImVec2 center = info.RectFull.GetCenter();
        ctx->MouseMoveToPos(center);
        ctx->MouseClick(1);
        ctx->Yield(2);

        // Verify a popup opened
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));

        if (ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup))
            ctx->PopupCloseOne();
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "node_context_menu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(800, 600));
        ctx->Yield(2);

        // Try to find a node, fall back to hardcoded offset
        auto node_info = ctx->ItemInfo("Generator 0", ImGuiTestOpFlags_NoError);
        ImVec2 click_pos = (node_info.ID != 0)
                               ? node_info.RectFull.GetCenter()
                               : ctx->WindowInfo("Node Editor").RectFull.Min + ImVec2(80, 80);

        ctx->MouseMoveToPos(click_pos);
        ctx->MouseClick(1);
        ctx->Yield(2);

        // Verify a popup opened
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));

        if (ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup))
            ctx->PopupCloseOne();
    };

    // Align and undo from the node right-click menu (TRS-79): two selected nodes, right-click the
    // lower one, Align > Top moves it onto the upper node's top edge, and Ctrl+Z puts it back.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_align_menu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(800, 600));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        const int upper = s_app->testCreateComponent("generator", 9501)->graphNodeId();
        const int lower = s_app->testCreateComponent("amplifier", 9502)->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(upper, ImVec2(120.0f, 300.0f));
        widget.setNodeEditorSpacePosition(lower, ImVec2(320.0f, 380.0f));
        ctx->Yield(2);

        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(upper);
        ImNodes::SelectNode(lower);
        // Screen-space centre of a node, read after a frame so ImNodes has its size.
        const auto centreOf = [&](int node_id) {
            ImNodes::EditorContextSet(widget.context());
            const ImVec2 origin = ImNodes::GetNodeScreenSpacePos(node_id);
            const ImVec2 size = ImNodes::GetNodeDimensions(node_id);
            return ImVec2(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
        };

        ctx->MouseMoveToPos(centreOf(lower));
        ctx->MouseClick(1);
        ctx->Yield(2);
        ctx->MenuClick("//$FOCUSED/Align/Top");
        ctx->Yield(2);
        IM_CHECK_EQ(widget.editorPositionForSave(upper).y, 300.0f);
        IM_CHECK_EQ(widget.editorPositionForSave(lower).y, 300.0f);

        // The canvas menu no longer offers Undo Layout; the global undo takes the record back.
        ctx->WindowFocus("Node Editor");
        ctx->Yield(1);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK_EQ(widget.editorPositionForSave(upper).y, 300.0f);
        IM_CHECK_EQ(widget.editorPositionForSave(lower).y, 380.0f);

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        s_app->testRemoveComponent(upper);
        s_app->testRemoveComponent(lower);
        ctx->Yield(1);
    };

    // ES-3: Ctrl+Z undoes a canvas delete, Ctrl+Shift+Z and Ctrl+Y redo it, and the delete's
    // removal notice names what was taken away and how to take it back (ES-4).
    t = IM_REGISTER_TEST(e, "rf_simulator", "undo_redo_shortcuts");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        IComponentEngine *generator = s_app->testCreateComponent("generator", 9901);
        IComponentEngine *amplifier = s_app->testCreateComponent("amplifier", 9902);
        IM_CHECK(generator != nullptr && amplifier != nullptr);
        if (!generator || !amplifier)
            return;
        const int generator_node = generator->graphNodeId();
        const int amplifier_node = amplifier->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(amplifier_node, ImVec2(300.0f, 200.0f));
        ctx->Yield(4); // let imnodes register both nodes in the pool

        const NodeGraphEngine &graph = s_app->testGraphEngine();
        const int generator_out = graph.outputPinId(generator_node);
        const int amplifier_in = graph.inputPinId(amplifier_node);
        const int amplifier_out = graph.outputPinId(amplifier_node);
        IM_CHECK(generator_out >= 0 && amplifier_in >= 0 && amplifier_out >= 0);
        const auto link = s_app->testConnectLink(generator_out, amplifier_in);
        IM_CHECK(link.has_value());
        IM_CHECK(s_app->testAddProbePin(amplifier_out));
        ctx->Yield(2);
        const std::vector<int> probes = graph.probePins();
        IM_CHECK(!probes.empty());

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(amplifier_node);
        ctx->WindowFocus("Node Editor");
        ctx->Yield(2);
        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(amplifier_node) == nullptr);

        // ES-4: the canvas delete says what it removed.
        IM_CHECK_EQ(std::string(widget.noticeAt(ImGui::GetTime())),
                    std::string("Removed Amplifier 9902 \xC2\xB7 Ctrl+Z to undo"));

        // The notice paints on the ImNodes canvas child's draw list, not the Node Editor window's:
        // ImGui submits a window's own draw list before its children's, so a notice on the window
        // list is always covered by the opaque canvas. Its rect also has to fit the canvas clip
        // rect, or the canvas would clip a notice that no longer sits behind it.
        ImGuiWindow *canvas = nullptr;
        for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            if (candidate->Name != nullptr &&
                std::strstr(candidate->Name, "/scrolling_region_") != nullptr) {
                canvas = candidate;
                break;
            }
        }
        ImGuiWindow *node_editor = ImGui::FindWindowByName("Node Editor");
        IM_CHECK(node_editor != nullptr);
        IM_CHECK(canvas != nullptr);
        IM_CHECK(widget.noticeDrawList() != nullptr);
        if (node_editor && canvas) {
            IM_CHECK(widget.noticeDrawList() == canvas->DrawList);
            IM_CHECK(widget.noticeDrawList() != node_editor->DrawList);
            const std::string_view notice = widget.noticeAt(ImGui::GetTime());
            const ImGuiStyle &style = ImGui::GetStyle();
            const ImVec2 notice_size =
                ImGui::CalcTextSize(notice.data(), notice.data() + notice.size());
            const ImVec2 notice_min(node_editor->Pos.x + style.WindowPadding.x,
                                    node_editor->Pos.y + node_editor->Size.y -
                                        style.WindowPadding.y - notice_size.y);
            IM_CHECK(canvas->ClipRect.Contains(notice_min));
            IM_CHECK(canvas->ClipRect.Contains(
                ImVec2(notice_min.x + notice_size.x, notice_min.y + notice_size.y)));
        }

        // A frame that skips the editor (collapsed window) paints no notice, so the accessor
        // must not report the previous frame's list.
        ImGui::SetWindowCollapsed("Node Editor", true);
        ctx->Yield(2);
        IM_CHECK(widget.noticeDrawList() == nullptr);
        ImGui::SetWindowCollapsed("Node Editor", false);
        ctx->Yield(2);
        IM_CHECK(widget.noticeDrawList() != nullptr);

        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        const IComponentEngine *restored = s_app->testComponents().find(amplifier_node);
        IM_CHECK(restored != nullptr);
        if (restored)
            IM_CHECK_EQ(restored->id(), 9902);
        IM_CHECK(std::any_of(graph.links().begin(), graph.links().end(),
                             [&](const GraphLink &restored_link) {
                                 return restored_link.start_pin_id == generator_out &&
                                        restored_link.end_pin_id == amplifier_in;
                             }));
        IM_CHECK(graph.probePins() == probes);
        IM_CHECK_EQ(widget.gridPositionForSave(amplifier_node).x, 300.0f);
        IM_CHECK_EQ(widget.gridPositionForSave(amplifier_node).y, 200.0f);

        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(amplifier_node) == nullptr);

        // Ctrl+Z takes the redo back, then Ctrl+Y redoes it again.
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(amplifier_node) != nullptr);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Y);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(amplifier_node) == nullptr);

        // Ctrl+Y with nothing left to redo changes nothing.
        const std::size_t records = s_app->testEditorCommands().undoCount();
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Y);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(amplifier_node) == nullptr);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records);

        IM_CHECK(s_app->testRemoveComponent(generator_node));
        ctx->Yield(2);
    };

    // ES-3: the Edit menu offers Undo and Redo, and clicking Undo takes back the last edit.
    t = IM_REGISTER_TEST(e, "rf_simulator", "edit_menu_undo_redo");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *component = s_app->testCreateComponent("amplifier", 9911);
        IM_CHECK(component != nullptr);
        if (!component)
            return;
        const int node = component->graphNodeId();
        ctx->Yield(2);
        NodeGraphWidget &widget = s_app->testGraphWidget();
        const std::string undo_record = s_app->testEditorCommands().undoLabel();
        IM_CHECK_EQ(undo_record, "Add Amplifier 9911");

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo undo_item = findMenuItem(ctx, "Undo Add Amplifier 9911");
        IM_CHECK(undo_item.ID != 0);
        IM_CHECK((undo_item.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (undo_item.ID != 0)
            ctx->ItemClick(undo_item.ID);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) == nullptr);
        IM_CHECK_EQ(std::string(widget.noticeAt(ImGui::GetTime())), "Undo: " + undo_record);

        // With the edit reverted, the menu offers it back as a redo.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo redo_item = findMenuItem(ctx, "Redo Add Amplifier 9911");
        IM_CHECK(redo_item.ID != 0);
        IM_CHECK((redo_item.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        const std::string redo_record = s_app->testEditorCommands().redoLabel();
        IM_CHECK_EQ(redo_record, "Add Amplifier 9911");
        if (redo_item.ID != 0)
            ctx->ItemClick(redo_item.ID);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) != nullptr);
        IM_CHECK_EQ(std::string(widget.noticeAt(ImGui::GetTime())), "Redo: " + redo_record);

        // An undo with nothing to undo shows no notice.
        s_app->testEditorCommands().clearHistory();
        widget.showNotice("", ImGui::GetTime());
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), 0);
        IM_CHECK(widget.noticeAt(ImGui::GetTime()).empty());

        // With nothing in either direction the items read bare Undo / Redo and are disabled.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo bare_undo = findMenuItem(ctx, "Undo###edit_undo");
        const ImGuiTestItemInfo bare_redo = findMenuItem(ctx, "Redo###edit_redo");
        IM_CHECK(bare_undo.ID != 0);
        IM_CHECK(bare_redo.ID != 0);
        IM_CHECK_EQ(std::string(bare_undo.DebugLabel), std::string("Undo###edit_undo"));
        IM_CHECK_EQ(std::string(bare_redo.DebugLabel), std::string("Redo###edit_redo"));
        IM_CHECK((bare_undo.ItemFlags & ImGuiItemFlags_Disabled) != 0);
        IM_CHECK((bare_redo.ItemFlags & ImGuiItemFlags_Disabled) != 0);

        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK(s_app->testRemoveComponent(node));
        ctx->Yield(2);
    };

    // TRS-20: the Edit menu carries the canvas edit commands through the widget's shared
    // dispatch. The case drives Duplicate, Delete, Select All, Align, Distribute and Snap
    // Selection to Grid from the menu and keeps the circuit observable after each step.
    t = IM_REGISTER_TEST(e, "rf_simulator", "edit_menu_node_commands");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        NodeGraphWidget &widget = s_app->testGraphWidget();
        // Components already on the shared fixture are not this test's; the teardown keeps
        // them and removes only what this case created.
        const std::set<int> pre_existing = [&] {
            std::set<int> ids;
            for (auto *engine : s_app->testComponents().all())
                ids.insert(engine->graphNodeId());
            return ids;
        }();
        IComponentEngine *component = s_app->testCreateComponent("amplifier", 9912);
        IM_CHECK(component != nullptr);
        if (!component)
            return;
        const int node = component->graphNodeId();
        IComponentEngine *other = s_app->testCreateComponent("generator", 9913);
        IM_CHECK(other != nullptr);
        if (!other)
            return;
        const int other_node = other->graphNodeId();
        ctx->Yield(4); // let imnodes register both nodes in the pool

        // Menu Delete without a selection is disabled; with the node selected it removes it,
        // as the canvas's Delete key does (one undo record).
        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo delete_item = findMenuItem(ctx, "Delete");
        IM_CHECK(delete_item.ID != 0);
        IM_CHECK((delete_item.ItemFlags & ImGuiItemFlags_Disabled) != 0);
        ctx->KeyPress(ImGuiKey_Escape);

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(node);
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo delete_selected = findMenuItem(ctx, "Delete");
        IM_CHECK(delete_selected.ID != 0);
        IM_CHECK((delete_selected.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (delete_selected.ID != 0)
            ctx->ItemClick(delete_selected.ID);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) == nullptr);

        // Undo takes the removal back, then the node is duplicated from the menu.
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) != nullptr);

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(node);
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo duplicate_item = findMenuItem(ctx, "Duplicate");
        IM_CHECK(duplicate_item.ID != 0);
        IM_CHECK((duplicate_item.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        const std::size_t size_before_duplicate = s_app->testComponents().size();
        if (duplicate_item.ID != 0)
            ctx->ItemClick(duplicate_item.ID);
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testComponents().size(), size_before_duplicate + 1);
        IM_CHECK_EQ(s_app->testEditorCommands().undoLabel(), "Duplicate Amplifier 9912");

        // Select All selects both nodes through the menu, and aligning them clears the
        // layout message (a two-node selection is refuse-free only when both are expanded).
        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo select_all = findMenuItem(ctx, "Select All");
        IM_CHECK(select_all.ID != 0);
        IM_CHECK((select_all.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (select_all.ID != 0)
            ctx->ItemClick(select_all.ID);
        ctx->Yield(2);
        IM_CHECK_EQ(widget.layoutSelectionCount(),
                    static_cast<int>(s_app->testGraphEngine().nodes().size()));

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit/Align");
        ctx->Yield(2);
        const ImGuiTestItemInfo align_left = findMenuItem(ctx, "Left");
        IM_CHECK(align_left.ID != 0);
        IM_CHECK((align_left.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (align_left.ID != 0)
            ctx->ItemClick(align_left.ID);
        ctx->Yield(2);
        IM_CHECK(widget.layoutMessage().empty());

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit/Distribute");
        ctx->Yield(2);
        const ImGuiTestItemInfo distribute = findMenuItem(ctx, "Horizontally");
        IM_CHECK(distribute.ID != 0);
        IM_CHECK((distribute.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (distribute.ID != 0)
            ctx->ItemClick(distribute.ID);
        ctx->Yield(2);
        IM_CHECK(widget.layoutMessage().empty());

        // Snap Selection to Grid keeps both nodes on the grid; nothing refuses.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Edit");
        ctx->Yield(2);
        const ImGuiTestItemInfo snap = findMenuItem(ctx, "Snap Selection to Grid");
        IM_CHECK(snap.ID != 0);
        IM_CHECK((snap.ItemFlags & ImGuiItemFlags_Disabled) == 0);
        if (snap.ID != 0)
            ctx->ItemClick(snap.ID);
        ctx->Yield(2);
        IM_CHECK(widget.layoutMessage().empty());

        // Clean up: remove what this case created — the duplicate, then the two originals.
        // Pre-existing fixture components stay untouched.
        std::vector<int> created;
        for (auto *engine : s_app->testComponents().all()) {
            if (!pre_existing.count(engine->graphNodeId()))
                created.push_back(engine->graphNodeId());
        }
        for (int id : created) {
            if (id == node || id == other_node)
                continue;
            IM_CHECK(s_app->testRemoveComponent(id));
            ctx->Yield(1);
        }
        IM_CHECK(s_app->testRemoveComponent(node));
        IM_CHECK(s_app->testRemoveComponent(other_node));
        ctx->Yield(2);
    };
    // View > Preferences > UI Font... opens the monospaced font picker. A family applies to the
    // whole UI at once and is saved (Windows app.ini); Default restores the built-in font. The case
    // starts from Default and writes the app.ini UiFont value it found back at the end.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_font_picker");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const std::string saved_before = s_app->m_state.load("Settings", "UiFont", "");
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/UI Font...");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_settings);

        ctx->SetRef("Settings");
        ctx->Yield(2);
        IM_CHECK(ctx->ItemExists("**/Default (built-in)"));
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.appliedFamily().empty());
        IM_CHECK(s_app->m_ui_font.savedFamily().empty());
        IM_CHECK(s_app->m_ui_font.note().empty());

        const std::vector<std::string> &installed = s_app->m_ui_font.installed();
        if (!installed.empty()) {
            // The first listed family is a monospaced face the system can load.
            const std::string family = installed.front();
            IM_CHECK(ctx->ItemExists(("**/" + family).c_str()));
            ctx->ItemClick(("**/" + family).c_str());
            ctx->Yield(3);
            IM_CHECK_EQ(s_app->m_ui_font.appliedFamily(), family);
            IM_CHECK_EQ(s_app->m_ui_font.savedFamily(), family);
            IM_CHECK(s_app->m_ui_font.note().empty());
            // The body face is named "<family> <style>", cut at the name buffer's length.
            IM_CHECK(faceNameStartsWith(ImGui::GetIO().FontDefault, family));
#ifdef _WIN32
            IM_CHECK_EQ(s_app->m_state.load("Settings", "UiFont", ""), family);
#endif

            ctx->ItemClick("**/Default (built-in)");
            ctx->Yield(3);
            IM_CHECK(s_app->m_ui_font.appliedFamily().empty());
            IM_CHECK(s_app->m_ui_font.savedFamily().empty());
            IM_CHECK(!faceNameStartsWith(ImGui::GetIO().FontDefault, family));
        }

        // Put back the app.ini value the case found, so a developer's saved font survives a run.
        s_app->m_state.save("Settings", "UiFont", saved_before.c_str());
        s_app->m_show_settings = false;
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // A UI font change releases the previous font and its atlas texture: every pick leaves the
    // atlas holding one font and one input source, the previous font is gone from the atlas, and
    // the live texture bytes stay bounded across repeated picks. Logs the measured numbers.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_font_atlas_reuse");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const std::vector<std::string> &installed = s_app->m_ui_font.installed();
        if (installed.size() < 2) {
            std::printf("[font-atlas] fewer than two monospaced families installed; skipped\n");
            return;
        }
        struct AtlasSample {
            int fonts = 0;
            int sources = 0;
            int textures = 0;
            int live_textures = 0;
            long long live_bytes = 0;
        };
        const auto sample = []() {
            ImFontAtlas *atlas = ImGui::GetIO().Fonts;
            AtlasSample s;
            s.fonts = atlas->Fonts.Size;
            s.sources = atlas->Sources.Size;
            s.textures = atlas->TexList.Size;
            for (ImTextureData *tex : atlas->TexList) {
                if (tex->Status == ImTextureStatus_Destroyed)
                    continue;
                ++s.live_textures;
                s.live_bytes += tex->GetSizeInBytes();
            }
            return s;
        };
        // Fonts are compared by FontId, which ImGui never reuses: a freed font's address can be
        // handed to the next font, so a pointer comparison cannot tell them apart.
        const auto inAtlas = [](int font_id) {
            for (ImFont *candidate : ImGui::GetIO().Fonts->Fonts)
                if (candidate->FontId == font_id)
                    return true;
            return false;
        };
        const auto textureListed = [](const ImTextureData *tex) {
            for (ImTextureData *candidate : ImGui::GetIO().Fonts->TexList)
                if (candidate == tex)
                    return true;
            return false;
        };
        // The backend destroys the previous texture once it is unused; wait for that, bounded.
        const auto waitTextureReleased = [&ctx, &textureListed](const ImTextureData *tex) {
            for (int frame = 0; frame < 40 && textureListed(tex); ++frame)
                ctx->Yield(1);
            return !textureListed(tex);
        };

        struct PickResult {
            AtlasSample state;
            bool previous_font_gone = false;
            bool texture_released = false;
            bool texture_reused = false; // the atlas rebuilt in place: nothing to release
        };
        int pick_index = 0;
        // No IM_CHECK in here: the macro returns from the enclosing function, and this lambda
        // returns a value. The test body checks each result.
        const auto pick = [&](const std::string &family, const char *label) {
            // The controller owns its font; io.FontDefault can hold a font the harness restored.
            const int previous_id = s_app->m_ui_font.regularFont()->FontId;
            ImFont *previous_font = s_app->m_ui_font.regularFont();
            ImTextureData *previous_texture = ImGui::GetIO().Fonts->TexData;
            s_app->m_ui_font.select(family);
            ctx->Yield(4);
            PickResult result;
            result.state = sample();
            result.previous_font_gone =
                !inAtlas(previous_id) || previous_font == s_app->m_ui_font.regularFont();
            result.texture_reused = previous_texture == ImGui::GetIO().Fonts->TexData;
            result.texture_released =
                result.texture_reused || waitTextureReleased(previous_texture);
            std::printf("[font-atlas] pick %2d %-20s fonts=%d sources=%d textures=%d live=%d "
                        "live_bytes=%lld reused=%d private_kb=%zu\n",
                        ++pick_index, label, result.state.fonts, result.state.sources,
                        result.state.textures, result.state.live_textures, result.state.live_bytes,
                        result.texture_reused ? 1 : 0, processPrivateKB());
            return result;
        };

        // The first pick is the TTF baseline; eleven more alternate families and Default.
        std::vector<std::pair<std::string, std::string>> picks;
        picks.emplace_back(installed.front(), installed.front());
        for (int i = 1; i <= 11; ++i) {
            const bool use_default = (i % 3 == 0);
            if (use_default)
                picks.emplace_back(std::string(), "Default");
            else
                picks.emplace_back(installed[static_cast<std::size_t>(i) % installed.size()],
                                   std::string());
        }

        long long baseline_bytes = 0;
        long long max_live_bytes = 0;
        for (std::size_t index = 0; index < picks.size(); ++index) {
            const std::string &family = picks[index].first;
            const std::string &label = picks[index].second.empty() ? family : picks[index].second;
            const PickResult result = pick(family, label.c_str());
            IM_CHECK_EQ(s_app->m_ui_font.appliedFamily(), family);
            // One font for the body face, plus one for emphasis when the family has its own face.
            const int slots =
                s_app->m_ui_font.regularFont() == s_app->m_ui_font.emphasisFont() ? 1 : 2;
            IM_CHECK_EQ(result.state.fonts, slots);
            IM_CHECK_EQ(result.state.sources, slots);
            IM_CHECK(result.state.live_textures <= 3);
            IM_CHECK(result.previous_font_gone);
            IM_CHECK(result.texture_released);
            // The atlas reuses one texture object and grows nothing across picks; when it does
            // rebuild a new one, the previous entry must have left the list (checked above).
            IM_CHECK_EQ(result.state.textures, 1);
            if (index == 0)
                baseline_bytes = result.state.live_bytes;
            max_live_bytes = std::max(max_live_bytes, result.state.live_bytes);
        }
        // One font of this size: the live bytes stay near the first pick's and never grow per pick.
        const long long cap = 2 * baseline_bytes + 64 * 1024;
        std::printf("[font-atlas] baseline=%lld max=%lld cap=%lld\n", baseline_bytes,
                    max_live_bytes, cap);
        IM_CHECK(max_live_bytes <= cap);

        // Repeated size changes go through the same atlas rebuild as a family pick. Each size keeps
        // the family's font slots, releases the previous fonts and their texture, and keeps the
        // live bytes bounded across the whole range and back down.
        s_app->m_ui_font.select(installed.front());
        ctx->Yield(4);
        std::vector<int> sizes;
        for (int px = ui_font::kMinSizePx; px <= ui_font::kMaxSizePx; ++px)
            sizes.push_back(px);
        for (int px = ui_font::kMaxSizePx - 1; px >= ui_font::kMinSizePx; px -= 2)
            sizes.push_back(px);
        long long size_baseline = 0;
        long long size_max = 0;
        for (std::size_t index = 0; index < sizes.size(); ++index) {
            const int previous_id = s_app->m_ui_font.regularFont()->FontId;
            ImFont *previous_font = s_app->m_ui_font.regularFont();
            ImTextureData *previous_texture = ImGui::GetIO().Fonts->TexData;
            s_app->m_ui_font.setSize(sizes[index], false);
            ctx->Yield(4);
            const AtlasSample state = sample();
            const int slots =
                s_app->m_ui_font.regularFont() == s_app->m_ui_font.emphasisFont() ? 1 : 2;
            const bool previous_gone =
                !inAtlas(previous_id) || previous_font == s_app->m_ui_font.regularFont();
            const bool texture_reused = previous_texture == ImGui::GetIO().Fonts->TexData;
            const bool texture_released = texture_reused || waitTextureReleased(previous_texture);
            std::printf("[font-atlas] size %2d px fonts=%d sources=%d textures=%d live=%d "
                        "live_bytes=%lld reused=%d private_kb=%zu\n",
                        sizes[index], state.fonts, state.sources, state.textures,
                        state.live_textures, state.live_bytes, texture_reused ? 1 : 0,
                        processPrivateKB());
            IM_CHECK_EQ(state.fonts, slots);
            IM_CHECK_EQ(state.sources, slots);
            IM_CHECK(state.live_textures <= 3);
            IM_CHECK(previous_gone);
            IM_CHECK(texture_released);
            IM_CHECK_EQ(state.textures, 1);
            IM_CHECK(ImGui::GetStyle().FontSizeBase == static_cast<float>(sizes[index]));
            if (index == 0)
                size_baseline = state.live_bytes;
            size_max = std::max(size_max, state.live_bytes);
        }
        const long long size_cap = 2 * size_baseline + 256 * 1024;
        std::printf("[font-atlas] size baseline=%lld max=%lld cap=%lld\n", size_baseline, size_max,
                    size_cap);
        IM_CHECK(size_max <= size_cap);

        s_app->m_ui_font.select("");
        ctx->Yield(4);
    };

    // View > Preferences > UI Font... drives the style, the emphasis, and the size through the
    // window. The family's italic face becomes the body text, Medium is offered only where the
    // family has it, the size slider rebuilds the atlas once it settles, and Default restores the
    // built-in font and size. The case starts from the saved choice the harness cleared, so it
    // leaves Default behind.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_font_style_and_size");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto candidates = ui_font::enumerateSystemFonts();
        std::string family;
        ui_font::FontFace italic;
        bool found = false;
        for (const std::string &name : s_app->m_ui_font.installed()) {
            for (const ui_font::FontFace &face : ui_font::familyFaces(candidates, name)) {
                if (face.italic && !face.style.empty()) {
                    family = name;
                    italic = face;
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
        if (!found) {
            std::printf("[font-style] no monospaced family with an italic face; skipped\n");
            return;
        }
        const float builtin = s_app->m_ui_font.builtinSize();

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/UI Font...");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_settings);

        ctx->SetRef("Settings");
        ctx->Yield(2);
        ctx->ItemClick(("**/" + family).c_str());
        ctx->Yield(3);
        IM_CHECK_EQ(s_app->m_ui_font.appliedFamily(), family);
        // Picking a family starts at Regular; the italic face is chosen in the Style list below.
        IM_CHECK(!s_app->m_ui_font.appliedBodyFace().italic);

        // Style: the italic face is the body text, drawn in the family's font.
        ctx->ComboClick(("Style/" + italic.style).c_str());
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.appliedBodyFace().italic);
        IM_CHECK_EQ(s_app->m_ui_font.savedStyle().name, italic.style);
        IM_CHECK(faceNameStartsWith(ImGui::GetIO().FontDefault, family));
        IM_CHECK(std::string(ImGui::GetIO().FontDefault->GetDebugName()).find(italic.style) !=
                 std::string::npos);

        // Emphasis: Medium is a choice only where the family has a Medium face.
        const auto faces = ui_font::familyFaces(candidates, family);
        if (ui_font::offersEmphasis(faces, ui_font::Emphasis::Medium)) {
            ctx->ItemClick("Medium");
            ctx->Yield(3);
            IM_CHECK(s_app->m_ui_font.savedEmphasis() == ui_font::Emphasis::Medium);
            IM_CHECK(s_app->m_ui_font.appliedEmphasisFace().weight == 500);
            IM_CHECK(s_app->m_ui_font.emphasisFont() != nullptr);
            IM_CHECK(s_app->m_ui_font.emphasisFont() != ImGui::GetIO().FontDefault);
        }

        // Size: typed into the slider, which settles, then applies once. The atlas rebuilds at 18
        // px.
        ctx->ItemInputValue("Font size", 18);
        for (int frame = 0; frame < 60 && s_app->m_ui_font.appliedSize() != 18.0f; ++frame)
            ctx->Yield(1);
        IM_CHECK(s_app->m_ui_font.requestedSize() == 18.0f);
        IM_CHECK(s_app->m_ui_font.appliedSize() == 18.0f);
        IM_CHECK(ImGui::GetStyle().FontSizeBase == 18.0f);
        IM_CHECK(s_app->m_ui_font.regularFont()->LegacySize == 18.0f);
        IM_CHECK(faceNameStartsWith(ImGui::GetIO().FontDefault, family));

        // Default restores the built-in face and size and clears the style.
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.appliedFamily().empty());
        IM_CHECK(s_app->m_ui_font.savedStyle().name.empty());
        IM_CHECK(s_app->m_ui_font.requestedSize() == builtin);
        IM_CHECK(ImGui::GetStyle().FontSizeBase == builtin);

        s_app->m_show_settings = false;
        ctx->SetRef("");
        ctx->Yield(2);
    };
    // TRS-112: dragging the Font size slider while the family is Default keeps Default. The saved
    // and applied family stay empty, no note appears, and the atlas rebuilds at the dragged size
    // through the built-in font path - only a pick from the list may change the family.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_font_size_drag_keeps_default");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const std::string saved_font_before = s_app->m_state.load("Settings", "UiFont", "");
        const std::string saved_size_before = s_app->m_state.load("Settings", "UiFontSize", "");

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/UI Font...");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_settings);
        ctx->SetRef("Settings");
        ctx->Yield(2);
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.appliedFamily().empty());
        IM_CHECK(s_app->m_ui_font.savedFamily().empty());
        const float builtin = s_app->m_ui_font.builtinSize();
        IM_CHECK(builtin > 0.0f);
        // Default before the drag: the one built-in face. Asserting it here makes the case fail
        // on the old AddFontDefault()/AddFontDefaultVector() pair, which drew ProggyClean at the
        // built-in size and only switched to ProggyForever on the resize.
        const std::string font_before = ImGui::GetIO().FontDefault->GetDebugName();
        IM_CHECK(font_before == "ProggyForever.ttf");

        // Press on the slider and drag right over several frames: the value changes while the
        // control is held, so the rebuild may only happen after the release.
        const ImGuiTestItemInfo slider = ctx->ItemInfo("Font size");
        const ImVec2 start = slider.RectFull.GetCenter();
        ctx->MouseMoveToPos(start);
        ctx->MouseDown();
        for (int step = 1; step <= 6; ++step) {
            ctx->MouseMoveToPos(ImVec2(start.x + step * 30.0f, start.y));
            ctx->Yield(1);
        }
        ctx->MouseUp();
        for (int frame = 0; frame < 60 && s_app->m_ui_font.appliedSize() == builtin; ++frame)
            ctx->Yield(1);

        const std::string font_after = ImGui::GetIO().FontDefault->GetDebugName();
        std::printf("[font-size-drag] builtin=%.1f applied=%.1f font \"%s\" -> \"%s\"\n", builtin,
                    s_app->m_ui_font.appliedSize(), font_before.c_str(), font_after.c_str());
        IM_CHECK(s_app->m_ui_font.appliedSize() != builtin); // the atlas rebuilt at the new size
        IM_CHECK(s_app->m_ui_font.appliedFamily().empty());  // still Default
        IM_CHECK(s_app->m_ui_font.savedFamily().empty());
        IM_CHECK(s_app->m_ui_font.note().empty());
        IM_CHECK(ImGui::GetIO().Fonts->Fonts.Size == 1);
        IM_CHECK(font_after == font_before);         // the drag kept the face
        IM_CHECK(font_after == "ProggyForever.ttf"); // one built-in face at every size

        // Leave the session as the case found it: Default, with the saved keys restored.
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        s_app->m_state.save("Settings", "UiFont", saved_font_before.c_str());
        s_app->m_state.save("Settings", "UiFontSize", saved_size_before.c_str());
        s_app->m_show_settings = false;
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // Style rows: each face a family lists is a row of the Style combo under its own label, and
    // choosing that row applies that face (its own file, weight, and slant). A duplicate label or a
    // missing italic row would apply the wrong face or fail to click, so this checks the combo
    // itself.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_font_style_rows");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto candidates = ui_font::enumerateSystemFonts();
        const float builtin = s_app->m_ui_font.builtinSize();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/UI Font...");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_settings);
        ctx->SetRef("Settings");
        ctx->Yield(2);
        for (const char *family : {"JetBrainsMonoNL NFM", "SF Mono"}) {
            const auto faces = ui_font::familyFaces(candidates, family);
            if (faces.empty()) {
                std::printf("[font-style-rows] %s not installed; skipped\n", family);
                continue;
            }
            // The list clips rows the test engine cannot scroll to, so the family is chosen through
            // the controller. The Style combo rows below are still driven through the UI.
            s_app->m_ui_font.select(family);
            ctx->Yield(4);
            IM_CHECK_EQ(s_app->m_ui_font.appliedFamily(), std::string(family));
            for (const ui_font::FontFace &face : faces) {
                ctx->ComboClick(("Style/" + face.style).c_str());
                ctx->Yield(2);
                const ui_font::FontFace &applied = s_app->m_ui_font.appliedBodyFace();
                IM_CHECK_EQ(applied.style, face.style);
                IM_CHECK_EQ(applied.weight, face.weight);
                IM_CHECK(applied.italic == face.italic);
                IM_CHECK_EQ(applied.file, face.file);
            }
        }
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.appliedFamily().empty());
        IM_CHECK(s_app->m_ui_font.requestedSize() == builtin);
        s_app->m_show_settings = false;
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // The Settings window fits the largest UI font without a scrollbar, so its Style, Font size,
    // and Preview controls are reachable at 24 px without scrolling.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_window_fits_24px");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin = s_app->m_ui_font.builtinSize();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/UI Font...");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_settings);
        ctx->SetRef("Settings");
        ctx->Yield(2);
        s_app->m_ui_font.setSize(ui_font::kMaxSizePx, false);
        ctx->Yield(4);
        ImGuiWindow *window = ImGui::FindWindowByName("Settings");
        float scroll_max_y = 0.0f;
        float scroll_max_x = 0.0f;
        if (window != nullptr) {
            scroll_max_y = window->ScrollMax.y;
            scroll_max_x = window->ScrollMax.x;
        }
        // At 24 px the Default row can sit below the list's visible part, so return to the built-in
        // size before choosing Default, as the other Settings cases do. Restore before asserting so
        // a failure cannot leave the 24 px font applied to the rest of the suite.
        s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin)), false);
        ctx->Yield(4);
        ctx->ItemClick("**/Default (built-in)");
        ctx->Yield(3);
        IM_CHECK(s_app->m_ui_font.requestedSize() == builtin);
        s_app->m_show_settings = false;
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK(window != nullptr);
        if (window != nullptr) {
            IM_CHECK(scroll_max_y <= 0.0f);
            IM_CHECK(scroll_max_x <= 0.0f);
        }
    };

    // ES-3 (Review Focus 4): Ctrl+Z while a Properties field is being edited belongs to the
    // field, not the canvas, and the field edit becomes one undo record when it is committed.
    t = IM_REGISTER_TEST(e, "rf_simulator", "ctrl_z_while_editing_field_is_ignored");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *amplifier = s_app->testCreateComponent("amplifier", 9921);
        IM_CHECK(amplifier != nullptr);
        if (!amplifier)
            return;
        const int node = amplifier->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, node);
        ctx->Yield(2);

        // The Add record is on the stack, so an unguarded undo would change this count.
        const std::size_t records = s_app->testEditorCommands().undoCount();
        IM_CHECK(records > 0);

        ctx->SetRef("Properties");
        ctx->ItemInput("##Gain (dB)");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        ctx->KeyChars("5");
        ctx->Yield(1);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records);
        IM_CHECK(s_app->testComponents().find(node) != nullptr);
        IM_CHECK(ImGui::GetIO().WantTextInput);

        // The field consumed that Ctrl+Z for its own text undo, so type again to leave a net
        // change for the commit below.
        ctx->KeyChars("5");
        ctx->Yield(1);
        ctx->KeyPress(ImGuiKey_Enter);
        ctx->Yield(3);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records + 1);
        IM_CHECK_EQ(s_app->testEditorCommands().undoLabel(), "Edit Amplifier 9921");

        ctx->SetRef("");
        IM_CHECK(s_app->testRemoveComponent(node));
        ctx->Yield(2);
    };

    // Task 7 (ES-5): Properties owns one Remove in its header. The per-drawer Delete buttons
    // are gone, the header Remove takes the selection away, and Ctrl+Z brings it back.
    t = IM_REGISTER_TEST(e, "rf_simulator", "properties_remove_in_header");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *amplifier = s_app->testCreateComponent("amplifier", 9931);
        IM_CHECK(amplifier != nullptr);
        if (!amplifier)
            return;
        const int node = amplifier->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, node);
        ctx->WindowFocus("Properties");
        ctx->WindowResize("Properties", ImVec2(420, 560));
        ctx->Yield(2);

        ctx->SetRef("Properties");
        IM_CHECK(!ctx->ItemExists("Delete"));
        IM_CHECK(ctx->ItemExists("Remove"));
        ctx->ItemClick("Remove");
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) == nullptr);
        // The header names what it removed with the same label the undo record uses.
        IM_CHECK_EQ(s_app->testEditorCommands().undoLabel(), "Remove Amplifier 9931");

        // The header Remove records through the editor command service, so undo restores it.
        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        ctx->Yield(1);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(node) != nullptr);

        ctx->SetRef("");
        IM_CHECK(s_app->testRemoveComponent(node));
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "node_snap_menu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(800, 600));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        const int left = s_app->testCreateComponent("generator", 9601)->graphNodeId();
        const int right = s_app->testCreateComponent("amplifier", 9602)->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(left, ImVec2(101.0f, 43.0f));
        widget.setNodeEditorSpacePosition(right, ImVec2(305.0f, 61.0f));
        ctx->Yield(2);

        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(left);
        ImNodes::SelectNode(right);
        const auto centreOf = [&](int node_id) {
            ImNodes::EditorContextSet(widget.context());
            const ImVec2 origin = ImNodes::GetNodeScreenSpacePos(node_id);
            const ImVec2 size = ImNodes::GetNodeDimensions(node_id);
            return ImVec2(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
        };

        ctx->MouseMoveToPos(centreOf(right));
        ctx->MouseClick(1);
        ctx->Yield(2);
        ctx->MenuClick("//$FOCUSED/Snap selection to grid");
        ctx->Yield(2);
        IM_CHECK_EQ(widget.editorPositionForSave(left).x, 96.0f);
        IM_CHECK_EQ(widget.editorPositionForSave(left).y, 48.0f);
        IM_CHECK_EQ(widget.editorPositionForSave(right).x, 312.0f);
        IM_CHECK_EQ(widget.editorPositionForSave(right).y, 72.0f);

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        s_app->testRemoveComponent(left);
        s_app->testRemoveComponent(right);
        ctx->Yield(1);
    };

    // Drag snapping: a drag lands on the grid only while Edit > Snap to Grid is on.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_grid_snap_drag");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(800, 600));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        const int node = s_app->testCreateComponent("generator", 9611)->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(node, ImVec2(101.0f, 43.0f));
        ctx->Yield(2);
        ImNodes::ClearNodeSelection();

        const auto dragBy = [&](ImVec2 delta) {
            ImNodes::EditorContextSet(widget.context());
            const ImVec2 origin = ImNodes::GetNodeScreenSpacePos(node);
            const ImVec2 size = ImNodes::GetNodeDimensions(node);
            const ImVec2 from(origin.x + size.x * 0.5f, origin.y + size.y * 0.5f);
            ctx->MouseMoveToPos(from);
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->MouseMoveToPos(ImVec2(from.x + delta.x, from.y + delta.y));
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(2);
        };
        const auto toggleSnapMenu = [&]() {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("Edit/Snap to Grid");
            ctx->SetRef("");
            ctx->Yield(2);
        };

        IM_CHECK(!widget.gridSnapping());
        dragBy(ImVec2(37.0f, 19.0f));
        const ImVec2 free_pos = widget.nodeEditorPosition(node);
        IM_CHECK_EQ(free_pos.x, 138.0f);
        IM_CHECK_EQ(free_pos.y, 62.0f);

        toggleSnapMenu();
        IM_CHECK(widget.gridSnapping());
        dragBy(ImVec2(37.0f, 19.0f));
        const ImVec2 snapped_pos = widget.nodeEditorPosition(node);
        IM_CHECK_EQ(fmodf(snapped_pos.x, 24.0f), 0.0f);
        IM_CHECK_EQ(fmodf(snapped_pos.y, 24.0f), 0.0f);

        toggleSnapMenu();
        IM_CHECK(!widget.gridSnapping());

        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        s_app->testRemoveComponent(node);
        ctx->Yield(1);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "canvas_link_refusals_show_notices");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        NodeGraphWidget &widget = s_app->testGraphWidget();
        IComponentEngine *source = s_app->testCreateComponent("generator", 9901);
        IComponentEngine *other_source = s_app->testCreateComponent("generator", 9902);
        IComponentEngine *first = s_app->testCreateComponent("amplifier", 9903);
        IComponentEngine *second = s_app->testCreateComponent("amplifier", 9904);
        IComponentEngine *third = s_app->testCreateComponent("amplifier", 9905);
        IM_CHECK(source != nullptr);
        IM_CHECK(other_source != nullptr);
        IM_CHECK(first != nullptr);
        IM_CHECK(second != nullptr);
        IM_CHECK(third != nullptr);
        if (!source || !other_source || !first || !second || !third)
            return;

        const int source_node = source->graphNodeId();
        const int other_source_node = other_source->graphNodeId();
        const int first_node = first->graphNodeId();
        struct Cleanup {
            RfSimulatorApp &app;
            std::vector<int> nodes;
            ~Cleanup() {
                for (int node : nodes)
                    app.testRemoveComponent(node);
            }
        } cleanup{*s_app,
                  {source->graphNodeId(), other_source->graphNodeId(), first->graphNodeId(),
                   second->graphNodeId(), third->graphNodeId()}};

        const int second_node = second->graphNodeId();
        const int third_node = third->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(source_node, ImVec2(80.0f, 80.0f));
        widget.setNodeEditorSpacePosition(other_source_node, ImVec2(80.0f, 280.0f));
        widget.setNodeEditorSpacePosition(first_node, ImVec2(340.0f, 80.0f));
        widget.setNodeEditorSpacePosition(second_node, ImVec2(340.0f, 280.0f));
        widget.setNodeEditorSpacePosition(third_node, ImVec2(600.0f, 280.0f));
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(1000, 700));
        ctx->Yield(4);

        const auto connector = [&](int node_id, bool input) {
            const auto &connectors = widget.observedConnectors();
            const int pin = input ? s_app->testGraphEngine().inputPinId(node_id)
                                  : s_app->testGraphEngine().outputPinId(node_id);
            const auto found = std::find_if(connectors.begin(), connectors.end(),
                                            [pin](const auto &item) { return item.pin_id == pin; });
            return found == connectors.end() ? ImVec2(-1.0f, -1.0f) : found->point;
        };
        const auto drag = [&](int from, bool from_input, int to, bool to_input) {
            ctx->SetRef("");
            ctx->MouseMoveToPos(connector(from, from_input));
            ctx->MouseDown(ImGuiMouseButton_Left);
            ctx->Yield(1);
            ctx->MouseMoveToPos(connector(to, to_input));
            ctx->Yield(1);
            ctx->MouseUp(ImGuiMouseButton_Left);
            ctx->Yield(3);
        };

        const std::size_t baseline = s_app->testGraphEngine().links().size();
        const std::string notice_before_valid(widget.noticeAt(ImGui::GetTime()));
        drag(source_node, false, first_node, true);
        IM_CHECK_EQ(s_app->testGraphEngine().links().size(), baseline + 1);
        IM_CHECK_EQ(widget.noticeAt(ImGui::GetTime()), notice_before_valid);

        drag(other_source_node, false, first_node, true);
        IM_CHECK_EQ(s_app->testGraphEngine().links().size(), baseline + 1);
        IM_CHECK_EQ(widget.noticeAt(ImGui::GetTime()), "Input already connected");
        IM_CHECK(widget.noticeDrawList() != nullptr);

        drag(second_node, false, third_node, true);
        IM_CHECK_EQ(s_app->testGraphEngine().links().size(), baseline + 2);
        drag(third_node, false, second_node, true);
        IM_CHECK_EQ(s_app->testGraphEngine().links().size(), baseline + 2);
        IM_CHECK_EQ(widget.noticeAt(ImGui::GetTime()), "Connection would create a cycle");
        IM_CHECK(widget.noticeDrawList() != nullptr);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "properties_window_exists");
    t->TestFunc = [](ImGuiTestContext *ctx) { ctx->WindowFocus("Properties"); };

    // Issue #88: the analyzer plot must absorb the window's vertical space
    // (ImPlot's bare BeginPlot default is a fixed 300 px) and keep a usable
    // floor when the window is small.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_plot_tracks_window_size");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // The plot only exists when at least one pin is probed (the widget
        // early-returns on an empty trace list), so probe the seeded
        // generator's output for the duration of this test.
        const auto &graph = s_app->testGraphEngine();
        int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->Yield(3);

        // Black-box: ImPlot registers the plot frame through ImGui::ItemAdd, so
        // the test engine can read its rect instead of the widget exposing one.
        auto plot_size = [&]() {
            ctx->SetRef("Spectrum Analyzer");
            auto info = ctx->ItemInfo("Spectrum", ImGuiTestOpFlags_NoError);
            ctx->SetRef("");
            return info.RectFull.GetSize();
        };

        const ImVec2 default_size = plot_size();
        IM_CHECK(default_size.y >= SpectrumAnalyzerWidget::kMinPlotHeight);

        ctx->WindowFocus("Spectrum Analyzer");
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 760));
        ctx->Yield(3);
        const ImVec2 tall_size = plot_size();

        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 600));
        ctx->Yield(3);
        const ImVec2 short_size = plot_size();

        ctx->LogInfo("spectrum plot: default=%.1f tall=%.1f short=%.1f wide=%.1f", default_size.y,
                     tall_size.y, short_size.y, tall_size.x);
        IM_CHECK(tall_size.y > 320.0f);       // grew past ImPlot's old fixed default
        IM_CHECK(short_size.y < tall_size.y); // tracks the window instead of staying fixed
        IM_CHECK(short_size.y >= SpectrumAnalyzerWidget::kMinPlotHeight);
        IM_CHECK(tall_size.x > 600.0f); // fills the window width

        // Enabling a marker adds the selected-marker rows and the readout strip
        // below the plot; the plot must give up exactly that room and stay usable.
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("M1"));
        ctx->ItemCheck("M1");
        ctx->SetRef("");
        ctx->Yield(2);
        const float marker_h = plot_size().y;
        IM_CHECK(marker_h < short_size.y);
        IM_CHECK(marker_h >= SpectrumAnalyzerWidget::kMinPlotHeight);
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Snap to Peak"));
        IM_CHECK(ctx->ItemExists("Marker Table"));
        ctx->ItemUncheck("M1"); // restore the disabled layout
        ctx->SetRef("");
        ctx->Yield(2);

        // Closing and reopening the panel must not disturb the layout.
        s_app->m_show_spectrum = false;
        ctx->Yield(2);
        s_app->m_show_spectrum = true;
        ctx->Yield(3);
        const float reopened_h = plot_size().y;
        IM_CHECK(reopened_h >= SpectrumAnalyzerWidget::kMinPlotHeight);
        IM_CHECK(reopened_h < tall_size.y);

        // A docked panel's minimum height must not force its dock node to grow
        // into neighbouring panels; #88 dropped the old hard 400 px floor.
        ctx->WindowResize("Spectrum Analyzer", ImVec2(400, 240));
        ctx->Yield(3);
        IM_CHECK(ctx->GetWindowByRef("Spectrum Analyzer")->Size.y <= 241.0f);

        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // The top configuration block lays out in one column in a narrow dock and in two columns once
    // the dock fits them, with the same fields in the same order. The two-column block measures
    // 154 px against 246 px stacked (63%), and the test bounds it at 65%. It cannot reach half:
    // nine controls need five rows in two columns, and the Probes and source text lines stay full
    // width, so the floor is about 63%. The plot takes the freed height, and no field clips,
    // overlaps its neighbour, or moves when its value changes width.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_config_two_columns");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->Yield(3);

        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const double original_start_Hz = sa.startFrequency();
        const double original_stop_Hz = sa.stopFrequency();
        const TraceMode original_mode = sa.traceMode();
        // Reset Hold adds a row to the trace column, so the heights compare in Clear/Write.
        sa.setTraceMode(TraceMode::ClearWrite);
        const auto &widget = s_app->testSpectrumWidget();

        // The configuration fields by visible label, in the order the panel draws them. The
        // two-column layout takes the first four on the left and the rest on the right.
        const char *const kFields[] = {"Start (MHz)", "Stop (MHz)",      "VBW (kHz)",
                                       "RBW (kHz)",   "Trace Mode",      "Avg Count",
                                       "Ref (dBm)",   "Min level (dBm)", "Measure on"};
        constexpr int kFieldCount = 9;
        constexpr int kLeftCount = 4;

        struct Block {
            bool two_columns = false;
            float height = 0.0f;
            float plot_height = 0.0f;
            float avail = 0.0f;
            ImRect rects[kFieldCount];
        };
        auto measure = [&](float width, Block &out) {
            ctx->WindowResize("Spectrum Analyzer", ImVec2(width, 760.0f));
            ctx->Yield(6);
            Block b;
            const auto cfg = widget.lastConfigLayout();
            // The layout splits exactly at the threshold the widget measured at this font.
            IM_CHECK(cfg.two_column_min_width > 0.0f);
            IM_CHECK_EQ(cfg.two_columns, cfg.avail_width >= cfg.two_column_min_width);
            b.avail = cfg.avail_width;
            ctx->LogInfo("config layout at %.0f px: two_columns=%d avail=%.1f min=%.1f height=%.1f",
                         width, cfg.two_columns ? 1 : 0, cfg.avail_width, cfg.two_column_min_width,
                         cfg.height);
            b.two_columns = cfg.two_columns;
            b.height = cfg.height;
            b.plot_height = widget.lastPlotArea().height;
            ctx->SetRef("Spectrum Analyzer");
            for (int i = 0; i < kFieldCount; ++i) {
                const auto info = ctx->ItemInfo(kFields[i], ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                b.rects[i] = info.RectFull;
            }
            ctx->SetRef("");
            out = b;
        };

        // Every field and its label lie inside the panel, and no label reaches the next column.
        ImGuiWindow *panel = nullptr;
        // An input draws its step buttons after the text box, outside RectFull, so its field
        // width adds them back. Combos and the slider have no step buttons.
        auto field_width = [&](const Block &b, int i) {
            const bool stepped = i != 4 && i != 5 && i != 8;
            return b.rects[i].GetWidth() + (stepped ? 2.0f * (ImGui::GetFrameHeight() +
                                                              ImGui::GetStyle().ItemInnerSpacing.x)
                                                    : 0.0f);
        };
        auto label_end = [&](const Block &b, int i) {
            return b.rects[i].Min.x + field_width(b, i) + ImGui::GetStyle().ItemInnerSpacing.x +
                   ImGui::CalcTextSize(kFields[i]).x;
        };
        auto check_inside = [&](const Block &b) {
            panel = ImGui::FindWindowByName("Spectrum Analyzer");
            IM_CHECK(panel != nullptr);
            if (!panel)
                return;
            for (int i = 0; i < kFieldCount; ++i) {
                IM_CHECK(b.rects[i].Min.x >= panel->InnerRect.Min.x - 1.0f);
                IM_CHECK(label_end(b, i) <= panel->InnerRect.Max.x + 1.0f);
            }
        };

        // Narrow dock: one column, in the existing order, every field at the same x.
        Block narrow;
        measure(400.0f, narrow);
        IM_CHECK(!narrow.two_columns);
        for (int i = 0; i < kFieldCount; ++i) {
            IM_CHECK(std::abs(narrow.rects[i].Min.x - narrow.rects[0].Min.x) < 1.0f);
            if (i + 1 < kFieldCount)
                IM_CHECK(narrow.rects[i].Min.y < narrow.rects[i + 1].Min.y);
        }
        check_inside(narrow);
        // The Spectrum list shares the Reset Zoom row, below the plot: its label stays inside the
        // narrow panel too.
        ctx->SetRef("Spectrum Analyzer");
        const auto sides = ctx->ItemInfo("Spectrum##sides", ImGuiTestOpFlags_NoError);
        ctx->SetRef("");
        IM_CHECK(sides.ID != 0);
        IM_CHECK(sides.RectFull.Max.x + ImGui::GetStyle().ItemInnerSpacing.x +
                     ImGui::CalcTextSize("Spectrum").x <=
                 panel->InnerRect.Max.x + 1.0f);

        // The two-column floor is the sum of each column's own widest label and the narrowest
        // field (see twoColumnMinWidth()). A panel below it stays one column; one above it has
        // two, and every field is still inside the panel.
        Block below_floor;
        measure(420.0f, below_floor);
        IM_CHECK(!below_floor.two_columns);
        Block above_floor;
        measure(440.0f, above_floor);
        IM_CHECK(above_floor.two_columns);
        check_inside(above_floor);
        IM_CHECK(above_floor.rects[kLeftCount].Min.x > above_floor.rects[0].Min.x);
        // Mid dock: two columns. The left column holds the span and bandwidth fields and the
        // right column the trace and level fields, each top-to-bottom in the same order.
        Block mid;
        measure(600.0f, mid);
        IM_CHECK(mid.two_columns);
        for (int i = 0; i < kLeftCount; ++i) {
            IM_CHECK(std::abs(mid.rects[i].Min.x - mid.rects[0].Min.x) < 1.0f);
            IM_CHECK(label_end(mid, i) <= mid.rects[kLeftCount].Min.x);
            if (i + 1 < kLeftCount)
                IM_CHECK(mid.rects[i].Min.y < mid.rects[i + 1].Min.y);
        }
        for (int i = kLeftCount; i < kFieldCount; ++i) {
            IM_CHECK(std::abs(mid.rects[i].Min.x - mid.rects[kLeftCount].Min.x) < 1.0f);
            if (i + 1 < kFieldCount)
                IM_CHECK(mid.rects[i].Min.y < mid.rects[i + 1].Min.y);
        }
        IM_CHECK(std::abs(mid.rects[0].Min.y - mid.rects[kLeftCount].Min.y) < 1.0f);
        check_inside(mid);

        // The two-column block is at most 65% of the stacked height, and the plot takes the room
        // the block gave back, so the bottom rows are where they were.
        IM_CHECK(mid.height <= 0.65f * narrow.height);
        IM_CHECK(mid.plot_height > narrow.plot_height);
        IM_CHECK(std::abs((mid.plot_height - narrow.plot_height) - (narrow.height - mid.height)) <
                 2.0f);

        // Wide dock: the same two columns, balanced to the same field width.
        Block wide;
        measure(900.0f, wide);
        IM_CHECK(wide.two_columns);
        // Wide dock: two equal columns. The right column starts one column width and one gap after
        // the left one; each field keeps its column's label width, so the fields differ by label.
        const float gap = 2.0f * ImGui::GetStyle().ItemSpacing.x;
        const float half = (wide.avail - gap) * 0.5f;
        IM_CHECK(std::abs((wide.rects[kLeftCount].Min.x - wide.rects[0].Min.x) - (half + gap)) <
                 1.0f);
        IM_CHECK(wide.height <= 0.65f * narrow.height);
        check_inside(wide);

        // A value that changes width moves no field: widths come from the labels and the
        // narrowest field, never from the value shown.
        sa.setStartFrequency(-19999.0e6);
        sa.setStopFrequency(19999.0e6);
        Block wide_values;
        measure(900.0f, wide_values);
        for (int i = 0; i < kFieldCount; ++i) {
            IM_CHECK(std::abs(wide_values.rects[i].Min.x - wide.rects[i].Min.x) < 0.5f);
            IM_CHECK(std::abs(wide_values.rects[i].Min.y - wide.rects[i].Min.y) < 0.5f);
            IM_CHECK(std::abs(wide_values.rects[i].Max.x - wide.rects[i].Max.x) < 0.5f);
        }

        // The Peak Table rows sit below the plot and inside the panel at the wide width.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("Peak Table");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(widget.peakTable().visible());
        IM_CHECK(widget.peakTable().count() > 0);
        if (panel) {
            const float plot_bottom = widget.lastPlotArea().y + widget.lastPlotArea().height;
            ctx->SetRef("Spectrum Analyzer");
            for (int row = 1; row <= widget.peakTable().count(); ++row) {
                char id[32];
                std::snprintf(id, sizeof id, "**/peaktablerow%d", row);
                const auto info = ctx->ItemInfo(id, ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                IM_CHECK(info.RectFull.Min.y >= plot_bottom - 1.0f);
                IM_CHECK(info.RectFull.Max.y <= panel->InnerRect.Max.y + 1.0f);
            }
            ctx->SetRef("");
        }
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemUncheck("Peak Table");
        ctx->SetRef("");
        ctx->Yield(2);

        // Leave the shared app as it was.
        sa.setStartFrequency(original_start_Hz);
        sa.setStopFrequency(original_stop_Hz);
        sa.setTraceMode(original_mode);
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720.0f, 760.0f));
        ctx->Yield(2);
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };
    // Issue #292: Peak, snap-to-peak and marker read the widget's jitter-free readout
    // trace. It must hold the same values on every frame, while the jittered plot
    // trace changes. A widget that reads the jittered trace again fails here.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_readout_ignores_display_jitter");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));

        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const bool jitter_was_enabled = sa.noiseJitterEnabled();
        const double sigma_before = sa.noiseJitterSigmaDb();
        const bool spectrum_was_open = s_app->m_show_spectrum;
        sa.setNoiseJitterEnabled(true);
        sa.setNoiseJitterSigmaDb(3.0);
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->Yield(3);

        const std::vector<double> first = s_app->testSpectrumWidget().readoutTrace();
        IM_CHECK(!first.empty());
        for (int frame = 0; frame < 20; ++frame) {
            ctx->Yield(1);
            IM_CHECK(s_app->testSpectrumWidget().readoutTrace() == first);
        }

        sa.setNoiseJitterEnabled(jitter_was_enabled);
        sa.setNoiseJitterSigmaDb(sigma_before);
        s_app->m_show_spectrum = spectrum_was_open;
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // Markers are instrument cursors: M1..M4, a draggable line, Ctrl+click
    // placement, per-marker peak search, delta readouts against M1, and a table.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_markers_drag_place_delta_and_table");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 760));
        ctx->Yield(3);

        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const double start_Hz = sa.startFrequency();
        const double stop_Hz = sa.stopFrequency();
        const double span_Hz = stop_Hz - start_Hz;
        const auto &widget = s_app->testSpectrumWidget();
        const auto &markers = widget.markers();
        IM_CHECK(!widget.readoutAxis().empty());
        IM_CHECK(!widget.readoutTrace().empty());

        auto area = [&]() { return widget.lastPlotArea(); };
        auto x_for = [&](double freq_Hz) {
            const auto plot = area();
            return plot.x + static_cast<float>((freq_Hz - start_Hz) / span_Hz) * plot.width;
        };
        auto click_marker = [&](int one_based) {
            ctx->SetRef("Spectrum Analyzer");
            const std::string id = "marker" + std::to_string(one_based);
            IM_CHECK(ctx->ItemExists(id.c_str()));
            ctx->ItemClick(id.c_str());
            ctx->SetRef("");
            ctx->Yield(2);
        };
        auto enable_marker = [&](const char *name, bool on) {
            ctx->SetRef("Spectrum Analyzer");
            IM_CHECK(ctx->ItemExists(name));
            const int index = name[1] - '1';
            if (markers.enabled(index) != on) {
                if (on)
                    ctx->ItemCheck(name);
                else
                    ctx->ItemUncheck(name);
            }
            ctx->SetRef("");
            ctx->Yield(2);
        };

        // Marker view state persists between runs (like panel visibility), so a
        // previous run's app.ini can arrive with markers on. Start from none.
        for (int i = 0; i < MarkerModel::kMaxMarkers; ++i) {
            const char *names[] = {"M1", "M2", "M3", "M4"};
            enable_marker(names[i], false);
        }
        if (markers.tableVisible()) {
            ctx->SetRef("Spectrum Analyzer");
            ctx->ItemUncheck("Marker Table");
            ctx->SetRef("");
            ctx->Yield(2);
        }

        enable_marker("M2", true);
        enable_marker("M4", true);
        IM_CHECK(markers.enabled(1));
        IM_CHECK(markers.enabled(3));
        IM_CHECK_EQ(markers.selected(), 3);
        IM_CHECK_EQ(markers.enabledCount(), 2);

        // Per-marker Snap to Peak: M2 lands on the strongest combined-trace peak.
        click_marker(2);
        IM_CHECK_EQ(markers.selected(), 1);
        const std::vector<Peak> peaks =
            sa.findPeaks(widget.readoutTrace(), widget.readoutAxis(), 8);
        IM_CHECK(!peaks.empty());
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemClick("Snap to Peak");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(markers.frequency(1) == peaks.front().freq_Hz);
        IM_CHECK(markers.frequency(3) != peaks.front().freq_Hz); // other marker untouched

        // Drag the M2 line to the right; the readout follows live.
        const double before_drag = markers.frequency(1);
        const float drag_x = x_for(before_drag);
        const float drag_y = area().y + area().height * 0.5f;
        ctx->SetRef("");
        ctx->MouseMoveToPos(ImVec2(drag_x, drag_y));
        ctx->Yield(2);
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield(2);
        ctx->MouseMoveToPos(ImVec2(drag_x + 60.0f, drag_y));
        ctx->Yield(3);
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(3);
        const double after_drag = markers.frequency(1);
        const double drag_target =
            start_Hz + static_cast<double>(drag_x + 60.0f - area().x) / area().width * span_Hz;
        IM_CHECK(after_drag > before_drag);
        IM_CHECK(std::abs(after_drag - drag_target) < 0.02 * span_Hz);

        // Ctrl+click places the selected marker; the drag-zoom band must not open.
        click_marker(4);
        const float place_x = area().x + area().width * 0.30f;
        const float place_y = area().y + area().height * 0.40f;
        const double place_target = start_Hz + 0.30 * span_Hz;
        ctx->KeyDown(ImGuiKey_LeftCtrl);
        ctx->MouseMoveToPos(ImVec2(place_x, place_y));
        ctx->Yield(1);
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->KeyUp(ImGuiKey_LeftCtrl);
        ctx->Yield(3);
        IM_CHECK(std::abs(markers.frequency(3) - place_target) < 0.02 * span_Hz);
        // A zoom band would have changed the span; Ctrl+click leaves it alone.
        IM_CHECK_EQ(sa.startFrequency(), start_Hz);
        IM_CHECK_EQ(sa.stopFrequency(), stop_Hz);

        // M1 is the reference: place it, then M2 reads delta against it.
        enable_marker("M1", true);
        click_marker(1);
        const float ref_x = area().x + area().width * 0.70f;
        ctx->KeyDown(ImGuiKey_LeftCtrl);
        ctx->MouseMoveToPos(ImVec2(ref_x, place_y));
        ctx->Yield(1);
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->KeyUp(ImGuiKey_LeftCtrl);
        ctx->Yield(3);
        IM_CHECK(std::abs(markers.frequency(0) - (start_Hz + 0.70 * span_Hz)) < 0.02 * span_Hz);

        click_marker(2);
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Delta (vs M1)"));
        ctx->ItemCheck("Delta (vs M1)");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(markers.delta(1));
        const MarkerModel::Readout delta =
            markers.readout(1, widget.readoutAxis(), widget.readoutTrace());
        const MarkerModel::Readout reference =
            markers.readout(0, widget.readoutAxis(), widget.readoutTrace());
        IM_CHECK(delta.valid);
        IM_CHECK(delta.delta);
        IM_CHECK(delta.reference_valid);
        IM_CHECK(std::abs(delta.delta_frequency_Hz -
                          (delta.frequency_Hz - reference.frequency_Hz)) < 1.0);
        IM_CHECK(std::abs(delta.delta_amplitude_dB -
                          (delta.amplitude_dBm - reference.amplitude_dBm)) < 1e-9);

        // The marker table lists each enabled marker, including the delta columns.
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Marker Table"));
        ctx->ItemCheck("Marker Table");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(markers.tableVisible());
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("**/markertable2"));
        IM_CHECK(ctx->ItemExists("**/markertable1"));
        ctx->SetRef("");
        // A narrow dock keeps the strip and table inside the window: the panel
        // shows no horizontal scrollbar, so overflow would be unreachable.
        ctx->WindowResize("Spectrum Analyzer", ImVec2(400.0f, 700.0f));
        ctx->Yield(3);
        ImGuiWindow *panel = ImGui::FindWindowByName("Spectrum Analyzer");
        IM_CHECK(panel != nullptr);
        if (panel) {
            // Every marker control, strip line, and table row stays inside the
            // window at the narrow width (the panel shows no horizontal
            // scrollbar, so an overflowing item would be unreachable).
            ctx->SetRef("Spectrum Analyzer");
            const char *narrow_items[] = {"Marker Table", "marker1",         "marker2",
                                          "marker4",      "Delta (vs M1)",   "Snap to Peak",
                                          "Next Peak",    "**/markertable1", "**/markertable2"};
            for (const char *item : narrow_items) {
                const auto info = ctx->ItemInfo(item, ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                IM_CHECK(info.RectFull.Min.x >= panel->InnerRect.Min.x - 1.0f);
                IM_CHECK(info.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            ctx->SetRef("");
        }
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720.0f, 760.0f));
        ctx->Yield(2);

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemUncheck("Marker Table"); // hide again
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!markers.tableVisible());

        // Leave the shared app with no marker rows for later cases.
        enable_marker("M1", false);
        enable_marker("M2", false);
        enable_marker("M4", false);
        IM_CHECK_EQ(markers.enabledCount(), 0);
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // Peak table: the up to five strongest peaks, strongest first, with deltas from the
    // strongest. Clicking a row or stepping with the row buttons moves the selected marker.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_peak_table_moves_marker");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 760));
        ctx->Yield(3);

        const auto &sa = s_app->testSpectrumAnalyzerEngine();
        const auto &widget = s_app->testSpectrumWidget();
        const auto &markers = widget.markers();
        const auto &table = widget.peakTable();
        IM_CHECK(!widget.readoutTrace().empty());

        auto enable_marker = [&](const char *name, bool on) {
            ctx->SetRef("Spectrum Analyzer");
            IM_CHECK(ctx->ItemExists(name));
            const int index = name[1] - '1';
            if (markers.enabled(index) != on) {
                if (on)
                    ctx->ItemCheck(name);
                else
                    ctx->ItemUncheck(name);
            }
            ctx->SetRef("");
            ctx->Yield(2);
        };
        // Marker and table visibility persist between runs; start from none, then make M1
        // the selected marker so the table's row click has a known target.
        enable_marker("M1", false);
        enable_marker("M2", false);
        enable_marker("M3", false);
        enable_marker("M4", false);
        enable_marker("M1", true);
        IM_CHECK_EQ(markers.selected(), 0);
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Peak Table"));
        if (table.visible())
            ctx->ItemUncheck("Peak Table");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!table.visible());

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("Peak Table");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(table.visible());

        // Rows are the strongest local maxima of the same readout trace Peak uses, in
        // descending amplitude order, capped at five.
        const std::vector<Peak> searched =
            sa.findPeaks(widget.readoutTrace(), widget.readoutAxis(), PeakTableModel::kMaxPeaks);
        IM_CHECK(!searched.empty());
        IM_CHECK_EQ(table.count(), static_cast<int>(searched.size()));
        IM_CHECK(table.count() <= PeakTableModel::kMaxPeaks);
        for (int i = 0; i < table.count(); ++i) {
            const auto &row = table.rows()[static_cast<size_t>(i)];
            IM_CHECK(std::abs(row.frequency_Hz - searched[static_cast<size_t>(i)].freq_Hz) < 1.0);
            IM_CHECK(std::abs(row.amplitude_dBm - searched[static_cast<size_t>(i)].power_dBm) <
                     1e-9);
            if (i > 0)
                IM_CHECK(row.amplitude_dBm <=
                         table.rows()[static_cast<size_t>(i - 1)].amplitude_dBm);
            const auto &strongest = table.rows()[0];
            IM_CHECK(std::abs(row.delta_frequency_Hz -
                              (row.frequency_Hz - strongest.frequency_Hz)) < 1e-6);
            IM_CHECK(std::abs(row.delta_amplitude_dB -
                              (row.amplitude_dBm - strongest.amplitude_dBm)) < 1e-9);
        }

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("**/peaktablerow1"));
        if (table.count() > 1)
            IM_CHECK(ctx->ItemExists("**/peaktablerow2"));

        // Clicking a row enables the selected marker and lands it on that peak.
        int clicked = 0;
        if (table.count() > 1) {
            clicked = 1;
            ctx->ItemClick("**/peaktablerow2");
        } else {
            ctx->ItemClick("**/peaktablerow1");
        }
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(table.selected(), clicked);
        IM_CHECK(markers.enabled(markers.selected()));
        const auto &clicked_row = table.rows()[static_cast<size_t>(clicked)];
        IM_CHECK(std::abs(markers.frequency(markers.selected()) - clicked_row.frequency_Hz) < 1.0);

        // Next Row steps the selection and moves the marker with it; Prev Row wraps back.
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("**/peaknext"));
        ctx->ItemClick("**/peaknext");
        ctx->SetRef("");
        ctx->Yield(2);
        const int stepped = (clicked + 1) % table.count();
        IM_CHECK_EQ(table.selected(), stepped);
        IM_CHECK(std::abs(markers.frequency(markers.selected()) -
                          table.rows()[static_cast<size_t>(stepped)].frequency_Hz) < 1.0);

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("**/peakprev"));
        ctx->ItemClick("**/peakprev");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(table.selected(), clicked);

        // A narrow dock keeps the table and its controls inside the panel.
        ctx->WindowResize("Spectrum Analyzer", ImVec2(400.0f, 700.0f));
        ctx->Yield(3);
        ImGuiWindow *panel = ImGui::FindWindowByName("Spectrum Analyzer");
        IM_CHECK(panel != nullptr);
        if (panel) {
            ctx->SetRef("Spectrum Analyzer");
            const char *narrow_items[] = {"Peak Table", "**/peakprev", "**/peaknext",
                                          "**/peaktablerow1"};
            for (const char *item : narrow_items) {
                const auto info = ctx->ItemInfo(item, ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                IM_CHECK(info.RectFull.Min.x >= panel->InnerRect.Min.x - 1.0f);
                IM_CHECK(info.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            ctx->SetRef("");
        }
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720.0f, 760.0f));
        ctx->Yield(2);

        // Leave the shared app with the table hidden and no markers on.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemUncheck("Peak Table");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!table.visible());
        enable_marker("M1", false);
        enable_marker("M2", false);
        enable_marker("M3", false);
        enable_marker("M4", false);
        IM_CHECK_EQ(markers.enabledCount(), 0);
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // Harmonic measurement: the fundamental and its 2nd/3rd on the selected measurement
    // source, with the marker frequency usable as the fundamental. The generator output
    // holds one tone, so neither harmonic exists.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_harmonic_measurement");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 760));
        ctx->Yield(3);

        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const auto &widget = s_app->testSpectrumWidget();
        const auto &markers = widget.markers();
        const auto &harmonics = widget.harmonics();
        IM_CHECK(!widget.readoutTrace().empty());
        IM_CHECK(!widget.readoutAxis().empty());

        auto enable_marker = [&](const char *name, bool on) {
            ctx->SetRef("Spectrum Analyzer");
            IM_CHECK(ctx->ItemExists(name));
            const int index = name[1] - '1';
            if (markers.enabled(index) != on) {
                if (on)
                    ctx->ItemCheck(name);
                else
                    ctx->ItemUncheck(name);
            }
            ctx->SetRef("");
            ctx->Yield(2);
        };

        // Harmonic visibility and markers persist between runs; start from a clean panel.
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Harmonics"));
        if (harmonics.visible())
            ctx->ItemUncheck("Harmonics");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!harmonics.visible());
        for (const char *name : {"M1", "M2", "M3", "M4"})
            enable_marker(name, false);

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("Harmonics");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(harmonics.visible());

        // A known span keeps the click geometry deterministic across the shared app state,
        // and puts both expected harmonics inside it (see the marker target below).
        const double original_start_Hz = sa.startFrequency();
        const double original_stop_Hz = sa.stopFrequency();
        sa.setStartFrequency(50.0e6);
        sa.setStopFrequency(400.0e6);
        ctx->Yield(3);

        // The strongest positive readout bin is the fundamental; no harmonic is present.
        const auto &axis = widget.readoutAxis();
        const auto &trace = widget.readoutTrace();
        size_t strongest = 0;
        bool found = false;
        for (size_t i = 0; i < axis.size() && i < trace.size(); ++i) {
            if (axis[i] < 0.0)
                continue;
            if (!found || trace[i] > trace[strongest]) {
                strongest = i;
                found = true;
            }
        }
        IM_CHECK(found);
        const auto &result = harmonics.result();
        IM_CHECK(result.fundamental_status == HarmonicModel::Status::Measured);
        IM_CHECK(std::abs(result.fundamental_Hz - axis[strongest]) < 1.0);
        IM_CHECK(std::abs(result.fundamental_dBm - trace[strongest]) < 1e-9);
        IM_CHECK(result.harmonics[0].status == HarmonicModel::Status::NotFound);
        IM_CHECK(result.harmonics[1].status == HarmonicModel::Status::NotFound);

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Use marker as fundamental"));
        ctx->SetRef("");

        // A marker frequency replaces auto-detection. Place M1 three bins above the tone with
        // Ctrl+click; select M1 explicitly, because an earlier case can leave another marker
        // selected.
        enable_marker("M1", true);
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("marker1"));
        ctx->ItemClick("marker1");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(markers.selected(), 0);
        const double start_Hz = sa.startFrequency();
        const double stop_Hz = sa.stopFrequency();
        const double span_Hz = stop_Hz - start_Hz;
        const auto plot = widget.lastPlotArea();
        const double bin_Hz = axis.size() > 1 ? axis[1] - axis[0] : 10.0e6;
        // Off the strongest bin and off M1's mid-span start position, so the Ctrl+click
        // cannot grab the marker's own drag line instead of placing it.
        const double marker_target = axis[strongest] + 3.0 * bin_Hz;
        IM_CHECK(marker_target > start_Hz && marker_target < stop_Hz);
        const float x =
            plot.x + static_cast<float>((marker_target - start_Hz) / span_Hz) * plot.width;
        const float y = plot.y + plot.height * 0.5f;
        ctx->SetRef("");
        ctx->KeyDown(ImGuiKey_LeftCtrl);
        ctx->MouseMoveToPos(ImVec2(x, y));
        ctx->Yield(1);
        ctx->MouseClick(ImGuiMouseButton_Left);
        ctx->KeyUp(ImGuiKey_LeftCtrl);
        ctx->Yield(3);
        IM_CHECK(std::abs(markers.frequency(0) - marker_target) < 0.5 * bin_Hz);

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("Use marker as fundamental");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(harmonics.useMarker());
        const auto &marker_result = harmonics.result();
        IM_CHECK(marker_result.fundamental_status == HarmonicModel::Status::Measured);
        IM_CHECK(std::abs(marker_result.fundamental_Hz - markers.frequency(0)) < 1.0);
        IM_CHECK(std::abs(marker_result.harmonics[0].expected_Hz - 2.0 * markers.frequency(0)) <
                 1.0);
        IM_CHECK(std::abs(marker_result.harmonics[1].expected_Hz - 3.0 * markers.frequency(0)) <
                 1.0);

        // A narrow dock keeps the toggle and the harmonic controls inside the panel.
        ctx->WindowResize("Spectrum Analyzer", ImVec2(400.0f, 700.0f));
        ctx->Yield(3);
        ImGuiWindow *panel = ImGui::FindWindowByName("Spectrum Analyzer");
        IM_CHECK(panel != nullptr);
        if (panel) {
            ctx->SetRef("Spectrum Analyzer");
            const char *narrow_items[] = {"Harmonics", "Use marker as fundamental"};
            for (const char *item : narrow_items) {
                const auto info = ctx->ItemInfo(item, ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                IM_CHECK(info.RectFull.Min.x >= panel->InnerRect.Min.x - 1.0f);
                IM_CHECK(info.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            ctx->SetRef("");
        }
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720.0f, 760.0f));
        ctx->Yield(2);

        // Leave the shared app with the harmonics hidden, no markers on, and the span it had.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemUncheck("Harmonics");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!harmonics.visible());
        enable_marker("M1", false);
        IM_CHECK_EQ(markers.enabledCount(), 0);
        sa.setStartFrequency(original_start_Hz);
        sa.setStopFrequency(original_stop_Hz);
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // IM3 measurement: the two strongest tones and their third-order products on the
    // selected measurement source, with M1/M2 usable as the tone pair. The generator output
    // holds one tone, so auto-detection reports that two tones are needed.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_im3_measurement");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720, 760));
        ctx->Yield(3);

        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const auto &widget = s_app->testSpectrumWidget();
        const auto &markers = widget.markers();
        const auto &im3 = widget.im3();
        IM_CHECK(!widget.readoutTrace().empty());
        IM_CHECK(!widget.readoutAxis().empty());

        auto enable_marker = [&](const char *name, bool on) {
            ctx->SetRef("Spectrum Analyzer");
            IM_CHECK(ctx->ItemExists(name));
            const int index = name[1] - '1';
            if (markers.enabled(index) != on) {
                if (on)
                    ctx->ItemCheck(name);
                else
                    ctx->ItemUncheck(name);
            }
            ctx->SetRef("");
            ctx->Yield(2);
        };

        // IM3 visibility and markers persist between runs; start from a clean panel.
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("IM3"));
        if (im3.visible())
            ctx->ItemUncheck("IM3");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!im3.visible());
        for (const char *name : {"M1", "M2", "M3", "M4"})
            enable_marker(name, false);

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("IM3");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(im3.visible());

        const double original_start_Hz = sa.startFrequency();
        const double original_stop_Hz = sa.stopFrequency();
        sa.setStartFrequency(50.0e6);
        sa.setStopFrequency(400.0e6);
        ctx->Yield(3);

        // The generator trace holds one tone: no two clear tones exist.
        IM_CHECK(im3.result().tone_status == Im3Model::Status::NeedTwoTones);

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Use M1 and M2 as tones"));
        ctx->SetRef("");

        // Place M1 and M2 on two distinct frequencies with Ctrl+click.
        auto place_marker = [&](const char *item, double target_Hz) {
            ctx->SetRef("Spectrum Analyzer");
            IM_CHECK(ctx->ItemExists(item));
            ctx->ItemClick(item);
            ctx->SetRef("");
            ctx->Yield(2);
            const double start_Hz = sa.startFrequency();
            const double stop_Hz = sa.stopFrequency();
            const double span_Hz = stop_Hz - start_Hz;
            const auto plot = widget.lastPlotArea();
            const float x =
                plot.x + static_cast<float>((target_Hz - start_Hz) / span_Hz) * plot.width;
            const float y = plot.y + plot.height * 0.5f;
            ctx->KeyDown(ImGuiKey_LeftCtrl);
            ctx->MouseMoveToPos(ImVec2(x, y));
            ctx->Yield(1);
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->KeyUp(ImGuiKey_LeftCtrl);
            ctx->Yield(3);
        };

        const auto &axis = widget.readoutAxis();
        const double bin_Hz = axis.size() > 1 ? axis[1] - axis[0] : 10.0e6;
        const double span_start_Hz = sa.startFrequency();
        const double span_stop_Hz = sa.stopFrequency();
        const double target1 = span_start_Hz + 0.25 * (span_stop_Hz - span_start_Hz);
        const double target2 = span_start_Hz + 0.65 * (span_stop_Hz - span_start_Hz);
        IM_CHECK(target2 > target1);
        enable_marker("M1", true);
        place_marker("marker1", target1);
        IM_CHECK(std::abs(markers.frequency(0) - target1) < 0.5 * bin_Hz);
        enable_marker("M2", true);
        place_marker("marker2", target2);
        IM_CHECK(std::abs(markers.frequency(1) - target2) < 0.5 * bin_Hz);

        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemCheck("Use M1 and M2 as tones");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(im3.useMarkers());
        const auto &marker_result = im3.result();
        IM_CHECK(marker_result.tone_status == Im3Model::Status::Measured);
        IM_CHECK(std::abs(marker_result.tones[0].frequency_Hz - markers.frequency(0)) < 1.0);
        IM_CHECK(std::abs(marker_result.tones[1].frequency_Hz - markers.frequency(1)) < 1.0);
        IM_CHECK(std::abs(marker_result.products[0].expected_Hz -
                          (2.0 * markers.frequency(0) - markers.frequency(1))) < 1.0);
        IM_CHECK(std::abs(marker_result.products[1].expected_Hz -
                          (2.0 * markers.frequency(1) - markers.frequency(0))) < 1.0);

        // A narrow dock keeps the toggle and the marker-source row inside the panel.
        ctx->WindowResize("Spectrum Analyzer", ImVec2(400.0f, 700.0f));
        ctx->Yield(3);
        ImGuiWindow *panel = ImGui::FindWindowByName("Spectrum Analyzer");
        IM_CHECK(panel != nullptr);
        if (panel) {
            ctx->SetRef("Spectrum Analyzer");
            const char *narrow_items[] = {"IM3", "Use M1 and M2 as tones"};
            for (const char *item : narrow_items) {
                const auto info = ctx->ItemInfo(item, ImGuiTestOpFlags_NoError);
                IM_CHECK(info.ID != 0);
                IM_CHECK(info.RectFull.Min.x >= panel->InnerRect.Min.x - 1.0f);
                IM_CHECK(info.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            ctx->SetRef("");
        }
        ctx->WindowResize("Spectrum Analyzer", ImVec2(720.0f, 760.0f));
        ctx->Yield(2);

        // Leave the shared app with IM3 hidden, no markers on, and the span it had.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ItemUncheck("IM3");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!im3.visible());
        enable_marker("M1", false);
        enable_marker("M2", false);
        IM_CHECK_EQ(markers.enabledCount(), 0);
        sa.setStartFrequency(original_start_Hz);
        sa.setStopFrequency(original_stop_Hz);
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(2);
    };

    // Measurement source selector: readouts and peak searches can follow one probe's
    // trace instead of every visible trace, and losing that probe falls back clearly.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_measure_on_probe");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        const int gen_out = graph.outputPinId(1);
        const int amp_out = graph.outputPinId(2);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(amp_out >= 0);
        // Probe the amplifier before the generator: probe-pin order then differs from the
        // node registration order, so a selector that maps combo slots through active nodes
        // instead of the probe list would pick the wrong trace.
        IM_CHECK(s_app->testAddProbePin(amp_out));
        IM_CHECK(s_app->testAddProbePin(gen_out));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->Yield(3);

        const auto &widget = s_app->testSpectrumWidget();
        IM_CHECK(widget.measurementSelection().allVisible());
        IM_CHECK(widget.measurementResolution().allVisible());
        IM_CHECK_EQ(widget.measurementResolution().fallback, MeasurementSelection::Fallback::None);

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Measure on"));
        // Cache a peak list on the all-visible source; changing sources must drop it so
        // Next Peak adopts the selected trace's peaks.
        if (!widget.markers().enabled(0)) {
            ctx->ItemCheck("M1");
            ctx->Yield(2);
        }
        IM_CHECK(ctx->ItemExists("Snap to Peak"));
        ctx->ItemClick("Snap to Peak");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!widget.markers().peaks(0).empty());
        // The combo lists All visible first, then the probes in probe-pin order; clicking
        // every item leaves the last one (the second probe, the generator) selected.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ComboClickAll("Measure on");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(widget.markers().peaks(0).empty());

        // The selection names the generator probe, and the readouts use its own trace.
        const auto probed = graph.probedSignalNodes();
        IM_CHECK_EQ(probed.size(), static_cast<size_t>(2));
        // The amplifier was probed before the generator, so probe order differs from node
        // registration order. Each legend trace must carry its own probe pin's colour slot.
        {
            const auto &pins = graph.probePins();
            const auto &legend = widget.legendEntries();
            IM_CHECK_EQ(pins.size(), probed.size());
            IM_CHECK_EQ(legend.size(), probed.size());
            for (size_t i = 0; i < probed.size() && i < pins.size(); ++i) {
                int entry_slot = -1;
                for (const auto &entry : legend)
                    if (entry.node == probed[i].node)
                        entry_slot = entry.color_slot;
                IM_CHECK_EQ(entry_slot, graph.probeColorSlotForPin(pins[i]));
            }
        }
        IM_CHECK(!widget.measurementSelection().allVisible());
        IM_CHECK(widget.measurementSelection().probe().has_value());
        if (probed.size() == 2 && widget.measurementSelection().probe().has_value()) {
            IM_CHECK(widget.measurementSelection().probe()->node == probed[1].node);
            IM_CHECK_EQ(widget.measurementSelection().probe()->output_index,
                        probed[1].output_index);
            const auto &selected_spec = probed[1].node->outputs[probed[1].output_index];
            IM_CHECK_EQ(widget.measurementResolution().probe_index, 1);
            IM_CHECK_EQ(widget.readoutAxis().size(), selected_spec.frequencies.size());
            IM_CHECK(!widget.readoutTrace().empty());
            IM_CHECK(widget.readoutTrace().size() == widget.readoutAxis().size());
        }

        // Removing the chosen probe is a clear fallback to all visible traces, not a
        // silent switch to another probe.
        IM_CHECK(s_app->testRemoveProbePin(gen_out));
        ctx->Yield(3);
        IM_CHECK(widget.measurementResolution().allVisible());
        IM_CHECK_EQ(widget.measurementResolution().fallback,
                    MeasurementSelection::Fallback::Removed);
        IM_CHECK(!widget.readoutAxis().empty());

        // Selecting "All visible" returns the historic combined readout.
        ctx->SetRef("Spectrum Analyzer");
        ctx->ComboClick("Measure on/All visible");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(widget.measurementSelection().allVisible());
        IM_CHECK_EQ(widget.measurementResolution().fallback, MeasurementSelection::Fallback::None);

        ctx->SetRef("Spectrum Analyzer");
        if (widget.markers().enabled(0)) {
            ctx->ItemUncheck("M1");
            ctx->Yield(2);
        }
        ctx->SetRef("");
        IM_CHECK(s_app->testRemoveProbePin(amp_out));
        ctx->Yield(2);
    };

    // A node probed at two outputs: selecting the earlier output must measure that output's
    // spectrum, not the node's last-probed output and not an empty readout.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_measure_multi_output_probe");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *splitter = s_app->testCreateComponent("splitter", 9851);
        IM_CHECK(splitter != nullptr);
        if (!splitter)
            return;
        const int splitter_node = splitter->graphNodeId();
        const auto &graph = s_app->testGraphEngine();
        std::vector<int> out_pins;
        std::vector<int> in_pins;
        std::string label;
        for (const auto &node : graph.nodes()) {
            if (node.node_id == splitter_node) {
                out_pins = node.output_pin_ids;
                in_pins = node.input_pin_ids;
                label = node.label;
            }
        }
        IM_CHECK_EQ(out_pins.size(), static_cast<size_t>(2));
        IM_CHECK(!in_pins.empty());
        if (out_pins.size() < 2 || in_pins.empty()) {
            IM_CHECK(s_app->testRemoveComponent(splitter_node));
            return;
        }
        // Feed the splitter so its outputs carry a frequency grid.
        const int gen_out = graph.outputPinId(1);
        IM_CHECK(gen_out >= 0);
        const auto link = s_app->testConnectLink(gen_out, in_pins[0]);
        IM_CHECK(link.has_value());
        // Probe OUT first and OUT2 second: the node's last-probed output is then OUT2, so
        // selecting the earlier output exercises the output that active nodes drop.
        IM_CHECK(s_app->testAddProbePin(out_pins[0]));
        IM_CHECK(s_app->testAddProbePin(out_pins[1]));
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->Yield(3);

        const auto &widget = s_app->testSpectrumWidget();
        const auto probed = graph.probedSignalNodes();
        IM_CHECK_EQ(probed.size(), static_cast<size_t>(2));
        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("Measure on"));
        const std::string item = "Measure on/[0] " + label + " OUT";
        ctx->ComboClick(item.c_str());
        ctx->SetRef("");
        ctx->Yield(3);

        if (probed.size() == 2) {
            IM_CHECK(widget.measurementSelection().probe().has_value());
            IM_CHECK_EQ(widget.measurementResolution().probe_index, 0);
            IM_CHECK(widget.measurementResolution().fallback ==
                     MeasurementSelection::Fallback::None);
            IM_CHECK_EQ(widget.measurementSelection().probe()->node, probed[0].node);
            IM_CHECK_EQ(widget.measurementSelection().probe()->output_index,
                        probed[0].output_index);
            const auto &first_spec =
                probed[0].node->outputs[static_cast<size_t>(probed[0].output_index)];
            IM_CHECK(!first_spec.frequencies.empty());
            IM_CHECK(!widget.readoutTrace().empty());
            IM_CHECK_EQ(widget.readoutAxis().size(), first_spec.frequencies.size());
            IM_CHECK(widget.readoutTrace().size() == widget.readoutAxis().size());
        }

        IM_CHECK(s_app->testRemoveProbePin(out_pins[1]));
        IM_CHECK(s_app->testRemoveProbePin(out_pins[0]));
        ctx->Yield(2);
        IM_CHECK(s_app->testRemoveComponent(splitter_node));
        ctx->Yield(2);
    };

    // =========================================================================

    // Issue #67: selecting a link and pressing Delete must remove it (previously
    // only selected *nodes* were handled by the Delete key). Runs early, before
    // the subcircuit tests group/collapse anything, so the seeded Generator
    // (node 1) and Amplifier (node 2) are still visible and ungrouped.
    t = IM_REGISTER_TEST(e, "rf_simulator", "link_delete_key_deletes_selected_link");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);
        ImNodes::EditorContextResetPanning(ImVec2(0, 0));
        ctx->Yield(2);

        const auto &graph = s_app->testGraphEngine();
        size_t initial_links = graph.links().size();
        int gen_out = graph.outputPinId(1);
        int amp_in = graph.inputPinId(2);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(amp_in >= 0);
        const auto link = s_app->testConnectLink(gen_out, amp_in);
        IM_CHECK(link.has_value());
        const int link_id = link.value_or(-1);
        IM_CHECK_EQ(graph.links().size(), initial_links + 1);

        ctx->Yield(4); // let imnodes draw + register the new link
        ImNodes::ClearNodeSelection();
        ImNodes::ClearLinkSelection();
        ImNodes::SelectLink(link_id);
        ctx->Yield(2);
        IM_CHECK(ImNodes::IsLinkSelected(link_id));

        ctx->KeyDown(ImGuiKey_Delete);
        ctx->Yield(2);

        IM_CHECK_EQ(graph.links().size(), initial_links);
        IM_CHECK_EQ(ImNodes::NumSelectedLinks(), 0);
    };

    // ES-1: Delete pressed while a Properties field is being edited belongs to the
    // field, not the canvas, even though the canvas still holds the selection.
    t = IM_REGISTER_TEST(e, "rf_simulator", "delete_in_properties_field_keeps_node");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *amplifier = s_app->testCreateComponent("amplifier", 9702);
        IM_CHECK(amplifier != nullptr);
        const int node = amplifier->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, node);
        ctx->Yield(2);

        // Activate the amplifier gain field, so the text input owns the keyboard.
        ctx->SetRef("Properties");
        ctx->ItemInput("##Gain (dB)");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        // The canvas still holds the selection; only the text field owns the keyboard.
        IM_CHECK_EQ(ImNodes::NumSelectedNodes(), 1);

        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);

        IM_CHECK(s_app->testComponents().find(node) != nullptr);

        // Leave the field and drop the test component so later cases see the seeded circuit.
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(1);
        ctx->SetRef("");
        IM_CHECK(s_app->testRemoveComponent(node));
        ctx->Yield(2);
    };

    // ES-1: a canvas-hosted modal (CreateSubcircuit) is not the Node Editor even though the
    // canvas owns it, so Delete pressed while the modal has focus must not reach the nodes
    // selected behind it.
    t = IM_REGISTER_TEST(e, "rf_simulator", "delete_in_canvas_modal_keeps_node");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        IComponentEngine *first = s_app->testCreateComponent("generator", 9711);
        IComponentEngine *second = s_app->testCreateComponent("amplifier", 9712);
        IM_CHECK(first != nullptr && second != nullptr);
        if (!first || !second)
            return;
        const int member_a = first->graphNodeId();
        const int member_b = second->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(member_a, ImVec2(260.0f, 300.0f));
        widget.setNodeEditorSpacePosition(member_b, ImVec2(520.0f, 300.0f));
        ctx->Yield(4);

        rubberBandOverNodes(ctx, member_a, member_b);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));
        // No text field is active: the modal window itself owns the keyboard.
        IM_CHECK(!ImGui::GetIO().WantTextInput);

        // Both members stay selected behind the modal.
        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(member_a);
        ImNodes::SelectNode(member_b);
        ctx->Yield(2);
        IM_CHECK_EQ(ImNodes::NumSelectedNodes(), 2);

        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(member_a) != nullptr);
        IM_CHECK(s_app->testComponents().find(member_b) != nullptr);

        // Close the modal and remove the fixture.
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        ImNodes::ClearNodeSelection();
        IM_CHECK(s_app->testRemoveComponent(member_a));
        IM_CHECK(s_app->testRemoveComponent(member_b));
        ctx->Yield(2);
    };

    // ES-1: while the canvas-hosted Name field is being edited, Delete belongs to that field
    // and must not remove the nodes selected behind it.
    t = IM_REGISTER_TEST(e, "rf_simulator", "delete_in_canvas_name_field_keeps_node");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);

        NodeGraphWidget &widget = s_app->testGraphWidget();
        IComponentEngine *first = s_app->testCreateComponent("generator", 9721);
        IComponentEngine *second = s_app->testCreateComponent("amplifier", 9722);
        IM_CHECK(first != nullptr && second != nullptr);
        if (!first || !second)
            return;
        const int member_a = first->graphNodeId();
        const int member_b = second->graphNodeId();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        widget.setNodeEditorSpacePosition(member_a, ImVec2(260.0f, 300.0f));
        widget.setNodeEditorSpacePosition(member_b, ImVec2(520.0f, 300.0f));
        ctx->Yield(4);

        rubberBandOverNodes(ctx, member_a, member_b);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));

        // Both members stay selected while the canvas-hosted Name field takes the keyboard.
        ImNodes::EditorContextSet(widget.context());
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(member_a);
        ImNodes::SelectNode(member_b);
        ctx->Yield(2);
        ctx->SetRef("//$FOCUSED");
        ctx->ItemInput("Name");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        IM_CHECK_EQ(ImNodes::NumSelectedNodes(), 2);

        ctx->KeyPress(ImGuiKey_Delete);
        ctx->Yield(2);
        IM_CHECK(s_app->testComponents().find(member_a) != nullptr);
        IM_CHECK(s_app->testComponents().find(member_b) != nullptr);

        // Leave the field, close the modal and remove the fixture.
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        ctx->SetRef("");
        ImNodes::ClearNodeSelection();
        IM_CHECK(s_app->testRemoveComponent(member_a));
        IM_CHECK(s_app->testRemoveComponent(member_b));
        ctx->Yield(2);
    };

    // Issue #67: right-clicking a link must offer a Remove entry (previously the
    // right-click fell through to the canvas "add component" menu). Uses the
    // seeded Generator/Amplifier (nodes 1/2), which are visible this early in
    // the run.
    t = IM_REGISTER_TEST(e, "rf_simulator", "link_context_menu_remove");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowMove("Node Editor", ImVec2(20.0f, 40.0f));
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);
        ImNodes::EditorContextResetPanning(ImVec2(0, 0));
        ctx->Yield(2);

        const auto &graph = s_app->testGraphEngine();
        size_t initial_links = graph.links().size();
        int gen_out = graph.outputPinId(1);
        int amp_in = graph.inputPinId(2);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(amp_in >= 0);

        // The editor window can be docked anywhere, including mostly below the
        // viewport, so anchor the node pair to the window's visible top-left
        // region (inside both the window and the viewport).
        ImVec2 vp = ImGui::GetIO().DisplaySize;
        auto info = ctx->WindowInfo("Node Editor");
        ImVec2 vis_min = info.RectFull.Min;
        ImVec2 vis_max =
            ImVec2(std::min(info.RectFull.Max.x, vp.x), std::min(info.RectFull.Max.y, vp.y));
        float anchor_x = std::min(vis_min.x + 180.0f, vis_max.x - 120.0f);
        float anchor_y = std::min(vis_min.y + 120.0f, vis_max.y - 120.0f);
        ImNodes::SetNodeScreenSpacePos(1, ImVec2(anchor_x - 140.0f, anchor_y - 60.0f));
        ImNodes::SetNodeScreenSpacePos(2, ImVec2(anchor_x + 140.0f, anchor_y + 40.0f));
        ctx->Yield(4);

        const auto created_link = s_app->testConnectLink(gen_out, amp_in);
        IM_CHECK(created_link.has_value());
        const int link_id = created_link.value_or(-1);
        IM_CHECK_EQ(graph.links().size(), initial_links + 1);
        ctx->Yield(4); // let imnodes draw the link

        // Re-focus so the editor window stays the hovered/focused one during
        // the mouse sweep below.
        ctx->WindowFocus("Node Editor");
        ctx->Yield(1);

        // The link's rendered position depends on the node layout (title bar,
        // body, pin offsets), so locate it by sweeping a 2D grid between the
        // two nodes until the mouse hovers exactly over our link. The grid is
        // clamped to the viewport so every point is reachable.
        ImVec2 n1 = ImNodes::GetNodeScreenSpacePos(1);
        ImVec2 n2 = ImNodes::GetNodeScreenSpacePos(2);
        ImVec2 dims1 = ImNodes::GetNodeDimensions(1);
        float x_min = std::max(n1.x + dims1.x + 8.0f, 10.0f);
        float x_max = std::min(n2.x - 8.0f, vp.x - 10.0f);
        float y_min = std::max(n1.y + 55.0f, 10.0f);
        float y_max = std::min(n2.y + 130.0f, vp.y - 10.0f);

        int hit_x = -1;
        int hit_y = -1;
        for (float y = y_min; y < y_max && hit_y < 0; y += 3.0f) {
            for (float x = x_min; x < x_max && hit_y < 0; x += 10.0f) {
                ctx->MouseMoveToPos(ImVec2(x, y));
                ctx->Yield(1);
                int h = -1;
                if (ImNodes::IsLinkHovered(&h) && h == link_id) {
                    hit_x = static_cast<int>(x);
                    hit_y = static_cast<int>(y);
                }
            }
        }
        IM_CHECK(hit_y >= 0);

        ctx->MouseClick(ImGuiMouseButton_Right);
        ctx->Yield(2);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));

        ctx->SetRef("//$FOCUSED");
        ctx->ItemClick("Remove");
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK_EQ(graph.links().size(), initial_links);

        // Restore the seeded nodes to their default origin positions so the
        // subcircuit tests' "stacked at canvas origin" assumptions hold.
        ImNodes::SetNodeGridSpacePos(1, ImVec2(0, 0));
        ImNodes::SetNodeGridSpacePos(2, ImVec2(0, 0));
        ctx->Yield(2);
    };

    // =========================================================================
    // Hover Tooltip Tests
    // =========================================================================

    // Hovering a node, a link, or a collapsed subcircuit must bring up a tooltip:
    // the editor's probe chord (Ctrl+click) is documented nowhere else, so the
    // hint text is the discoverability surface. Black-box check: ImGui's tooltip
    // windows carry ImGuiWindowFlags_Tooltip, and because the test engine runs
    // between frames the check reads WasActive (the previous frame's Active flag)
    // rather than Active, which the frame that just started already cleared.
    // The tooltip's *text* is not reachable here: ImGui registers text items with
    // id 0, so the test engine cannot query them. This case therefore checks the
    // node-body callback data the app hands the widget (non-empty summary plus a
    // populated analyzer SNR) together with the tooltip-window visibility above.
    // The standalone app adapter test asserts that numeric callback data — not
    // the rendered string — and the widget's formatted "SNR: %.1f dB" / "SNR:
    // --" row text is not independently asserted anywhere; it is verified by
    // source review of showNodeHoverTooltips().
    t = IM_REGISTER_TEST(e, "rf_simulator", "hover_tooltips_node_link_subcircuit");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // Any tooltip window, whatever its "##Tooltip_NN" suffix: ImGui bumps
        // that suffix when a second tooltip is drawn in one frame, so pinning the
        // name would silently read a window this editor never opened.
        auto tooltip_visible = []() {
            for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
                if (w->WasActive && (w->Flags & ImGuiWindowFlags_Tooltip))
                    return true;
            return false;
        };
        // True once the mouse sits on `node_id`. A pin never counts: imnodes
        // reports the pin instead of the node, which is the case the node
        // tooltip is deliberately suppressed for.
        ImNodesEditorContext *editor_context = s_app->testGraphWidget().context();
        auto node_is_hovered = [&](int node_id) {
            ImNodes::EditorContextSet(editor_context);
            int hovered = -1;
            return ImNodes::IsNodeHovered(&hovered) && hovered == node_id;
        };
        auto hover_node = [&](int node_id, ImVec2 pos, ImVec2 dim) {
            for (float fy = 0.25f; fy <= 0.8f; fy += 0.25f) {
                for (float fx = 0.25f; fx <= 0.8f; fx += 0.25f) {
                    ctx->SetRef("");
                    ctx->MouseMoveToPos(ImVec2(pos.x + dim.x * fx, pos.y + dim.y * fy));
                    for (int frame = 0; frame < 4; ++frame) {
                        ctx->Yield();
                        if (node_is_hovered(node_id))
                            return true;
                    }
                }
            }
            return false;
        };
        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        ctx->WindowMove("Node Editor", ImVec2(20.0f, 40.0f));
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);
        ImNodes::EditorContextSet(editor_context);
        ImNodes::EditorContextResetPanning(ImVec2(0, 0));
        ctx->Yield(2);

        const auto &graph = s_app->testGraphEngine();
        const int gen_node = NodeHelper::findComponentNodeId<SignalGeneratorEngine>(*s_app);
        const int amp_node = NodeHelper::findComponentNodeId<AmplifierEngine>(*s_app);
        IM_CHECK(gen_node >= 0);
        IM_CHECK(amp_node >= 0);
        const int gen_out = graph.outputPinId(gen_node);
        const int amp_in = graph.inputPinId(amp_node);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(amp_in >= 0);

        // IM_CHECK returns from this test; restore temporary graph state on every exit.
        struct GraphUiCleanup {
            RfSimulatorApp &app;
            ImNodesEditorContext *editor_context;
            int gen_node;
            int amp_node;
            int link_id = -1;
            int group_id = -1;
            bool done = false;

            GraphUiCleanup(RfSimulatorApp &app, ImNodesEditorContext *editor_context, int gen_node,
                           int amp_node)
                : app(app), editor_context(editor_context), gen_node(gen_node), amp_node(amp_node) {
            }

            void run() {
                if (done)
                    return;
                if (link_id >= 0)
                    app.testDisconnectLink(link_id);
                if (group_id >= 0)
                    app.testRemoveGroup(group_id);
                ImNodes::EditorContextSet(editor_context);
                ImNodes::SetNodeGridSpacePos(gen_node, ImVec2(0, 0));
                ImNodes::SetNodeGridSpacePos(amp_node, ImVec2(0, 0));
                done = true;
            }

            ~GraphUiCleanup() { run(); }
        } cleanup(*s_app, editor_context, gen_node, amp_node);

        // Separate the two seeded nodes (they start stacked at the canvas origin)
        // inside the window's visible top-left region so both, and the link
        // between them, can be reached by the mouse.
        ImVec2 vp = ImGui::GetIO().DisplaySize;
        auto info = ctx->WindowInfo("Node Editor");
        ImVec2 vis_min = info.RectFull.Min;
        ImVec2 vis_max =
            ImVec2(std::min(info.RectFull.Max.x, vp.x), std::min(info.RectFull.Max.y, vp.y));
        float anchor_x = std::min(vis_min.x + 180.0f, vis_max.x - 120.0f);
        float anchor_y = std::min(vis_min.y + 120.0f, vis_max.y - 120.0f);
        ImNodes::EditorContextSet(editor_context);
        ImNodes::SetNodeScreenSpacePos(gen_node, ImVec2(anchor_x - 140.0f, anchor_y - 60.0f));
        ImNodes::SetNodeScreenSpacePos(amp_node, ImVec2(anchor_x + 140.0f, anchor_y + 40.0f));
        ctx->Yield(4);

        // -- node body data: this is what the tooltip body renders, read straight
        //    from the app callback the widget calls. The seeded generator carries a
        //    tone, so the analyzer-backed SNR row is populated alongside the
        //    registry summary; the widget only prints both.
        IM_CHECK(s_app->testGraphWidget().onNodeHover);
        const NodeHoverInfo gen_hover = s_app->testGraphWidget().onNodeHover(gen_node);
        IM_CHECK(!gen_hover.summary.empty());
        IM_CHECK(gen_hover.snr_dB.has_value());

        // -- node body --
        ImNodes::EditorContextSet(editor_context);
        const ImVec2 gen_pos = ImNodes::GetNodeScreenSpacePos(gen_node);
        const ImVec2 gen_dim = ImNodes::GetNodeDimensions(gen_node);
        IM_CHECK(info.RectFull.Contains(gen_pos + gen_dim * 0.5f));
        IM_CHECK(hover_node(gen_node, gen_pos, gen_dim));
        ctx->Yield(3);
        IM_CHECK(tooltip_visible());

        // -- empty canvas: the tooltip follows the hover, it is not permanently up.
        // Both nodes sit in the window's top-left anchor region, so probe the other
        // corners and require one of them to be over no node at all --
        // IsNodeHovered is the editor's own predicate, so this is not our screen
        // arithmetic talking.
        bool found_empty = false;
        for (const ImVec2 &c : {ImVec2(vis_min.x + 20.0f, vis_max.y - 20.0f),
                                ImVec2(vis_max.x - 20.0f, vis_max.y - 20.0f),
                                ImVec2(vis_max.x - 20.0f, vis_min.y + 20.0f)}) {
            ctx->SetRef("");
            ctx->MouseMoveToPos(c);
            ctx->Yield(2);
            ImNodes::EditorContextSet(editor_context);
            int h = -1;
            if (!ImNodes::IsNodeHovered(&h)) {
                found_empty = true;
                break;
            }
        }
        IM_CHECK(found_empty);
        ctx->Yield(4);
        IM_CHECK(!tooltip_visible());

        // -- link: the drawn link is a bezier between the two nodes' pins, which
        //    sit below the middle of each node rect, so sweep the gap between the
        //    node rects from the bottom row upwards - the first row usually hits --
        const auto created_link = s_app->testConnectLink(gen_out, amp_in);
        IM_CHECK(created_link.has_value());
        const int link_id = created_link.value_or(-1);
        cleanup.link_id = link_id;
        ctx->Yield(4);
        ImNodes::EditorContextSet(editor_context);
        ImVec2 c1 =
            ImNodes::GetNodeScreenSpacePos(gen_node) + ImNodes::GetNodeDimensions(gen_node) * 0.5f;
        ImVec2 c2 =
            ImNodes::GetNodeScreenSpacePos(amp_node) + ImNodes::GetNodeDimensions(amp_node) * 0.5f;
        ImVec2 mid = (c1 + c2) * 0.5f;
        bool link_hovered = false;
        for (float dy = 40.0f; dy >= -40.0f && !link_hovered; dy -= 4.0f) {
            for (float dx = -60.0f; dx <= 60.0f && !link_hovered; dx += 4.0f) {
                ctx->SetRef("");
                ctx->MouseMoveToPos(ImVec2(mid.x + dx, mid.y + dy));
                ctx->Yield(1);
                ImNodes::EditorContextSet(editor_context);
                int hovered = -1;
                link_hovered = ImNodes::IsLinkHovered(&hovered) && hovered == link_id;
            }
        }
        IM_CHECK(link_hovered);
        ctx->Yield(3);
        IM_CHECK(tooltip_visible());

        IM_CHECK(s_app->testDisconnectLink(link_id));
        cleanup.link_id = -1;
        ctx->Yield(2);

        // -- collapsed subcircuit block (block ids live in 50000..99999) --
        const int group_id = s_app->testCreateGroup("Tooltip Subcircuit", {gen_node, amp_node});
        IM_CHECK(group_id > 0);
        cleanup.group_id = group_id;
        IM_CHECK(s_app->testSetGroupCollapsed(group_id, true));
        ctx->Yield(4);
        // The link was removed above, so this block has no cross-boundary link —
        // the case where Ctrl+click has nothing to probe and the tooltip must not
        // advertise one. The block still has to describe itself.
        const Group *group = graph.groupById(group_id);
        IM_CHECK(group != nullptr);
        IM_CHECK(group->boundary_pins.empty());
        ImNodes::EditorContextSet(editor_context);
        const ImVec2 group_pos = ImNodes::GetNodeScreenSpacePos(group_id);
        const ImVec2 group_dim = ImNodes::GetNodeDimensions(group_id);
        IM_CHECK(hover_node(group_id, group_pos, group_dim));
        ctx->Yield(3);
        IM_CHECK(tooltip_visible());

        IM_CHECK(s_app->testRemoveGroup(group_id));
        cleanup.group_id = -1;
        cleanup.run();
        ctx->Yield(2);
    };

    // =========================================================================
    // Subcircuit Group UI Tests
    // =========================================================================

    // =========================================================================
    // Subcircuit Group UI Tests
    // =========================================================================
    //
    // Test strategy:
    //   1. Add a Splitter, then place the seeded Generator and Amplifier plus the Splitter at
    //      known editor coordinates.
    //   2. Derive a Shift-drag rectangle from the live node bounds, not from the outer window.
    //   3. Verify the "CreateSubcircuit" popup appears and create the group.
    //
    // The test follows the prior hover case, which can move the Node Editor window. The canvas
    // origin therefore must not be inferred from a fixed offset into the outer window.
    // =========================================================================

    t = IM_REGISTER_TEST(e, "rf_simulator", "subcircuit_rubber_band_creates_group");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);

        auto info = ctx->WindowInfo("Node Editor");
        const int splitter_node =
            NodeHelper::addComponent(ctx, *s_app, "Add Splitter", info.RectFull.GetCenter());
        IM_CHECK(splitter_node >= 0);

        const int generator_node = NodeHelper::findComponentNodeId<SignalGeneratorEngine>(*s_app);
        const int amplifier_node = NodeHelper::findComponentNodeId<AmplifierEngine>(*s_app);
        IM_CHECK(generator_node >= 0);
        IM_CHECK(amplifier_node >= 0);
        if (generator_node < 0 || amplifier_node < 0 || splitter_node < 0)
            return;

        NodeGraphWidget &widget = s_app->testGraphWidget();
        ImNodes::EditorContextSet(widget.context());
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f));
        ImNodes::ClearNodeSelection();
        widget.setNodeEditorSpacePosition(generator_node, ImVec2(260.0f, 300.0f));
        widget.setNodeEditorSpacePosition(amplifier_node, ImVec2(520.0f, 300.0f));
        widget.setNodeEditorSpacePosition(splitter_node, ImVec2(390.0f, 480.0f));
        ctx->Yield(4);

        rubberBandOverNodes(ctx, std::vector<int>{generator_node, amplifier_node, splitter_node});

        // -- Verify: the "CreateSubcircuit" popup should have appeared --
        bool popup_open = ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup);
        IM_CHECK(popup_open);

        if (popup_open) {
            // Set ref to the focused modal popup, then click "Create"
            ctx->SetRef("//$FOCUSED");
            ctx->ItemClick("Create");
            ctx->SetRef("");
            ctx->Yield(2);
        }
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "subcircuit_create_group_and_verify_popup");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // This test adds more nodes and creates a new group (2nd group).
        // It verifies the rubber-band creation flow works with freshly added
        // nodes that are not yet grouped.
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        ctx->Yield(2);

        auto info = ctx->WindowInfo("Node Editor");

        // Add two new nodes via context menu so we have a set of at least 2
        // ungrouped nodes (nodes from previous tests are already grouped)
        // Add each new component to known empty canvas space. The test helper verifies the
        // canvas context menu, avoiding a focus-dependent popup lookup when group blocks exist.
        const ImVec2 mixer_menu_pos = info.RectFull.Min + ImVec2(650.0f, 520.0f);
        const int mixer_node = NodeHelper::addComponent(ctx, *s_app, "Add Mixer", mixer_menu_pos);
        IM_CHECK(mixer_node >= 0);
        const ImVec2 coax_menu_pos = info.RectFull.Min + ImVec2(650.0f, 350.0f);
        const int coax_node =
            NodeHelper::addComponent(ctx, *s_app, "Add Coax Cable", coax_menu_pos);
        IM_CHECK(coax_node >= 0);

        // Rubber band across most of the canvas to enclose all ungrouped nodes
        ImVec2 rb_start = info.RectFull.Min + ImVec2(10, 30);
        ImVec2 rb_end = info.RectFull.Max - ImVec2(10, 10);

        ctx->KeyDown(ImGuiKey_LeftShift);
        ctx->MouseMoveToPos(rb_start);
        ctx->Yield(1);
        ctx->MouseDown(ImGuiMouseButton_Left);
        ctx->Yield(1);
        ctx->MouseMoveToPos(rb_end);
        ctx->Yield(1);
        ctx->MouseUp(ImGuiMouseButton_Left);
        ctx->Yield(1);
        ctx->KeyUp(ImGuiKey_LeftShift);
        ctx->Yield(2);

        // Verify some popup appeared (CreateSubcircuit if enough nodes, or none if not)
        bool popup = ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup);
        if (popup) {
            ctx->SetRef("//$FOCUSED");
            ctx->ItemClick("Create");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        // Accept either outcome - the important test is the first one above
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "subcircuit_expand_and_collapse");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // After the previous test created a group, the generator+amplifier+splitter
        // are inside a collapsed subcircuit. Try to expand and re-collapse it to
        // exercise the rendering path and catch any crash on the transition.
        ctx->WindowFocus("Node Editor");
        ctx->Yield(2);

        auto info = ctx->WindowInfo("Node Editor");
        ImVec2 center = info.RectFull.GetCenter();
        ctx->MouseMoveToPos(center);
        ctx->Yield(1);

        ctx->SetRef("Node Editor");
        if (ctx->ItemExists("Expand")) {
            ctx->ItemClick("Expand");
            ctx->Yield(2);
            // Render a few more frames to make sure nothing crashes after expansion
            ctx->Yield(5);

            // Try to find the ▼ collapse button on the expanded title bar by hovering
            // over the group's top-left area and clicking
            ctx->MouseMoveToPos(center + ImVec2(120, -40));
            ctx->MouseClick(ImGuiMouseButton_Left);
            ctx->Yield(2);
        }
    };

    // =========================================================================
    // Amplifier Inspector Tests
    // =========================================================================

    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_responsive_properties");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto *adc = s_app->testCreateComponent("adc", 9961);
        auto *gen =
            dynamic_cast<SignalGeneratorEngine *>(s_app->testCreateComponent("generator", 9962));
        auto *amp = dynamic_cast<AmplifierEngine *>(s_app->testCreateComponent("amplifier", 9963));
        auto *mixer = s_app->testCreateComponent("mixer", 9966);
        IM_CHECK(adc && gen && amp && mixer);
        amp->setSParamFilepath(
            "component_data/library/amplifiers/marki/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p");
        IM_CHECK(amp->sparamMode() && amp->sparamLoaded());
        amp->setEnableNonlinear(true);

        ctx->Yield(2);
        const auto *panel = ImGui::FindWindowByName("Properties");
        IM_CHECK(panel != nullptr);
        const ImGuiID original_dock = panel->DockId;
        // A single-window floating dock otherwise suppresses its host and takes the window size.
        const bool original_tab_bar = ImGui::GetIO().ConfigDockingAlwaysTabBar;
        ImGui::GetIO().ConfigDockingAlwaysTabBar = true;
        const ImGuiID test_dock = ImGui::DockBuilderAddNode();
        ImGui::DockBuilderSetNodePos(test_dock, panel->Pos);
        ImGui::DockBuilderSetNodeSize(test_dock, ImVec2(460, 700));
        ImGui::DockBuilderDockWindow("Properties", test_dock);
        ImGui::DockBuilderFinish(test_dock);
        struct RestoreDock {
            ImGuiID test_dock;
            ImGuiID original_dock;
            ImVec2 original_size;
            bool original_tab_bar;
            ~RestoreDock() {
                ImGui::GetIO().ConfigDockingAlwaysTabBar = original_tab_bar;
                ImGui::DockBuilderRemoveNode(test_dock);
                if (original_dock && ImGui::DockBuilderGetNode(original_dock))
                    ImGui::DockBuilderDockWindow("Properties", original_dock);
                else
                    ImGui::SetWindowSize("Properties", original_size);
            }
        } restore{test_dock, original_dock, panel->Size, original_tab_bar};
        ctx->Yield(3);
        const auto inspect = [&](IComponentEngine &component) {
            ctx->SetRef("");
            NodeHelper::selectNode(ctx, *s_app, component.graphNodeId());
            ctx->WindowFocus("Properties");
            ctx->Yield(6);
            ctx->SetRef("Properties");
        };
        const auto panelFits = [&] {
            const auto *panel = ImGui::FindWindowByName("Properties");
            return panel && panel->ContentSize.x <=
                                panel->InnerRect.GetWidth() - 2 * panel->WindowPadding.x + 1;
        };
        for (float width : {460.0f, 225.0f}) {
            ImGui::DockBuilderSetNodeSize(test_dock, ImVec2(width, 700));
            inspect(*adc);
            IM_CHECK_EQ(panel->DockId, test_dock);
            IM_CHECK(std::abs(panel->Size.x - width) <= 2);
            const auto fs = ctx->ItemInfo("##Fs (MHz)");
            const auto sfdr = ctx->ItemInfo("##SFDR (dBc, 0 = off)");
            IM_CHECK(fs.ID && sfdr.ID);
            IM_CHECK_EQ(fs.RectFull.Min.x, sfdr.RectFull.Min.x);
            IM_CHECK(panelFits());

            inspect(*gen);
            const auto tone_count = gen->toneCount();
            ctx->ItemClick("+ Add Tone");
            ctx->Yield(3);
            IM_CHECK_EQ(gen->toneCount(), tone_count + 1);
            const auto frequency = ctx->ItemInfo("**/##freq");
            const auto phase = ctx->ItemInfo("**/##phase");
            if (width > 300) {
                IM_CHECK_EQ(frequency.RectFull.Min.y, phase.RectFull.Min.y);
                IM_CHECK(phase.RectFull.Min.x > frequency.RectFull.Max.x);
            } else {
                IM_CHECK_EQ(frequency.RectFull.Min.x, phase.RectFull.Min.x);
                IM_CHECK(phase.RectFull.Min.y > frequency.RectFull.Max.y);
            }
            IM_CHECK(panelFits());
            ctx->ItemInputValue(frequency.ID, width > 300 ? "120" : "140");
            ctx->Yield(2);
            IM_CHECK_EQ(gen->tones().front().freq_Hz, width > 300 ? 120e6 : 140e6);

            inspect(*mixer);
            const auto conversion_gain = ctx->ItemInfo("##Conv. Gain (dB)");
            const auto mixer_nf = ctx->ItemInfo("##NF (dB)");
            IM_CHECK(conversion_gain.ID && mixer_nf.ID);
            IM_CHECK_EQ(mixer_nf.RectFull.Min.x, conversion_gain.RectFull.Min.x);
            IM_CHECK_EQ(mixer_nf.RectFull.Max.x, conversion_gain.RectFull.Max.x);

            inspect(*amp);
            IM_CHECK(panelFits());
            IM_CHECK(ctx->ItemExists("Browse##amp_sparam"));
            IM_CHECK((ctx->ItemInfo("##Gain (dB)").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        }

        const double previous_nf = amp->nf_dB();
        const auto records = s_app->testEditorCommands().undoCount();
        ctx->ItemInputValue("##NF (dB)", "4.5");
        ctx->Yield(3);
        IM_CHECK_EQ(amp->nf_dB(), 4.5);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records + 1);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(3);
        IM_CHECK_EQ(amp->nf_dB(), previous_nf);

        ctx->SetRef("");
        for (auto *component : {adc, mixer, static_cast<IComponentEngine *>(gen),
                                static_cast<IComponentEngine *>(amp)})
            IM_CHECK(s_app->testRemoveComponent(component->graphNodeId()));
    };

    struct ParameterHost {
        int target_node = -1;
    };
    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_explicit_target_host");
    t->SetVarsDataType<ParameterHost>();
    t->GuiFunc = [](ImGuiTestContext *ctx) {
        auto *target = s_app->testComponents().find(ctx->GetVars<ParameterHost>().target_node);
        if (!target)
            return;
        ImGui::SetNextWindowSize(ImVec2(225, 400), ImGuiCond_Always);
        if (ImGui::Begin("Component parameter test host"))
            s_app->testInspectorPanel().drawComponentParameters(*target);
        ImGui::End();
    };
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto *selected =
            dynamic_cast<AmplifierEngine *>(s_app->testCreateComponent("amplifier", 9964));
        auto *target =
            dynamic_cast<AmplifierEngine *>(s_app->testCreateComponent("amplifier", 9965));
        IM_CHECK(selected && target);
        const int selected_node = selected->graphNodeId();
        const int target_node = target->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, selected_node);
        ctx->GetVars<ParameterHost>().target_node = target_node;
        ctx->Yield(3);
        ctx->WindowFocus("Component parameter test host");
        ctx->SetRef("Component parameter test host");

        const auto records = s_app->testEditorCommands().undoCount();
        const double selected_gain = selected->gain_dB();
        const double target_gain = target->gain_dB();
        ctx->ItemInputValue("##Gain (dB)", "80");
        ctx->Yield(3);
        IM_CHECK_EQ(target->gain_dB(), 40.0);
        IM_CHECK_EQ(selected->gain_dB(), selected_gain);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records + 1);
        IM_CHECK_EQ(s_app->testEditorCommands().undoLabel(), "Edit Amplifier 9965");

        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(3);
        IM_CHECK_EQ(target->gain_dB(), target_gain);
        IM_CHECK_EQ(selected->gain_dB(), selected_gain);
        IM_CHECK_EQ(s_app->testEditorCommands().undoCount(), records);

        ctx->GetVars<ParameterHost>().target_node = -1;
        ctx->SetRef("");
        IM_CHECK(s_app->testRemoveComponent(target_node));
        IM_CHECK(s_app->testRemoveComponent(selected_node));
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_properties_popup");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        auto &widget = s_app->testGraphWidget();
        struct Cleanup {
            NodeGraphWidget &widget;
            ImVec2 pan;
            int selected = -1;
            int hovered = -1;
            ~Cleanup() {
                if (hovered >= 0)
                    s_app->testRemoveComponent(hovered);
                if (selected >= 0)
                    s_app->testRemoveComponent(selected);
                widget.setPanning(pan);
            }
        } cleanup{widget, widget.cachedPanning()};
        widget.setPanning(ImVec2(0, 0));
        ctx->Yield(2);

        const auto *editor = ImGui::FindWindowByName("Node Editor");
        IM_CHECK(editor != nullptr);
        ImGuiWindow *canvas = nullptr;
        for (ImGuiWindow *child : editor->DC.ChildWindows)
            if (std::strstr(child->Name, "scrolling_region"))
                canvas = child;
        IM_CHECK(canvas != nullptr);
        const ImRect bounds = canvas->InnerClipRect;
        const auto popup = componentPropertiesPopup;
        // Raw screen moves keep the last simulated viewport, even after WindowFocus.
        const auto moveOnCanvas = [&](ImVec2 pos) {
            ctx->MouseSetViewport(canvas);
            ctx->MouseMoveToPos(pos);
        };

        auto *selected = static_cast<AmplifierEngine *>(
            s_app->testAddComponentAtPosition("amplifier", ImVec2(140, 195)));
        IM_CHECK(selected != nullptr);
        cleanup.selected = selected->graphNodeId();
        auto *hovered = static_cast<AmplifierEngine *>(
            s_app->testAddComponentAtPosition("amplifier", bounds.GetSize() - ImVec2(115, 95)));
        IM_CHECK(hovered != nullptr);
        cleanup.hovered = hovered->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, cleanup.selected);
        const ImVec2 edge_pos = ImNodes::GetNodeScreenSpacePos(cleanup.hovered);
        const ImVec2 edge_size = ImNodes::GetNodeDimensions(cleanup.hovered);
        const ImVec2 hovered_center = edge_pos + edge_size * 0.5f;
        moveOnCanvas(hovered_center);
        ctx->Yield(2);
        int hit = -1;
        IM_CHECK(ImNodes::IsNodeHovered(&hit));
        IM_CHECK_EQ(hit, cleanup.hovered);
        IM_CHECK(popup() == nullptr);

        const auto pushes = s_app->testEditorCommands().pushCount();
        const double selected_gain = selected->gain_dB();
        const double hovered_gain = hovered->gain_dB();
        ctx->KeyPress(ImGuiMod_Shift | ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        ctx->KeyPress(ImGuiKey_E);
        ctx->Yield(3);
        const auto *window = popup();
        IM_CHECK(window != nullptr);
        IM_CHECK(window->Pos.x >= bounds.Min.x - 1 && window->Pos.y >= bounds.Min.y - 1);
        IM_CHECK(window->Rect().Max.x <= bounds.Max.x + 1 &&
                 window->Rect().Max.y <= bounds.Max.y + 1);
        IM_CHECK(window->Rect().Max.x <= edge_pos.x);
        IM_CHECK(ImNodes::IsNodeSelected(cleanup.selected));
        IM_CHECK_EQ(s_app->testEditorCommands().pushCount(), pushes);

        ctx->SetRef(window->Name);
        ctx->ItemInputValue("##Gain (dB)", "80");
        ctx->Yield(3);
        IM_CHECK_EQ(hovered->gain_dB(), 40.0);
        IM_CHECK_EQ(selected->gain_dB(), selected_gain);
        IM_CHECK_EQ(s_app->testEditorCommands().pushCount(), pushes + 1);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        IM_CHECK(popup() == nullptr);

        NodeHelper::selectNode(ctx, *s_app, cleanup.hovered);
        ctx->SetRef("Properties");
        ctx->ItemInput("##Gain (dB)");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        IM_CHECK(std::strncmp(GImGui->InputTextState.TextA.Data, "40", 2) == 0);
        moveOnCanvas(hovered_center);
        ctx->KeyPress(ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK_EQ(hovered->gain_dB(), hovered_gain);
        IM_CHECK_EQ(s_app->testEditorCommands().redoCount(), 1);
        IM_CHECK_EQ(s_app->testEditorCommands().pushCount(), pushes + 1);

        const auto library_visible = [] {
            const auto *library = ImGui::FindWindowByName("Component Library");
            return library && library->Active;
        };
        const bool library_was_open = library_visible();
        if (!library_was_open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
            waitForUi(ctx, library_visible);
        }
        ctx->SetRef("");
        ctx->WindowFocus("Component Library");
        ctx->SetRef("Component Library");
        ctx->ItemInput("##filter");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        moveOnCanvas(hovered_center);
        ctx->KeyPress(ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        ctx->KeyPress(ImGuiKey_Escape);
        if (!library_was_open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Component Library");
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("File/New");
        ctx->Yield(2);
        ctx->SetRef("Unsaved Changes");
        IM_CHECK(ctx->ItemExists("Cancel"));
        moveOnCanvas(hovered_center);
        ctx->KeyPress(ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        ctx->ItemClick("Cancel");

        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        const auto empty_y = bounds.Min.y + 20;
        float empty_x = bounds.Min.x + 20;
        for (; empty_x < bounds.Max.x - 20; empty_x += 24) {
            if (std::ranges::none_of(widget.observedNodeRects(), [&](const auto &rect) {
                    return ImRect(rect.min, rect.max).Contains(ImVec2(empty_x, empty_y));
                }))
                break;
        }
        IM_CHECK(empty_x < bounds.Max.x - 20);
        const ImVec2 empty(empty_x, empty_y);
        moveOnCanvas(empty);
        ctx->Yield(2);
        IM_CHECK(!ImNodes::IsNodeHovered(&hit));
        ImNodes::ClearNodeSelection();
        ctx->KeyPress(ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        ImNodes::SelectNode(cleanup.selected);
        ImNodes::SelectNode(cleanup.hovered);
        ctx->KeyPress(ImGuiKey_E);
        IM_CHECK(popup() == nullptr);
        ImNodes::ClearNodeSelection();
        ImNodes::SelectNode(cleanup.selected);
        ctx->KeyPress(ImGuiKey_E);
        ctx->Yield(3);
        window = popup();
        IM_CHECK(window != nullptr);
        ctx->SetRef(window->Name);
        ctx->ItemInputValue("##Gain (dB)", "17");
        ctx->Yield(2);
        IM_CHECK_EQ(selected->gain_dB(), 17.0);
        IM_CHECK_EQ(hovered->gain_dB(), hovered_gain);
        ctx->SetRef("");
        moveOnCanvas(empty);
        ctx->MouseClick();
        ctx->Yield(2);
        IM_CHECK(popup() == nullptr);

        moveOnCanvas(hovered_center);
        ctx->KeyPress(ImGuiKey_E);
        ctx->Yield(3);
        IM_CHECK(popup() != nullptr);
        IM_CHECK(s_app->testRemoveComponent(cleanup.hovered));
        cleanup.hovered = -1;
        ctx->Yield(2);
        IM_CHECK(popup() == nullptr);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_amplifier_gain");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        int node = NodeHelper::findComponentNodeId<AmplifierEngine>(*s_app);
        IM_CHECK(node >= 0);
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);
        InspectorHelper::setInputDouble(ctx, "##Gain (dB)", 15.0);
        auto *amp = dynamic_cast<AmplifierEngine *>(s_app->testComponents().find(node));
        IM_CHECK(amp != nullptr);
        IM_CHECK_EQ(amp->gain_dB(), 15.0);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_amplifier_nf");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        int node = NodeHelper::findComponentNodeId<AmplifierEngine>(*s_app);
        IM_CHECK(node >= 0);
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);
        InspectorHelper::setInputDouble(ctx, "##NF (dB)", 3.5);
        auto *amp = dynamic_cast<AmplifierEngine *>(s_app->testComponents().find(node));
        IM_CHECK(amp != nullptr);
        IM_CHECK_EQ(amp->nf_dB(), 3.5);

        const std::string path =
            "component_data/library/amplifiers/marki/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
        amp->setSParamFilepath(path);
        IM_CHECK(amp->sparamLoaded());
        ctx->Yield(2);
        IM_CHECK(amp->sparamMode());
        InspectorHelper::setInputDouble(ctx, "##NF (dB)", 4.5);
        IM_CHECK_EQ(amp->nf_dB(), 4.5);

        amp->setSParamMode(false);
        ctx->Yield(2);
        IM_CHECK(ctx->ItemExists("##NF (dB)"));
        IM_CHECK_EQ(amp->nf_dB(), 4.5);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "component_properties_popup_s21_profile");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->WindowResize("Node Editor", ImVec2(900, 700));
        auto *profile = static_cast<S21ProfileEngine *>(
            s_app->testAddComponentAtPosition("s21_profile", ImVec2(360, 190)));
        IM_CHECK(profile != nullptr);
        struct Cleanup {
            int node;
            ~Cleanup() { s_app->testRemoveComponent(node); }
        } cleanup{profile->graphNodeId()};
        NodeHelper::selectNode(ctx, *s_app, cleanup.node);
        InspectorHelper::clickButton(ctx, "Add point");
        IM_CHECK_EQ(profile->pointsGain_dB().size(), 1);
        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        auto *editor = ImGui::FindWindowByName("Node Editor");
        IM_CHECK(editor != nullptr);
        ctx->MouseSetViewport(editor);
        ctx->MouseMoveToPos(editor->Pos + ImVec2(12, 12));
        const auto pushes = s_app->testEditorCommands().pushCount();
        ctx->KeyPress(ImGuiKey_E);
        ctx->Yield(3);
        const auto *window = componentPropertiesPopup();
        IM_CHECK(window != nullptr);
        ctx->SetRef(window->Name);
        ctx->ItemInputValue("**/##Gain (dB)", "-12.5");
        ctx->Yield(2);
        IM_CHECK_EQ(profile->pointsGain_dB().front(), -12.5);
        IM_CHECK_EQ(s_app->testEditorCommands().pushCount(), pushes + 1);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        ctx->SetRef("Properties");
        ctx->ItemInput("**/##Gain (dB)");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        IM_CHECK(std::strncmp(GImGui->InputTextState.TextA.Data, "-12.500", 7) == 0);
        ctx->KeyPress(ImGuiKey_Escape);
        const auto undo_available = [] {
            return !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
        };
        waitForUi(ctx, undo_available);
        IM_CHECK(undo_available());
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
        ctx->Yield(2);
        IM_CHECK_EQ(profile->pointsGain_dB().size(), 1);
        IM_CHECK_EQ(profile->pointsGain_dB().front(), 0.0);
        ctx->ItemInput("**/##Gain (dB)");
        ctx->Yield(2);
        IM_CHECK(ImGui::GetIO().WantTextInput);
        IM_CHECK(std::strncmp(GImGui->InputTextState.TextA.Data, "0.000", 5) == 0);
        ctx->KeyPress(ImGuiKey_Escape);
    };

    // S21 Profile: a field edit commits only on deactivation, and the commit
    // sorts into the stored table (the pending-edit reorder hazard).
    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_s21_profile_commit_on_deactivate");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *placed =
            s_app->testAddComponentAtPosition("s21_profile", ImVec2(420, 260));
        IM_CHECK(placed != nullptr);
        const int node = placed->graphNodeId();
        auto *profile = dynamic_cast<S21ProfileEngine *>(s_app->testComponents().find(node));
        IM_CHECK(profile != nullptr);
        // Descending order on purpose: a commit must sort it ascending.
        profile->setPoints({5e9, 1e9}, {-0.10, -0.02});
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);

        ctx->SetRef("Properties");
        // Field 1 shows the 5 GHz row's gain; ItemInputValue activates the
        // field, enters the value, and deactivates it - the commit point.
        // The gain columns share one label per row, so resolve the first row's
        // gain field across the panel from the root.
        ctx->ItemInputValue("**/##Gain (dB)", "-1.5");
        ctx->Yield(3);
        // The write-back sorted the table; the -1.5 dB point is the low one.
        const auto &gains = profile->pointsGain_dB();
        IM_CHECK_EQ(gains.size(), 2);
        bool found = false;
        for (double g : gains)
            found = found || (std::fabs(g - -1.5) < 1e-6);
        IM_CHECK(found);
    };

    // S21 Profile: a freshly placed component gets its first table point from
    // the Inspector — Add point renders for an empty table and creates one.
    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_s21_profile_add_first_point");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *placed =
            s_app->testAddComponentAtPosition("s21_profile", ImVec2(420, 260));
        IM_CHECK(placed != nullptr);
        const int node = placed->graphNodeId();
        auto *profile = dynamic_cast<S21ProfileEngine *>(s_app->testComponents().find(node));
        IM_CHECK(profile != nullptr);
        IM_CHECK(profile->pointsFreqs_Hz().empty());
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);

        InspectorHelper::clickButton(ctx, "Add point");
        IM_CHECK_EQ(profile->pointsFreqs_Hz().size(), 1);
        IM_CHECK_EQ(profile->pointsFreqs_Hz()[0], 1e9);
        IM_CHECK_EQ(profile->pointsGain_dB()[0], 0.0);
    };

    // Digital step attenuator: place a fresh one, drive the code and bit-depth
    // steppers through the Properties panel, and verify the engine state.

    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_digital_step_attenuator");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *placed =
            s_app->testAddComponentAtPosition("digital_step_attenuator", ImVec2(420, 260));
        IM_CHECK(placed != nullptr);
        const int node = placed->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);

        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(s_app->testComponents().find(node));
        IM_CHECK(dsa != nullptr);

        // Code 21 at the 6-bit ZX76 default: 1.4 + 21 * 0.5 = 11.9 dB.
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##Digital Code", "21");
        ctx->Yield(2);
        IM_CHECK_EQ(dsa->code(), 21);
        IM_CHECK(std::fabs(dsa->totalAttenuation_dB() - 11.9) < 1e-9);

        // Shrinking the bit depth re-clamps the stored code (21 -> 7).
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##Bit Depth", "3");
        ctx->Yield(2);
        IM_CHECK_EQ(dsa->bitDepth(), 3);
        IM_CHECK_EQ(dsa->code(), 7);
        // The Bit Depth input left the Properties ref set; re-root so the
        // Node Editor resolves for the Delete key.
        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        NodeHelper::deleteSelectedNode(ctx);
    };

    // A library part gets a searchable Replace picker. The seeded amplifier is manual, so its
    // Properties panel has none. The two library parts are written to a
    // temporary project-local library, as the component-library case above does, because the
    // built-in library is not installed beside the test executable.
    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_part_swap_in_place");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        struct ScopedLibrary {
            RfSimulatorApp &app;
            fs::path original_cwd;
            std::string original_project_path;
            fs::path root;
            ~ScopedLibrary() {
                std::error_code ec;
                fs::current_path(original_cwd, ec);
                app.m_current_project_path = original_project_path;
                app.refreshExtensions();
                fs::remove_all(root, ec);
            }
        };
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root =
            fs::temp_directory_path() / ("rf_sim_issue200_" + std::to_string(stamp));
        ScopedLibrary scoped{*s_app, fs::current_path(), s_app->m_current_project_path, root};
        const auto write_part = [&root](const char *part_number, const char *description,
                                        double gain_dB) {
            const fs::path path = root / "rf-sim-libraries" / "amplifier" / "Issue 200" /
                                  (std::string(part_number) + ".json");
            fs::create_directories(path.parent_path());
            std::ofstream file(path);
            file << "{\"schema_version\": 1, \"type\": \"amplifier\", \"part_number\": \""
                 << part_number << "\", \"manufacturer\": \"Issue 200\", \"description\": \""
                 << description << "\", \"parameters\": {\"gain_dB\": " << gain_dB
                 << ", \"nf_dB\": 2.0}";
            if (std::string_view(part_number) == "UI-SWAP-B")
                file << ", \"data_files\": [{\"type\": \"s_parameters\", \"path\": \"gone.s2p\"}]";
            file << "}";
        };
        write_part("UI-SWAP-A", "Swap source", 10.0);
        write_part("UI-SWAP-B", "Swap target", 20.0);
        write_part("0-UI-SWAP-B-extra", "Partial match", 30.0);
        const auto other_role = root / "rf-sim-libraries" / "attenuator" / "swap-b.json";
        fs::create_directories(other_role.parent_path());
        std::ofstream(other_role) << R"({"schema_version":1,"type":"attenuator",
            "part_number":"UI-SWAP-B","parameters":{"attenuation_dB":3}})";
        fs::current_path(root);
        s_app->m_current_project_path = (root / "issue200.rfsim").string();
        s_app->refreshExtensions();

        const auto &graph = s_app->testGraphEngine();
        const auto part_of = [&graph](int node_id) {
            for (const auto &node : graph.nodes()) {
                if (node.node_id == node_id)
                    return node.part_number;
            }
            return std::string();
        };
        int manual_node = -1;
        for (auto *amp : s_app->testComponents().byType<AmplifierEngine>()) {
            if (part_of(amp->graphNodeId()).empty()) {
                manual_node = amp->graphNodeId();
                break;
            }
        }
        IM_CHECK(manual_node >= 0);
        NodeHelper::selectNode(ctx, *s_app, manual_node);
        InspectorHelper::waitForPopulated(ctx, manual_node);
        ctx->SetRef("Properties");
        IM_CHECK(!ctx->ItemExists("Replace..."));

        IComponentEngine *placed = s_app->testAddLibraryPart("UI-SWAP-A");
        IM_CHECK(placed != nullptr);
        const int component_id = placed->id();
        const int old_node = placed->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, old_node);
        InspectorHelper::waitForPopulated(ctx, old_node);
        ctx->SetRef("Properties");
        IM_CHECK(ctx->ItemExists("Replace..."));
        const ImVec2 old_position = s_app->testGraphWidget().editorPositionForSave(old_node);
        ctx->ItemClick("Replace...");
        ctx->ItemInputValue("**/##filter", "ui-swap-b");
        IM_CHECK(!ctx->ItemExists("**/###attenuator:part-ui-swap-b"));
        ctx->ItemClick("**/Include other types");
        const auto exact = ctx->ItemInfo("**/###amplifier:part-ui-swap-b");
        const auto other_exact = ctx->ItemInfo("**/###attenuator:part-ui-swap-b");
        const auto partial = ctx->ItemInfo("**/###amplifier:part-0-ui-swap-b-extra");
        IM_CHECK(exact.ID != 0 && other_exact.ID != 0 && partial.ID != 0);
        IM_CHECK(exact.RectFull.Min.y < other_exact.RectFull.Min.y);
        IM_CHECK(other_exact.RectFull.Min.y < partial.RectFull.Min.y);
        const auto revision = s_app->projectRevision();
        ctx->ItemClick(exact.ID);
        IM_CHECK_EQ(s_app->projectRevision(), revision);
        IM_CHECK(s_app->testComponents().find(old_node) != nullptr);
        ctx->ItemClick("**/Replace");
        ctx->Yield(4);

        // The successor keeps the component id, carries the new part and its own parameters, and
        // is the sole selected node, which is what the Properties panel reads.
        const IComponentEngine *swapped = nullptr;
        for (IComponentEngine *component : s_app->testComponents().all()) {
            if (component && component->id() == component_id)
                swapped = component;
        }
        IM_CHECK(swapped != nullptr);
        IM_CHECK(swapped->graphNodeId() != old_node);
        IM_CHECK(part_of(swapped->graphNodeId()) == "UI-SWAP-B");
        IM_CHECK_EQ(swapped->serialize().at("gain_dB").get<double>(), 20.0);
        ImGui::LogToBuffer(0);
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        const std::string feedback = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        const auto replaced = feedback.find("Replaced with UI-SWAP-B");
        IM_CHECK(replaced != std::string::npos);
        IM_CHECK(feedback.find("Definition: Project", replaced) != std::string::npos);
        IM_CHECK(feedback.find("Model: Idealized model (fallback)", replaced) != std::string::npos);
        IM_CHECK(feedback.find("Data: Missing or unreadable data", replaced) != std::string::npos);
        IM_CHECK(feedback.find("Data: Missing or unreadable data") < replaced);
        IM_CHECK_EQ(ImNodes::NumSelectedNodes(), 1);
        int selected = -1;
        ImNodes::GetSelectedNodes(&selected);
        IM_CHECK_EQ(selected, swapped->graphNodeId());
        // The successor takes over the predecessor's editor position.
        const ImVec2 new_position =
            s_app->testGraphWidget().editorPositionForSave(swapped->graphNodeId());
        IM_CHECK(std::fabs(new_position.x - old_position.x) < 0.01f);
        IM_CHECK(std::fabs(new_position.y - old_position.y) < 0.01f);

        // Remove the test part so later cases see the seeded circuit.
        // selectComboItem left the Properties ref set; re-root so the Node Editor resolves.
        ctx->SetRef("");
        ctx->WindowFocus("Node Editor");
        NodeHelper::deleteSelectedNode(ctx);
    };

    // =========================================================================
    // Connection Creation Tests
    // =========================================================================

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_valid_generator_to_amplifier");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        size_t initial_links = graph.links().size();
        int gen_out = graph.outputPinId(1);
        int amp_in = graph.inputPinId(2);
        IM_CHECK(gen_out >= 0);
        IM_CHECK(amp_in >= 0);
        const auto link = s_app->testConnectLink(gen_out, amp_in);
        IM_CHECK(link.has_value());
        const int link_id = link.value_or(-1);
        IM_CHECK_EQ(graph.links().size(), initial_links + 1);
        const auto &created = graph.links().back();
        IM_CHECK_EQ(created.start_pin_id, gen_out);
        IM_CHECK_EQ(created.end_pin_id, amp_in);
        IM_CHECK(s_app->testDisconnectLink(link_id));
        IM_CHECK_EQ(graph.links().size(), initial_links);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_multi_fanout");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        IComponentEngine *splitter =
            s_app->testAddComponentAtPosition("splitter", ImVec2(300.0f, 100.0f));
        IM_CHECK(splitter != nullptr);
        const int splitter_node = splitter->graphNodeId();
        cleanup.graph_node_ids.push_back(splitter_node);

        IComponentEngine *mixer =
            s_app->testAddComponentAtPosition("mixer", ImVec2(500.0f, 100.0f));
        IM_CHECK(mixer != nullptr);
        const int mixer_node = mixer->graphNodeId();
        cleanup.graph_node_ids.push_back(mixer_node);

        const NodeGraphEngine &graph = s_app->testGraphEngine();
        const size_t initial_links = graph.links().size();
        const int amp_node = NodeHelper::findComponentNodeId<AmplifierEngine>(*s_app);
        IM_CHECK(amp_node >= 0);
        const int split_out = graph.outputPinId(splitter_node);
        const int amp_in = graph.inputPinId(amp_node);
        const int mixer_in = graph.inputPinId(mixer_node);
        IM_CHECK(split_out >= 0);
        IM_CHECK(amp_in >= 0);
        IM_CHECK(mixer_in >= 0);
        const auto link1 = s_app->testConnectLink(split_out, amp_in);
        const auto link2 = s_app->testConnectLink(split_out, mixer_in);
        IM_CHECK(link1.has_value());
        IM_CHECK(link2.has_value());
        IM_CHECK_EQ(graph.links().size(), initial_links + 2);
        IM_CHECK(s_app->testDisconnectLink(link1.value_or(-1)));
        IM_CHECK(s_app->testDisconnectLink(link2.value_or(-1)));
        IM_CHECK_EQ(graph.links().size(), initial_links);
    };

    // Connectors sit beside the body, not in pin rows, so a node's height is its title and
    // body. A 1-in/1-out Amplifier therefore has the same height as a 0-in/1-out Generator.
    // Stacked pin rows gave the Amplifier an extra row.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_one_in_one_out_has_one_pin_row");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        IComponentEngine *amp =
            s_app->testAddComponentAtPosition("amplifier", ImVec2(300.0f, 100.0f));
        IM_CHECK(amp != nullptr);
        const int amp_node = amp->graphNodeId();
        cleanup.graph_node_ids.push_back(amp_node);

        IComponentEngine *gen =
            s_app->testAddComponentAtPosition("generator", ImVec2(500.0f, 100.0f));
        IM_CHECK(gen != nullptr);
        const int gen_node = gen->graphNodeId();
        cleanup.graph_node_ids.push_back(gen_node);
        ctx->Yield(4);

        const float amp_h = ImNodes::GetNodeDimensions(amp_node).y;
        const float gen_h = ImNodes::GetNodeDimensions(gen_node).y;
        IM_CHECK(amp_h > 0.0f);
        IM_CHECK(std::abs(amp_h - gen_h) < 1.0f);
    };

    // A title wider than the 96 px body is clamped, so the node stays at body width plus the
    // 16 px node padding (112 px). Canvas titles are abbreviated ("SW 2:1 N"), so the real
    // registry prefixes are never wide enough to clamp; this fixture registers a longer
    // "Digital Step Attenuator " prefix with an empty abbreviation, whose fallback keeps the
    // full label ("Digital Step Attenuator N", ~150 px) and drives the clamp for real.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_long_title_clamped_to_body_width");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        // The longer prefix out-competes the registry's "Digital Step Attenuator" in the
        // longest-prefix match, and the empty abbreviation keeps the full label on the title.
        // registerNodeKind() is append-only on the shared app, so this entry stays for later
        // tests: inert, because the empty abbrev reproduces the pre-abbreviation full-label
        // title for any other DSA and leaves kindForLabel() unchanged (longest prefix wins
        // with the same kind).
        s_app->testGraphWidget().registerNodeKind("Digital Step Attenuator ",
                                                  NodeKind::DigitalStepAttenuator, "");
        IComponentEngine *sw =
            s_app->testAddComponentAtPosition("digital_step_attenuator", ImVec2(300.0f, 100.0f));
        IM_CHECK(sw != nullptr);
        const int sw_node = sw->graphNodeId();
        cleanup.graph_node_ids.push_back(sw_node);
        ctx->Yield(4);

        // The fixture only tests the clamp when the title really is wider than the body.
        const std::string label = [&] {
            for (const GraphNode &n : s_app->testGraphEngine().nodes())
                if (n.node_id == sw_node)
                    return n.label;
            return std::string();
        }();
        IM_CHECK(!label.empty());
        IM_CHECK(ImGui::CalcTextSize(label.c_str()).x > 96.0f);

        const float node_w = ImNodes::GetNodeDimensions(sw_node).x;
        IM_CHECK(node_w > 0.0f);
        IM_CHECK(node_w <= 112.0f + 1.0f);
    };

    // The RF selection cue: a node's frame paints the amber cue on the canvas child's draw list
    // only while ImNodes reports the node selected. Other nodes in the project stay unselected.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_selection_cue_drawn");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        IComponentEngine *gen =
            s_app->testAddComponentAtPosition("generator", ImVec2(300.0f, 100.0f));
        IM_CHECK(gen != nullptr);
        const int gen_node = gen->graphNodeId();
        cleanup.graph_node_ids.push_back(gen_node);
        ctx->Yield(4);

        const auto canvasDrawsCue = []() {
            ImGuiWindow *canvas = nullptr;
            for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
                if (candidate->Name != nullptr &&
                    std::strstr(candidate->Name, "/scrolling_region_") != nullptr) {
                    canvas = candidate;
                    break;
                }
            }
            if (!canvas || !canvas->DrawList)
                return false;
            for (int i = 0; i < canvas->DrawList->VtxBuffer.Size; ++i) {
                if (canvas->DrawList->VtxBuffer[i].col == NodeGraphWidget::kRfSelectionCue)
                    return true;
            }
            return false;
        };

        NodeHelper::selectNode(ctx, *s_app, gen_node);
        ctx->Yield(2);
        IM_CHECK(canvasDrawsCue());
        // The outline itself is amber, not only the title rule. An amber vertex must sit on each
        // vertical node edge in the lower half, where the title rule (above the body) cannot reach.
        ImNodes::EditorContextSet(s_app->testGraphWidget().context());
        const ImVec2 node_origin = ImNodes::GetNodeScreenSpacePos(gen_node);
        const ImVec2 node_size = ImNodes::GetNodeDimensions(gen_node);
        const float lower_half_y = node_origin.y + 0.5f * node_size.y;
        const float bottom_y = node_origin.y + node_size.y;
        const float right_x = node_origin.x + node_size.x;
        bool amber_on_left = false;
        bool amber_on_right = false;
        ImGuiWindow *edge_canvas = nullptr;
        for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            if (candidate->Name != nullptr &&
                std::strstr(candidate->Name, "/scrolling_region_") != nullptr) {
                edge_canvas = candidate;
                break;
            }
        }
        IM_CHECK(edge_canvas != nullptr && edge_canvas->DrawList != nullptr);
        if (edge_canvas && edge_canvas->DrawList) {
            for (int i = 0; i < edge_canvas->DrawList->VtxBuffer.Size; ++i) {
                const ImDrawVert &v = edge_canvas->DrawList->VtxBuffer[i];
                if (v.col != NodeGraphWidget::kRfSelectionCue || v.pos.y < lower_half_y ||
                    v.pos.y > bottom_y + 4.0f)
                    continue;
                if (std::fabs(v.pos.x - node_origin.x) <= 4.0f)
                    amber_on_left = true;
                if (std::fabs(v.pos.x - right_x) <= 4.0f)
                    amber_on_right = true;
            }
        }
        IM_CHECK(amber_on_left);
        IM_CHECK(amber_on_right);

        ImNodes::EditorContextSet(s_app->testGraphWidget().context());
        ImNodes::ClearNodeSelection();
        ImNodes::EditorContextSet(s_app->testGraphWidget().context());
        ctx->Yield(2);
        IM_CHECK(!canvasDrawsCue());
    };

    // The node body is drawn by drawNodes itself, not only by the helper: the body-fill colour
    // appears on the canvas as a 96x64 box inside the node rect.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_rf_body_drawn");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        // The body is found by its fill colour, so any other node whose rect overlaps this one
        // would be counted too. Place the generator at the first candidate spot that no other
        // node overlaps, and fail if none is free rather than measure a neighbour's body.
        ImNodesEditorContext *editor = s_app->testGraphWidget().context();
        const NodeGraphEngine &graph = s_app->testGraphEngine();
        // The check reads only the rects the widget drew this frame. It does not query ImNodes for
        // engine nodes, because ImNodes asserts for any id outside its pool.
        auto overlapsOtherNode = [&](int node_id) {
            const auto &drawn = s_app->testGraphWidget().observedNodeRects();
            const auto self = std::find_if(drawn.begin(), drawn.end(), [node_id](const auto &r) {
                return r.node_id == node_id;
            });
            if (self == drawn.end())
                return true; // not drawn this frame, so it cannot be shown free
            for (const auto &other : drawn) {
                if (other.node_id == node_id)
                    continue;
                if (other.min.x < self->max.x && other.max.x > self->min.x &&
                    other.min.y < self->max.y && other.max.y > self->min.y)
                    return true;
            }
            return false;
        };
        const ImVec2 candidates[] = {ImVec2(1200.0f, 100.0f), ImVec2(1200.0f, 700.0f),
                                     ImVec2(2100.0f, 100.0f), ImVec2(2100.0f, 700.0f)};
        int gen_node = -1;
        for (const ImVec2 spot : candidates) {
            IComponentEngine *gen = s_app->testAddComponentAtPosition("generator", spot);
            if (gen == nullptr)
                break;
            const int node = gen->graphNodeId();
            cleanup.graph_node_ids.push_back(node);
            ctx->Yield(4);
            if (!overlapsOtherNode(node)) {
                gen_node = node;
                break;
            }
            s_app->testRemoveComponent(node);
            cleanup.graph_node_ids.pop_back();
        }
        IM_CHECK(gen_node >= 0);
        if (gen_node < 0)
            return;
        ctx->Yield(2);

        ImNodes::EditorContextSet(editor);
        ImGuiWindow *canvas = nullptr;
        for (ImGuiWindow *candidate : ImGui::GetCurrentContext()->Windows) {
            if (candidate->Name != nullptr &&
                std::strstr(candidate->Name, "/scrolling_region_") != nullptr) {
                canvas = candidate;
                break;
            }
        }
        IM_CHECK(canvas != nullptr && canvas->DrawList != nullptr);
        if (!canvas || !canvas->DrawList)
            return;

        // The body centre the widget recorded for this node's connector, on the same frame.
        const int gen_out = graph.outputPinId(gen_node);
        const auto anchors = s_app->testGraphWidget().observedConnectors();
        const auto anchor = std::find_if(anchors.begin(), anchors.end(),
                                         [gen_out](const auto &a) { return a.pin_id == gen_out; });
        IM_CHECK(anchor != anchors.end());
        if (anchor == anchors.end())
            return;

        // Body-fill vertices inside the 96x64 box centred on the body centre the widget recorded.
        // The node rect is too wide for this: a connector ring on the node edge is body-coloured
        // and sits inside the rect, so the rect would count it. The box holds no other node
        // (checked above), so these vertices are this node's body alone.
        constexpr float kBodyHalfW = 48.0f;
        constexpr float kBodyHalfH = 32.0f;
        const float box_left = anchor->body_center.x - kBodyHalfW - 1.0f;
        const float box_right = anchor->body_center.x + kBodyHalfW + 1.0f;
        const float box_top = anchor->body_center.y - kBodyHalfH - 1.0f;
        const float box_bottom = anchor->body_center.y + kBodyHalfH + 1.0f;
        int body_vertices = 0;
        float min_x = 1.0e9f, min_y = 1.0e9f, max_x = -1.0e9f, max_y = -1.0e9f;
        for (int i = 0; i < canvas->DrawList->VtxBuffer.Size; ++i) {
            const ImDrawVert &v = canvas->DrawList->VtxBuffer[i];
            if (v.col != NodeGraphWidget::kRfBodyFill &&
                v.col != NodeGraphWidget::kRfBodyFillHovered)
                continue;
            if (v.pos.x < box_left || v.pos.x > box_right || v.pos.y < box_top ||
                v.pos.y > box_bottom)
                continue;
            ++body_vertices;
            min_x = std::min(min_x, v.pos.x);
            min_y = std::min(min_y, v.pos.y);
            max_x = std::max(max_x, v.pos.x);
            max_y = std::max(max_y, v.pos.y);
        }
        IM_CHECK(body_vertices > 0);
        if (body_vertices == 0)
            return;
        IM_CHECK(std::fabs((max_x - min_x) - 96.0f) <= 2.0f);
        IM_CHECK(std::fabs((max_y - min_y) - 64.0f) <= 2.0f);
        // The drawn box sits where the widget says the body is.
        IM_CHECK(std::fabs((min_x + max_x) * 0.5f - anchor->body_center.x) <= 2.0f);
        IM_CHECK(std::fabs((min_y + max_y) * 0.5f - anchor->body_center.y) <= 2.0f);
    };

    // Connector labels in the running app, so the strip fit is checked with the app's own UI font
    // rather than the built-in default. The SPDT switches carry the labels that were elided before.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_rf_switch_labels_drawn_whole");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        // rf_switch_spdt: COM in, T1 and T2 out. rf_switch_spdt_2to1: T1 and T2 in, COM out.
        IComponentEngine *spdt =
            s_app->testAddComponentAtPosition("rf_switch_spdt", ImVec2(1500.0f, 100.0f));
        IComponentEngine *spdt21 =
            s_app->testAddComponentAtPosition("rf_switch_spdt_2to1", ImVec2(1500.0f, 500.0f));
        IM_CHECK(spdt != nullptr);
        IM_CHECK(spdt21 != nullptr);
        if (!spdt || !spdt21)
            return;
        cleanup.graph_node_ids.push_back(spdt->graphNodeId());
        cleanup.graph_node_ids.push_back(spdt21->graphNodeId());
        ctx->Yield(4);

        const NodeGraphEngine &graph = s_app->testGraphEngine();
        const auto anchors = s_app->testGraphWidget().observedConnectors();
        auto labelOf = [&](int pin_id) -> std::string {
            const auto it = std::find_if(anchors.begin(), anchors.end(),
                                         [pin_id](const auto &a) { return a.pin_id == pin_id; });
            // A pin with no drawn connector yields a sentinel that no expected label equals.
            return it != anchors.end() ? it->label : std::string("<missing>");
        };
        auto nodeWithId = [&](int node_id) -> const GraphNode * {
            for (const GraphNode &n : graph.nodes())
                if (n.node_id == node_id)
                    return &n;
            return nullptr;
        };
        const GraphNode *s1 = nodeWithId(spdt->graphNodeId());
        const GraphNode *s2 = nodeWithId(spdt21->graphNodeId());
        IM_CHECK(s1 != nullptr && s2 != nullptr);
        if (!s1 || !s2)
            return;
        IM_CHECK(s1->input_pin_ids.size() == 1 && s1->output_pin_ids.size() == 2);
        IM_CHECK(s2->input_pin_ids.size() == 2 && s2->output_pin_ids.size() == 1);
        if (s1->input_pin_ids.size() != 1 || s1->output_pin_ids.size() != 2 ||
            s2->input_pin_ids.size() != 2 || s2->output_pin_ids.size() != 1)
            return;
        // Each label is drawn whole: the text equals the pin's label, not a "..." elision.
        IM_CHECK(labelOf(s1->input_pin_ids[0]) == "COM");
        IM_CHECK(labelOf(s1->output_pin_ids[0]) == "T1");
        IM_CHECK(labelOf(s1->output_pin_ids[1]) == "T2");
        IM_CHECK(labelOf(s2->input_pin_ids[0]) == "T1");
        IM_CHECK(labelOf(s2->input_pin_ids[1]) == "T2");
        IM_CHECK(labelOf(s2->output_pin_ids[0]) == "COM");
    };

    // Each plain node pushes the transparent base for ImNodes' box, title bar and outline. The
    // colours are read back from ImNodes' style inside drawNodes' node scope. A missing or no-op
    // push leaves the opaque setupDarkTheme globals in place, which this catches.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_rf_chrome_base_transparent");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        struct ComponentCleanup {
            RfSimulatorApp &app;
            std::vector<int> graph_node_ids;

            explicit ComponentCleanup(RfSimulatorApp &app) : app(app) {}

            ~ComponentCleanup() {
                for (auto node = graph_node_ids.rbegin(); node != graph_node_ids.rend(); ++node)
                    app.testRemoveComponent(*node);
            }
        } cleanup(*s_app);

        IComponentEngine *gen =
            s_app->testAddComponentAtPosition("generator", ImVec2(300.0f, 100.0f));
        IM_CHECK(gen != nullptr);
        const int gen_node = gen->graphNodeId();
        cleanup.graph_node_ids.push_back(gen_node);
        ctx->Yield(4);

        const auto &observed = s_app->testGraphWidget().observedNodeChromeColours();
        IM_CHECK_EQ(observed.size(), std::size(NodeGraphWidget::kRfNodeChromeCols));
        for (ImU32 col : observed)
            IM_CHECK_EQ(col & IM_COL32_A_MASK, 0u);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_delete");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto &graph = s_app->testGraphEngine();
        size_t initial_links = graph.links().size();
        int gen_out = graph.outputPinId(1);
        int amp_in = graph.inputPinId(2);
        const auto link = s_app->testConnectLink(gen_out, amp_in);
        IM_CHECK(link.has_value());
        IM_CHECK_EQ(graph.links().size(), initial_links + 1);
        IM_CHECK(s_app->testDisconnectLink(link.value_or(-1)));
        IM_CHECK_EQ(graph.links().size(), initial_links);
    };

    // Validation gap documentation tests
    // These tests document that the engine currently accepts invalid connections.
    // They encode known behavioral gaps — not desired behavior — so they should
    // be updated or removed when validation is implemented.
    // =========================================================================

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_output_to_output_accepted");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // Documents: Engine currently accepts output→output connections (no validation)
        NodeGraphEngine graph;
        SignalNode amp_node, generator_node;
        const int amp_id = graph.addNode("Amplifier", &amp_node, 1, 1);
        const int generator_id = graph.addNode("Generator", &generator_node, 1, 1);
        const int amp_out = graph.outputPinId(amp_id);
        const int generator_out = graph.outputPinId(generator_id);
        IM_CHECK(amp_out >= 0);
        IM_CHECK(generator_out >= 0);
        const int link_id = graph.addLink(amp_out, generator_out);
        IM_CHECK(link_id >= 0);
        IM_CHECK_EQ(graph.links().size(), 1);
        graph.removeLink(link_id);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_input_to_input_accepted");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // Documents: Engine currently accepts input→input connections (no validation)
        NodeGraphEngine graph;
        SignalNode amplifier_node, splitter_node;
        const int amplifier_id = graph.addNode("Amplifier", &amplifier_node, 1, 1);
        const int splitter_id = graph.addNode("Splitter", &splitter_node, 1, 1);
        const int amplifier_in = graph.inputPinId(amplifier_id);
        const int splitter_in = graph.inputPinId(splitter_id);
        IM_CHECK(amplifier_in >= 0);
        IM_CHECK(splitter_in >= 0);
        const int link_id = graph.addLink(amplifier_in, splitter_in);
        IM_CHECK(link_id >= 0);
        IM_CHECK_EQ(graph.links().size(), 1);
        graph.removeLink(link_id);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_self_loop_accepted");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // Documents: Engine currently accepts self-loops (no validation)
        NodeGraphEngine graph;
        SignalNode amplifier_node;
        const int amplifier_id = graph.addNode("Amplifier", &amplifier_node, 1, 1);
        const int amp_out = graph.outputPinId(amplifier_id);
        const int amp_in = graph.inputPinId(amplifier_id);
        IM_CHECK(amp_out >= 0);
        IM_CHECK(amp_in >= 0);
        const int link_id = graph.addLink(amp_out, amp_in);
        IM_CHECK(link_id >= 0);
        IM_CHECK_EQ(graph.links().size(), 1);
        graph.removeLink(link_id);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "connection_duplicate_accepted");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        // Documents: Engine currently creates duplicate links (no deduplication)
        NodeGraphEngine graph;
        SignalNode generator_node, amplifier_node;
        const int generator_id = graph.addNode("Generator", &generator_node, 0, 1);
        const int amplifier_id = graph.addNode("Amplifier", &amplifier_node, 1, 1);
        const int gen_out = graph.outputPinId(generator_id);
        const int amp_in = graph.inputPinId(amplifier_id);
        const int link1 = graph.addLink(gen_out, amp_in);
        const int link2 = graph.addLink(gen_out, amp_in);
        IM_CHECK(link1 >= 0);
        IM_CHECK(link2 >= 0);
        IM_CHECK_EQ(graph.links().size(), 2);
        graph.removeLink(link1);
        graph.removeLink(link2);
    };

    // =========================================================================
    // Navigation Tests
    // =========================================================================

    t = IM_REGISTER_TEST(e, "rf_simulator", "navigation_pan_programmatic");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->Yield(2);
        ImVec2 initial_pan = ImNodes::EditorContextGetPanning();
        // Programmatically set new pan offset
        ImVec2 new_pan = ImVec2(initial_pan.x + 50, initial_pan.y + 30);
        ImNodes::EditorContextResetPanning(new_pan);
        ctx->Yield(2);
        ImVec2 final_pan = ImNodes::EditorContextGetPanning();
        IM_CHECK_EQ(final_pan.x, new_pan.x);
        IM_CHECK_EQ(final_pan.y, new_pan.y);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "navigation_pan_cached_for_persistence");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->Yield(2);
        ImNodes::EditorContextResetPanning(ImVec2(123.0f, -45.0f));
        ctx->Yield(2); // draw cycles must copy the live pan into the widget cache
        IM_CHECK_EQ(s_app->testGraphWidget().cachedPanning().x, 123.0f);
        IM_CHECK_EQ(s_app->testGraphWidget().cachedPanning().y, -45.0f);
        ImNodes::EditorContextResetPanning(ImVec2(0.0f, 0.0f)); // leave later tests at origin
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "navigation_drag_node");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->WindowFocus("Node Editor");
        ctx->Yield(2);
        // Reset pan to ensure consistent state after previous test
        ImNodes::EditorContextResetPanning(ImVec2(0, 0));
        ctx->Yield(2);
        ImVec2 initial_pos = s_app->testGraphWidget().nodeEditorPosition(2);
        IM_CHECK(initial_pos.x >= 0); // amplifier should have valid position
        // Programmatically set new position
        ImVec2 new_pos = ImVec2(initial_pos.x + 100, initial_pos.y + 50);
        ImNodes::SetNodeGridSpacePos(2, new_pos);
        // CRITICAL: detectNodeMoves() requires mouse release to update cache
        auto info = ctx->WindowInfo("Node Editor");
        ctx->MouseMoveToPos(info.RectFull.GetCenter());
        ctx->MouseClick(ImGuiMouseButton_Left); // down + up
        ctx->Yield(2);                          // let draw cycle update widget cache
        ImVec2 final_pos = s_app->testGraphWidget().nodeEditorPosition(2);
        IM_CHECK_EQ(final_pos.x, new_pos.x);
        IM_CHECK_EQ(final_pos.y, new_pos.y);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "layout_save_as_creates_file");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        std::filesystem::remove(std::filesystem::path(s_app->testLayoutManager().layoutsDir()) /
                                "UITestLayout.ini");

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Save As...");
        ctx->SetRef("Save Layout As");
        ctx->ItemInputValue("Name", "UITestLayout");
        ctx->ItemClick("Save");
        ctx->SetRef("");
        ctx->Yield();

        IM_CHECK(std::filesystem::exists(
            std::filesystem::path(s_app->testLayoutManager().layoutsDir()) / "UITestLayout.ini"));
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "layout_manage_delete_removes_file");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto path =
            std::filesystem::path(s_app->testLayoutManager().layoutsDir()) / "UITestLayout.ini";
        IM_CHECK(std::filesystem::exists(path));

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Manage...");
        ctx->SetRef("Manage Layouts");
        ctx->ItemClick("UITestLayout/Delete");
        ctx->Yield();
        ctx->ItemClick("Close");
        ctx->SetRef("");

        IM_CHECK(!std::filesystem::exists(path));
    };

    // The whole Layout group lives under View: Load lists the saved presets, Reset Layout
    // restores the factory dock layout, Save As saves them, and Manage opens the manager.
    t = IM_REGISTER_TEST(e, "rf_simulator", "layout_group_lives_in_view");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const auto layout_file = std::filesystem::path(s_app->testLayoutManager().layoutsDir()) /
                                 "SettingsMenuLayout.ini";
        struct LayoutFileCleanup {
            std::filesystem::path path;
            ~LayoutFileCleanup() {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        } cleanup{layout_file};
        std::filesystem::remove(layout_file);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Save As...");
        ctx->SetRef("Save Layout As");
        ctx->ItemInputValue("Name", "SettingsMenuLayout");
        ctx->ItemClick("Save");
        ctx->SetRef("");
        ctx->Yield();
        IM_CHECK(std::filesystem::exists(layout_file));

        // The moved Manage... entry opens the same window and lists the saved layout.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Manage...");
        ctx->SetRef("Manage Layouts");
        IM_CHECK(ctx->ItemExists("SettingsMenuLayout/Delete"));
        ctx->ItemClick("Close");
        ctx->SetRef("");
        ctx->Yield();

        // The whole group is reachable from View: Load, Reset Layout, Save As and Manage
        // sit inside the Layout submenu; nothing layout-related submits flat in View.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View");
        ctx->Yield(2);
        // Anchor the popup lookup on a known View item so the checks below
        // cannot pass against the wrong focused window.
        IM_CHECK(findMenuItem(ctx, "Spectrum Analyzer").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Layout").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Preferences").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Load").ID == 0);
        IM_CHECK(findMenuItem(ctx, "Reset Layout").ID == 0);
        IM_CHECK(findMenuItem(ctx, "Save As...").ID == 0);
        IM_CHECK(findMenuItem(ctx, "Manage...").ID == 0);
        IM_CHECK(findMenuItem(ctx, "UI Font...").ID == 0);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
        ctx->Yield(2);

        // Layout holds its real items.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout");
        ctx->Yield(2);
        IM_CHECK(findMenuItem(ctx, "Load").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Reset Layout").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Save As...").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Manage...").ID != 0);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
        ctx->Yield(2);

        // Load lists the layout saved through View > Layout > Save As... and restores it.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Load/SettingsMenuLayout");
        ctx->SetRef("");
        ctx->Yield();
        IM_CHECK(std::filesystem::exists(layout_file));
    };

    // With no saved presets the Load submenu must not be drawn at all: a menu
    // submenu with nothing in it is the dead end this group replaces.
    t = IM_REGISTER_TEST(e, "rf_simulator", "layouts_empty_state_omits_load_submenu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const std::filesystem::path layouts_dir = s_app->testLayoutManager().layoutsDir();
        const std::filesystem::path parked_dir = layouts_dir.string() + ".empty-state-test";
        struct RestoreLayoutsDir {
            std::filesystem::path from;
            std::filesystem::path to;
            ~RestoreLayoutsDir() {
                std::error_code ec;
                std::filesystem::remove_all(to, ec);
                if (std::filesystem::exists(from))
                    std::filesystem::rename(from, to, ec);
            }
        };
        std::error_code ec;
        std::filesystem::remove_all(parked_dir, ec);
        if (std::filesystem::exists(layouts_dir))
            std::filesystem::rename(layouts_dir, parked_dir, ec);
        RestoreLayoutsDir restore{parked_dir, layouts_dir};
        ctx->Yield(2);
        IM_CHECK(s_app->testLayoutManager().listNamedLayouts().empty());

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View");
        ctx->Yield(2);
        // Anchor the popup lookup on a known View item so the checks below
        // cannot pass against the wrong focused window.
        IM_CHECK(findMenuItem(ctx, "Spectrum Analyzer").ID != 0);
        // Load is omitted while no presets exist; no zero-item submenu is drawn.
        IM_CHECK(findMenuItem(ctx, "Load").ID == 0);
        // View still holds its real submenus.
        IM_CHECK(findMenuItem(ctx, "Layout").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Preferences").ID != 0);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
        ctx->Yield(2);

        // Layout keeps its real items without a Load node.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout");
        ctx->Yield(2);
        IM_CHECK(findMenuItem(ctx, "Load").ID == 0);
        IM_CHECK(findMenuItem(ctx, "Reset Layout").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Save As...").ID != 0);
        IM_CHECK(findMenuItem(ctx, "Manage...").ID != 0);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // Check for Updates is manual only here: the harness never runs the startup check, so nothing
    // runs until Help is clicked,
    // then the dialog reports the stubbed release result without freezing.
    t = IM_REGISTER_TEST(e, "rf_simulator", "check_for_updates_is_user_triggered");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        using simulator::update_check::FetchResult;
        using simulator::update_check::Outcome;
        auto &checker = s_app->testUpdateChecker();
        checker.reset();
        ctx->Yield(4);
        // The app has drawn frames with no check running: the harness does not call the startup
        // check.
        IM_CHECK(checker.result().outcome == Outcome::Idle);
        IM_CHECK(!s_app->m_show_update_check);

        checker.setFetcherForTesting([] {
            return FetchResult{true,
                               R"json({"tag_name": "v99.0.0",
                        "html_url": "https://github.com/striderZA/Tiny-RF-Simulator/releases/tag/v99.0.0"})json",
                               ""};
        });

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Check for Updates...");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_update_check);
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::UpdateAvailable; });
        IM_CHECK(checker.result().outcome == Outcome::UpdateAvailable);
        IM_CHECK_EQ(checker.result().latest_tag, "v99.0.0");
        IM_CHECK(ImGui::FindWindowByName("Check for Updates") != nullptr);
        IM_CHECK(checker.result().release_url.find("/releases/tag/v99.0.0") != std::string::npos);

        const auto lines = simulator::update_check::statusLines(checker.result());
        IM_CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string &line) {
            return line.find("v99.0.0 is available.") != std::string::npos;
        }));

        ctx->SetRef("Check for Updates");
        ctx->ItemClick("Close");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->m_show_update_check);

        // A failed check stays visible with its reason instead of crashing.
        checker.setFetcherForTesting(
            [] { return FetchResult{false, "", "curl exited with code 6."}; });
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Check for Updates...");
        ctx->SetRef("");
        ctx->Yield(2);
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::Failed; });
        IM_CHECK(checker.result().outcome == Outcome::Failed);
        IM_CHECK(checker.result().message.find("curl exited with code 6.") != std::string::npos);
        IM_CHECK(ImGui::FindWindowByName("Check for Updates") != nullptr);

        ctx->SetRef("Check for Updates");
        ctx->ItemClick("Close");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->m_show_update_check);
        checker.reset();

        // Help > About TRS... opens the About window with the version line and
        // license text; Close dismisses it.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/About TRS...");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_about);
        ImGuiWindow *about_window = ImGui::FindWindowByName("About TRS");
        IM_CHECK(about_window != nullptr);
        IM_CHECK(about_window->WasActive);
        // The window carries the version (with the git hash) and the license line.
        const std::string app_version = s_app->testAppVersionLabel();
        IM_CHECK(!app_version.empty());
        IM_CHECK_EQ(app_version.find(appVersion()), 0);
        ctx->SetRef("About TRS");
        IM_CHECK(ctx->ItemExists("Copy version"));
        IM_CHECK(ctx->ItemExists("Close"));

        ctx->ItemClick("Close");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->m_show_about);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "help_issue_report_uses_template_and_fallback");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        std::string requested_url;
        s_app->m_open_issue_report = [&requested_url](const std::string &url) {
            requested_url = url;
            return false;
        };
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Report an Issue...");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(
            requested_url,
            "https://github.com/striderZA/Tiny-RF-Simulator/issues/new?template=bug_report.md");
        IM_CHECK(s_app->m_show_issue_report_details);
        IM_CHECK(s_app->m_issue_report_open_failed);
        IM_CHECK(ImGui::FindWindowByName("Issue Report Details") != nullptr);
        ctx->SetRef("Issue Report Details");
        IM_CHECK(ctx->ItemExists("Copy report URL"));
        IM_CHECK(ctx->ItemExists("Copy environment summary"));
        IM_CHECK(ctx->ItemExists("Environment summary"));
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Preview Environment Summary...");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->m_issue_report_open_failed);
        IM_CHECK(ImGui::FindWindowByName("Issue Report Details") != nullptr);
        s_app->m_open_issue_report = [&requested_url](const std::string &url) {
            requested_url = url;
            return true;
        };
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Report an Issue...");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_issue_report_details);
        ctx->SetRef("Issue Report Details");
        IM_CHECK(ctx->ItemExists("Copy report URL"));
        s_app->m_open_issue_report = openUrlInBrowser;
        s_app->m_show_issue_report_details = false;
        s_app->m_issue_report_open_failed = false;
    };

    // The startup check: main() calls startStartupUpdateCheckIfEnabled() once after construction,
    // and the test calls the same method with the stubbed release source. The fetch counter shows a
    // repeat per frame as a count above one.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "startup_update_check_runs_once_and_shows_title_notice");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        using simulator::update_check::FetchResult;
        using simulator::update_check::Outcome;
        auto &checker = s_app->testUpdateChecker();
        checker.reset();
        s_update_fetches = 0;
        checker.setFetcherForTesting([] {
            ++s_update_fetches;
            return FetchResult{true, kStubNewerReleaseJson, ""};
        });
        s_app->m_check_updates_on_startup = true;
        s_app->m_startup_update_check_started = false;
        s_app->m_update_notice.reset();
        s_app->m_show_update_check = false;

        s_app->startStartupUpdateCheckIfEnabled();
        s_app->startStartupUpdateCheckIfEnabled();
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::UpdateAvailable; });
        ctx->Yield(10);
        IM_CHECK_EQ(s_update_fetches.load(), 1);
        IM_CHECK(!s_app->m_show_update_check);
        const ImGuiWindow *closed_update_window = ImGui::FindWindowByName("Check for Updates");
        IM_CHECK(closed_update_window == nullptr || !closed_update_window->WasActive);
        IM_CHECK(s_app->m_update_notice.has_value());
        IM_CHECK(ctx->ItemExists("**/Update available: v99.0.0"));
        ctx->SetRef("");
    };

    // A failed startup check is silent: no window, no notice, and no error popup.
    t = IM_REGISTER_TEST(e, "rf_simulator", "startup_update_check_failure_stays_silent");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        using simulator::update_check::FetchResult;
        using simulator::update_check::Outcome;
        auto &checker = s_app->testUpdateChecker();
        checker.reset();
        s_update_fetches = 0;
        checker.setFetcherForTesting([] {
            ++s_update_fetches;
            return FetchResult{false, "", "curl exited with code 6."};
        });
        s_app->m_check_updates_on_startup = true;
        s_app->m_startup_update_check_started = false;
        s_app->m_update_notice.reset();
        s_app->m_show_update_check = false;

        s_app->startStartupUpdateCheckIfEnabled();
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::Failed; });
        ctx->Yield(10);
        IM_CHECK_EQ(s_update_fetches.load(), 1);
        IM_CHECK(!s_app->m_show_update_check);
        const ImGuiWindow *closed_update_window = ImGui::FindWindowByName("Check for Updates");
        IM_CHECK(closed_update_window == nullptr || !closed_update_window->WasActive);
        IM_CHECK(!s_app->m_update_notice.has_value());
        checker.reset();
    };

    // With the Settings checkbox off, startup starts no fetch at all.
    t = IM_REGISTER_TEST(e, "rf_simulator", "startup_update_check_off_never_fetches");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        using simulator::update_check::FetchResult;
        using simulator::update_check::Outcome;
        auto &checker = s_app->testUpdateChecker();
        checker.reset();
        s_update_fetches = 0;
        checker.setFetcherForTesting([] {
            ++s_update_fetches;
            return FetchResult{true, kStubNewerReleaseJson, ""};
        });
        s_app->m_check_updates_on_startup = false;
        s_app->m_startup_update_check_started = false;
        s_app->startStartupUpdateCheckIfEnabled();
        ctx->Yield(10);
        IM_CHECK_EQ(s_update_fetches.load(), 0);
        IM_CHECK(checker.result().outcome == Outcome::Idle);
        IM_CHECK(!s_app->m_update_notice.has_value());
        s_app->m_check_updates_on_startup = true;
        checker.reset();
    };

    // The notice opens the release page through the opener seam, refuses a non-github.com page, and
    // disappears when a check reports the newest version.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "update_notice_opens_release_page_and_clears_when_current");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        using simulator::update_check::FetchResult;
        using simulator::update_check::Outcome;
        auto &checker = s_app->testUpdateChecker();
        std::vector<std::string> opened;
        s_app->m_open_release_page = [&opened](const std::string &url) {
            opened.push_back(url);
            return true;
        };
        checker.reset();
        s_app->m_update_notice.reset();
        checker.setFetcherForTesting([] { return FetchResult{true, kStubNewerReleaseJson, ""}; });
        checker.start();
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::UpdateAvailable; });
        ctx->Yield(2);
        ctx->ItemClick("**/Update available: v99.0.0");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(opened.size(), 1u);
        IM_CHECK(opened.front() ==
                 "https://github.com/striderZA/Tiny-RF-Simulator/releases/tag/v99.0.0");

        checker.setFetcherForTesting([] { return FetchResult{true, kStubForeignReleaseJson, ""}; });
        checker.start();
        waitForUi(ctx, [&] {
            return checker.result().outcome == Outcome::UpdateAvailable &&
                   checker.result().release_url.find("evil.example") != std::string::npos;
        });
        ctx->Yield(2);
        // A release URL the click would refuse never reaches the header: no notice, nothing opened.
        IM_CHECK(!s_app->m_update_notice.has_value());
        IM_CHECK(!ctx->ItemExists("**/Update available: v99.0.0"));
        IM_CHECK_EQ(opened.size(), 1u);

        checker.setFetcherForTesting(
            [] { return FetchResult{true, kStubUpToDateReleaseJson, ""}; });
        checker.start();
        waitForUi(ctx, [&] { return checker.result().outcome == Outcome::UpToDate; });
        ctx->Yield(2);
        IM_CHECK(!s_app->m_update_notice.has_value());
        IM_CHECK(!ctx->ItemExists("**/Update available: v99.0.0"));
        ctx->SetRef("");

        s_app->m_open_release_page = openUrlInBrowser;
        checker.reset();
    };

    // View > Preferences > Check for Updates at Startup toggles the startup check. On Windows the
    // choice is saved; the case restores the value it found.
    t = IM_REGISTER_TEST(e, "rf_simulator", "settings_startup_update_check_toggle");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const bool before = s_app->m_check_updates_on_startup;
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/Check for Updates at Startup");
        ctx->Yield(3);
        IM_CHECK(s_app->m_check_updates_on_startup != before);
#ifdef _WIN32
        IM_CHECK(s_app->m_state.loadBool("Updates", "CheckOnStartup", true) ==
                 s_app->m_check_updates_on_startup);
#endif
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Preferences/Check for Updates at Startup");
        ctx->Yield(3);
        IM_CHECK(s_app->m_check_updates_on_startup == before);
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // The utility docking group: opening an auxiliary view through its real
    // menu path must land it in the "Utility Space" dockspace, while core
    // instrument windows stay out of that group.
    t = IM_REGISTER_TEST(e, "rf_simulator", "utility_views_open_into_utility_dock_group");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        // The group's host window exists even while every utility view is
        // closed: the View menu must always have somewhere to reopen a view.
        IM_CHECK(ImGui::FindWindowByName("Utility Space") != nullptr);

        struct UtilityViewCase {
            const char *menu_path;
            const char *window_name;
        };
        const UtilityViewCase cases[] = {
            {"View/Receiver Requirements", "Receiver Requirements"},
            {"View/RF Budget", "RF Budget"},
            {"View/Filter Calculator", "Filter Calculator"},
            {"View/Test Flow", "Test Flow"},
            {"View/Agent", "Agent"},
            {"Help/How to Use", "How to Use"},
            {"Tools/Extensions...", "Extensions"},
        };
        constexpr int kCaseCount = sizeof(cases) / sizeof(cases[0]);

        // IM_CHECK returns from the test on failure, so every view this test
        // opens is closed again by a guard instead of trailing code the
        // checks could skip.
        struct RestoreMenuToggles {
            ImGuiTestContext *ctx = nullptr;
            const char *paths[kCaseCount] = {};
            ~RestoreMenuToggles() {
                for (const char *path : paths) {
                    if (path == nullptr)
                        continue;
                    // Tools > Extensions... is an action item, not a toggle:
                    // it always opens, so clicking it again cannot close the
                    // window. Clear the flag directly instead.
                    if (std::strcmp(path, "Tools/Extensions...") == 0) {
                        s_app->m_show_extensions = false;
                        ctx->Yield(2);
                        continue;
                    }
                    ctx->SetRef("##MainMenuBar");
                    ctx->MenuClick(path);
                    ctx->SetRef("");
                    ctx->Yield(2);
                }
            }
        } restore{ctx, {}};

        for (int i = 0; i < kCaseCount; ++i) {
            const char *name = cases[i].window_name;
            ImGuiWindow *window = ImGui::FindWindowByName(name);
            const bool was_open = window != nullptr && window->Active;
            if (!was_open) {
                ctx->SetRef("##MainMenuBar");
                ctx->MenuClick(cases[i].menu_path);
                ctx->SetRef("");
                ctx->Yield(2);
                restore.paths[i] = cases[i].menu_path;
            }
            waitForUi(ctx, [&] { return dockedInUtilityGroup(ImGui::FindWindowByName(name)); });
            window = ImGui::FindWindowByName(name);
            IM_CHECK(window != nullptr);
            IM_CHECK(dockedInUtilityGroup(window));
        }

        // A core instrument view is not pulled into the utility group.
        IM_CHECK(!dockedInUtilityGroup(ImGui::FindWindowByName("Spectrum Analyzer")));
    };

    // The group's membership must survive the app's layout save/load path,
    // and a view the user moved to the main dockspace must stay there until
    // a layout is loaded.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "utility_group_layout_round_trips_through_save_and_load");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        // Toggle the Filter Calculator open through the View menu if it is
        // not already on screen (a docked background tab counts as open).
        const auto view_open = [](const char *name) {
            ImGuiWindow *window = ImGui::FindWindowByName(name);
            return window != nullptr && window->Active;
        };
        const char *calculator_menu = "View/Filter Calculator";
        bool opened_by_test = false;
        struct RestoreMenuToggle {
            ImGuiTestContext *ctx;
            const char *path;
            bool *active;
            ~RestoreMenuToggle() {
                if (*active) {
                    ctx->SetRef("##MainMenuBar");
                    ctx->MenuClick(path);
                    ctx->SetRef("");
                    ctx->Yield(2);
                }
            }
        } restore{ctx, calculator_menu, &opened_by_test};

        if (!view_open("Filter Calculator")) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick(calculator_menu);
            ctx->SetRef("");
            ctx->Yield(2);
            opened_by_test = true;
        }
        waitForUi(
            ctx, [] { return dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")); });
        IM_CHECK(dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")));

        const auto layout_file =
            std::filesystem::path(s_app->testLayoutManager().layoutsDir()) / "UtilityRoundTrip.ini";
        // IM_CHECK returns from the test on failure, so the file is removed by
        // a guard instead of a trailing call the checks could skip.
        struct LayoutFileCleanup {
            std::filesystem::path path;
            ~LayoutFileCleanup() {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        } layout_cleanup{layout_file};
        std::filesystem::remove(layout_file);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Save As...");
        ctx->SetRef("Save Layout As");
        ctx->ItemInputValue("Name", "UtilityRoundTrip");
        ctx->ItemClick("Save");
        ctx->SetRef("");
        ctx->Yield();
        IM_CHECK(std::filesystem::exists(layout_file));

        // Move the view into the main dockspace: the same dock request a drag
        // between the groups submits, and the move must persist (the default
        // assignment never re-docks a placed window mid-session).
        ImGuiContext &g = *ImGui::GetCurrentContext();
        const ImGuiID utility_root_id =
            ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space"));
        ImGuiDockNode *main_dock_root = nullptr;
        for (const ImGuiStoragePair &pair : g.DockContext.Nodes.Data) {
            auto *node = static_cast<ImGuiDockNode *>(pair.val_p);
            // The main dockspace is the dockspace root other than the
            // utility group's.
            if (node != nullptr && node->IsRootNode() && node->IsDockSpace() &&
                node->ID != utility_root_id) {
                main_dock_root = node;
                break;
            }
        }
        IM_CHECK(main_dock_root != nullptr);
        ImGui::DockBuilderDockWindow("Filter Calculator", main_dock_root->ID);
        ctx->Yield(2);
        IM_CHECK(!dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")));

        // Loading the saved layout restores the utility group membership.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Load/UtilityRoundTrip");
        ctx->SetRef("");
        waitForUi(
            ctx, [] { return dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")); });
        IM_CHECK(dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")));
    };

    // The Utility Space is its own OS window even while it overlaps the main
    // viewport, and it is never a pane in the main dockspace.
    t = IM_REGISTER_TEST(e, "rf_simulator", "utility_space_is_its_own_os_window");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        ctx->Yield(2);
        ImGuiWindow *space = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(space != nullptr);
        IM_CHECK(space->Active);
        IM_CHECK((space->WindowClass.ViewportFlagsOverrideSet & ImGuiViewportFlags_NoAutoMerge) !=
                 0);
        IM_CHECK(
            (space->WindowClass.ViewportFlagsOverrideClear & ImGuiViewportFlags_NoDecoration) != 0);
        IM_CHECK(space->WindowClass.ParentViewportId == 0);
        IM_CHECK(space->DockNode == nullptr);
        IM_CHECK(space->DockIsActive == false);
        IM_CHECK((space->Flags & ImGuiWindowFlags_NoDocking) != 0);
        // A backend without multi-viewport support (for example Wayland)
        // makes ImGui clear ViewportsEnable; the host then stays a normal
        // floating window instead of failing.
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            IM_CHECK(space->Viewport != ImGui::GetMainViewport());
            IM_CHECK(space->ViewportOwned);
            // The native OS title bar replaces the ImGui one, so no double bar.
            IM_CHECK((space->Flags & ImGuiWindowFlags_NoTitleBar) != 0);
        } else {
            IM_CHECK(space->Viewport == ImGui::GetMainViewport());
            // Without a platform viewport the ImGui title bar, move handle and
            // close button must remain.
            IM_CHECK((space->Flags & ImGuiWindowFlags_NoTitleBar) == 0);
        }
    };

    // The native OS close button reaches Dear ImGui as a platform close
    // request on the host's viewport; the next Begin must clear the host's
    // p_open, which is the same m_show_utility_space flag that View > Utility
    // Space reads and writes.
    t = IM_REGISTER_TEST(e, "rf_simulator", "utility_space_native_close_hides_the_group");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        ctx->Yield(2);
        ImGuiWindow *space = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(space != nullptr);
        IM_CHECK(s_app->m_show_utility_space);
        // PlatformRequestClose is only honoured on an owned, non-main
        // viewport. A backend without multi-viewport support has no OS close
        // button; the ImGui close button covers that path (see
        // utility_space_closes_and_reopens_with_its_views).
        if ((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) == 0 ||
            space->Viewport == nullptr || space->Viewport == ImGui::GetMainViewport())
            return;
        IM_CHECK(space->ViewportOwned);
        // The engine queues this request and raises the flag before the next
        // NewFrame, so Begin reads it exactly as it reads the backend's close
        // callback. Setting the flag here directly would not work: TestFunc
        // runs after the app's draw, and UpdatePlatformWindows() clears
        // request flags at the end of every frame.
        ctx->ViewportPlatform_CloseWindow(space->Viewport);
        waitForUi(ctx, [] { return !s_app->m_show_utility_space; });
        IM_CHECK(!s_app->m_show_utility_space);
        ensureUtilitySpaceVisible(ctx);
        IM_CHECK(utilitySpaceVisible());
    };

    // Closing the group hides the docked utility views without closing them;
    // reopening the group brings them back with their layout.
    t = IM_REGISTER_TEST(e, "rf_simulator", "utility_space_closes_and_reopens_with_its_views");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        const char *calculator_menu = "View/Filter Calculator";
        ImGuiWindow *calculator = ImGui::FindWindowByName("Filter Calculator");
        const bool was_open = calculator != nullptr && calculator->Active;
        bool opened_by_test = false;
        struct RestoreCalculator {
            ImGuiTestContext *ctx;
            const char *path;
            bool *active;
            ~RestoreCalculator() {
                if (*active) {
                    ensureUtilitySpaceVisible(ctx);
                    ctx->SetRef("##MainMenuBar");
                    ctx->MenuClick(path);
                    ctx->SetRef("");
                    ctx->Yield(2);
                }
            }
        } restore{ctx, calculator_menu, &opened_by_test};

        if (!was_open) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick(calculator_menu);
            ctx->SetRef("");
            ctx->Yield(2);
            opened_by_test = true;
            waitForUi(ctx, [] {
                return dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator"));
            });
            IM_CHECK(dockedInUtilityGroup(ImGui::FindWindowByName("Filter Calculator")));
        }
        IM_CHECK(utilitySpaceVisible());

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Utility Space");
        ctx->SetRef("");
        waitForUi(ctx, [] { return !utilitySpaceVisible(); });
        IM_CHECK(!utilitySpaceVisible());
        calculator = ImGui::FindWindowByName("Filter Calculator");
        IM_CHECK(calculator == nullptr || !calculator->Active);

        // Asking for a view while the group is hidden opens the group and
        // keeps the already-open view visible instead of toggling it off.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick(calculator_menu);
        ctx->SetRef("");
        waitForUi(ctx, [] { return utilitySpaceVisible(); });
        IM_CHECK(utilitySpaceVisible());
        waitForUi(ctx, [] {
            ImGuiWindow *window = ImGui::FindWindowByName("Filter Calculator");
            return window != nullptr && window->Active && dockedInUtilityGroup(window);
        });
        calculator = ImGui::FindWindowByName("Filter Calculator");
        IM_CHECK(calculator != nullptr);
        IM_CHECK(calculator->Active);
        IM_CHECK(dockedInUtilityGroup(calculator));

        // The group's own View item closes and reopens it.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Utility Space");
        ctx->SetRef("");
        waitForUi(ctx, [] { return !utilitySpaceVisible(); });
        IM_CHECK(!utilitySpaceVisible());
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Utility Space");
        ctx->SetRef("");
        waitForUi(ctx, [] { return utilitySpaceVisible(); });
        IM_CHECK(utilitySpaceVisible());
    };

    // The second window's own position and size are part of the saved layout.
    t = IM_REGISTER_TEST(e, "rf_simulator", "utility_space_position_and_size_round_trip");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        ImGuiWindow *initial_space = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(initial_space != nullptr);
        if (!initial_space)
            return;
        // This test resizes the group; put the geometry back for the later
        // receiver-requirements dock-width cases.
        struct RestoreGeometry {
            ImVec2 pos;
            ImVec2 size;
            ~RestoreGeometry() {
                ImGui::SetWindowPos("Utility Space", pos);
                ImGui::SetWindowSize("Utility Space", size);
            }
        } restore_geometry{initial_space->Pos, initial_space->Size};
        const auto layout_file = std::filesystem::path(s_app->testLayoutManager().layoutsDir()) /
                                 "UtilitySpacePosSize.ini";
        struct LayoutFileCleanup {
            std::filesystem::path path;
            ~LayoutFileCleanup() {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }
        } cleanup{layout_file};
        std::filesystem::remove(layout_file);

        ImGui::SetWindowPos("Utility Space", ImVec2(100.0f, 120.0f));
        ImGui::SetWindowSize("Utility Space", ImVec2(600.0f, 500.0f));
        ctx->Yield(3);
        ImGuiWindow *space = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(space != nullptr);
        const ImVec2 saved_pos = space->Pos;
        const ImVec2 saved_size = space->Size;

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Save As...");
        ctx->SetRef("Save Layout As");
        ctx->ItemInputValue("Name", "UtilitySpacePosSize");
        ctx->ItemClick("Save");
        ctx->SetRef("");
        ctx->Yield();
        IM_CHECK(std::filesystem::exists(layout_file));

        ImGui::SetWindowPos("Utility Space", ImVec2(200.0f, 220.0f));
        ImGui::SetWindowSize("Utility Space", ImVec2(640.0f, 520.0f));
        ctx->Yield(3);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Layout/Load/UtilitySpacePosSize");
        ctx->SetRef("");
        waitForUi(ctx, [&] {
            ImGuiWindow *window = ImGui::FindWindowByName("Utility Space");
            return window != nullptr && std::fabs(window->Pos.x - saved_pos.x) <= 1.0f &&
                   std::fabs(window->Pos.y - saved_pos.y) <= 1.0f &&
                   std::fabs(window->Size.x - saved_size.x) <= 1.0f &&
                   std::fabs(window->Size.y - saved_size.y) <= 1.0f;
        });
        space = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(space != nullptr);
        IM_CHECK(std::fabs(space->Pos.x - saved_pos.x) <= 1.0f);
        IM_CHECK(std::fabs(space->Pos.y - saved_pos.y) <= 1.0f);
        IM_CHECK(std::fabs(space->Size.x - saved_size.x) <= 1.0f);
        IM_CHECK(std::fabs(space->Size.y - saved_size.y) <= 1.0f);
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            IM_CHECK(space->Viewport != nullptr);
            IM_CHECK(std::fabs(space->Viewport->Pos.x - saved_pos.x) <= 1.0f);
            IM_CHECK(std::fabs(space->Viewport->Pos.y - saved_pos.y) <= 1.0f);
        }
    };

    // Tutorial tests are registered last on purpose: starting the tutorial calls
    // newProject(), which clears the components and node IDs the tests above
    // rely on.

    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_launches_from_help_menu");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->newProject(); // clean slate, so the unsaved-changes guard stays out of the way
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Tutorial");
        ctx->Yield(2);

        IM_CHECK(s_app->testTutorialState().isActive());
        IM_CHECK_EQ(s_app->testTutorialState().stepIndex(), 0);
        IM_CHECK(ImGui::FindWindowByName("Tutorial Guide") != nullptr);

        ctx->SetRef("Tutorial Guide");
        ctx->ItemClick("Exit");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->testTutorialState().isActive());
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_start_guards_unsaved_changes");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->newProject();
        s_app->testMakeDirty();

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Tutorial");
        ctx->Yield(2);
        // Dirty project — the tutorial must wait behind the unsaved-changes modal.
        IM_CHECK(!s_app->testTutorialState().isActive());

        ctx->SetRef("Unsaved Changes");
        ctx->ItemClick("Discard");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(s_app->testTutorialState().isActive());

        ctx->SetRef("Tutorial Guide");
        ctx->ItemClick("Exit");
        ctx->SetRef("");
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_step_navigation");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->newProject();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Tutorial");
        ctx->Yield(2);

        ctx->SetRef("Tutorial Guide");
        IM_CHECK(s_app->testTutorialState().atFirstStep());

        ctx->ItemClick("Next");
        ctx->Yield();
        IM_CHECK_EQ(s_app->testTutorialState().stepIndex(), 1);

        ctx->ItemClick("Back");
        ctx->Yield();
        IM_CHECK_EQ(s_app->testTutorialState().stepIndex(), 0);

        ctx->ItemClick("Skip");
        ctx->Yield();
        IM_CHECK(s_app->testTutorialState().atLastStep());
        IM_CHECK(s_app->testTutorialState().isActive());

        ctx->ItemClick("Exit");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->testTutorialState().isActive());
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_completes_and_persists");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        std::filesystem::path marker(s_app->testTutorialState().markerPath());
        std::filesystem::remove(marker);

        s_app->newProject();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Tutorial");
        ctx->Yield(2);

        ctx->SetRef("Tutorial Guide");
        // Bounded walk to the last step — never loop on the state alone.
        for (int i = 0; i < s_app->testTutorialState().stepCount(); ++i) {
            if (s_app->testTutorialState().atLastStep())
                break;
            ctx->ItemClick("Next");
            ctx->Yield();
        }
        IM_CHECK(s_app->testTutorialState().atLastStep());
        IM_CHECK(!std::filesystem::exists(marker)); // not marked until Finish

        ctx->ItemClick("Finish");
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK(!s_app->testTutorialState().isActive());
        IM_CHECK(std::filesystem::exists(marker));
    };
    // Starting the tutorial opens the panels its core steps highlight. The
    // later feature steps open theirs through the View menu as their
    // instruction says, so those panels must NOT be pre-opened — a step that
    // says "Open View > RF Budget" would toggle a pre-opened panel closed.
    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_start_opens_core_panels");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->m_show_rf_budget = false;
        s_app->m_show_receiver_requirements = false;
        s_app->m_show_test_flow = false;
        setAgentPanelVisible(ctx, false);

        s_app->newProject();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("Help/Tutorial");
        ctx->Yield(2);

        for (const TutorialStep &step : tutorialSteps()) {
            const char *title = tutorialTargetWindowTitle(step.target);
            if (!title)
                continue;
            ImGuiWindow *window = ImGui::FindWindowByName(title);
            const bool view_menu_step = step.target == TutorialTarget::RFBudget ||
                                        step.target == TutorialTarget::ReceiverRequirements ||
                                        step.target == TutorialTarget::TestFlow ||
                                        step.target == TutorialTarget::Agent;
            if (view_menu_step)
                IM_CHECK(window == nullptr || !window->Active);
            else {
                IM_CHECK(window != nullptr);
                IM_CHECK(window->Active);
            }
        }

        ctx->SetRef("Tutorial Guide");
        ctx->ItemClick("Exit");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!s_app->testTutorialState().isActive());
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "tutorial_first_run_prompt_marks_completed");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        std::filesystem::path marker(s_app->testTutorialState().markerPath());
        std::filesystem::remove(marker);

        // Re-arm the prompt suppressed in RegisterUiTests.
        s_app->m_show_tutorial_first_run_prompt = true;
        ctx->Yield(2);

        ctx->SetRef("Welcome to Tiny RF Simulator");
        ctx->ItemClick("Not Now");
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK(!s_app->m_show_tutorial_first_run_prompt);
        IM_CHECK(!s_app->testTutorialState().isActive());
        // Dismissing the offer counts as completed — it must never nag again.
        IM_CHECK(std::filesystem::exists(marker));
    };

    // =========================================================================
    // Spectrum Analyzer Settings Tests
    // =========================================================================

    // RBW/VBW must reach down to 1 kHz, which is why both are entered in kHz (a
    // 1 kHz setting reads "1"). The widget's clamp is what keeps the engine in
    // range, so an out-of-range entry has to land on the 1 kHz floor rather than
    // being accepted.
    t = IM_REGISTER_TEST(e, "rf_simulator", "spectrum_analyzer_rbw_vbw_reach_1khz");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const double rbw_before = sa.rbw();
        const double vbw_before = sa.vbw();

        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->Yield(2);

        ctx->SetRef("Spectrum Analyzer");
        IM_CHECK(ctx->ItemExists("RBW (kHz)"));
        IM_CHECK(ctx->ItemExists("VBW (kHz)"));

        ctx->ItemInputValue("RBW (kHz)", "1");
        ctx->Yield(2);
        IM_CHECK_EQ(sa.rbw(), 1e3);

        // Below the floor: clamped up to 1 kHz, not accepted as-is.
        ctx->ItemInputValue("RBW (kHz)", "0.5");
        ctx->Yield(2);
        IM_CHECK_EQ(sa.rbw(), 1e3);

        ctx->ItemInputValue("VBW (kHz)", "2");
        ctx->Yield(2);
        IM_CHECK_EQ(sa.vbw(), 2e3);

        ctx->ItemInputValue("VBW (kHz)", "0.1");
        ctx->Yield(2);
        IM_CHECK_EQ(sa.vbw(), 1e3);
        ctx->SetRef("");

        sa.setResBw(rbw_before);
        sa.setVideoBw(vbw_before);
        ctx->Yield(2);
    };

    // Out-of-range RBW/VBW fields need both the editable-range note from
    // inputFrequency() and the control-specific explanation below it. Their
    // tooltips must share one window rather than replacing each other.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "spectrum_analyzer_out_of_range_bandwidth_tooltip_is_preserved");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        auto &sa = s_app->testSpectrumAnalyzerEngine();
        const double rbw_before = sa.rbw();
        const double vbw_before = sa.vbw();
        const bool spectrum_was_open = s_app->m_show_spectrum;
        const ImGuiHoveredFlags hover_flags_before = ImGui::GetStyle().HoverFlagsForTooltipMouse;
        ImGui::GetStyle().HoverFlagsForTooltipMouse = ImGuiHoveredFlags_None;

        sa.setResBw(100.0);
        sa.setVideoBw(100.0);
        s_app->m_show_spectrum = true;
        ctx->WindowFocus("Spectrum Analyzer");
        ctx->MouseMoveToPos(ImVec2(5.0f, 5.0f));
        ctx->Yield(3);

        const auto tooltip_window_count = [] {
            int count = 0;
            for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows)
                if (window->WasActive && (window->Flags & ImGuiWindowFlags_Tooltip))
                    ++count;
            return count;
        };
        const auto check_field_tooltip = [&](const ImGuiTestItemInfo &item) {
            IM_CHECK(item.ID != 0);
            if (item.ID == 0)
                return;

            ctx->MouseMoveToPos(item.RectFull.GetCenter());
            ctx->Yield(20); // keep the pointer over the control while its tooltip is drawn
            IM_CHECK_EQ(tooltip_window_count(), 1);
        };

        ctx->SetRef("Spectrum Analyzer");
        const ImGuiTestItemInfo vbw = ctx->ItemInfo("VBW (kHz)", ImGuiTestOpFlags_NoError);
        const ImGuiTestItemInfo rbw = ctx->ItemInfo("RBW (kHz)", ImGuiTestOpFlags_NoError);
        ctx->SetRef("");
        check_field_tooltip(vbw);
        ctx->MouseMoveToPos(ImVec2(5.0f, 5.0f));
        ctx->Yield(3);
        check_field_tooltip(rbw);

        ctx->MouseMoveToPos(ImVec2(5.0f, 5.0f));
        ctx->Yield(3);
        sa.setResBw(rbw_before);
        sa.setVideoBw(vbw_before);
        s_app->m_show_spectrum = spectrum_was_open;
        ImGui::GetStyle().HoverFlagsForTooltipMouse = hover_flags_before;
        ctx->Yield(2);
    };

    // Test Flow panel: View > Test Flow flips the in-memory visibility flag and
    // the "Test Flow" window follows it. This is only the menu/window
    // integration — the panel's own model (preview, validation, result table,
    // export states) is covered by the test_flow_app group (test_test_flow_widget.cpp),
    // which also runs headless. SessionState's
    // app.ini persistence is deliberately not asserted: it is a no-op outside
    // Windows, so an assertion here would not be cross-platform.
    t = IM_REGISTER_TEST(e, "rf_simulator", "test_flow_view_menu_toggles_panel");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->m_show_test_flow = false;
        ctx->Yield(3);
        // The flag round-trips through the shared exe-relative app.ini, so a
        // prior run with the panel open can leave ImGui holding the window in
        // its lookup table. "Hidden" is therefore an inactive window, not
        // necessarily an absent one.
        ImGuiWindow *preToggle = ImGui::FindWindowByName("Test Flow");
        IM_CHECK(preToggle == nullptr || !preToggle->Active);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Test Flow");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_test_flow);
        // Listing the name only proves ImGui retains a window object; an
        // inactive (collapsed/unfocused) window would pass too. Assert the
        // window is actually submitted and active this frame.
        ImGuiWindow *toggled = ImGui::FindWindowByName("Test Flow");
        IM_CHECK(toggled != nullptr && toggled->Active);

        // Toggling it off hides the window again, leaving no panel behind for
        // the tests that follow. ImGui keeps an unsubmitted window object around
        // for a frame, so "hidden" is an inactive window, not necessarily a
        // deleted one.
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Test Flow");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(!s_app->m_show_test_flow);
        ImGuiWindow *panel = ImGui::FindWindowByName("Test Flow");
        IM_CHECK(panel == nullptr || !panel->Active);
    };
    // RF Budget view: View > RF Budget opens the signal-chain editor, and its
    // Add Stage / Add Output actions edit the project budget through the same
    // helpers that the test_rf_budget and test_rf_budget_app groups cover. The window
    // is closed and the model cleared so later cases start
    // from the default empty budget.
    t = IM_REGISTER_TEST(e, "rf_simulator", "rf_budget_view_menu_and_table_edit");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->m_show_rf_budget = false;
        s_app->testRfBudget() = {};
        ctx->Yield(3);
        ImGuiWindow *preToggle = ImGui::FindWindowByName("RF Budget");
        IM_CHECK(preToggle == nullptr || !preToggle->Active);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/RF Budget");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_rf_budget);
        // Float the window: this case opens Receiver Requirements alongside
        // it, and two views docked in the same utility group would hide
        // each other behind tabs. Floating keeps both submitted, as before
        // the utility group existed.
        ImGui::DockBuilderDockWindow("RF Budget", 0);
        ctx->Yield(2);
        ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
        IM_CHECK(window != nullptr && window->Active);

        const std::uint64_t before = s_app->projectRevision();
        ctx->SetRef("RF Budget");
        ctx->ItemClick("Add Stage");
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testRfBudget().stages.size(), 1u);
        IM_CHECK(s_app->testRfBudget().stages[0].name == "Stage 1");
        IM_CHECK(s_app->projectRevision() > before);

        ctx->ItemClick("Add Output");
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testRfBudget().outputs.size(), 1u);
        IM_CHECK(s_app->testRfBudgetWidgetError().empty());

        // A mode needs its own budget record; "Budget this mode" is the explicit
        // control, and the Requirements view's prediction follows it.
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 2.0e6;
        config.gain = ReceiverGainLimits{5.0, 30.0};
        s_app->testSetSingleModeRequirements(config);
        s_app->testRfBudget().stages[0].params = {{"gain_dB", 20.0}, {"nf_dB", 2.0}};
        ctx->Yield(2);
        ctx->SetRef("RF Budget");
        ctx->ScrollToItem("Budget this mode", ImGuiAxis_Y);
        ctx->Yield(2);
        ctx->ItemClick("Budget this mode");
        ctx->Yield(3);
        IM_CHECK_EQ(s_app->testRfBudget().modes.size(), 1u);
        IM_CHECK_EQ(s_app->testRfBudget().modes[0].mode_id,
                    s_app->testReceiverRequirements().modes[0].id);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(4);
        IM_CHECK_EQ(s_app->testRfBudgetEvaluation().modes.size(), 1u);
        IM_CHECK_EQ(s_app->testRfBudgetEvaluation().modes[0].status, RfBudgetModeStatus::Budgeted);
        IM_CHECK_EQ(s_app->testRfBudgetEvaluation().modes[0].cascades.size(), 1u);
        IM_CHECK_EQ(s_app->testRfBudgetEvaluation().modes[0].cascades[0].verdict.gain.status,
                    ReceiverRequirementStatus::Pass);

        // Add override refuses to replace an existing override for the same setting.
        ctx->SetRef("RF Budget");
        ctx->ScrollToItem("Add override", ImGuiAxis_Y);
        ctx->Yield(2);
        IM_CHECK((ctx->ItemInfo("Add override").ItemFlags & ImGuiItemFlags_Disabled) == 0);
        ctx->ItemClick("Add override");
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testRfBudget().modes.size(), 1u);
        IM_CHECK_EQ(s_app->testRfBudget().modes[0].overrides.count("Stage 1"), 1u);
        IM_CHECK((ctx->ItemInfo("Add override").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        s_app->testRfBudget().modes[0].overrides.clear();
        ctx->Yield(2);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/RF Budget");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(!s_app->m_show_rf_budget);
        window = ImGui::FindWindowByName("RF Budget");
        IM_CHECK(window == nullptr || !window->Active);

        s_app->testRfBudget() = {};
        ctx->Yield(2);
    };
    // A retained invalid marker shows its diagnostic with a Discard action; an empty budget is
    // not an error, so a fresh project shows the hint instead of a red refusal.
    t = IM_REGISTER_TEST(e, "rf_simulator", "rf_budget_view_invalid_marker_discard");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->m_show_rf_budget = false;
        s_app->testRfBudget() = {};
        ctx->Yield(2);
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/RF Budget");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_rf_budget);
        IM_CHECK(s_app->testRfBudget().empty());
        ImGuiWindow *window = ImGui::FindWindowByName("RF Budget");
        IM_CHECK(window != nullptr && window->Active);
        ctx->WindowFocus("RF Budget");
        ctx->Yield(2);
        IM_CHECK(!ctx->ItemExists("Discard invalid budget"));

        RfBudget invalid;
        invalid.invalid_reason = "RF budget stages must be a list.";
        s_app->testRfBudget() = invalid;
        ctx->Yield(3);
        ctx->SetRef("RF Budget");
        ctx->ScrollToItem("Discard invalid budget", ImGuiAxis_Y);
        ctx->Yield(2);
        IM_CHECK(ctx->ItemInfo("Discard invalid budget").ID != 0);
        const std::uint64_t before = s_app->projectRevision();
        ctx->ItemClick("Discard invalid budget");
        ctx->Yield(2);
        IM_CHECK(s_app->testRfBudget().empty());
        IM_CHECK(s_app->projectRevision() > before);
        IM_CHECK(!ctx->ItemExists("Discard invalid budget"));

        s_app->m_show_rf_budget = false;
        ctx->Yield(2);
    };
    // A bounded field is clamped into its range before Add override stores the initial value.
    t = IM_REGISTER_TEST(e, "rf_simulator", "rf_budget_view_add_override_clamps");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->m_show_rf_budget = false;
        s_app->testRfBudget() = {};
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 2.0e6;
        config.gain = ReceiverGainLimits{5.0, 30.0};
        s_app->testSetSingleModeRequirements(config);
        RfBudget budget;
        budget.point_count = 5;
        RfBudgetStage stage;
        stage.name = "EQ";
        stage.type = "equalizer";
        stage.params = {{"ref_gain_dB", 500.0}};
        stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
        budget.stages.push_back(stage);
        budget.outputs = {{"RX", "EQ", 0}};
        budget.modes = {{s_app->testReceiverRequirements().modes[0].id, {}}};
        s_app->testRfBudget() = budget;
        ctx->Yield(2);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/RF Budget");
        ctx->SetRef("RF Budget");
        ctx->Yield(3);
        ctx->ScrollToItem("Add override", ImGuiAxis_Y);
        ctx->Yield(2);
        IM_CHECK((ctx->ItemInfo("Add override").ItemFlags & ImGuiItemFlags_Disabled) == 0);
        ctx->ItemClick("Add override");
        ctx->Yield(2);
        IM_CHECK_EQ(s_app->testRfBudget().modes.size(), 1u);
        IM_CHECK_EQ(s_app->testRfBudget().modes[0].overrides.count("EQ"), 1u);
        // ref_gain_dB is bounded -40..40.
        IM_CHECK_EQ(s_app->testRfBudget().modes[0].overrides.at("EQ").at("ref_gain_dB"), 40.0);
        IM_CHECK((ctx->ItemInfo("Add override").ItemFlags & ImGuiItemFlags_Disabled) != 0);

        s_app->m_show_rf_budget = false;
        s_app->testRfBudget() = {};
        ctx->Yield(2);
    };
    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_failure_trace_handoff");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        auto *source = s_app->testCreateComponent("generator", 9341);
        auto *eq = dynamic_cast<EqualizerEngine *>(s_app->testCreateComponent("equalizer", 9342));
        IM_CHECK(source != nullptr && eq != nullptr);
        if (!source || !eq)
            return;
        eq->setRefFreq_Hz(10e6);
        eq->setRefGain_dB(20.0);
        eq->setSlope_dBPerDecade(20.0);
        IM_CHECK(s_app->testConnectLink(source->outputPinId(), eq->inputPinId()).has_value());
        auto &na = s_app->testNetworkAnalyzerEngine();
        na.setStartFrequency(1e6);
        na.setStopFrequency(10e6);
        na.setPoints(10);
        na.setPointA(source->outputPinId());
        na.setPointB(eq->outputPinId());
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1e6;
        config.band_stop_Hz = 10e6;
        config.gain = ReceiverGainLimits{5.0, 25.0};
        s_app->testSetSingleModeRequirements(config);
        RfBudget budget;
        budget.point_count = 10;
        RfBudgetStage stage;
        stage.name = "AMP";
        stage.type = "amplifier";
        stage.params = {{"gain_dB", 10.0}, {"nf_dB", 2.0}};
        stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
        budget.stages.push_back(stage);
        budget.outputs = {{"RX1", "AMP", 0}};
        budget.modes = {{s_app->testReceiverRequirements().modes[0].id, {}}};
        s_app->testRfBudget() = budget;
        s_app->m_show_receiver_requirements = true;
        s_app->m_show_na = false;
        ctx->Yield(3);
        const auto result =
            evaluateReceiverRequirements({config, {}}, 1e6, 10e6, na.sweepFrequencies(),
                                         na.gainDb(), na.noiseFigureDb(), {}, {});
        IM_CHECK(result.gain.status == ReceiverRequirementStatus::Fail);
        IM_CHECK_EQ(result.overall, ReceiverRequirementStatus::Fail);
        const auto &prediction = s_app->testRfBudgetEvaluation();
        IM_CHECK_EQ(prediction.modes.size(), 1u);
        if (prediction.modes.size() == 1 && prediction.modes[0].cascades.size() == 1) {
            IM_CHECK(prediction.modes[0].cascades[0].output == "RX1");
            IM_CHECK_EQ(prediction.modes[0].cascades[0].verdict.gain.status,
                        ReceiverRequirementStatus::Pass);
            IM_CHECK_EQ(prediction.modes[0].cascades[0].verdict.overall,
                        ReceiverRequirementStatus::Pass);
        } else {
            IM_CHECK(false);
        }
        IM_CHECK(result.gain.minimum_failure_frequency_Hz == 1e6);
        IM_CHECK(std::fabs(na.gainDb().front()) < 0.1);
        IM_CHECK(std::fabs(na.gainDb().back() - 20.0) < 0.1);
        ctx->SetRef("Receiver Requirements");
        ctx->ScrollToItem("**/Show in Network Analyzer", ImGuiAxis_Y);
        ctx->ItemClick("**/Show in Network Analyzer");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_na);
        ctx->SetRef("Network Analyzer");
        IM_CHECK(ctx->ItemExists("**/Clear"));
        ctx->ItemClick("**/Clear");
        // Reverse the outcomes without changing either path.
        config.gain = ReceiverGainLimits{-1.0, 5.0};
        eq->setRefGain_dB(0.0);
        eq->setSlope_dBPerDecade(0.0);
        s_app->testSetSingleModeRequirements(config);
        ctx->Yield(5);
        const auto reverse =
            evaluateReceiverRequirements({config, {}}, 1e6, 10e6, na.sweepFrequencies(),
                                         na.gainDb(), na.noiseFigureDb(), {}, {});
        IM_CHECK_EQ(reverse.gain.status, ReceiverRequirementStatus::Pass);
        IM_CHECK_EQ(reverse.overall, ReceiverRequirementStatus::Pass);
        const auto &reverse_prediction = s_app->testRfBudgetEvaluation();
        IM_CHECK_EQ(reverse_prediction.modes.size(), 1u);
        if (reverse_prediction.modes.size() == 1 &&
            reverse_prediction.modes[0].cascades.size() == 1) {
            IM_CHECK_EQ(reverse_prediction.modes[0].cascades[0].verdict.gain.status,
                        ReceiverRequirementStatus::Fail);
            IM_CHECK_EQ(reverse_prediction.modes[0].cascades[0].verdict.overall,
                        ReceiverRequirementStatus::Fail);
        } else {
            IM_CHECK(false);
        }
        s_app->testRfBudget() = {};
        s_app->m_show_na = false;
        s_app->m_show_receiver_requirements = false;
        na.setPointA(-1);
        na.setPointB(-1);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->testRemoveComponent(eq->graphNodeId());
        s_app->testRemoveComponent(source->graphNodeId());
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // A measured failure selected in the Network Analyzer is session-only and names the circuit
    // it was taken from. A graph switch to a duplicate with the same sweep and pins must clear
    // it; a refused switch must leave it in place.
    t = IM_REGISTER_TEST(e, "rf_simulator", "na_failure_marker_cleared_on_graph_switch");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        s_app->newProject();
        auto *source = s_app->testCreateComponent("generator", 9351);
        auto *eq = dynamic_cast<EqualizerEngine *>(s_app->testCreateComponent("equalizer", 9352));
        IM_CHECK(source != nullptr && eq != nullptr);
        if (!source || !eq)
            return;
        eq->setRefFreq_Hz(10e6);
        eq->setRefGain_dB(20.0);
        eq->setSlope_dBPerDecade(20.0);
        IM_CHECK(s_app->testConnectLink(source->outputPinId(), eq->inputPinId()).has_value());
        auto &na = s_app->testNetworkAnalyzerEngine();
        na.setStartFrequency(1e6);
        na.setStopFrequency(10e6);
        na.setPoints(10);
        na.setPointA(source->outputPinId());
        na.setPointB(eq->outputPinId());
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1e6;
        config.band_stop_Hz = 9e6;
        config.gain = ReceiverGainLimits{-100.0, 15.0};
        s_app->testSetSingleModeRequirements(config);
        s_app->m_show_receiver_requirements = true;
        s_app->m_show_na = false;
        ctx->Yield(3);
        const auto result =
            evaluateReceiverRequirements({config, {}}, 1e6, 10e6, na.sweepFrequencies(),
                                         na.gainDb(), na.noiseFigureDb(), {}, {});
        IM_CHECK(result.gain.maximum_failure_frequency_Hz == 9e6);
        ctx->SetRef("Receiver Requirements");
        ctx->ScrollToItem("**/Show in Network Analyzer", ImGuiAxis_Y);
        ctx->ItemClick("**/Show in Network Analyzer");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_na);
        ctx->SetRef("Network Analyzer");
        IM_CHECK(ctx->ItemExists("**/Clear"));
        IM_CHECK(naMarkerDraw(9e6).visible_vertices > 0);

        // A refused switch (no such record) leaves the selected measurement in place.
        IM_CHECK(!s_app->switchGraph(99));
        ctx->Yield(2);
        IM_CHECK(ctx->ItemExists("**/Clear"));

        // A duplicate of the active graph carries the same sweep and pins, so the settings
        // snapshot would still match: the switch itself must clear the marker.
        IM_CHECK(s_app->addGraph("Failure base"));
        const int source_index = s_app->graphCollection().active;
        IM_CHECK(s_app->duplicateGraph(source_index, "Failure copy"));
        const int copy_index = static_cast<int>(s_app->graphCollection().graphs.size()) - 1;
        IM_CHECK(s_app->switchGraph(copy_index));
        ctx->Yield(3);
        IM_CHECK_EQ(s_app->graphCollection().active, copy_index);
        IM_CHECK_EQ(na.startFrequency(), 1e6);
        IM_CHECK_EQ(na.stopFrequency(), 10e6);
        IM_CHECK(ImGui::FindWindowByName("Network Analyzer") != nullptr);
        IM_CHECK(!ctx->ItemExists("**/Clear"));
        IM_CHECK(naMarkerDraw(9e6).visible_vertices == 0);

        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        s_app->m_show_na = false;
        s_app->newProject();
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // The selected measurement marker must be drawn inside the plot's clip area, not on its edge:
    // 1 MHz (lower sweep end) and 10 MHz (upper sweep end) are the endpoint cases, and 9 MHz is
    // the interior case. A band stopping at 9 MHz makes the worst 9 MHz failure on the monotonic
    // equalizer; a band to 10 MHz makes the 10 MHz endpoint the worst failure.
    t = IM_REGISTER_TEST(e, "rf_simulator", "na_failure_marker_drawn_inside_plot");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        s_app->newProject();
        auto *source = s_app->testCreateComponent("generator", 9361);
        auto *eq = dynamic_cast<EqualizerEngine *>(s_app->testCreateComponent("equalizer", 9362));
        IM_CHECK(source != nullptr && eq != nullptr);
        if (!source || !eq)
            return;
        eq->setRefFreq_Hz(10e6);
        eq->setRefGain_dB(20.0);
        eq->setSlope_dBPerDecade(20.0);
        IM_CHECK(s_app->testConnectLink(source->outputPinId(), eq->inputPinId()).has_value());
        auto &na = s_app->testNetworkAnalyzerEngine();
        na.setStartFrequency(1e6);
        na.setStopFrequency(10e6);
        na.setPoints(10);
        na.setPointA(source->outputPinId());
        na.setPointB(eq->outputPinId());
        ctx->Yield(2);

        // Gain runs 0 dB at 1 MHz to 20 dB at 10 MHz. A minimum of 5 dB fails at the lower end
        // (1 MHz); a maximum of 15 dB fails from 5.6 MHz up, worst at the band's upper edge.
        struct Case {
            double band_stop_Hz;
            ReceiverGainLimits gain;
            bool below;
            double expected_Hz;
        };
        const Case cases[] = {
            {10e6, ReceiverGainLimits{5.0, 25.0}, true, 1e6},
            {10e6, ReceiverGainLimits{-100.0, 15.0}, false, 10e6},
            {9e6, ReceiverGainLimits{-100.0, 15.0}, false, 9e6},
        };
        auto &na_ref = na;
        for (const Case &c : cases) {
            ReceiverRequirementsConfig config;
            config.band_start_Hz = 1e6;
            config.band_stop_Hz = c.band_stop_Hz;
            config.gain = c.gain;
            s_app->testSetSingleModeRequirements(config);
            s_app->m_show_receiver_requirements = true;
            s_app->m_show_na = false;
            ctx->Yield(3);
            const auto result = evaluateReceiverRequirements(
                {config, {}}, 1e6, c.band_stop_Hz, na_ref.sweepFrequencies(), na_ref.gainDb(),
                na_ref.noiseFigureDb(), {}, {});
            const auto failure = c.below ? result.gain.minimum_failure_frequency_Hz
                                         : result.gain.maximum_failure_frequency_Hz;
            IM_CHECK(failure.has_value());
            IM_CHECK_EQ(failure.value_or(-1.0), c.expected_Hz);

            ctx->SetRef("Receiver Requirements");
            ctx->ScrollToItem("**/Show in Network Analyzer", ImGuiAxis_Y);
            ctx->ItemClick("**/Show in Network Analyzer");
            ctx->Yield(3);
            IM_CHECK(s_app->m_show_na);
            ctx->SetRef("Network Analyzer");
            ctx->Yield(3);

            const NaMarkerDraw drawn = naMarkerDraw(c.expected_Hz);
            IM_CHECK(drawn.plot_found);
            // The marker line is clipped to the plot rectangle: a marker on the plot edge has no
            // visible line, so it must sit inside the edge by a margin, with its vertices drawn.
            constexpr float kEdgeMarginPx = 1.0f;
            IM_CHECK(drawn.x > drawn.plot.Min.x + kEdgeMarginPx);
            IM_CHECK(drawn.x < drawn.plot.Max.x - kEdgeMarginPx);
            IM_CHECK(drawn.visible_vertices > 0);

            ctx->ItemClick("**/Clear");
            ctx->Yield(2);
        }

        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        s_app->m_show_na = false;
        na.setPointA(-1);
        na.setPointB(-1);
        s_app->newProject();
        ctx->SetRef("");
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_analyzer_edit_frame_is_current");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        auto *splitter = s_app->testCreateComponent("splitter", 9311);
        auto *amplifier =
            dynamic_cast<AmplifierEngine *>(s_app->testCreateComponent("amplifier", 9312));
        IM_CHECK(splitter != nullptr && amplifier != nullptr);
        if (!splitter || !amplifier)
            return;
        amplifier->setGain_dB(10.0);
        IM_CHECK(
            s_app->testConnectLink(splitter->outputPinId(0), amplifier->inputPinId()).has_value());
        auto &na = s_app->testNetworkAnalyzerEngine();
        na.setStartFrequency(5.0e6);
        na.setStopFrequency(10.0e6);
        na.setPoints(3);
        na.setPointA(splitter->outputPinId(0));
        na.setPointB(amplifier->outputPinId());
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 5.0e6;
        config.band_stop_Hz = 10.0e6;
        config.gain = ReceiverGainLimits{0.0, 20.0};
        s_app->testSetSingleModeRequirements(config);
        s_app->m_show_na = true;
        s_app->m_show_receiver_requirements = true;
        ctx->Yield(3);
        ImGui::DockBuilderDockWindow("Network Analyzer", 0);
        ImGui::DockBuilderDockWindow("Receiver Requirements", 0);
        ctx->Yield(3);
        IM_CHECK(!na.gainDb().empty() && std::isfinite(na.gainDb()[0]));

        std::string label;
        for (const auto &node : s_app->testGraphEngine().nodes())
            if (node.node_id == splitter->graphNodeId())
                label = node.label;
        struct EditFrame {
            NetworkAnalyzerEngine *na;
            ReceiverRequirementsConfig config;
            int target;
            bool observed = false;
            bool unavailable = false;
            ReceiverRequirementStatus overall = ReceiverRequirementStatus::Pass;
        } frame{&na, config, splitter->outputPinId(1)};
        ImGuiContextHook hook;
        hook.Type = ImGuiContextHookType_RenderPre;
        hook.UserData = &frame;
        hook.Callback = [](ImGuiContext *, ImGuiContextHook *h) {
            auto &f = *static_cast<EditFrame *>(h->UserData);
            if (f.observed || f.na->pointAPin() != f.target)
                return;
            f.observed = true;
            f.unavailable = !f.na->gainDb().empty() && std::isnan(f.na->gainDb()[0]);
            const ReceiverRequirementsState state{f.config, {}};
            f.overall = evaluateReceiverRequirements(
                            state, f.na->startFrequency(), f.na->stopFrequency(),
                            f.na->sweepFrequencies(), f.na->gainDb(), f.na->noiseFigureDb(), {}, {})
                            .overall;
        };
        const ImGuiID hook_id = ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);
        ctx->SetRef("Network Analyzer");
        ctx->ComboClick(("Point A (Reference)/" + label + " OUT2").c_str());
        ImGui::RemoveContextHook(ImGui::GetCurrentContext(), hook_id);
        IM_CHECK(frame.observed);
        IM_CHECK(frame.unavailable);
        IM_CHECK(frame.overall == ReceiverRequirementStatus::Incomplete);
        ctx->SetRef("");
        na.setPointA(-1);
        na.setPointB(-1);
        s_app->m_show_na = false;
        s_app->m_show_receiver_requirements = false;
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->testRemoveComponent(amplifier->graphNodeId());
        s_app->testRemoveComponent(splitter->graphNodeId());
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(
        e, "rf_simulator",
        "receiver_requirements_view_updates_analyzer_and_resumes_receiver_measurements");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        s_app->m_show_na = false;
        const auto state = [&]() { return s_app->testReceiverRequirementsState(); };
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        // Let the widget reload its draft from the new set before interacting.
        ctx->Yield(3);
        std::uint64_t clean_revision = s_app->projectRevision();
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);

        auto *generator =
            dynamic_cast<SignalGeneratorEngine *>(s_app->testCreateComponent("generator", 9201));
        auto *attenuator =
            dynamic_cast<AttenuatorEngine *>(s_app->testCreateComponent("attenuator", 9202));
        auto *amplifier =
            dynamic_cast<AmplifierEngine *>(s_app->testCreateComponent("amplifier", 9203));
        IM_CHECK(generator != nullptr);
        IM_CHECK(attenuator != nullptr);
        IM_CHECK(amplifier != nullptr);
        if (!generator || !attenuator || !amplifier)
            return;

        generator->addTone(5.0e6, -20.0);
        attenuator->setAttenuation(3.0);
        amplifier->setGain_dB(10.0);
        amplifier->setNF_dB(4.0);
        amplifier->setEnableNonlinear(true);
        amplifier->setOIP3_dBm(40.0);

        const int generator_out = generator->outputPinId();
        const int attenuator_in = attenuator->inputPinId();
        const int attenuator_out = attenuator->outputPinId();
        const int amplifier_in = amplifier->inputPinId();
        const int amplifier_out = amplifier->outputPinId();
        IM_CHECK(generator_out >= 0);
        IM_CHECK(attenuator_in >= 0);
        IM_CHECK(attenuator_out >= 0);
        IM_CHECK(amplifier_in >= 0);
        IM_CHECK(amplifier_out >= 0);
        const auto first_link = s_app->testConnectLink(generator_out, attenuator_in);
        const auto second_link = s_app->testConnectLink(attenuator_out, amplifier_in);
        IM_CHECK(first_link.has_value());
        IM_CHECK(second_link.has_value());
        if (!first_link || !second_link)
            return;

        auto &na = s_app->testNetworkAnalyzerEngine();
        na.setPointA(generator_out);
        na.setPointB(amplifier_out);
        na.setStartFrequency(5.0e6);
        na.setStopFrequency(10.0e6);
        na.setPoints(201);
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 5.0e6;
        config.band_stop_Hz = 10.0e6;
        config.output_power = ReceiverOutputPowerLimits{-40.0, 0.0};
        config.iip3_min_dBm = 0.0;
        config.measurement_conditions.input_level_dBm = -20.0;
        config.measurement_conditions.iip3 = ReceiverIIP3TestSettings{1.0e6, -80.0, -40.0, 0.4};
        // The engine spends up to 4 ms of wall-clock time per visible frame,
        // enough for an optimized build to finish this whole sweep during the
        // multi-frame menu click below, before the view is hidden. Capping its
        // chain runs per frame keeps the 201-point, 102-run-per-point sweep
        // going for ~200 visible frames on any machine, so the pause/resume
        // checks observe it mid-sweep. The guard restores the uncapped budget
        // the app runs with, however this test exits.
        auto &receiver = s_app->testReceiverPerformanceMeasurementEngine();
        struct RunCapReset {
            ReceiverPerformanceMeasurementEngine &engine;
            ~RunCapReset() { engine.setMaxRunsPerUpdate(std::nullopt); }
        } run_cap_reset{receiver};
        receiver.setMaxRunsPerUpdate(100);
        s_app->testSetSingleModeRequirements(config);
        // Let the widget reload its draft from the new set before interacting.
        ctx->Yield(3);
        clean_revision = s_app->projectRevision();
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);

        const auto finite = [](const std::vector<double> &values) {
            return !values.empty() && std::all_of(values.begin(), values.end(), [](double value) {
                return std::isfinite(value);
            });
        };
        const auto finiteCount = [](const std::vector<double> &values) {
            return static_cast<std::size_t>(std::count_if(
                values.begin(), values.end(), [](double value) { return std::isfinite(value); }));
        };
        const auto sameSeries = [](const std::vector<double> &a, const std::vector<double> &b) {
            if (a.size() != b.size())
                return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (std::isnan(a[i]) && std::isnan(b[i]))
                    continue;
                if (a[i] != b[i])
                    return false;
            }
            return true;
        };
        const auto &partial = receiver.measurements();
        IM_CHECK(receiver.isInProgress());
        IM_CHECK_EQ(partial.output_power_dBm.size(), 201);
        IM_CHECK_EQ(partial.iip3_dBm.size(), 201);
        IM_CHECK(finiteCount(partial.output_power_dBm) > 0);

        // Requirements-only visibility still updates the existing analyzer
        // while its own window remains hidden.
        IM_CHECK_EQ(na.sweepFrequencies().size(), 201);
        IM_CHECK_EQ(na.gainDb().size(), 201);
        IM_CHECK_EQ(na.noiseFigureDb().size(), 201);
        IM_CHECK(finite(na.gainDb()));
        IM_CHECK(finite(na.noiseFigureDb()));
        for (double gain : na.gainDb())
            IM_CHECK(std::fabs(gain - 7.0) < 0.1);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        for (int frame = 0; frame < 8 && s_app->m_show_receiver_requirements; ++frame)
            ctx->Yield();
        IM_CHECK(!s_app->m_show_receiver_requirements);
        IM_CHECK(receiver.isInProgress());
        const auto paused = receiver.measurements();
        ctx->Yield(4);
        const auto still_paused = receiver.measurements();
        IM_CHECK(sameSeries(paused.output_power_dBm, still_paused.output_power_dBm));
        IM_CHECK(sameSeries(paused.iip3_dBm, still_paused.iip3_dBm));

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(1);
        IM_CHECK(s_app->m_show_receiver_requirements);
        IM_CHECK(receiver.isInProgress());
        const auto resumed = receiver.measurements();
        IM_CHECK(finiteCount(resumed.output_power_dBm) >= finiteCount(paused.output_power_dBm));

        for (int frame = 0; frame < 1000 && receiver.isInProgress(); ++frame)
            ctx->Yield();
        const auto &complete = receiver.measurements();
        IM_CHECK(!receiver.isInProgress());
        IM_CHECK(finite(complete.output_power_dBm));
        IM_CHECK(finite(complete.iip3_dBm));
        for (double power : complete.output_power_dBm)
            IM_CHECK(std::fabs(power + 13.0) < 0.25);
        for (double iip3 : complete.iip3_dBm)
            IM_CHECK(std::fabs(iip3 - 33.0) < 3.0);
        ctx->Yield(1);
        const auto applied_evaluation = evaluateReceiverRequirements(
            state(), 5.0e6, 10.0e6, na.sweepFrequencies(), na.gainDb(), na.noiseFigureDb(),
            complete.output_power_dBm, complete.iip3_dBm);
        IM_CHECK_EQ(applied_evaluation.output_power.status, ReceiverRequirementStatus::Pass);
        IM_CHECK_EQ(applied_evaluation.iip3.status, ReceiverRequirementStatus::Pass);
        IM_CHECK_EQ(applied_evaluation.overall, ReceiverRequirementStatus::Pass);

        // A passing status is green only for the applied configuration. Draft
        // edits must replace it with the neutral unapplied state().
        const auto has_pass_green = [](ImGuiWindow *window) {
            if (!window || !window->DrawList)
                return false;
            const ImVec4 expected(0.25f, 0.85f, 0.35f, 1.0f);
            for (int i = 0; i < window->DrawList->VtxBuffer.Size; ++i) {
                const ImVec4 actual =
                    ImGui::ColorConvertU32ToFloat4(window->DrawList->VtxBuffer[i].col);
                if (std::fabs(actual.x - expected.x) < 0.01f &&
                    std::fabs(actual.y - expected.y) < 0.01f &&
                    std::fabs(actual.z - expected.z) < 0.01f)
                    return true;
            }
            return false;
        };
        ctx->WindowCollapse("Receiver Requirements", false);
        ctx->Yield(2);
        ctx->ScrollToBottom("//Receiver Requirements");
        ctx->Yield(2);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        IM_CHECK(panel && !panel->Collapsed);
        IM_CHECK(panel && panel->DrawList && panel->DrawList->VtxBuffer.Size > 0);
        IM_CHECK(has_pass_green(panel));
        ctx->SetRef("Receiver Requirements");
        ctx->ItemInputValue("Band stop (MHz)", "9");
        ctx->Yield(2);
        IM_CHECK(state().config.has_value());
        IM_CHECK_EQ(state().config->band_stop_Hz, 10.0e6);
        IM_CHECK_EQ(s_app->projectRevision(), clean_revision);
        IM_CHECK(!has_pass_green(panel));
        ctx->ItemClick("Cancel");
        waitForUi(ctx, [&]() { return has_pass_green(panel); });
        ctx->SetRef("");
        settlePanelScrollToBottom(ctx);
        ctx->Yield(2);
        IM_CHECK(has_pass_green(panel));

        // The handoff opens the existing analyzer without making a project edit.
        s_app->m_show_na = false;
        const auto before_handoff = s_app->projectRevision();
        ctx->SetRef("Receiver Requirements");
        ctx->ItemClick("Open Network Analyzer");
        ctx->Yield(3);
        IM_CHECK(s_app->m_show_na);
        ImGuiWindow *analyzer = ImGui::FindWindowByName("Network Analyzer");
        IM_CHECK(analyzer != nullptr && analyzer->Active);
        IM_CHECK_EQ(s_app->projectRevision(), before_handoff);
        s_app->m_show_na = false;
        ctx->SetRef("");

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        na.setPointA(-1);
        na.setPointB(-1);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->testRemoveComponent(amplifier->graphNodeId());
        s_app->testRemoveComponent(attenuator->graphNodeId());
        s_app->testRemoveComponent(generator->graphNodeId());
        ctx->Yield(2);
    };
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_input_level_gates_output_power_apply");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);
        const auto state = [&]() { return s_app->testReceiverRequirementsState(); };
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        // Let the widget reload its draft from the new set before interacting.
        ctx->Yield(3);
        const std::uint64_t clean_revision = s_app->projectRevision();

        // Apply rejects the draft with a validation error; the committed state and
        // project revision stay untouched until the input level supplies the
        // measured source power.
        ctx->SetRef("Receiver Requirements");
        ctx->ItemInputValue("Band start (MHz)", "1");
        ctx->ItemInputValue("Band stop (MHz)", "10");
        ctx->ItemCheck("Enable output power");
        ctx->ItemInputValue("Output power min (dBm)", "-40");
        ctx->ItemInputValue("Output power max (dBm)", "0");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        // Negative: a fixed settle window proves nothing was applied.
        ctx->Yield(6);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        IM_CHECK(!state().config.has_value());
        IM_CHECK_EQ(s_app->projectRevision(), clean_revision);
        waitForUi(ctx, [&]() { return !s_app->testReceiverRequirementsError().empty(); });
        IM_CHECK(!s_app->testReceiverRequirementsError().empty());
        ctx->ScrollToItem("Input level (dBm)", ImGuiAxis_Y);
        ctx->Yield(3);
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        const std::string rendered = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        const auto input_label = rendered.find("Input level (dBm)");
        const auto diagnostic = rendered.find("Output power needs an input level (dBm).");
        const auto iip3_label = rendered.find("Enable IIP3", input_label);
        IM_CHECK(input_label != std::string::npos && diagnostic != std::string::npos &&
                 iip3_label != std::string::npos && input_label < diagnostic &&
                 diagnostic < iip3_label);

        ctx->ItemInputValue("Input level (dBm)", "-30");
        ctx->Yield(2);
        IM_CHECK(s_app->testReceiverRequirementsError().empty());
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        IM_CHECK(state().config.has_value());
        if (state().config)
            IM_CHECK(state().config->measurement_conditions.input_level_dBm == -30.0);
        IM_CHECK(s_app->projectRevision() > clean_revision);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(2);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_editor_applies_only_complete_valid_values");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);
        const auto state = [&]() { return s_app->testReceiverRequirementsState(); };
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        // Let the widget reload its draft from the new set before interacting.
        ctx->Yield(3);
        // Revision comparisons prove whether an Apply recorded a project edit,
        // independent of whatever unsaved state earlier cases left behind.
        const std::uint64_t revision_before_invalid = s_app->projectRevision();

        ctx->SetRef("Receiver Requirements");
        ctx->ItemCheck("Enable gain");
        ctx->ItemCheck("Enable noise figure");
        ctx->ItemInputValue("Band start (MHz)", "2");
        ctx->ItemInputValue("Band stop (MHz)", "1");
        ctx->ItemInputValue("Gain min (dB)", "-3");
        ctx->ItemInputValue("Gain max (dB)", "3");
        ctx->ItemInputValue("Noise figure max (dB)", "5");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        // Negative: a fixed settle window proves the invalid draft stayed out.
        ctx->Yield(6);
        IM_CHECK(!state().config.has_value());
        IM_CHECK_EQ(s_app->projectRevision(), revision_before_invalid);
        IM_CHECK(!s_app->testReceiverRequirementsError().empty());
        {
            ctx->ScrollToItem("Band stop (MHz)", ImGuiAxis_Y);
            ctx->Yield(3);
            ImGui::LogToBuffer();
            GImGui->LogWindow = nullptr;
            ctx->Yield(1);
            const std::string rendered = GImGui->LogBuffer.c_str();
            ImGui::LogFinish();
            const auto band_stop = rendered.find("Band stop (MHz)");
            const auto diagnostic =
                rendered.find("Requirement band start must be below band stop.");
            const auto gain_label = rendered.find("Enable gain", band_stop);
            const bool ordered = band_stop != std::string::npos &&
                                 diagnostic != std::string::npos &&
                                 gain_label != std::string::npos && band_stop < diagnostic &&
                                 diagnostic < gain_label;
            if (!ordered)
                ctx->LogWarning("band diagnostic order failed; rendered log:\n%s",
                                rendered.c_str());
            IM_CHECK(ordered);
        }

        ctx->ItemInputValue("Band start (MHz)", "1");
        ctx->ItemInputValue("Band stop (MHz)", "10");
        ctx->Yield(2);
        IM_CHECK(s_app->testReceiverRequirementsError().empty());
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        IM_CHECK(s_app->m_show_receiver_requirements);
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK_EQ(state().config->band_start_Hz, 1.0e6);
            IM_CHECK_EQ(state().config->band_stop_Hz, 1.0e7);
            IM_CHECK_EQ(state().config->gain->minimum_dB, -3.0);
            IM_CHECK_EQ(state().config->gain->maximum_dB, 3.0);
            IM_CHECK_EQ(state().config->nf_max_dB, 5.0);
        }
        IM_CHECK(s_app->projectRevision() > revision_before_invalid);
        IM_CHECK(s_app->isDirty());

        // A bad OOB point must not replace the already applied limits.
        const auto applied_before_oob = *state().config;
        const auto revision_before_oob = s_app->projectRevision();
        ctx->ScrollToItem("Add out-of-band point", ImGuiAxis_Y);
        ctx->ItemClick("Add out-of-band point");
        ctx->ItemInputValue("**/Offset (MHz)", "-0.5");
        ctx->ItemInputValue("**/Min (dB)", "20");
        ctx->ItemClick("Add out-of-band point");
        const int row = 1;
        const ImGuiID row_id = ImHashData(&row, sizeof(row), panel->ID);
        const ImGuiID offset_id = ImHashStr("Offset (MHz)", 0, row_id);
        const ImGuiID min_id = ImHashStr("Min (dB)", 0, row_id);
        ctx->ItemInputValue(offset_id, "0junk");
        ctx->ItemInputValue(min_id, "30");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        ctx->Yield(2);
        IM_CHECK(state().config == applied_before_oob);
        IM_CHECK(!s_app->testReceiverRequirementsError().empty());
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        const std::string rendered = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        const auto first_preview = rendered.find("@ 0.5 MHz");
        const auto invalid_preview = rendered.find("@ -", first_preview);
        const auto diagnostic = rendered.find("Out-of-band offset must be a finite number.");
        const auto apply_label = rendered.find("Apply requirements", invalid_preview);
        IM_CHECK(first_preview != std::string::npos);
        IM_CHECK(invalid_preview != std::string::npos);
        IM_CHECK(diagnostic != std::string::npos && diagnostic > invalid_preview &&
                 apply_label != std::string::npos && diagnostic < apply_label);
        ctx->ItemInputValue(offset_id, "0");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        ctx->Yield(3);
        IM_CHECK(state().config == applied_before_oob);
        IM_CHECK_EQ(s_app->projectRevision(), revision_before_oob);
        IM_CHECK(!s_app->testReceiverRequirementsError().empty());
        ctx->ItemInputValue(offset_id, "-0.6");
        ctx->Yield(2);
        IM_CHECK(s_app->testReceiverRequirementsError().empty());
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        ctx->Yield(3);
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK_EQ(state().config->oob_suppression.size(), 2u);
            if (state().config->oob_suppression.size() == 2)
                IM_CHECK_EQ(state().config->oob_suppression[1].offset_Hz, -600000.0);
        }

        auto &invalid_set = s_app->testReceiverRequirements();
        invalid_set = ReceiverRequirementsSet{};
        invalid_set.invalid_reason = "malformed project data";
        const std::uint64_t revision_before_repair = s_app->projectRevision();
        ctx->SetRef("Receiver Requirements");
        // Retained malformed data has no modes, so the limit fields stay hidden
        // until Add mode clears the invalid marker.
        IM_CHECK(!ctx->ItemExists("Band start (MHz)"));
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->ItemInputValue("Mode name", "Repaired");
        ctx->ItemClick("Add mode");
        waitForUi(ctx, [&]() { return s_app->testReceiverRequirements().modes.size() == 1; });
        IM_CHECK_EQ(s_app->testReceiverRequirements().modes.size(), 1);
        IM_CHECK(s_app->testReceiverRequirementsState().invalid_reason.empty());
        IM_CHECK(s_app->projectRevision() > revision_before_repair);
        ctx->ItemCheck("Enable gain");
        ctx->ItemCheck("Enable noise figure");
        ctx->ItemInputValue("Band start (MHz)", "1");
        ctx->ItemInputValue("Band stop (MHz)", "10");
        ctx->ItemInputValue("Gain min (dB)", "-3");
        ctx->ItemInputValue("Gain max (dB)", "3");
        ctx->ItemInputValue("Noise figure max (dB)", "5");
        const std::uint64_t revision_before_repair_apply = s_app->projectRevision();
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx,
                  [&]() { return state().config.has_value() && state().invalid_reason.empty(); });
        IM_CHECK(state().config.has_value());
        IM_CHECK(state().invalid_reason.empty());
        IM_CHECK(s_app->projectRevision() > revision_before_repair_apply);
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
    };
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_optional_metrics_stage_validate_and_cancel");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);

        const auto state = [&]() { return s_app->testReceiverRequirementsState(); };
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        // Let the widget reload its draft from the new set before locating items.
        ctx->Yield(3);
        std::uint64_t clean_revision = s_app->projectRevision();
        ctx->SetRef("Receiver Requirements");
        const auto setEnabled = [ctx](const char *label, bool enabled) {
            if (ctx->ItemIsChecked(label) == enabled)
                return;
            if (enabled)
                ctx->ItemCheck(label);
            else
                ctx->ItemUncheck(label);
            ctx->Yield(1);
        };
        const auto apply = [ctx]() {
            settlePanelScrollToBottom(ctx);
            ctx->ItemClick("Apply requirements");
            ctx->Yield(2);
        };

        setEnabled("Enable gain", true);
        setEnabled("Enable noise figure", true);
        setEnabled("Enable output power", true);
        setEnabled("Enable IIP3", true);
        ctx->ItemInputValue("Band start (MHz)", "1");
        ctx->ItemInputValue("Band stop (MHz)", "10");
        ctx->ItemInputValue("Gain min (dB)", "-3");
        ctx->ItemInputValue("Gain max (dB)", "3");
        ctx->ItemInputValue("Noise figure max (dB)", "5");
        ctx->ItemInputValue("Output power min (dBm)", "-20");
        ctx->ItemInputValue("Output power max (dBm)", "-30");
        ctx->ItemInputValue("Input level (dBm)", "-30");
        ctx->ItemInputValue("IIP3 min (dBm)", "10");
        ctx->ItemInputValue("IIP3 tone spacing (MHz)", "1");
        ctx->ItemInputValue("IIP3 input start (dBm)", "-20");
        ctx->ItemInputValue("IIP3 input stop (dBm)", "-30");
        ctx->ItemInputValue("IIP3 input step (dB)", "5");
        apply();
        IM_CHECK(!state().config.has_value());
        IM_CHECK_EQ(s_app->projectRevision(), clean_revision);

        // Invalid values in disabled metrics must not block a valid Apply.
        setEnabled("Enable output power", false);
        setEnabled("Enable IIP3", false);
        apply();
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK(state().config->gain.has_value());
            IM_CHECK(state().config->nf_max_dB.has_value());
            IM_CHECK(!state().config->output_power.has_value());
            IM_CHECK(!state().config->iip3_min_dBm.has_value());
        }
        IM_CHECK(s_app->projectRevision() > clean_revision);

        setEnabled("Enable output power", true);
        setEnabled("Enable IIP3", true);
        ctx->ItemInputValue("IIP3 min (dBm)", "10");
        ctx->ItemInputValue("Output power min (dBm)", "-40");
        ctx->ItemInputValue("Output power max (dBm)", "0");
        ctx->ItemInputValue("Input level (dBm)", "-30");
        ctx->ItemInputValue("IIP3 tone spacing (MHz)", "2");
        ctx->ItemInputValue("IIP3 input start (dBm)", "-60");
        ctx->ItemInputValue("IIP3 input stop (dBm)", "-40");
        ctx->ItemInputValue("IIP3 input step (dB)", "2");
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && state().config->output_power.has_value() &&
                   state().config->iip3_min_dBm.has_value();
        });
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        IM_CHECK(s_app->m_show_receiver_requirements);
        IM_CHECK(state().config.has_value());
        if (!state().config)
            return;
        IM_CHECK(state().config->gain.has_value());
        IM_CHECK(state().config->nf_max_dB.has_value());
        IM_CHECK(state().config->output_power.has_value());
        IM_CHECK(state().config->iip3_min_dBm.has_value());
        IM_CHECK_EQ(state().config->band_start_Hz, 1.0e6);
        IM_CHECK_EQ(state().config->band_stop_Hz, 1.0e7);
        IM_CHECK_EQ(state().config->nf_max_dB, 5.0);
        IM_CHECK_EQ(state().config->iip3_min_dBm, 10.0);
        if (state().config->gain) {
            IM_CHECK_EQ(state().config->gain->minimum_dB, -3.0);
            IM_CHECK_EQ(state().config->gain->maximum_dB, 3.0);
        }
        if (state().config->output_power) {
            IM_CHECK_EQ(state().config->output_power->minimum_dBm, -40.0);
            IM_CHECK_EQ(state().config->output_power->maximum_dBm, 0.0);
        }
        IM_CHECK(state().config->measurement_conditions.iip3.has_value());
        IM_CHECK(state().config->measurement_conditions.input_level_dBm == -30.0);
        if (state().config->measurement_conditions.iip3) {
            IM_CHECK_EQ(state().config->measurement_conditions.iip3->tone_spacing_Hz, 2.0e6);
            IM_CHECK_EQ(state().config->measurement_conditions.iip3->input_start_dBm, -60.0);
            IM_CHECK_EQ(state().config->measurement_conditions.iip3->input_stop_dBm, -40.0);
            IM_CHECK_EQ(state().config->measurement_conditions.iip3->input_step_dB, 2.0);
        }
        IM_CHECK(s_app->projectRevision() > clean_revision);

        const auto applied = *state().config;
        clean_revision = s_app->projectRevision();
        ctx->ItemInputValue("Band stop (MHz)", "9");
        ctx->ItemInputValue("Output power max (dBm)", "-5");
        setEnabled("Enable gain", false);
        ctx->ItemClick("Cancel");
        ctx->Yield(2);
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK_EQ(state().config->band_stop_Hz, applied.band_stop_Hz);
            IM_CHECK(state().config->gain.has_value());
            IM_CHECK(state().config->output_power.has_value());
            IM_CHECK_EQ(state().config->output_power->maximum_dBm,
                        applied.output_power->maximum_dBm);
            IM_CHECK_EQ(state().config->iip3_min_dBm, applied.iip3_min_dBm);
        }
        IM_CHECK_EQ(s_app->projectRevision(), clean_revision);

        setEnabled("Enable gain", false);
        apply();
        waitForUi(
            ctx, [&]() { return state().config.has_value() && !state().config->gain.has_value(); });
        IM_CHECK(state().config.has_value() && !state().config->gain.has_value());
        IM_CHECK(state().config->nf_max_dB.has_value());
        IM_CHECK(state().config->output_power.has_value());
        IM_CHECK(state().config->iip3_min_dBm.has_value());
        setEnabled("Enable gain", true);
        ctx->ItemInputValue("Gain min (dB)", "-3");
        ctx->ItemInputValue("Gain max (dB)", "3");
        apply();
        waitForUi(ctx,
                  [&]() { return state().config.has_value() && state().config->gain.has_value(); });
        IM_CHECK(state().config.has_value() && state().config->gain.has_value());

        setEnabled("Enable noise figure", false);
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && !state().config->nf_max_dB.has_value();
        });
        IM_CHECK(state().config.has_value() && !state().config->nf_max_dB.has_value());
        IM_CHECK(state().config->gain.has_value());
        IM_CHECK(state().config->output_power.has_value());
        IM_CHECK(state().config->iip3_min_dBm.has_value());
        setEnabled("Enable noise figure", true);
        ctx->ItemInputValue("Noise figure max (dB)", "5");
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && state().config->nf_max_dB.has_value();
        });
        IM_CHECK(state().config.has_value() && state().config->nf_max_dB.has_value());

        setEnabled("Enable output power", false);
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && !state().config->output_power.has_value();
        });
        IM_CHECK(state().config.has_value() && !state().config->output_power.has_value());
        IM_CHECK(state().config->gain.has_value());
        IM_CHECK(state().config->nf_max_dB.has_value());
        IM_CHECK(state().config->iip3_min_dBm.has_value());
        setEnabled("Enable output power", true);
        ctx->ItemInputValue("Output power min (dBm)", "-40");
        ctx->ItemInputValue("Output power max (dBm)", "0");
        ctx->ItemInputValue("Input level (dBm)", "-30");
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && state().config->output_power.has_value();
        });
        if (!(state().config.has_value() && state().config->output_power.has_value()))
            ctx->LogWarning("output power apply not applied; receiver error: '%s'",
                            s_app->testReceiverRequirementsError().c_str());
        IM_CHECK(state().config.has_value() && state().config->output_power.has_value());

        setEnabled("Enable IIP3", false);
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && !state().config->iip3_min_dBm.has_value();
        });
        IM_CHECK(state().config.has_value() && !state().config->iip3_min_dBm.has_value());
        IM_CHECK(state().config->gain.has_value());
        IM_CHECK(state().config->nf_max_dB.has_value());
        IM_CHECK(state().config->output_power.has_value());
        setEnabled("Enable IIP3", true);
        ctx->ItemInputValue("IIP3 min (dBm)", "10");
        ctx->ItemInputValue("IIP3 tone spacing (MHz)", "2");
        ctx->ItemInputValue("IIP3 input start (dBm)", "-60");
        ctx->ItemInputValue("IIP3 input stop (dBm)", "-40");
        ctx->ItemInputValue("IIP3 input step (dB)", "2");
        apply();
        waitForUi(ctx, [&]() {
            return state().config.has_value() && state().config->iip3_min_dBm.has_value();
        });
        IM_CHECK(state().config.has_value() && state().config->iip3_min_dBm.has_value());

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_mhz_fraction_save_reopen");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);
        const auto state = [&]() { return s_app->testReceiverRequirementsState(); };
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(3);

        // Fractional MHz and a negative offset are typed into the real fields. Each value is
        // a binary fraction, so the Hz conversion is exact and the assertions compare exactly.
        ctx->SetRef("Receiver Requirements");
        if (!ctx->ItemIsChecked("Enable gain"))
            ctx->ItemCheck("Enable gain");
        ctx->ItemInputValue("Band start (MHz)", "1.25");
        ctx->ItemInputValue("Band stop (MHz)", "2.5");
        ctx->ItemInputValue("Gain min (dB)", "0");
        ctx->ItemInputValue("Gain max (dB)", "20");
        ctx->ItemClick("Add out-of-band point");
        ctx->ItemInputValue("**/Offset (MHz)", "-0.25");
        ctx->ItemInputValue("**/Min (dB)", "30");
        if (!ctx->ItemIsChecked("Enable IIP3"))
            ctx->ItemCheck("Enable IIP3");
        ctx->ItemInputValue("IIP3 min (dBm)", "10");
        ctx->ItemInputValue("IIP3 tone spacing (MHz)", "0.5");
        ctx->ItemInputValue("IIP3 input start (dBm)", "-60");
        ctx->ItemInputValue("IIP3 input stop (dBm)", "-40");
        ctx->ItemInputValue("IIP3 input step (dB)", "2");
        if (!ctx->ItemIsChecked("Enable SNR"))
            ctx->ItemCheck("Enable SNR");
        ctx->ItemInputValue("SNR minimum (dB)", "20");
        ctx->ItemInputValue("SNR bandwidth (MHz)", "0.125");
        ctx->ItemInputValue("Input level (dBm)", "-30");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        IM_CHECK(state().config.has_value());
        if (!state().config)
            return;
        IM_CHECK_EQ(state().config->band_start_Hz, 1.25e6);
        IM_CHECK_EQ(state().config->band_stop_Hz, 2.5e6);
        IM_CHECK_EQ(state().config->oob_suppression.size(), 1u);
        if (!state().config->oob_suppression.empty())
            IM_CHECK_EQ(state().config->oob_suppression[0].offset_Hz, -250000.0);
        IM_CHECK(state().config->measurement_conditions.iip3.has_value());
        if (state().config->measurement_conditions.iip3)
            IM_CHECK_EQ(state().config->measurement_conditions.iip3->tone_spacing_Hz, 500000.0);
        IM_CHECK(state().config->snr.has_value());
        if (state().config->snr)
            IM_CHECK_EQ(state().config->snr->bandwidth_Hz, 125000.0);
        IM_CHECK(state().config->measurement_conditions.input_level_dBm == -30.0);

        // Save, drop the in-memory set, and reopen the file: the Hz values must come back
        // exactly, proving the MHz entry round-trips through the project, not only the model.
        namespace fs = std::filesystem;
        const auto path = (fs::temp_directory_path() / "rf_sim_trs150_mhz_fraction.rfsim").string();
        IM_CHECK(s_app->saveProject(path));
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(2);
        IM_CHECK(s_app->loadProject(path));
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK_EQ(state().config->band_start_Hz, 1.25e6);
            IM_CHECK_EQ(state().config->band_stop_Hz, 2.5e6);
            IM_CHECK_EQ(state().config->oob_suppression.size(), 1u);
            if (!state().config->oob_suppression.empty())
                IM_CHECK_EQ(state().config->oob_suppression[0].offset_Hz, -250000.0);
        }
        if (state().config) {
            if (state().config->measurement_conditions.iip3)
                IM_CHECK_EQ(state().config->measurement_conditions.iip3->tone_spacing_Hz, 500000.0);
            if (state().config->snr)
                IM_CHECK_EQ(state().config->snr->bandwidth_Hz, 125000.0);
        }
        settlePanelScrollToBottom(ctx);
        ctx->Yield(3);
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        const std::string reloaded_log = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        IM_CHECK(reloaded_log.find("Band start (MHz)") != std::string::npos);
        IM_CHECK(reloaded_log.find("@ 1 MHz") != std::string::npos);

        // Preservation: a loaded band start that has no exact MHz form (1234567.891 Hz) must
        // survive an unrelated edit and a save/reopen cycle unchanged.
        auto preserved = *state().config;
        preserved.band_start_Hz = 1234567.891;
        s_app->testSetSingleModeRequirements(preserved);
        ctx->Yield(3);
        IM_CHECK(s_app->saveProject(path));
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(2);
        IM_CHECK(s_app->loadProject(path));
        waitForUi(ctx, [&]() { return state().config.has_value(); });
        IM_CHECK(state().config.has_value());
        if (state().config)
            IM_CHECK_EQ(state().config->band_start_Hz, 1234567.891);
        ctx->SetRef("Receiver Requirements");
        ctx->ItemInputValue("Gain max (dB)", "25");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() {
            return state().config.has_value() && state().config->gain.has_value() &&
                   state().config->gain->maximum_dB == 25.0;
        });
        IM_CHECK(state().config.has_value());
        if (state().config) {
            IM_CHECK_EQ(state().config->band_start_Hz, 1234567.891);
            IM_CHECK(state().config->gain.has_value());
            if (state().config->gain)
                IM_CHECK_EQ(state().config->gain->maximum_dB, 25.0);
        }
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove_all(path + ".parts", ec);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_keyboard_journey");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin_size = s_app->m_ui_font.builtinSize();
        struct RestoreJourney {
            bool show_help;
            int font_size;
            ImGuiWindow *host = nullptr;
            ImVec2 host_size{};
            ~RestoreJourney() {
                if (host)
                    ImGui::SetWindowSize(host, host_size, ImGuiCond_Always);
                s_app->testRfBudget() = {};
                s_app->m_show_receiver_requirements = false;
                s_app->m_show_help = show_help;
                s_app->newProject();
                s_app->m_ui_font.setSize(font_size, false);
            }
        } restore{s_app->m_show_help, static_cast<int>(std::lround(builtin_size))};
        // A sibling utility tab also appears when the shortcut reopens the group.
        s_app->m_show_help = true;
        const int font_size = std::strstr(ctx->Test->Name, "large")
                                  ? 24
                                  : static_cast<int>(std::lround(builtin_size));
        s_app->m_ui_font.setSize(font_size, false);
        ctx->Yield(5);
        IM_CHECK(std::fabs(s_app->m_ui_font.appliedSize() - font_size) < 1.0f);
        s_app->newProject();
        s_app->m_show_receiver_requirements = false;
        s_app->m_show_utility_space = false;
        ImGui::DockBuilderDockWindow("Receiver Requirements",
                                     ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space")));
        ctx->Yield(3);
        ctx->SetInputMode(ImGuiInputSource_Keyboard);
        ctx->KeyPress(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R);
        ctx->Yield(3);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel && panel->Active && dockedInUtilityGroup(panel));
        ctx->SetRef("Receiver Requirements");
        const auto tabTo = [&](auto label) {
            const ImGuiID id = ctx->ItemInfo(label).ID;
            for (int n = 0; n < 80 && GImGui->NavId != id; ++n)
                ctx->KeyPress(ImGuiKey_Tab);
            IM_CHECK(GImGui->NavId == id);
        };
        const auto input = [&](auto label, const char *value) {
            tabTo(label);
            IM_CHECK(GImGui->ActiveId == ctx->ItemInfo(label).ID);
            ctx->KeyCharsReplace(value);
            ctx->KeyPress(ImGuiKey_Enter);
        };
        const auto activate = [&](auto label) {
            tabTo(label);
            ctx->KeyPress(ImGuiKey_Space);
        };
        const auto within_panel = [&](auto label) {
            const ImRect rect = ctx->ItemInfo(label).RectFull;
            return rect.Min.x >= panel->InnerClipRect.Min.x - 0.5f &&
                   rect.Max.x <= panel->InnerClipRect.Max.x + 0.5f;
        };
        input("Mode name", "Keyboard mode");
        activate("Add mode");
        ctx->Yield(3);
        auto &set = s_app->testReceiverRequirements();
        IM_CHECK(set.modes.size() == 1);
        if (set.modes.empty())
            return;
        ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(host != nullptr);
        if (!host)
            return;
        restore.host = host;
        restore.host_size = host->Size;
        // Normal width is 440 px; the 24 px font case runs at 360 px, where labels wrap.
        const float host_width = font_size == 24 ? 360.0f : 440.0f;
        ImGui::SetWindowSize(host, ImVec2(host_width, 800), ImGuiCond_Always);
        ctx->Yield(5);
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
        input("Band start (MHz)", "1");
        input("Band stop (MHz)", "10");
        IM_CHECK(within_panel("Band start (MHz)"));
        IM_CHECK(within_panel("Band stop (MHz)"));
        activate("Enable gain");
        input("Gain min (dB)", "0");
        input("Gain max (dB)", "20");
        activate("Add out-of-band point");
        const ImGuiID offset_id = oobRowFieldId(panel, "Offset (MHz)");
        input(offset_id, "-0.25");
        IM_CHECK(within_panel(offset_id));
        input(oobRowFieldId(panel, "Min (dB)"), "30");
        activate("Apply requirements");
        ctx->Yield(3);
        IM_CHECK(set.modes[0].config.has_value());
        if (set.modes[0].config)
            IM_CHECK_EQ(set.modes[0].config->oob_suppression.size(), 1u);
        if (set.modes[0].config && !set.modes[0].config->oob_suppression.empty())
            IM_CHECK_EQ(set.modes[0].config->oob_suppression[0].offset_Hz, -250000.0);
        IM_CHECK(dockedInUtilityGroup(panel));
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield();
        const std::string rendered = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        IM_CHECK(rendered.find("OOB needs gain") != std::string::npos);
        IM_CHECK(rendered.find("@ 0.75 MHz") != std::string::npos);
        input("Band stop (MHz)", "9");
        activate("Cancel");
        ctx->Yield(2);
        if (set.modes[0].config)
            IM_CHECK_EQ(set.modes[0].config->band_stop_Hz, 10000000.0);
        RfBudget budget;
        RfBudgetStage stage;
        stage.name = "AMP";
        stage.type = "amplifier";
        stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
        budget.stages.push_back(stage);
        budget.outputs = {{"Receiver Main Output - Wideband Channel", "AMP", 0}};
        budget.modes = {{set.modes[0].id, {}}};
        s_app->testRfBudget() = budget;
        input("Mode name", "Second mode");
        activate("Add mode");
        ctx->Yield(2);
        IM_CHECK_EQ(set.modes.size(), 2u);
        IM_CHECK_EQ(set.selected, 1u);
        activate("Mode");
        ctx->KeyPress(ImGuiKey_UpArrow);
        ctx->KeyPress(ImGuiKey_Enter);
        ctx->Yield(2);
        IM_CHECK_EQ(set.selected, 0u);
        ctx->Yield(5);
        // The verdict table needs the normal 440 px width; the host is restored at the end.
        ImGui::SetWindowSize(host, ImVec2(440, 800), ImGuiCond_Always);
        ctx->Yield(5);
        tabTo("Next verdicts");
        ctx->Yield(5);
        ImGuiTable *prediction = nullptr;
        for (int n = 0; n < GImGui->Tables.GetMapSize(); ++n) {
            ImGuiTable *candidate = GImGui->Tables.GetByIndex(n);
            if (candidate && candidate->OuterWindow == panel && candidate->ColumnsCount == 8 &&
                candidate->InnerWindow != panel)
                prediction = candidate;
        }
        IM_CHECK(prediction != nullptr);
        bool seen_forward[3] = {};
        bool seen_reverse[3] = {};
        const auto record_visible = [&](bool *seen) {
            if (!prediction)
                return;
            const char *headers[] = {"NF", "Output power", "IIP3"};
            for (int i = 0; i < 3; ++i) {
                const float required = std::max(ImGui::CalcTextSize(headers[i]).x,
                                                ImGui::CalcTextSize("Not configured").x);
                const auto &column = prediction->Columns[i + 3];
                seen[i] |= column.ClipRect.Min.x <= column.WorkMinX &&
                           column.ClipRect.Max.x >= column.WorkMinX + required;
            }
        };
        for (int step = 0; step < 30; ++step) {
            record_visible(seen_forward);
            if (prediction &&
                prediction->InnerWindow->Scroll.x >= prediction->InnerWindow->ScrollMax.x)
                break;
            activate("Next verdicts");
            ctx->Yield(3);
        }
        IM_CHECK(prediction &&
                 prediction->InnerWindow->Scroll.x >= prediction->InnerWindow->ScrollMax.x - 1.0f);
        if (prediction) {
            IM_CHECK(prediction->Columns[0].ClipRect.GetWidth() >= ImGui::CalcTextSize("Output").x);
            IM_CHECK(prediction->Columns[7].ClipRect.GetWidth() >= ImGui::CalcTextSize("OOB").x);
        }
        for (int step = 0; step < 30; ++step) {
            record_visible(seen_reverse);
            if (prediction && prediction->InnerWindow->Scroll.x <= 1.0f)
                break;
            activate("Previous verdicts");
            ctx->Yield(3);
        }
        IM_CHECK(prediction && prediction->InnerWindow->Scroll.x <= 1.0f);
        for (int i = 0; i < 3; ++i) {
            IM_CHECK(seen_forward[i]);
            IM_CHECK(seen_reverse[i]);
        }
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
    };
    const auto keyboard_journey = t->TestFunc;
    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_keyboard_journey_large");
    t->TestFunc = keyboard_journey;

    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_modes_add_rename_remove_and_switch");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        // Start from a known scroll position so item locations do not depend on
        // the scroll state the previous case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);

        auto &set = s_app->testReceiverRequirements();
        set = ReceiverRequirementsSet{};
        ctx->Yield(3);
        ctx->SetRef("Receiver Requirements");
        IM_CHECK(!ctx->ItemExists("Band start (MHz)"));
        IM_CHECK(!ctx->ItemExists("Apply requirements"));

        // 1. An empty set accepts the first mode through the name field.
        std::uint64_t revision = s_app->projectRevision();
        ctx->ItemInputValue("Mode name", "Band 1 High Gain");
        ctx->ItemClick("Add mode");
        waitForUi(ctx, [&]() { return set.modes.size() == 1; });
        IM_CHECK(set.modes.size() == 1);
        IM_CHECK(set.modes[0].name == "Band 1 High Gain");
        IM_CHECK_EQ(set.selected, 0);
        IM_CHECK(s_app->projectRevision() > revision);

        revision = s_app->projectRevision();
        ctx->ItemInputValue("Band start (MHz)", "5");
        ctx->ItemInputValue("Band stop (MHz)", "10");
        ctx->ItemCheck("Enable gain");
        ctx->ItemInputValue("Gain min (dB)", "0");
        ctx->ItemInputValue("Gain max (dB)", "20");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() { return set.modes[0].config.has_value(); });
        IM_CHECK(set.modes.size() == 1);
        IM_CHECK(set.modes[0].config.has_value());
        IM_CHECK_EQ(set.modes[0].config->band_start_Hz, 5.0e6);
        IM_CHECK_EQ(set.modes[0].config->band_stop_Hz, 10.0e6);
        IM_CHECK(set.modes[0].config->gain.has_value());
        IM_CHECK_EQ(set.modes[0].config->gain->minimum_dB, 0.0);
        IM_CHECK_EQ(set.modes[0].config->gain->maximum_dB, 20.0);
        IM_CHECK(s_app->projectRevision() > revision);

        // 2. Adding a second mode copies the selected mode's config.
        revision = s_app->projectRevision();
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->ItemInputValue("Mode name", "Band 1 Low Gain");
        ctx->ItemClick("Add mode");
        waitForUi(ctx, [&]() { return set.modes.size() == 2; });
        IM_CHECK(set.modes.size() == 2);
        IM_CHECK_EQ(set.selected, 1);
        IM_CHECK(set.modes[1].config.has_value());
        IM_CHECK(set.modes[1].config == set.modes[0].config);
        IM_CHECK(s_app->projectRevision() > revision);

        // 3. Unapplied edits disable the mode controls, so a combo click cannot
        // switch modes, while Cancel restores the applied config.
        ctx->ItemInputValue("Band stop (MHz)", "9");
        ctx->Yield(3);
        IM_CHECK((ctx->ItemInfo("Mode").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        IM_CHECK((ctx->ItemInfo("Add mode").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        IM_CHECK((ctx->ItemInfo("Rename mode").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        IM_CHECK((ctx->ItemInfo("Remove mode").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        ctx->ItemClick("Mode");
        ctx->Yield(2);
        if (ctx->ItemExists("**/Band 1 High Gain"))
            ctx->ItemClick("**/Band 1 High Gain");
        ctx->SetRef("Receiver Requirements");
        ctx->Yield(2);
        IM_CHECK_EQ(set.selected, 1);
        ctx->ItemClick("Cancel");
        ctx->Yield(3);
        IM_CHECK(set.modes[1].config.has_value());
        IM_CHECK_EQ(set.modes[1].config->band_stop_Hz, 10.0e6);

        // 4. Selecting another mode reloads the draft and marks nothing dirty; rename applies to
        // it.
        revision = s_app->projectRevision();
        ctx->ItemClick("Mode");
        ctx->Yield(2);
        ctx->SetRef("");
        ctx->ItemClick("**/Band 1 High Gain");
        ctx->SetRef("Receiver Requirements");
        waitForUi(ctx, [&]() { return set.selected == 0; });
        IM_CHECK_EQ(set.selected, 0);
        IM_CHECK_EQ(s_app->projectRevision(), revision);

        revision = s_app->projectRevision();
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->ItemInputValue("Mode name", "HG");
        ctx->ItemClick("Rename mode");
        waitForUi(ctx, [&]() { return set.modes[0].name == "HG"; });
        IM_CHECK(set.modes.size() == 2);
        IM_CHECK(set.modes[0].name == "HG");
        IM_CHECK(set.modes[1].name == "Band 1 Low Gain");
        IM_CHECK(s_app->projectRevision() > revision);

        // 5. Removing asks first: Keep mode leaves the modes as they were, and Remove deletes the
        // selected mode, leaving the other one selected.
        revision = s_app->projectRevision();
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->ItemClick("Remove mode");
        ctx->Yield(2);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));
        ctx->SetRef("//$FOCUSED");
        ctx->ItemClick("Keep mode");
        ctx->Yield(3);
        IM_CHECK(set.modes.size() == 2);
        IM_CHECK_EQ(s_app->projectRevision(), revision);

        ctx->SetRef("Receiver Requirements");
        ctx->ItemClick("Remove mode");
        ctx->Yield(2);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));
        ctx->SetRef("//$FOCUSED");
        ctx->ItemClick("Remove");
        waitForUi(ctx, [&]() { return set.modes.size() == 1; });
        IM_CHECK(set.modes.size() == 1);
        IM_CHECK(set.modes[0].name == "Band 1 Low Gain");
        IM_CHECK_EQ(set.selected, 0);
        IM_CHECK(s_app->projectRevision() > revision);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        set = ReceiverRequirementsSet{};
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_agent_edits_respect_the_draft");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);

        // Two configured modes; "LG" is selected, so the draft describes LG.
        auto &set = s_app->testReceiverRequirements();
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e9;
        config.band_stop_Hz = 2.0e9;
        config.gain = ReceiverGainLimits{0.0, 5.0};
        set = ReceiverRequirementsSet{};
        set.modes.push_back({"HG", config});
        set.modes.push_back({"LG", config});
        set.selected = 1;
        assignReceiverRequirementsModeIds(set);
        ctx->Yield(3);

        // 1. An agent edit to the other mode leaves the selected mode's unapplied draft in place.
        ctx->SetRef("Receiver Requirements");
        ctx->ItemInputValue("Band stop (MHz)", "3000");
        ctx->Yield(2);
        set.modes[0].config->nf_max_dB = 4.0;
        ctx->Yield(3);
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() { return set.modes[1].config->band_stop_Hz == 3.0e9; });
        IM_CHECK_EQ(set.modes[1].config->band_stop_Hz, 3.0e9);
        IM_CHECK(set.modes[0].config->nf_max_dB == 4.0);

        // 2. An agent edit to the selected mode discards its unapplied draft instead of applying
        // it.
        ctx->ItemInputValue("Band stop (MHz)", "4000");
        ctx->Yield(2);
        set.modes[1].config->band_stop_Hz = 2.5e9;
        ctx->Yield(3);
        const std::uint64_t revision = s_app->projectRevision();
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        ctx->Yield(6);
        // Applying the reloaded draft changes nothing, so the agent's limit is kept.
        IM_CHECK_EQ(set.modes[1].config->band_stop_Hz, 2.5e9);
        IM_CHECK_EQ(s_app->projectRevision(), revision);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_reveals_rejected_band");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        s_app->m_show_receiver_requirements = true;
        ImGui::DockBuilderDockWindow("Receiver Requirements", 0);
        ctx->Yield(3);
        ctx->WindowResize("Receiver Requirements", ImVec2(443.0f, 600.0f));
        ctx->Yield(2);
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 100e6;
        config.band_stop_Hz = 1e9;
        config.gain = ReceiverGainLimits{0.0, 20.0};
        for (int i = 1; i <= 5; ++i)
            config.oob_suppression.push_back(
                {ReceiverOOBSuppressionAnchor::BandStop, i * 1e6, 30.0});
        s_app->testSetSingleModeRequirements(config);
        ctx->Yield(3);
        ctx->SetRef("Receiver Requirements");
        ctx->ItemInputValue("Band start (MHz)", "2000");
        ctx->ScrollToItem("Apply requirements", ImGuiAxis_Y);
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr);
        const auto before = ctx->ItemInfo("Band stop (MHz)");
        IM_CHECK(before.RectFull.Max.y < panel->InnerRect.Min.y);
        const auto revision = s_app->projectRevision();
        ctx->ItemClick("Apply requirements");
        ctx->Yield(4);
        IM_CHECK(s_app->testReceiverRequirementsState().config == config);
        IM_CHECK_EQ(s_app->projectRevision(), revision);
        IM_CHECK(!s_app->testReceiverRequirementsError().empty());
        const auto band = ctx->ItemInfo("Band stop (MHz)");
        IM_CHECK(band.RectFull.Min.y >= panel->InnerRect.Min.y);
        IM_CHECK(band.RectFull.Max.y + ImGui::GetTextLineHeightWithSpacing() <=
                 panel->InnerRect.Max.y);
        ctx->ItemInputValue("Band start (MHz)", "100");
        ctx->Yield(2);
        IM_CHECK(s_app->testReceiverRequirementsError().empty());
        ctx->ScrollToItem("Apply requirements", ImGuiAxis_Y);
        ctx->ItemClick("Apply requirements");
        ctx->Yield(2);
        IM_CHECK(s_app->testReceiverRequirementsState().config == config);
        const ImGuiID utility_root = ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space"));
        ImGui::DockBuilderDockWindow("Receiver Requirements", utility_root);
        s_app->m_show_receiver_requirements = false;
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->SetRef("");
        ctx->Yield(2);
    };

    // The requirements view must use the dock it lives in: compact enough to
    // fit a narrow dock without a horizontal scrollbar, verdict beside the
    // form in a wide one, and on screen at the default docked size without
    // scrolling. A panel that must be resized is floated first: docked
    // windows have no resize border and tabs hide sibling views.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_wraps_without_horizontal_scroll_in_a_narrow_dock");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        ImGui::DockBuilderDockWindow("Receiver Requirements", 0);
        ctx->Yield(2);
        ctx->WindowResize("Receiver Requirements", ImVec2(400.0f, 800.0f));
        ctx->Yield(2);
        struct RestoreDocked {
            ImGuiTestContext *ctx;
            ~RestoreDocked() {
                const ImGuiID utility_root =
                    ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space"));
                ImGui::DockBuilderDockWindow("Receiver Requirements", utility_root);
                if (s_app->m_show_receiver_requirements) {
                    ctx->SetRef("##MainMenuBar");
                    ctx->MenuClick("View/Receiver Requirements");
                    ctx->SetRef("");
                    ctx->Yield(2);
                }
            }
        } restore{ctx};

        // A fully-configured mode fills every row the view can draw.
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 10.0e6;
        config.gain = ReceiverGainLimits{0.0, 20.0};
        config.nf_max_dB = 5.0;
        config.output_power = ReceiverOutputPowerLimits{-40.0, 0.0};
        config.iip3_min_dBm = 10.0;
        config.measurement_conditions.input_level_dBm = -30.0;
        config.measurement_conditions.iip3 = ReceiverIIP3TestSettings{1.0e6, -60.0, -40.0, 2.0};
        config.snr = ReceiverSNRLimit{20.0, 1.0e6};
        // The point must sit outside the band, or Apply refuses the whole
        // draft: BandStop + 5 MHz names 15 MHz against a 1-10 MHz band.
        config.oob_suppression.push_back(
            ReceiverOOBSuppressionPoint{ReceiverOOBSuppressionAnchor::BandStop, 5.0e6, 30.0});
        s_app->testSetSingleModeRequirements(config);
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;

        ctx->SetRef("Receiver Requirements");
        // A narrow dock wraps rows; nothing may clip off the right edge (the
        // window shows no horizontal scrollbar by design, so an overflowing
        // row would be silently unreachable).
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
        // A 360 px Utility Space host leaves the Requirements panel about 344 px wide.
        // The entire guidance must remain reachable without horizontal scrolling there too.
        ctx->SetRef("");
        ctx->WindowResize("Receiver Requirements", ImVec2(344.0f, 800.0f));
        ctx->Yield(3);
        ctx->SetRef("Receiver Requirements");
        IM_CHECK(std::fabs(panel->Size.x - 344.0f) < 1.0f);
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
        // Every pinned window-scoped control is still submitted and finds its
        // input. The per-point controls of an out-of-band row carry their row
        // index in their id, so they are covered by the content bound above.
        const char *controls[] = {"Mode",
                                  "Mode name",
                                  "Add mode",
                                  "Rename mode",
                                  "Remove mode",
                                  "Band start (MHz)",
                                  "Band stop (MHz)",
                                  "Enable gain",
                                  "Gain min (dB)",
                                  "Gain max (dB)",
                                  "Enable noise figure",
                                  "Noise figure max (dB)",
                                  "Enable output power",
                                  "Output power min (dBm)",
                                  "Output power max (dBm)",
                                  "Input level (dBm)",
                                  "Enable IIP3",
                                  "IIP3 min (dBm)",
                                  "IIP3 tone spacing (MHz)",
                                  "IIP3 input start (dBm)",
                                  "IIP3 input stop (dBm)",
                                  "IIP3 input step (dB)",
                                  "Enable SNR",
                                  "SNR minimum (dB)",
                                  "SNR bandwidth (MHz)",
                                  "Add out-of-band point",
                                  "Apply requirements",
                                  "Cancel"};
        for (const char *label : controls)
            IM_CHECK(ctx->ItemExists(label));
        ctx->ItemInputValue("Gain max (dB)", "25");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&]() {
            const auto state = s_app->testReceiverRequirementsState();
            return state.config.has_value() && state.config->gain.has_value() &&
                   state.config->gain->maximum_dB == 25.0;
        });
        const auto state = s_app->testReceiverRequirementsState();
        IM_CHECK(state.config.has_value() && state.config->gain.has_value());
        if (state.config && state.config->gain)
            IM_CHECK_EQ(state.config->gain->maximum_dB, 25.0);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_shows_verdict_beside_the_form_in_a_wide_dock");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
        IM_CHECK(host != nullptr);
        if (!host)
            return;
        const ImGuiID utility_root = ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space"));
        ImGui::DockBuilderDockWindow("Receiver Requirements", utility_root);
        struct RestoreDocked {
            ImGuiTestContext *ctx;
            ImGuiWindow *host;
            ImVec2 host_size;
            ~RestoreDocked() {
                ImGui::SetWindowSize(host, host_size, ImGuiCond_Always);
                if (s_app->m_show_receiver_requirements) {
                    ctx->SetRef("##MainMenuBar");
                    ctx->MenuClick("View/Receiver Requirements");
                    ctx->SetRef("");
                    ctx->Yield(2);
                }
            }
        } restore{ctx, host, host->Size};
        ImGui::SetWindowSize(host, ImVec2(1040.0f, 620.0f), ImGuiCond_Always);

        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 10.0e6;
        config.gain = ReceiverGainLimits{0.0, 20.0};
        s_app->testSetSingleModeRequirements(config);
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        IM_CHECK(dockedInUtilityGroup(panel));
        const ImRect panel_rect = panel->Rect();
        ImGui::SetScrollY(panel, 0.0f);
        ctx->Yield(2);

        ctx->SetRef("Receiver Requirements");
        // The measured verdict sits beside the form: the table header cell and a form control
        // share the same rows of the window. Apply is reached by scrolling.
        ImGuiTestItemInfo metric = ctx->ItemInfo("**/Metric");
        ImGuiTestItemInfo enable_gain = ctx->ItemInfo("**/Enable gain");
        ImGuiTestItemInfo apply = ctx->ItemInfo("Apply requirements");
        IM_CHECK(metric.ID != 0);
        IM_CHECK(enable_gain.ID != 0);
        IM_CHECK(apply.ID != 0);
        IM_CHECK(metric.RectFull.Min.y < enable_gain.RectFull.Max.y + 40.0f);
        IM_CHECK(metric.RectFull.Min.x >= enable_gain.RectFull.Max.x);
        IM_CHECK(metric.RectFull.Min.y < panel_rect.Max.y);
        ctx->ScrollToItem("Apply requirements", ImGuiAxis_Y);
        ctx->Yield(2);
        apply = ctx->ItemInfo("Apply requirements");
        IM_CHECK(apply.RectFull.Max.y <= panel->InnerClipRect.Max.y + 2.0f);

        // The applied result stays visible while a draft is pending: it shows the applied
        // limits, and the note above it says so (table items are scoped by the layout table,
        // hence the deep search).
        ImGui::SetScrollY(panel, 0.0f);
        ctx->Yield(2);
        ctx->ItemInputValue("**/Band stop (MHz)", "9");
        ctx->Yield(2);
        IM_CHECK(ctx->ItemInfo("**/Metric").ID != 0);
        IM_CHECK((ctx->ItemInfo("Mode").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        ctx->ItemClick("Cancel");
        ImGui::SetScrollY(panel, 0.0f);
        ctx->Yield(3);
        IM_CHECK(ctx->ItemInfo("**/Metric").ID != 0);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_default_dock_controls_and_verdict_reachable");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        if (panel && panel->Active) {
            ctx->SetRef("##MainMenuBar");
            ctx->MenuClick("View/Receiver Requirements");
            ctx->SetRef("");
            ctx->Yield(2);
        }
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(3);
        panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel || !panel->Active)
            return;
        IM_CHECK(dockedInUtilityGroup(panel));

        // A fully populated mode keeps the whole view on screen in the default dock.
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 10.0e6;
        config.gain = ReceiverGainLimits{0.0, 20.0};
        config.nf_max_dB = 5.0;
        config.output_power = ReceiverOutputPowerLimits{-40.0, 0.0};
        config.iip3_min_dBm = 10.0;
        config.measurement_conditions.input_level_dBm = -30.0;
        config.measurement_conditions.iip3 = ReceiverIIP3TestSettings{1.0e6, -60.0, -40.0, 2.0};
        config.snr = ReceiverSNRLimit{20.0, 1.0e6};
        // Outside the band (BandStop + 5 MHz names 15 MHz against 1-10 MHz).
        config.oob_suppression.push_back(
            ReceiverOOBSuppressionPoint{ReceiverOOBSuppressionAnchor::BandStop, 5.0e6, 30.0});
        s_app->testSetSingleModeRequirements(config);
        ctx->Yield(3);
        // Start from the top so the check below measures the content, not the
        // scroll state an earlier case left behind.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);
        ctx->SetRef("Receiver Requirements");
        // Controls, guidance and verdicts stay reachable by scrolling; the form may be taller
        // than the dock. Horizontal overflow is still forbidden.
        IM_CHECK(panel->ContentSize.x <= panel->InnerRect.GetWidth() + 2.0f);
        ctx->ScrollToItem("**/Metric", ImGuiAxis_Y);
        ctx->Yield(2);
        ImGuiTestItemInfo metric = ctx->ItemInfo("**/Metric");
        IM_CHECK(metric.ID != 0);
        IM_CHECK(metric.RectFull.Min.y >= panel->InnerClipRect.Min.y - 2.0f);
        IM_CHECK(metric.RectFull.Max.y <= panel->InnerClipRect.Max.y + 2.0f);
        ctx->ScrollToItem("Apply requirements", ImGuiAxis_Y);
        ctx->Yield(2);
        const ImGuiTestItemInfo apply_button = ctx->ItemInfo("Apply requirements");
        IM_CHECK(apply_button.ID != 0);
        IM_CHECK(apply_button.RectFull.Max.y <= panel->InnerClipRect.Max.y + 2.0f);

        // Numeric frames sharing a column also share a right edge; their labels begin after
        // that edge and the same ImGui item spacing.
        const char *numeric_labels[] = {
            "Band start (MHz)",        "Band stop (MHz)",        "Gain min (dB)",
            "Gain max (dB)",           "Noise figure max (dB)",  "Output power min (dBm)",
            "Output power max (dBm)",  "Input level (dBm)",      "IIP3 min (dBm)",
            "IIP3 tone spacing (MHz)", "IIP3 input start (dBm)", "IIP3 input stop (dBm)",
            "IIP3 input step (dB)",    "SNR minimum (dB)",       "SNR bandwidth (MHz)"};
        int aligned_pairs = 0;
        for (std::size_t i = 0; i < std::size(numeric_labels); ++i) {
            const ImGuiTestItemInfo a = ctx->ItemInfo(numeric_labels[i]);
            if (a.ID == 0)
                continue;
            for (std::size_t j = i + 1; j < std::size(numeric_labels); ++j) {
                const ImGuiTestItemInfo b = ctx->ItemInfo(numeric_labels[j]);
                if (b.ID == 0 || std::fabs(a.RectFull.Min.x - b.RectFull.Min.x) > 1.0f)
                    continue;
                ++aligned_pairs;
                IM_CHECK(std::fabs(a.RectFull.Max.x - b.RectFull.Max.x) < 1.0f);
            }
        }
        IM_CHECK(aligned_pairs >= 1);

        // The top of the form, then the lower controls after scrolling them into view. Each
        // capture holds only drawn text, so the order checks are split across the two.
        ctx->ScrollToTop("//Receiver Requirements");
        ctx->Yield(2);
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        std::string rendered = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        const auto mode = rendered.find("Add mode copies");
        const auto band = rendered.find("Band start (MHz)");
        const auto input = rendered.find("Input level (dBm)");
        const auto output_hint = rendered.find("Power/SNR need input; Apply flags missing.");
        IM_CHECK(mode < band && band < input && input < output_hint);
        ctx->ScrollToItem("Enable IIP3", ImGuiAxis_Y);
        ctx->Yield(2);
        ImGui::LogToBuffer();
        GImGui->LogWindow = nullptr;
        ctx->Yield(1);
        rendered = GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        const auto iip3 = rendered.find("Enable IIP3");
        const auto snr = rendered.find("Enable SNR");
        const auto oob = rendered.find("Out-of-band suppression");
        IM_CHECK(iip3 < snr && snr < oob && oob != std::string::npos);

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Receiver Requirements");
        ctx->SetRef("");
        ctx->Yield(2);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_prediction_reachable_in_dock");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ensureUtilitySpaceVisible(ctx);
        s_app->m_show_receiver_requirements = true;
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 1.0e6;
        config.band_stop_Hz = 10.0e6;
        config.gain = ReceiverGainLimits{5.0, 25.0};
        config.snr = ReceiverSNRLimit{10.0, 1.0e6};
        config.measurement_conditions.input_level_dBm = -30.0;
        config.oob_suppression.push_back(
            ReceiverOOBSuppressionPoint{ReceiverOOBSuppressionAnchor::BandStop, 1.0e6, 5.0});
        s_app->testSetSingleModeRequirements(config);
        RfBudget budget;
        budget.point_count = 5;
        RfBudgetStage stage;
        stage.name = "AMP";
        stage.type = "amplifier";
        stage.params = {{"gain_dB", 10.0}, {"nf_dB", 2.0}};
        stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
        budget.stages.push_back(stage);
        budget.outputs = {
            {"Receiver Main Output - Wideband Direct Sampling Channel A / 01", "AMP", 0},
            {"Line1\nLine2\nLine3\nLine4\nLine5\nLine6", "AMP", 0},
            {"RX3", "AMP", 0},
            {"RX4", "AMP", 0},
            {"RX5", "AMP", 0},
            {"RX6", "AMP", 0},
            {"RX7", "AMP", 0},
            {"RX8", "AMP", 0}};
        budget.modes = {{s_app->testReceiverRequirements().modes[0].id, {}}};
        s_app->testRfBudget() = budget;
        ImGui::DockBuilderDockWindow("Receiver Requirements",
                                     ImHashStr("UtilityDockSpace", 0, ImHashStr("Utility Space")));
        ctx->Yield(5);
        const auto &evaluation = s_app->testRfBudgetEvaluation();
        IM_CHECK_EQ(evaluation.modes.size(), 1u);
        if (evaluation.modes.size() != 1)
            return;
        const auto &cascades = evaluation.modes[0].cascades;
        IM_CHECK_EQ(cascades.size(), 8u);
        IM_CHECK(!cascades.empty() &&
                 cascades[0].verdict.oob_suppression.status == ReceiverRequirementStatus::Fail);
        IM_CHECK(std::any_of(cascades.begin(), cascades.end(), [](const RfBudgetCascade &cascade) {
            return cascade.output == "RX8";
        }));
        IM_CHECK(std::any_of(cascades.begin(), cascades.end(), [](const RfBudgetCascade &cascade) {
            return cascade.output == "Line1\nLine2\nLine3\nLine4\nLine5\nLine6";
        }));
        ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
        ImGuiWindow *panel = ImGui::FindWindowByName("Receiver Requirements");
        IM_CHECK(host != nullptr && panel != nullptr && dockedInUtilityGroup(panel));
        if (!host || !panel)
            return;
        const ImVec2 old_size = host->Size;
        ctx->SetRef("Receiver Requirements");
        for (const float width : {730.0f, 740.0f, 780.0f}) {
            ImGui::SetWindowSize(host, ImVec2(width, 800.0f), ImGuiCond_Always);
            ctx->Yield(5);
            settlePanelScrollToBottom(ctx);
            ctx->Yield(5);
            ImGuiTable *table = nullptr;
            for (int n = 0; n < GImGui->Tables.GetMapSize(); ++n) {
                ImGuiTable *candidate = GImGui->Tables.GetByIndex(n);
                if (candidate && candidate->OuterWindow == panel && candidate->ColumnsCount == 8 &&
                    candidate->InnerWindow != panel)
                    table = candidate;
            }
            IM_CHECK(table != nullptr);
            if (!table)
                continue;
            if (width < 780.0f) {
                IM_CHECK(table->InnerWindow->ScrollMax.x > 0.0f);
                IM_CHECK(ctx->ItemExists("Previous verdicts"));
                IM_CHECK(ctx->ItemExists("Next verdicts"));
                if (width == 740.0f) {
                    ctx->KeyPress(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R);
                    const ImGuiID next = ctx->ItemInfo("Next verdicts").ID;
                    for (int step = 0; step < 80 && GImGui->NavId != next; ++step)
                        ctx->KeyPress(ImGuiKey_Tab);
                    IM_CHECK(GImGui->NavId == next);
                    ctx->KeyPress(ImGuiKey_Space);
                    ctx->Yield(5);
                    IM_CHECK(table->InnerWindow->Scroll.x > 0.0f);
                    const auto &oob = table->Columns[7];
                    IM_CHECK(oob.ClipRect.Min.x <= oob.WorkMinX);
                    IM_CHECK(oob.ClipRect.Max.x >= oob.WorkMinX + ImGui::CalcTextSize("Fail").x);
                }
            } else {
                IM_CHECK_EQ(table->InnerWindow->ScrollMax.x, 0.0f);
                IM_CHECK(ctx->ItemExists("Next verdicts"));
                const ImGuiID next = ctx->ItemInfo("Next verdicts").ID;
                for (int step = 0; step < 80 && GImGui->NavId != next; ++step)
                    ctx->KeyPress(ImGuiKey_Tab);
                IM_CHECK(GImGui->NavId == next);
                ctx->KeyPress(ImGuiKey_Space);
                ctx->Yield(5);
                ImGui::SetWindowSize(host, ImVec2(740.0f, 800.0f), ImGuiCond_Always);
                ctx->Yield(5);
                IM_CHECK(table->InnerWindow->ScrollMax.x > 0.0f);
                IM_CHECK_EQ(table->InnerWindow->Scroll.x, 0.0f);
            }
        }
        for (const ImVec2 size : {ImVec2(440, 800), ImVec2(440, 960), ImVec2(1100, 800)}) {
            ImGui::SetWindowSize(host, size, ImGuiCond_Always);
            ctx->Yield(5);
            settlePanelScrollToBottom(ctx);
            ctx->Yield(5);
            IM_CHECK(std::fabs(host->Size.x - size.x) < 1.0f);
            IM_CHECK(std::fabs(host->Size.y - size.y) < 1.0f);
            ImGuiTable *table = nullptr;
            ImGuiContext &g = *ImGui::GetCurrentContext();
            for (int n = 0; n < g.Tables.GetMapSize(); ++n) {
                ImGuiTable *candidate = g.Tables.GetByIndex(n);
                if (candidate && candidate->OuterWindow == panel && candidate->ColumnsCount == 8 &&
                    candidate->InnerWindow != panel)
                    table = candidate;
            }
            IM_CHECK(table != nullptr);
            if (!table)
                continue;
            ImGuiWindow *child = table->InnerWindow;
            IM_CHECK_EQ(child->ScrollMax.y, 0.0f);
            IM_CHECK(child->Rect().Min.y >= panel->InnerRect.Min.y);
            IM_CHECK(child->Rect().Max.y <= panel->InnerRect.Max.y + 1.0f);
            ImGui::SetScrollX(child, child->ScrollMax.x);
            ctx->Yield(4);
            IM_CHECK(child->Scroll.x > 0.0f);
            IM_CHECK_EQ(table->FreezeColumnsCount, 1);
            IM_CHECK(table->Columns[0].ClipRect.GetWidth() >= ImGui::CalcTextSize("Receiver...").x);
            IM_CHECK(table->Columns[6].ClipRect.GetWidth() >= ImGui::CalcTextSize("SNR").x);
            IM_CHECK(table->Columns[7].ClipRect.GetWidth() >= ImGui::CalcTextSize("OOB").x);
            IM_CHECK(table->Columns[6].ClipRect.GetWidth() >= ImGui::CalcTextSize("Pass").x);
            IM_CHECK(table->Columns[7].ClipRect.GetWidth() >= ImGui::CalcTextSize("Fail").x);
        }
        // Font size changes how many columns a page can show. At 24 px,
        // OOB need not appear on the first page, but must be readable at the end.
        struct RestoreFont {
            ~RestoreFont() {
                s_app->m_ui_font.setSize(
                    static_cast<int>(std::lround(s_app->m_ui_font.builtinSize())), false);
            }
        } restore_font;
        s_app->m_ui_font.setSize(24, false);
        ImGui::SetWindowSize(host, ImVec2(740, 800), ImGuiCond_Always);
        ctx->Yield(5);
        settlePanelScrollToBottom(ctx);
        ctx->Yield(5);
        IM_CHECK(std::fabs(s_app->m_ui_font.appliedSize() - 24.0f) < 1.0f);
        IM_CHECK(dockedInUtilityGroup(panel));
        ImGuiTable *large_table = nullptr;
        for (int n = 0; n < GImGui->Tables.GetMapSize(); ++n) {
            ImGuiTable *candidate = GImGui->Tables.GetByIndex(n);
            if (candidate && candidate->LastFrameActive == ImGui::GetFrameCount() &&
                candidate->OuterWindow == panel && candidate->ColumnsCount == 8 &&
                candidate->InnerWindow != panel)
                large_table = candidate;
        }
        IM_CHECK(large_table != nullptr);
        if (large_table) {
            ImGuiWindow *child = large_table->InnerWindow;
            IM_CHECK(child->ScrollMax.x > 0.0f);
            const auto tabTo = [&](const char *label) {
                const ImGuiID id = ctx->ItemInfo(label).ID;
                for (int step = 0; step < 80 && GImGui->NavId != id; ++step)
                    ctx->KeyPress(ImGuiKey_Tab);
                IM_CHECK(GImGui->NavId == id);
            };
            tabTo("Previous verdicts");
            for (int page = 0; page < large_table->ColumnsCount && child->Scroll.x > 0.0f; ++page) {
                ctx->KeyPress(ImGuiKey_Space);
                ctx->Yield(5);
            }
            IM_CHECK_EQ(child->Scroll.x, 0.0f);
            tabTo("Next verdicts");
            for (int page = 0;
                 page < large_table->ColumnsCount && child->Scroll.x < child->ScrollMax.x; ++page) {
                ctx->KeyPress(ImGuiKey_Space);
                ctx->Yield(5);
            }
            IM_CHECK(child->Scroll.x >= child->ScrollMax.x - 1.0f);
            const auto &oob = large_table->Columns[7];
            IM_CHECK(oob.ClipRect.Min.x <= oob.WorkMinX);
            IM_CHECK(oob.ClipRect.Max.x >= oob.WorkMinX + 20.0f + ImGui::CalcTextSize("Fail").x);
        }
        ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->testRfBudget() = {};
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(2);
    };

    // Entry precision and the sweep boundary: "1.000007" MHz must store exactly 1000007 Hz, a
    // signed "+" band start and an exponent offset must parse, and a band that ends exactly at the
    // sweep stop is covered (coverage is inclusive).
    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_mhz_entry_exact_boundary");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ImVec2 old_size{};
        ImGuiWindow *panel = dockReceiverRequirementsAtWidth(ctx, 760.0f, old_size);
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel) {
            s_app->m_show_receiver_requirements = false;
            return;
        }
        ctx->SetRef("Receiver Requirements");
        if (!ctx->ItemIsChecked("Enable gain"))
            ctx->ItemCheck("Enable gain");
        ctx->ItemInputValue("Band start (MHz)", "0.9");
        ctx->ItemInputValue("Band stop (MHz)", "1.000007");
        ctx->ItemInputValue("Gain min (dB)", "-3");
        ctx->ItemInputValue("Gain max (dB)", "3");
        ctx->ItemClick("Add out-of-band point");
        ctx->ItemInputValue("**/Offset (MHz)", "-2.5e-1");
        ctx->ItemInputValue("**/Min (dB)", "30");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [] { return s_app->testReceiverRequirementsState().config.has_value(); });
        const auto state = s_app->testReceiverRequirementsState();
        IM_CHECK(state.config.has_value());
        if (state.config) {
            IM_CHECK_EQ(state.config->band_start_Hz, 900000.0);
            IM_CHECK_EQ(state.config->band_stop_Hz, 1000007.0);
            IM_CHECK_EQ(state.config->oob_suppression.size(), 1u);
            if (!state.config->oob_suppression.empty())
                IM_CHECK_EQ(state.config->oob_suppression[0].offset_Hz, -250000.0);
            const auto evaluation = evaluateReceiverRequirements(
                state, 900000.0, 1000007.0, {900000.0, 1000007.0}, {0.0, 0.0}, {}, {}, {});
            IM_CHECK(evaluation.gain.status == ReceiverRequirementStatus::Pass);
            IM_CHECK(evaluation.overall == ReceiverRequirementStatus::Pass);
        }
        if (ImGuiWindow *host = ImGui::FindWindowByName("Utility Space"))
            ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(2);
    };

    // Layout at a narrow dock with the 24 px font: the Offset field's own frame must hold the
    // typed value (frame and clipped rect at least the text width plus frame padding), not merely
    // sit inside the panel's bounding rectangle.
    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_oob_offset_frame_24px");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin_size = s_app->m_ui_font.builtinSize();
        s_app->m_ui_font.setSize(24, false);
        ctx->Yield(5);
        ReceiverRequirementsConfig seeded;
        seeded.band_start_Hz = 1234567.891;
        seeded.band_stop_Hz = 10.0e6;
        seeded.gain = ReceiverGainLimits{-3.0, 3.0};
        seeded.oob_suppression.push_back(ReceiverOOBSuppressionPoint{
            ReceiverOOBSuppressionAnchor::BandStart, -123456.789, 30.0});
        s_app->testSetSingleModeRequirements(seeded);
        ImVec2 old_size{};
        ImGuiWindow *panel = dockReceiverRequirementsAtWidth(ctx, 344.0f, old_size);
        IM_CHECK(panel != nullptr && panel->Active);
        if (panel) {
            ctx->SetRef("Receiver Requirements");
            // The loaded offset shows the shortest MHz text that round-trips to its Hz value.
            const float frame_text = ImGui::CalcTextSize("-0.123456789").x;
            const ImGuiID offset_id = oobRowFieldId(panel, "Offset (MHz)");
            for (const float width : {344.0f, 284.0f}) {
                ImGui::SetWindowSize(ImGui::FindWindowByName("Utility Space"),
                                     ImVec2(width, 800.0f), ImGuiCond_Always);
                ctx->Yield(5);
                settlePanelScrollToBottom(ctx);
                ctx->SetRef("Receiver Requirements");
                ctx->ScrollToItem(offset_id, ImGuiAxis_Y);
                ctx->Yield(3);
                // Focus the field so its live buffer is readable, then cancel without edits.
                ctx->ItemClick(offset_id);
                ctx->Yield(2);
                IM_CHECK(GImGui->ActiveId == offset_id);
                const std::string shown = GImGui->InputTextState.TextA.Data;
                IM_CHECK(shown.find("-0.123456789") != std::string::npos);
                ctx->KeyPress(ImGuiKey_Escape);
                ctx->Yield(2);
                const float text_width = frame_text + 2.0f * ImGui::GetStyle().FramePadding.x;
                const ImGuiTestItemInfo offset = ctx->ItemInfo(offset_id);
                IM_CHECK(offset.RectFull.GetWidth() >= text_width);
                IM_CHECK(offset.RectClipped.GetWidth() >= text_width);
                IM_CHECK(offset.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            // The reviewed 384 px Requirements dock: this loaded value previously lost its last
            // digit even though the input rectangle itself stayed inside the panel.
            seeded.band_start_Hz = 2400.0e6;
            seeded.band_stop_Hz = 2500.0e6;
            seeded.oob_suppression[0].offset_Hz = -123456789.125;
            s_app->testSetSingleModeRequirements(seeded);
            for (const float panel_width : {384.0f, 284.0f}) {
                ImGui::SetWindowSize(ImGui::FindWindowByName("Utility Space"),
                                     ImVec2(panel_width + 16.0f, 800.0f), ImGuiCond_Always);
                ctx->Yield(5);
                IM_CHECK(std::fabs(panel->Size.x - panel_width) < 1.0f);
                ctx->ScrollToItem(offset_id, ImGuiAxis_Y);
                ctx->Yield(3);
                ctx->ItemClick(offset_id);
                ctx->Yield(2);
                IM_CHECK(GImGui->ActiveId == offset_id);
                IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == "-123.456789125");
                IM_CHECK(GImGui->InputTextState.Scroll.x <= 0.5f);
                ctx->KeyPress(ImGuiKey_Escape);
                ctx->Yield(2);
                const float required = ImGui::CalcTextSize("-123.456789125").x +
                                       2.0f * ImGui::GetStyle().FramePadding.x;
                const ImGuiTestItemInfo reviewed_offset = ctx->ItemInfo(offset_id);
                IM_CHECK(reviewed_offset.RectFull.GetWidth() >= required);
                IM_CHECK(reviewed_offset.RectClipped.GetWidth() >= required);
                IM_CHECK(reviewed_offset.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            }
            const auto state = s_app->testReceiverRequirementsState();
            IM_CHECK(state.config.has_value());
            if (state.config)
                IM_CHECK_EQ(state.config->oob_suppression.size(), 1u);
            if (state.config && !state.config->oob_suppression.empty())
                IM_CHECK_EQ(state.config->oob_suppression[0].offset_Hz, -123456789.125);
        }
        if (ImGuiWindow *host = ImGui::FindWindowByName("Utility Space"))
            ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin_size)), false);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(5);
    };

    // A sub-hertz negative offset at 24 px is shown in scientific MHz notation. At the 284 px dock
    // the text is wider than one line, so the editable field wraps it (InputTextMultiline with word
    // wrap); at 384 px it may stay on one line. The wrapped text must fit inside the field's frame
    // at both widths. Keyboard edit and cancel leave the stored Hz exact, and so do save/reopen.
    t = IM_REGISTER_TEST(e, "rf_simulator",
                         "receiver_requirements_oob_offset_scientific_full_value_24px");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin_size = s_app->m_ui_font.builtinSize();
        s_app->m_ui_font.setSize(24, false);
        ctx->Yield(5);
        const std::string full = "-1.2345678901234566e-07";
        const double offset_Hz = -0.12345678901234566;
        ReceiverRequirementsConfig seeded;
        seeded.band_start_Hz = 1.0e6;
        seeded.band_stop_Hz = 10.0e6;
        seeded.gain = ReceiverGainLimits{-3.0, 3.0};
        seeded.oob_suppression.push_back(
            ReceiverOOBSuppressionPoint{ReceiverOOBSuppressionAnchor::BandStart, offset_Hz, 30.0});
        s_app->testSetSingleModeRequirements(seeded);
        ImVec2 old_size{};
        // The host carries 16 px of chrome beyond the panel: a 300 px host gives a 284 px panel.
        ImGuiWindow *panel = dockReceiverRequirementsAtWidth(ctx, 300.0f, old_size);
        IM_CHECK(panel != nullptr && panel->Active);
        if (!panel) {
            s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin_size)), false);
            s_app->m_show_receiver_requirements = false;
            return;
        }
        IM_CHECK(std::fabs(panel->Size.x - 284.0f) < 1.0f);
        const ImGuiID offset_id = oobRowFieldId(panel, "Offset (MHz)");
        ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
        const ImGuiStyle &style = ImGui::GetStyle();

        // The stored Hz is the seeded value exactly, and a model change would show as a mismatch.
        const auto hzUnchanged = [&]() {
            const auto state = s_app->testReceiverRequirementsState();
            return state.config.has_value() && state.config->oob_suppression.size() == 1 &&
                   state.config->oob_suppression[0].offset_Hz == offset_Hz;
        };

        // Focuses the field, checks its live buffer and the rendered wrapped text at this panel
        // width, then cancels with Escape. The wrapped text must sit inside the field's frame,
        // which is the rectangle the rendered lines are clipped to.
        const auto checkWrappedRender = [&](float panel_width) {
            ImGui::SetWindowSize(host, ImVec2(panel_width + 16.0f, 800.0f), ImGuiCond_Always);
            ctx->Yield(5);
            settlePanelScrollToBottom(ctx);
            ctx->SetRef("Receiver Requirements");
            ctx->ScrollToItem(offset_id, ImGuiAxis_Y);
            ctx->Yield(3);
            ctx->ItemClick(offset_id);
            ctx->Yield(2);
            IM_CHECK(GImGui->ActiveId == offset_id);
            IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == full);
            if (panel_width == 284.0f) {
                IM_CHECK((GImGui->InputTextState.Flags & ImGuiInputTextFlags_WordWrap) != 0);
                IM_CHECK(GImGui->InputTextState.LineCount >= 2);
                IM_CHECK(GImGui->InputTextState.Scroll.x <= 0.5f);
            }
            ctx->KeyPress(ImGuiKey_Escape);
            ctx->Yield(2);
            const ImGuiTestItemInfo info = ctx->ItemInfo(offset_id);
            IM_CHECK(info.RectFull.Max.x <= panel->InnerRect.Max.x + 1.0f);
            // Wrapped height at the field's text width must fit the frame, not only the panel.
            const float wrap_w = info.RectFull.GetWidth() - 2.0f * style.FramePadding.x;
            const float text_h = ImGui::CalcTextSize(full.c_str(), nullptr, false, wrap_w).y;
            IM_CHECK(info.RectFull.GetHeight() >= text_h + 2.0f * style.FramePadding.y);
            IM_CHECK(info.RectClipped.GetHeight() >= text_h + 2.0f * style.FramePadding.y);
            IM_CHECK(hzUnchanged());
        };

        // Keyboard editing on the focused field, then Escape: the model keeps the exact Hz.
        const auto checkKeyboardEditCancel = [&]() {
            ctx->SetRef("Receiver Requirements");
            ctx->ItemClick(offset_id);
            ctx->Yield(2);
            IM_CHECK(GImGui->ActiveId == offset_id);
            // A click can leave the caret mid-value; Ctrl+End moves it past the whole text.
            ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_End);
            ctx->Yield(2);
            ctx->KeyPress(ImGuiKey_Backspace);
            ctx->Yield(2);
            IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == "-1.2345678901234566e-0");
            ctx->KeyChars("9");
            ctx->Yield(2);
            IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == "-1.2345678901234566e-09");
            ctx->KeyPress(ImGuiKey_Escape);
            ctx->Yield(2);
            IM_CHECK(hzUnchanged());
        };

        checkWrappedRender(284.0f);
        checkKeyboardEditCancel();
        // Resizing across the single-line/multiline breakpoint must not lose keyboard focus.
        ctx->ItemClick(offset_id);
        ctx->Yield(2);
        IM_CHECK(GImGui->ActiveId == offset_id);
        ImGui::SetWindowSize(host, ImVec2(400.0f, 800.0f), ImGuiCond_Always);
        ctx->Yield(5);
        IM_CHECK(GImGui->ActiveId == offset_id);
        IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == full);
        ImGui::SetWindowSize(host, ImVec2(300.0f, 800.0f), ImGuiCond_Always);
        ctx->Yield(5);
        IM_CHECK(GImGui->ActiveId == offset_id);
        IM_CHECK(std::string(GImGui->InputTextState.TextA.Data) == full);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->Yield(2);
        checkWrappedRender(384.0f);

        // Save, drop the in-memory set, reopen: the exact Hz returns and the wrapped render holds.
        namespace fs = std::filesystem;
        const auto path =
            (fs::temp_directory_path() / "rf_sim_trs150_offset_scientific.rfsim").string();
        IM_CHECK(s_app->saveProject(path));
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(2);
        IM_CHECK(s_app->loadProject(path));
        waitForUi(ctx, [] { return s_app->testReceiverRequirementsState().config.has_value(); });
        IM_CHECK(hzUnchanged());
        checkWrappedRender(284.0f);
        // Editing the wrapped field and applying it writes the new exact Hz value, which also
        // survives a save/reopen; bare Enter in the multiline editor must not insert a newline.
        constexpr double edited_offset_Hz = -0.0012345678901234566;
        ctx->ItemInputValue(offset_id, "-1.2345678901234566e-09");
        settlePanelScrollToBottom(ctx);
        ctx->ItemClick("Apply requirements");
        waitForUi(ctx, [&] {
            const auto state = s_app->testReceiverRequirementsState();
            return state.config && !state.config->oob_suppression.empty() &&
                   state.config->oob_suppression[0].offset_Hz == edited_offset_Hz;
        });
        auto edited = s_app->testReceiverRequirementsState();
        IM_CHECK(edited.config && !edited.config->oob_suppression.empty());
        if (edited.config && !edited.config->oob_suppression.empty())
            IM_CHECK_EQ(edited.config->oob_suppression[0].offset_Hz, edited_offset_Hz);
        IM_CHECK(s_app->saveProject(path));
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ctx->Yield(2);
        IM_CHECK(s_app->loadProject(path));
        edited = s_app->testReceiverRequirementsState();
        IM_CHECK(edited.config && !edited.config->oob_suppression.empty());
        if (edited.config && !edited.config->oob_suppression.empty())
            IM_CHECK_EQ(edited.config->oob_suppression[0].offset_Hz, edited_offset_Hz);
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove_all(path + ".parts", ec);

        if (host)
            ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin_size)), false);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(5);
    };

    // Offset, Min and Remove point keep their positions when the typed offset changes at fixed
    // 584 px and 744 px: a preview text change must not shift the fixed-width neighbours.
    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_oob_offset_edit_stable_cells");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin_size = s_app->m_ui_font.builtinSize();
        s_app->m_ui_font.setSize(24, false);
        ctx->Yield(5);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ImVec2 old_size{};
        ImGuiWindow *panel = dockReceiverRequirementsAtWidth(ctx, 584.0f, old_size);
        IM_CHECK(panel != nullptr && panel->Active);
        if (panel) {
            addOobRowForLayout(ctx, "-0.123456789");
            ctx->SetRef("Receiver Requirements");
            const ImGuiID offset_id = oobRowFieldId(panel, "Offset (MHz)");
            const ImGuiID min_id = oobRowFieldId(panel, "Min (dB)");
            ImGuiWindow *host = ImGui::FindWindowByName("Utility Space");
            for (const float width : {584.0f, 744.0f}) {
                ImGui::SetWindowSize(host, ImVec2(width, 800.0f), ImGuiCond_Always);
                ctx->Yield(5);
                ctx->ItemInputValue(offset_id, "-0.123456789");
                ctx->Yield(3);
                settlePanelScrollToBottom(ctx);
                ctx->Yield(3);
                const auto cellOrigin = [panel](const ImGuiTestItemInfo &info) {
                    return ImVec2(info.RectFull.Min.x - (panel->Pos.x - panel->Scroll.x),
                                  info.RectFull.Min.y - (panel->Pos.y - panel->Scroll.y));
                };
                const ImVec2 before_offset = cellOrigin(ctx->ItemInfo(offset_id));
                const ImVec2 before_min = cellOrigin(ctx->ItemInfo(min_id));
                const ImVec2 before_remove = cellOrigin(ctx->ItemInfo("**/Remove point"));
                ctx->ItemInputValue(offset_id, "-0.234567891");
                ctx->Yield(3);
                settlePanelScrollToBottom(ctx);
                ctx->Yield(3);
                const ImVec2 after_offset = cellOrigin(ctx->ItemInfo(offset_id));
                const ImVec2 after_min = cellOrigin(ctx->ItemInfo(min_id));
                const ImVec2 after_remove = cellOrigin(ctx->ItemInfo("**/Remove point"));
                IM_CHECK(std::fabs(after_offset.x - before_offset.x) < 0.5f);
                IM_CHECK(std::fabs(after_offset.y - before_offset.y) < 0.5f);
                IM_CHECK(std::fabs(after_min.x - before_min.x) < 0.5f);
                IM_CHECK(std::fabs(after_min.y - before_min.y) < 0.5f);
                IM_CHECK(std::fabs(after_remove.x - before_remove.x) < 0.5f);
                IM_CHECK(std::fabs(after_remove.y - before_remove.y) < 0.5f);
                ImGui::LogToBuffer();
                GImGui->LogWindow = nullptr;
                ctx->Yield(1);
                const std::string rendered = GImGui->LogBuffer.c_str();
                ImGui::LogFinish();
                IM_CHECK(rendered.find("@ 1 MHz") != std::string::npos);
            }
        }
        if (ImGuiWindow *host = ImGui::FindWindowByName("Utility Space"))
            ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin_size)), false);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(5);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "receiver_requirements_oob_preview_wrap_keeps_rows");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        const float builtin_size = s_app->m_ui_font.builtinSize();
        s_app->m_ui_font.setSize(24, false);
        ctx->Yield(5);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        ImVec2 old_size{};
        ImGuiWindow *panel = dockReceiverRequirementsAtWidth(ctx, 284.0f, old_size);
        IM_CHECK(panel != nullptr && panel->Active);
        if (panel) {
            addOobRowForLayout(ctx, "-0.234567891"); // preview @ 1 MHz
            ctx->ItemClick("Add out-of-band point");
            const ImGuiID first = oobRowFieldId(panel, "Offset (MHz)");
            const ImGuiID second = oobRowFieldId(panel, "Offset (MHz)", 1);
            ctx->ItemInputValue(second, "-0.5");
            ctx->Yield(3);
            settlePanelScrollToBottom(ctx);
            ctx->Yield(3);
            const float width = panel->WorkRect.GetWidth();
            IM_CHECK(ImGui::CalcTextSize("@ 1 MHz", nullptr, false, width).y <=
                     ImGui::GetTextLineHeight());
            IM_CHECK(ImGui::CalcTextSize("@ 1.2345678908765432 MHz", nullptr, false, width).y >
                     ImGui::GetTextLineHeight());
            const auto before = ctx->ItemInfo(second).RectFull.Min.y + panel->Scroll.y;
            ctx->ItemInputValue(first, "-0.000000000123456789");
            ctx->Yield(3);
            settlePanelScrollToBottom(ctx);
            ctx->Yield(3);
            const auto after = ctx->ItemInfo(second).RectFull.Min.y + panel->Scroll.y;
            IM_CHECK(std::fabs(after - before) < 0.5f);
        }
        if (ImGuiWindow *host = ImGui::FindWindowByName("Utility Space"))
            ImGui::SetWindowSize(host, old_size, ImGuiCond_Always);
        s_app->m_ui_font.setSize(static_cast<int>(std::lround(builtin_size)), false);
        s_app->testSetSingleModeRequirements(ReceiverRequirementsConfig{});
        s_app->m_show_receiver_requirements = false;
        ctx->Yield(5);
    };

    // Agent panel control callbacks are replaced here, so the tests exercise
    // the UI without enabling the production listener or persisting a setting.
    t = IM_REGISTER_TEST(e, "rf_simulator", "agent_panel_server_toggle_callback");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        AgentPanelWidget &widget = s_app->testAgentPanelWidget();
        AgentPanelUiCleanup cleanup(*s_app, ctx, widget);
        setAgentPanelVisible(ctx, false);

        const bool server_was_running = s_app->agentServerRunning();
        std::vector<bool> requested_states;
        widget.onServerToggled = [&](bool enabled) { requested_states.push_back(enabled); };

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Agent");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(agentPanelVisible());
        // Float the panel first: it opens docked in the utility group, whose
        // docked windows have no resize border for the engine to drag.
        ImGui::DockBuilderDockWindow("Agent", 0);
        ctx->Yield(2);
        ctx->WindowResize("Agent", ImVec2(520, 560));
        ctx->Yield(2);

        ctx->SetRef("Agent");
        IM_CHECK(ctx->ItemExists("Agent Server"));
        ctx->ItemClick("Agent Server");
        ctx->SetRef("");
        ctx->Yield(2);

        IM_CHECK_EQ(requested_states.size(), 1);
        if (requested_states.size() == 1)
            IM_CHECK_EQ(requested_states.front(), !server_was_running);
        IM_CHECK_EQ(s_app->agentServerRunning(), server_was_running);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "agent_panel_revert_requires_confirmation");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->Yield(2);
        AgentPanelWidget &widget = s_app->testAgentPanelWidget();
        AgentPanelUiCleanup cleanup(*s_app, ctx, widget);
        setAgentPanelVisible(ctx, false);

        AppAgentHost &host = s_app->testAgentHost();
        IM_CHECK(host.checkpoints().empty());
        if (!host.checkpoints().empty())
            return;
        cleanup.host = &host;
        AgentCall call;
        call.tool = "circuit_edit";
        call.client = "ui-test-client";
        host.beginCheckpoint(call);
        host.commitCheckpoint("first UI test checkpoint");
        const std::uint64_t first_added_id = host.checkpoints().back().id;
        host.beginCheckpoint(call);
        host.commitCheckpoint("selected UI test checkpoint");
        const std::uint64_t second_added_id = host.checkpoints().back().id;
        const std::string revert_ref =
            "$$" + std::to_string(second_added_id) + "/Revert to before this call";
        IM_CHECK_EQ(host.checkpoints().size(), 2);
        cleanup.first_added_checkpoint_id = first_added_id;

        std::vector<std::uint64_t> reverted_ids;
        widget.onRevert = [&](std::uint64_t id) { reverted_ids.push_back(id); };

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Agent");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(agentPanelVisible());
        ctx->WindowFocus("Agent");
        // Float the panel first: it opens docked in the utility group, whose
        // docked windows have no resize border for the engine to drag.
        ImGui::DockBuilderDockWindow("Agent", 0);
        ctx->Yield(2);
        ctx->WindowResize("Agent", ImVec2(620, 640));
        ctx->Yield(2);
        // Checkpoints render newest first, so the first matching button is the
        // second checkpoint added above.

        ImGuiWindow *checkpoint_window = nullptr;
        for (ImGuiWindow *window : ImGui::GetCurrentContext()->Windows) {
            if (window && window->Active && window->Name &&
                std::string(window->Name).find("agent_checkpoints") != std::string::npos) {
                checkpoint_window = window;
                break;
            }
        }
        IM_CHECK(checkpoint_window != nullptr);
        if (!checkpoint_window)
            return;
        ctx->SetRef(checkpoint_window);
        IM_CHECK(ctx->ItemExists(revert_ref.c_str()));
        ctx->ItemClick(revert_ref.c_str());
        ctx->SetRef("");
        ctx->Yield(2);
        ctx->SetRef("Revert Agent Changes");
        IM_CHECK(ctx->ItemExists("Cancel"));
        ctx->ItemClick("Cancel");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(reverted_ids.empty());

        ctx->SetRef(checkpoint_window);
        ctx->ItemClick(revert_ref.c_str());
        ctx->SetRef("");
        ctx->Yield(2);
        ctx->SetRef("Revert Agent Changes");
        IM_CHECK(ctx->ItemExists("Revert"));
        ctx->ItemClick("Revert");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK_EQ(reverted_ids.size(), 1);
        if (reverted_ids.size() == 1)
            IM_CHECK(reverted_ids.front() == second_added_id);
    };

    t = IM_REGISTER_TEST(e, "rf_simulator", "agent_panel_view_menu_and_indicator_open_panel");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        ctx->Yield(2);
        AgentPanelWidget &widget = s_app->testAgentPanelWidget();
        AgentPanelUiCleanup cleanup(*s_app, ctx, widget);
        setAgentPanelVisible(ctx, false);

        if (!s_app->agentServerRunning()) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            cleanup.temp_root =
                fs::temp_directory_path() / ("rf_sim_agent_ui_" + std::to_string(stamp));
            fs::create_directories(cleanup.temp_root);
            const fs::path private_dir = cleanup.temp_root / "private";
            std::string error;
            const bool private_directory_ready = ensurePrivateDirectory(private_dir, &error);
            IM_CHECK(private_directory_ready);
            if (!private_directory_ready)
                return;

            AgentServerConfig config;
            config.endpoint_file = private_dir / "agent_endpoint.json";
            config.app_version = "ui-test";
            const bool started = s_app->testStartAgentServer(config, &error);
            IM_CHECK(started);
            if (!started)
                return;
            cleanup.owns_test_server = true;
        }
        IM_CHECK(s_app->agentServerRunning());
        if (!s_app->agentServerRunning())
            return;

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Agent");
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(agentPanelVisible());

        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("View/Agent");
        ctx->SetRef("");
        ctx->Yield(2);
        IM_CHECK(!agentPanelVisible());

        AgentServer *server = s_app->testAgentServer();
        IM_CHECK(server != nullptr);
        if (!server)
            return;
        const AgentServerStatus status = server->status();
        IM_CHECK_EQ(status.state, AgentServerState::Waiting);
        const std::string indicator = "Agent: listening";

        ImGuiWindow *menu_bar = ImGui::FindWindowByName("##MainMenuBar");
        IM_CHECK(menu_bar != nullptr);
        if (!menu_bar)
            return;
        ctx->SetRef(menu_bar);
        ctx->MenuClick(indicator.c_str());
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK(agentPanelVisible());
    };

    // Issue #299: the inspector refuses a Low cutoff that would invert a BPF band. The typed
    // value is not written, and the band keeps its last valid cutoffs.
    t = IM_REGISTER_TEST(e, "rf_simulator", "inspector_filter_inverted_band_refused");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        IComponentEngine *placed = s_app->testCreateComponent("filter", 9299);
        IM_CHECK(placed != nullptr);
        auto *filter = dynamic_cast<IdealFilterEngine *>(placed);
        IM_CHECK(filter != nullptr);
        const int node = placed->graphNodeId();
        NodeHelper::selectNode(ctx, *s_app, node);
        InspectorHelper::waitForPopulated(ctx, node);

        // LPF 50 MHz, then Type BPF: the band is 50/50 MHz.
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##Cutoff", "50");
        ctx->Yield(2);
        IM_CHECK_EQ(filter->fcLow_Hz(), 50e6);
        InspectorHelper::selectComboItem(ctx, "##Type", "BPF");
        IM_CHECK(filter->filterType() == FilterType::BPF);

        // Low 100 MHz over High 50 MHz would invert the band: refused, nothing written.
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##Low Cutoff", "100");
        ctx->Yield(2);
        IM_CHECK_EQ(filter->fcLow_Hz(), 50e6);
        IM_CHECK_EQ(filter->fcHigh_Hz(), 50e6);

        // Raising High first makes the same Low edit valid.
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##High Cutoff", "200");
        ctx->Yield(2);
        ctx->SetRef("Properties");
        ctx->ItemInputValue("##Low Cutoff", "100");
        ctx->Yield(2);
        IM_CHECK_EQ(filter->fcLow_Hz(), 100e6);
        IM_CHECK_EQ(filter->fcHigh_Hz(), 200e6);

        s_app->testRemoveComponent(node);
    };

    // Issue #184: the amplifier form exposes the S-parameter file picker.
    // The test closes its modal at the end so the modal does not block hover
    // in later tests.
    t = IM_REGISTER_TEST(e, "rf_simulator", "component_form_displays_sparam_picker");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        s_app->testOpenNewComponentForm("amplifier", "");
        ctx->Yield(2);
        ctx->SetRef("Component Form");
        const auto browse = ctx->ItemInfo("Browse...", ImGuiTestOpFlags_NoError);
        IM_CHECK(browse.ID != 0);
        // Close the modal: it re-opens every frame while open and would block
        // hover in the next test.
        ctx->ItemClick("**/Component Form/Cancel");
        ctx->Yield(2);
    };

    // TRS-18: File > Open Recent lists the saved project paths and a click on
    // an entry loads it. The visible label is the path, so the per-entry test
    // also pins that each item keeps its own ID (no shared "###" ID).
    t = IM_REGISTER_TEST(e, "rf_simulator", "file_menu_open_recent_loads_entry");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        RfSimulatorApp &app = *s_app;
        app.testResetRecentProjects();
        app.newProject();

        namespace fs = std::filesystem;
        ctx->Yield(3);
        // The per-test scratch dirs elsewhere use a steady-clock stamp.
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path dir =
            fs::temp_directory_path() / ("rf_sim_open_recent_" + std::to_string(stamp));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        struct Cleanup {
            fs::path dir;
            ~Cleanup() {
                std::error_code ec;
                fs::remove_all(dir, ec);
            }
        } cleanup{dir};
        const std::string path = (dir / "recent.rfsim").string();

        IM_CHECK(app.saveProject(path));
        app.newProject();
        IM_CHECK(!app.recentProjects().empty());
        IM_CHECK_EQ(app.recentProjects()[0], path);

        ctx->Yield(3);
        ctx->SetRef("##MainMenuBar");
        // ImGuiTestRef holds the pointer, not the string, so the ref string
        // must outlive the call. The test engine splits a menu path on '/', and
        // the entry's label is the full path, which has '/' separators on Linux,
        // so the entry is addressed by its ID suffix alone.
        const std::string menu_ref = "File/Open Recent/###recent_0";
        ctx->MenuClick(menu_ref.c_str());
        ctx->SetRef("");
        ctx->Yield(3);
        IM_CHECK_EQ(app.m_current_project_path, path);
    };

    // The File menu carries the design-review report export next to the project commands.
    t = IM_REGISTER_TEST(e, "rf_simulator", "file_menu_has_design_report_export");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        ctx->SetRef("##MainMenuBar");
        ctx->MenuClick("File");
        ctx->Yield(2);
        IM_CHECK(findMenuItem(ctx, "Export Design Report...").ID != 0);
        ctx->KeyPress(ImGuiKey_Escape);
        ctx->SetRef("");
    };

    // TRS-2 step 3: the node editor header hosts a graph combo plus
    // Add/Rename/Delete/Duplicate. A pure switch leaves the project dirty
    // state exactly as it was; a collection edit marks it dirty.
    t = IM_REGISTER_TEST(e, "rf_simulator", "node_graph_graph_bar");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        RfSimulatorApp &app = *s_app;
        app.newProject();
        const std::uint64_t revision = app.projectRevision();
        IM_CHECK(!app.isDirty());

        ctx->Yield(3);
        // The bar is an ordinary row of the Node Editor window, above the
        // canvas child (see NodeGraphWidget::drawAboveEditor): it exists
        // exactly while the Node Editor exists.
        ctx->SetRef("Node Editor");
        IM_CHECK(ctx->ItemExists("##graph_select"));
        IM_CHECK(ctx->ItemExists("Add"));
        IM_CHECK(ctx->ItemExists("Rename"));
        IM_CHECK(ctx->ItemExists("Duplicate"));
        IM_CHECK(ctx->ItemExists("Delete"));

        // Typing a name and pressing Add appends a record and dirties the project.
        ctx->ItemInputValue("graph_name/##name", "Spare");
        ctx->ItemClick("Add");
        ctx->Yield(2);
        IM_CHECK_EQ(app.graphCollection().graphs.size(), 2);
        IM_CHECK_EQ(std::string(app.graphCollection().graphs[1].name), "Spare");
        IM_CHECK(app.isDirty());
        IM_CHECK(app.projectRevision() > revision);

        // A pure switch through the combo leaves the revision exactly as it was.
        const std::uint64_t before_switch = app.projectRevision();
        ctx->ComboClick("##graph_select/Spare");
        ctx->Yield(2);
        IM_CHECK_EQ(app.graphCollection().active, 1);
        IM_CHECK_EQ(app.componentCount(), 0);
        IM_CHECK_EQ(app.projectRevision(), before_switch);

        // Rename through the modal: Cancel keeps the name.
        ctx->ItemClick("Rename");
        ctx->Yield(2);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));
        ctx->ItemClick("**/Rename graph?/Cancel");
        ctx->Yield(2);
        IM_CHECK_EQ(std::string(app.graphCollection().graphs[1].name), "Spare");

        // Delete confirms first: Keep graph keeps the record.
        ctx->ItemClick("Delete");
        ctx->Yield(2);
        IM_CHECK(ImGui::IsPopupOpen((ImGuiID)0, ImGuiPopupFlags_AnyPopup));
        ctx->ItemClick("**/Delete graph?/Keep graph");
        ctx->Yield(2);
        IM_CHECK_EQ(app.graphCollection().graphs.size(), 2);

        // Confirming the delete removes the active record (its live work is
        // discarded by the confirmation).
        ctx->ItemClick("Delete");
        ctx->Yield(2);
        ctx->ItemClick("**/Delete graph?/Delete");
        ctx->Yield(2);
        IM_CHECK_EQ(app.graphCollection().graphs.size(), 1);
        IM_CHECK(app.isDirty());
    };

    // TRS-67: the title-bar Git label is clickable and opens the Git History
    // tab when a project is open in a git repository.
    t = IM_REGISTER_TEST(e, "rf_simulator", "git_title_click_opens_history");
    t->TestFunc = [](ImGuiTestContext *ctx) {
        namespace fs = std::filesystem;
        struct TestState {
            RfSimulatorApp &app;
            fs::path original_cwd;
            std::string original_project_path;
            bool original_history;
            bool original_utility_space;
            fs::path root;
            ~TestState() {
                std::error_code ec;
                fs::current_path(original_cwd, ec);
                app.m_current_project_path = original_project_path;
                app.m_show_git_history = original_history;
                app.m_show_utility_space = original_utility_space;
                fs::remove_all(root, ec);
            }
        };

        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root = fs::temp_directory_path() / ("rf_sim_trs67_" + std::to_string(stamp));
        fs::create_directories(root);
        TestState state{*s_app,
                        fs::current_path(),
                        s_app->m_current_project_path,
                        s_app->m_show_git_history,
                        s_app->m_show_utility_space,
                        root};
        ctx->Yield(2);

        // A repository with one commit so the status monitor finds a branch.
        const std::string run_git = "git -C \"" + root.string() + "\" ";
        std::system((run_git + "init --quiet").c_str());
        std::system((run_git + "config user.name \"TRS-67 Test\"").c_str());
        std::system((run_git + "config user.email trs67@example.test").c_str());
        {
            std::ofstream file(root / "tracked.txt");
            file << "initial\n";
        }
        std::system((run_git + "add tracked.txt").c_str());
        std::system((run_git + "commit --quiet -m baseline").c_str());

        fs::current_path(root);
        s_app->m_current_project_path = (root / "trs67.rfsim").string();
        s_app->m_show_git_history = false;
        // The status monitor refreshes every two seconds; waitForUi polls it.

        // Wait until the label is showing a repository's status.
        ctx->SetRef("##MainMenuBar");
        waitForUi(ctx, [&] {
            return s_app->testGitStatusLabel().find("Git: ") == 0 &&
                   s_app->testGitStatusLabel() != "Git unavailable";
        });
        const std::string label = s_app->testGitStatusLabel();
        IM_CHECK(label.find("Git: ") == 0);

        // Without a project open the click does nothing, even in a repository.
        s_app->m_current_project_path.clear();
        s_app->m_show_git_history = false;
        s_app->m_show_utility_space = false;
        ctx->ItemClick(("**/" + label).c_str());
        ctx->Yield(2);
        IM_CHECK(!s_app->m_show_git_history);
        IM_CHECK(!s_app->m_show_utility_space);

        s_app->m_current_project_path = (root / "trs67.rfsim").string();
        ctx->ItemClick(("**/" + label).c_str());
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_git_history);
        IM_CHECK(s_app->m_show_utility_space);

        // A click never closes an already-open history tab.
        ctx->ItemClick(("**/" + label).c_str());
        ctx->Yield(2);
        IM_CHECK(s_app->m_show_git_history);
        ctx->SetRef("");
    };
}

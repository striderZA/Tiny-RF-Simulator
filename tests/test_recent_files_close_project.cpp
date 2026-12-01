// TRS-18: coverage for File > Open Recent and File > Close Project.
//
// The recent list is SessionState session state: a successful save or load
// moves the path to the front of a de-duplicated, at-most-10 list, and the
// list survives into a fresh app instance (a fresh app is a new process, the
// SessionState default, so the round trip reads the real persistence path).
// Close Project resets to untitled and clears the save path, so a later
// Ctrl+S can never reach the previous file (the issue #113 stale-save-target
// rule; ctrlS() mirrors the dispatch in draw_ui()).
//
// Standalone executable (not part of the main `tests` binary): constructing
// RfSimulatorApp writes the shared exe-relative app.ini, so it must run
// serially, and the MinGW-w64 toolchain silently drops TEST_CASE
// registrations beyond a ceiling in tests.exe.
#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace {

struct ImGuiFixture {
    ImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~ImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

struct TempTree {
    fs::path dir;
    explicit TempTree(const char *stem) {
        static std::mt19937_64 rng{std::random_device{}()};
        const auto suffix = std::to_string(rng());
        dir = fs::temp_directory_path() / ("rf_recent_close_" + std::string(stem) + "_" + suffix);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempTree() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path file(const std::string &name) const { return dir / name; }
};

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Mirrors the Ctrl+S dispatch in RfSimulatorApp::draw_ui(): with a current
// path it saves there, otherwise Save As would open. A test asserts the
// previous file's bytes survive the call.
void ctrlS(RfSimulatorApp &app) {
    if (!app.m_current_project_path.empty())
        app.saveProject(app.m_current_project_path);
}

} // namespace

// ---------------------------------------------------------------------------
// noteRecentProject de-duplicates and re-orders; saveProject and loadProject
// feed it on success.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture, "Open Recent keeps the last saved and loaded projects",
                 "[recent_files][project]") {
    TempTree tree("recent");
    const auto a = tree.file("a.rfsim");
    const auto b = tree.file("b.rfsim");

    RfSimulatorApp app;
    app.testResetRecentProjects();
    REQUIRE(app.recentProjects().empty());

    REQUIRE(app.saveProject(a.string()));
    REQUIRE(app.recentProjects().size() == 1);
    REQUIRE(app.recentProjects()[0] == a.string());

    REQUIRE(app.saveProject(b.string()));
    REQUIRE(app.recentProjects().size() == 2);
    REQUIRE(app.recentProjects()[0] == b.string());
    REQUIRE(app.recentProjects()[1] == a.string());

    // Re-saving a moves it back to the front without a duplicate.
    REQUIRE(app.saveProject(a.string()));
    REQUIRE(app.recentProjects().size() == 2);
    REQUIRE(app.recentProjects()[0] == a.string());
    REQUIRE(app.recentProjects()[1] == b.string());

    // Loading moves the loaded file to the front too.
    REQUIRE(app.loadProject(b.string()));
    REQUIRE(app.recentProjects().size() == 2);
    REQUIRE(app.recentProjects()[0] == b.string());
}

// ---------------------------------------------------------------------------
// The list survives a restart: a fresh app instance reads the persisted list.
// The per-process temp tag keeps other tests' writes out of this read.
// Windows only: SessionState persists there alone; elsewhere the list is not
// stored (like test_session_state).
// ---------------------------------------------------------------------------
#ifdef _WIN32
TEST_CASE_METHOD(ImGuiFixture, "Open Recent persists across app restarts",
                 "[recent_files][project]") {
    TempTree tree("persist");
    const auto p = tree.file("p.rfsim");
    {
        RfSimulatorApp seed;
        REQUIRE(seed.saveProject(p.string()));
    }

    RfSimulatorApp app;
    REQUIRE_FALSE(app.recentProjects().empty());
    REQUIRE(app.recentProjects()[0] == p.string());
}
#endif // _WIN32

// ---------------------------------------------------------------------------
// More than kMaxRecentProjects saves keep the newest kMaxRecentProjects.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture, "Open Recent holds at most kMaxRecentProjects paths",
                 "[recent_files][project]") {
    TempTree tree("trim");
    RfSimulatorApp app;
    app.testResetRecentProjects();
    for (int i = 0; i < 12; ++i) {
        const auto path = tree.file("p" + std::to_string(i) + ".rfsim");
        REQUIRE(app.saveProject(path.string()));
    }
    REQUIRE(app.recentProjects().size() == RfSimulatorApp::kMaxRecentProjects);
    REQUIRE(app.recentProjects()[0] == tree.file("p11.rfsim").string());
    REQUIRE(app.recentProjects().back() == tree.file("p2.rfsim").string());
}

// ---------------------------------------------------------------------------
// A dead path (a file that no longer exists) is pruned from the recent list
// when a click loads it, so it does not stay clickable forever. The failed
// load leaves the live circuit intact (issue #113: no path reset on a clean
// file-open failure), so nothing else moves.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture, "a dead Open Recent path is pruned when clicked",
                 "[recent_files][project]") {
    TempTree tree("prune");
    RfSimulatorApp app;
    app.testResetRecentProjects();
    const auto live = tree.file("live.rfsim");
    const auto dead = tree.file("dead.rfsim");

    REQUIRE(app.saveProject(dead.string()));
    REQUIRE(app.saveProject(live.string()));
    REQUIRE(app.recentProjects().size() == 2);
    // The list entry outlives the file: remove it from disk so the click hits
    // a genuinely missing project file.
    std::error_code ec;
    fs::remove(dead, ec);
    REQUIRE_FALSE(fs::exists(dead));

    app.newProject();
    REQUIRE_FALSE(app.loadRecentProject(dead.string()));
    REQUIRE(app.recentProjects().size() == 1);
    REQUIRE(app.recentProjects()[0] == live.string());
    REQUIRE(app.m_current_project_path.empty()); // live circuit untouched
    REQUIRE(app.componentCount() == 0);
    REQUIRE_FALSE(app.isDirty());

    // The pruned entry is also gone after a restart (Windows persistence).
#ifdef _WIN32
    RfSimulatorApp restarted;
    REQUIRE(restarted.recentProjects().size() == 1);
    REQUIRE(restarted.recentProjects()[0] == live.string());
#endif
}

// ---------------------------------------------------------------------------
// Close Project returns to untitled and drops the save path, so a later
// Ctrl+S cannot write the previous file (issue #113 policy).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture, "Close Project resets to untitled and clears the save target",
                 "[close_project][project]") {
    TempTree tree("close");
    const auto old_path = tree.file("old.rfsim");

    RfSimulatorApp app;
    app.testResetRecentProjects();
    REQUIRE(app.saveProject(old_path.string()));
    REQUIRE(app.testCreateComponent("generator", 100) != nullptr);
    REQUIRE(app.isDirty());

    app.closeProject();
    REQUIRE(app.m_current_project_path.empty());
    REQUIRE(app.componentCount() == 0);
    REQUIRE_FALSE(app.isDirty());

    const std::string old_bytes = readText(old_path);
    REQUIRE_FALSE(old_bytes.empty());
    ctrlS(app); // no path -> would open Save As; must not touch old.rfsim
    REQUIRE(readText(old_path) == old_bytes);
}

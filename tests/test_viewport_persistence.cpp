// TRS-102: the node-graph viewport (canvas pan) persists per project and per
// graph in SessionState [Viewport], never in the project file and never in the
// revision. The seed app's scope exit mirrors src/main.cpp: the global ImNodes
// context is destroyed before ~RfSimulatorApp(), so persisting must read the
// widget's pan cache and must never call ImNodes.
//
// Windows only: SessionState persists there alone, so on POSIX the feature is
// a no-op and there is nothing to assert (like test_recent_files_close_project).
#ifdef _WIN32

#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>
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
        dir = fs::temp_directory_path() / ("rf_viewport_" + std::string(stem) + "_" + suffix);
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

} // namespace

// Acceptance: pan, restart, pan restored; no project bytes and no revision
// change. The explicit DestroyContext before the seed leaves scope reproduces
// src/main.cpp's teardown order, so a destructor that touched ImNodes would
// crash this test.
TEST_CASE_METHOD(ImGuiFixture, "node graph pan persists across app restarts",
                 "[viewport][project]") {
    TempTree tree("viewport");
    const auto p = tree.file("p.rfsim");
    {
        RfSimulatorApp seed;
        REQUIRE(seed.saveProject(p.string()));
        const auto revision = seed.projectRevision();
        seed.testGraphWidget().setPanning(ImVec2(120.0f, -40.0f));
        CHECK(seed.projectRevision() == revision); // pan is not an edit
        CHECK_FALSE(seed.isDirty());
        ImNodes::DestroyContext(); // src/main.cpp destroys before ~RfSimulatorApp
    } // the destructor must persist from the cache alone
    ImNodes::CreateContext();

    const std::string bytes = readText(p);
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(p.string()));
        // restoreViewportPan() set the widget's editor context, so this reads
        // the restored value, not a foreign context's.
        const ImVec2 pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 120.0f);
        CHECK(pan.y == -40.0f);
        CHECK(readText(p) == bytes); // project bytes untouched
        CHECK_FALSE(app.isDirty());  // viewport hooks never mark dirty
    }
}

// Per graph: each record keeps its own entry under the same project path. The
// seed loads its own save once so the collection holds a real "Main" record
// (a fresh app's collection is empty until then).
TEST_CASE_METHOD(ImGuiFixture, "each graph keeps its own pan", "[viewport][project]") {
    TempTree tree("graphs");
    const auto p = tree.file("p.rfsim");
    {
        RfSimulatorApp seed;
        REQUIRE(seed.saveProject(p.string()));
        REQUIRE(seed.loadProject(p.string()));
        seed.testGraphWidget().setPanning(ImVec2(10.0f, 20.0f)); // Main
        REQUIRE(seed.addGraph("Second"));
        REQUIRE(seed.switchGraph(1)); // saves (p,Main); (p,Second) has no entry yet
        seed.testGraphWidget().setPanning(ImVec2(300.0f, -50.0f));
        REQUIRE(seed.saveProject(p.string())); // writes (p,Second) under the active record
    }
    ImNodes::CreateContext();
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(p.string())); // v2 file, active = Second
        ImVec2 pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 300.0f);
        CHECK(pan.y == -50.0f);
        REQUIRE(app.switchGraph(0));
        pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 10.0f);
        CHECK(pan.y == 20.0f);
    }
}

// Save As re-keys: the adopted path restores on its own entry, and the old
// path keeps its entry (both keys stay independently readable).
TEST_CASE_METHOD(ImGuiFixture, "Save As re-keys the viewport", "[viewport][project]") {
    TempTree tree("rekey");
    const auto p = tree.file("p.rfsim");
    const auto q = tree.file("q.rfsim");
    {
        RfSimulatorApp seed;
        REQUIRE(seed.saveProject(p.string()));
        seed.testGraphWidget().setPanning(ImVec2(120.0f, -40.0f));
        REQUIRE(seed.saveProject(q.string()));
    }
    ImNodes::CreateContext();
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(q.string()));
        ImVec2 pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 120.0f);
        CHECK(pan.y == -40.0f);
        // A different live pan, then the old path: its entry still restores.
        app.testGraphWidget().setPanning(ImVec2(7.0f, 7.0f));
        REQUIRE(app.loadProject(p.string()));
        pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 120.0f);
        CHECK(pan.y == -40.0f);
    }
}

// Save As moves the whole collection to the new path: every graph's stored
// pan follows, not just the active one's — switchGraph clears the save path
// and forces Save As, so this is the normal multi-graph flow.
TEST_CASE_METHOD(ImGuiFixture, "Save As carries every graph's pan to the new path",
                 "[viewport][project]") {
    TempTree tree("migrate");
    const auto p = tree.file("p.rfsim");
    const auto q = tree.file("q.rfsim");
    {
        RfSimulatorApp seed;
        REQUIRE(seed.saveProject(p.string()));
        REQUIRE(seed.loadProject(p.string()));
        seed.testGraphWidget().setPanning(ImVec2(10.0f, 20.0f)); // Main
        REQUIRE(seed.addGraph("Second"));
        REQUIRE(seed.switchGraph(1)); // (p,Main) = 10,20 written here
        seed.testGraphWidget().setPanning(ImVec2(300.0f, -50.0f));
        REQUIRE(seed.saveProject(q.string())); // Save As: both entries move to q
    }
    ImNodes::CreateContext();
    {
        RfSimulatorApp app;
        REQUIRE(app.loadProject(q.string())); // active = Second
        ImVec2 pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 300.0f);
        CHECK(pan.y == -50.0f);
        REQUIRE(app.switchGraph(0)); // Main's entry must have migrated to q
        pan = ImNodes::EditorContextGetPanning();
        CHECK(pan.x == 10.0f);
        CHECK(pan.y == 20.0f);
    }
}

#endif // _WIN32

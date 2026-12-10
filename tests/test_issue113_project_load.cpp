// Regression coverage for issue #113: a failed project load must not leave the
// previous file as the Ctrl+S save target, invalid `window_state`/`graph_state`
// fields must be rejected before any reset (so a corrupt optional scalar never
// discards the live project), and a failed save must leave the original file
// byte-identical (temp + rename).
//
// Built in the test_project group, not the main `tests` binary; these cases must
// actually run on every CI platform.
#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "project_file_test_support.h"
#include "signal_generator_engine.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ImGuiFixture_test_issue113_project_load {
    ImGuiFixture_test_issue113_project_load() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_issue113_project_load() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// Owns a unique temp directory per test; the random suffix keeps parallel
// CTest *processes* from colliding (a per-process counter alone would not).
struct TempTree_test_issue113_project_load {
    fs::path dir;
    explicit TempTree_test_issue113_project_load(const char *stem) {
        static std::mt19937_64 rng{std::random_device{}()};
        const auto suffix = std::to_string(rng());
        dir = fs::temp_directory_path() / ("rf_issue113_" + std::string(stem) + "_" + suffix);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempTree_test_issue113_project_load() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path file(const std::string &name) const { return dir / name; }
};

void writeText(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

void writeJson(const fs::path &path, const nlohmann::json &j) { writeText(path, j.dump(2)); }

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool hasErrorLogContaining(const std::string &text) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error && entry.message.find(text) != std::string::npos)
            return true;
    return false;
}

// Mirrors the Ctrl+S dispatch in `RfSimulatorApp::draw_ui()`: with a current
// path it saves there, otherwise it would fall through to Save As. Tests use
// this to prove a stale path can no longer reach the previous file.
void ctrlS(RfSimulatorApp &app) {
    if (!app.m_current_project_path.empty())
        app.saveProject(app.m_current_project_path);
}

} // namespace

// ---------------------------------------------------------------------------
// A wrong-shaped top-level section fails the load and resets, so the previous
// file must be dropped as the save target; a subsequent Ctrl+S cannot reach it.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue113_project_load,
                 "Issue #113: section-shape load failure clears the previous save target",
                 "[issue113][project]") {
    TempTree_test_issue113_project_load tree("path");
    const auto old_path = tree.file("old.rfsim");

    RfSimulatorApp app;
    app.saveProject(old_path.string());
    REQUIRE(app.m_current_project_path == old_path.string());
    const std::string old_bytes = readText(old_path);
    REQUIRE_FALSE(old_bytes.empty());

    const auto check_reset = [&](const std::string &name, const std::string &body,
                                 const std::string &expected_diagnostic) {
        REQUIRE(app.loadProject(old_path.string()));
        CHECK(app.testProjectOperationNoticeAt(ImGui::GetTime()) == "Project opened.");
        REQUIRE(app.m_current_project_path == old_path.string());
        REQUIRE_FALSE(app.isDirty());

        LoggerCore::instance().clear();
        const auto corrupt = tree.file(name);
        writeText(corrupt, body);
        REQUIRE_FALSE(app.loadProject(corrupt.string()));
        const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
        CHECK(notice.find("Open failed; project reset") == 0);
        if (!expected_diagnostic.empty()) {
            CHECK(notice.find(expected_diagnostic) != std::string::npos);
            CHECK(hasErrorLogContaining(expected_diagnostic));
        }

        REQUIRE(app.componentCount() == 0);
        REQUIRE(app.m_current_project_path.empty());
        REQUIRE(app.isDirty());
        ctrlS(app); // no path -> would open Save As; must not touch old.rfsim
        REQUIRE(readText(old_path) == old_bytes);
    };

    SECTION("components is not an array") {
        check_reset("components.rfsim", R"({"components": 5})", "must be an array");
    }
    SECTION("window_state section is not an object") {
        check_reset("window.rfsim", R"({"window_state": 5})", {});
    }
    SECTION("graph_state section is not an object") {
        check_reset("graph.rfsim", R"({"graph_state": []})", "must be an object");
    }
}

// ---------------------------------------------------------------------------
// A field-level invalid scalar is rejected *before* reset, so the live project
// — and the current save path — are left completely untouched: the boolean set
// by the prior valid load survives, and the counter keeps its value instead of
// wrapping through get<int>() or being reset to a default.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue113_project_load,
                 "Issue #113: invalid window/graph scalar is rejected without mutating the project",
                 "[issue113][project]") {
    TempTree_test_issue113_project_load tree("guard");
    const auto base = tree.file("base.rfsim");
    {
        RfSimulatorApp seed;
        seed.newProject();
        seed.testCreateComponent("generator", 10001);
        seed.saveProject(base.string());
    }
    // Non-default singleton values so the assertions can tell "untouched" from
    // "reset/defaulted".
    auto base_json = project_file_test_support::readSavedDocument(base);
    base_json["window_state"]["log"] = false;
    base_json["graph_state"]["next_component_id"] = 777;
    writeJson(base, base_json);

    RfSimulatorApp app;
    app.loadProject(base.string());
    REQUIRE(app.componentCount() == 1);
    REQUIRE(app.m_current_project_path == base.string());
    REQUIRE_FALSE(app.isDirty());

    const auto check_rejected = [&](const std::string &name, const std::string &body,
                                    const std::string &expected_diagnostic) {
        LoggerCore::instance().clear();
        const auto malformed = tree.file(name);
        writeText(malformed, body);
        REQUIRE_FALSE(app.loadProject(malformed.string()));
        const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
        CHECK(notice.find("Open failed; current project kept: ") == 0);
        CHECK(notice.find(expected_diagnostic) != std::string::npos);
        CHECK(hasErrorLogContaining(expected_diagnostic));

        // Rejected: path/project/dirty unchanged (no reset, no partial restore).
        REQUIRE(app.m_current_project_path == base.string());
        REQUIRE_FALSE(app.isDirty());
        REQUIRE(app.componentCount() == 1);

        // Observe the live values through the serializer: both must still be
        // the ones set by the valid load.
        const auto probe = tree.file(name + ".probe.rfsim");
        app.saveProject(probe.string());
        const auto j = project_file_test_support::readSavedDocument(probe);
        REQUIRE(j["window_state"]["log"].get<bool>() == false);
        REQUIRE(j["graph_state"]["next_component_id"].get<int>() == 777);
    };
    SECTION("non-boolean window flag") {
        check_rejected("bad_window.rfsim", R"({"window_state": {"log": 1}})", "must be a boolean");
    }
    SECTION("oversized next_component_id") {
        check_rejected("bad_graph.rfsim", R"({"graph_state": {"next_component_id": 4294967296}})",
                       "non-negative integer");
    }
    SECTION("fractional next_component_id") {
        check_rejected("frac_graph.rfsim", R"({"graph_state": {"next_component_id": 1.5}})",
                       "non-negative integer");
    }
}

// ---------------------------------------------------------------------------
// A save that cannot complete must leave the previous file byte-identical:
// save() serializes to a sibling "<path>.tmp" and only renames on success.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue113_project_load,
                 "Issue #113: a failed save leaves the original file byte-identical",
                 "[issue113][project]") {
    TempTree_test_issue113_project_load tree("atomic");
    const auto target = tree.file("project.rfsim");
    const std::string original = R"({"marker": "original"})";
    writeText(target, original);

    RfSimulatorApp app;

    // Establish a real "previous file" first, so the failed save's refusal to
    // adopt the new path is observable rather than trivially true on a fresh
    // app (issue #77/#113).
    const auto previous = tree.file("previous.rfsim");
    app.saveProject(previous.string());
    REQUIRE(app.m_current_project_path == previous.string());
    REQUIRE_FALSE(app.isDirty());

    // Block the documented sibling temp path with a directory so the temp
    // write cannot start; this reproduces a failed save deterministically on
    // every platform (an ofstream cannot open a directory for writing).
    const auto temp = fs::path(target.string() + ".tmp");
    fs::create_directory(temp);

    app.testMakeDirty();
    app.saveProject(target.string());

    REQUIRE(app.isDirty());
    REQUIRE(app.m_current_project_path == previous.string());
    REQUIRE(readText(target) == original);

    // Unblocking the temp path lets the retry succeed, replacing the target
    // and leaving no temp file behind (issue #77's retry contract).
    std::error_code ec;
    fs::remove(temp, ec);
    app.saveProject(target.string());

    REQUIRE_FALSE(app.isDirty());
    REQUIRE(app.m_current_project_path == target.string());
    REQUIRE_FALSE(fs::exists(temp));
    REQUIRE(readText(target) != original);
}

// ---------------------------------------------------------------------------
// A section-shape failure resets the project and drops its path, so the
// project-local extension roots must follow it: `ExtensionManager` is re-scanned
// against the CWD ("no project open") instead of leaving the destroyed
// project's tools/data packs active under the now-untitled project.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue113_project_load,
                 "Issue #113: a section-shape load failure re-roots extensions at the CWD",
                 "[issue113][project]") {
    // Two directories: the previous project's extension root must actually
    // change, so the corrupt file cannot live beside the good one.
    TempTree_test_issue113_project_load old_tree("ext_old");
    TempTree_test_issue113_project_load corrupt_tree("ext_corrupt");

    const auto old_path = old_tree.file("old.rfsim");
    {
        RfSimulatorApp seed;
        seed.saveProject(old_path.string());
    }

    RfSimulatorApp app;
    app.loadProject(old_path.string());
    REQUIRE(app.m_current_project_path == old_path.string());
    const auto old_root = fs::weakly_canonical(old_tree.dir / "rf-sim-extensions");
    REQUIRE(app.testExtensionManager().projectExtensionRoot() == old_root);

    const auto corrupt = corrupt_tree.file("corrupt.rfsim");
    writeText(corrupt, R"({"components": 5})");
    app.loadProject(corrupt.string());

    REQUIRE(app.m_current_project_path.empty());
    REQUIRE(app.componentCount() == 0);
    const auto cwd_root = fs::weakly_canonical(fs::current_path() / "rf-sim-extensions");
    REQUIRE(app.testExtensionManager().projectExtensionRoot() == cwd_root);
}

// A malformed low saved counter must not undo the IDs consumed while rebuilding
// this project. The serialized runtime counter lets the test inspect that value
// without adding another application test accessor.
TEST_CASE_METHOD(ImGuiFixture_test_issue113_project_load,
                 "Issue #113: a low saved ID counter does not collide with restored components",
                 "[issue113][project]") {
    TempTree_test_issue113_project_load tree("id_counter");
    const auto source = tree.file("source.rfsim");
    {
        RfSimulatorApp seed;
        seed.newProject();
        REQUIRE(seed.testCreateComponent("generator", 100) != nullptr);
        REQUIRE(seed.testCreateComponent("amplifier", 101) != nullptr);
        REQUIRE(seed.testCreateComponent("generator", 102) != nullptr);
        seed.saveProject(source.string());
    }

    auto low_counter_project = project_file_test_support::readSavedDocument(source);
    low_counter_project["graph_state"]["next_component_id"] = 100;
    const auto low_counter = tree.file("low_counter.rfsim");
    writeJson(low_counter, low_counter_project);

    RfSimulatorApp app;
    app.loadProject(low_counter.string());
    REQUIRE(app.componentCount() == 3);

    std::vector<int> restored_ids;
    int max_restored_id = 0;
    for (IComponentEngine *component : app.testComponents().all()) {
        REQUIRE(component != nullptr);
        restored_ids.push_back(component->id());
        max_restored_id = std::max(max_restored_id, component->id());
    }
    REQUIRE(restored_ids.size() == 3);

    const auto counter_snapshot = tree.file("after_load.rfsim");
    app.saveProject(counter_snapshot.string());
    const int next_component_id = project_file_test_support::readSavedDocument(
                                      counter_snapshot)["graph_state"]["next_component_id"]
                                      .get<int>();
    CHECK(next_component_id > max_restored_id);

    IComponentEngine *created = app.testCreateComponent("generator", next_component_id);
    REQUIRE(created != nullptr);
    CHECK(std::find(restored_ids.begin(), restored_ids.end(), created->id()) == restored_ids.end());
}

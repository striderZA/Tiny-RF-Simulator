// Regression coverage for issue #77: a failed project save (unwritable target
// path) must not clear the app's dirty state or replace the current project
// path, so the user keeps the chance to retry instead of losing track of
// unsaved changes. `ProjectSerializer::save()` reports open/write/flush/close
// failures to the caller and `RfSimulatorApp::saveProject()` acts on the
// result; successful saves still adopt the path, clear dirty state, and
// round-trip.
//
// Built in the test_project group, not the main `tests` binary; these cases must
// actually run on every CI platform.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

struct ImGuiFixture_test_issue77_save_failure {
    ImGuiFixture_test_issue77_save_failure() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(480.0f, 360.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~ImGuiFixture_test_issue77_save_failure() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// RAII guard for temp project files: removes the file on scope exit so an
// assertion failure unwinding the test never leaks issue77_*.rfsim.
struct TempFile_test_issue77_save_failure {
    fs::path path;
    std::string str() const { return path.string(); }
    ~TempFile_test_issue77_save_failure() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

// Unique temp path per call so parallel test processes don't collide.
TempFile_test_issue77_save_failure uniqueTempFile(const char *stem) {
    static unsigned sequence = 0;
    return TempFile_test_issue77_save_failure{
        fs::temp_directory_path() / (std::string(stem) + std::to_string(++sequence) + ".rfsim")};
}

// A path whose parent directory does not exist: opening the ofstream fails on
// every platform, deterministically reproducing a failed save.
fs::path unwritablePath(const char *stem) {
    static unsigned sequence = 0;
    return fs::temp_directory_path() / (std::string(stem) + std::to_string(++sequence)) /
           "project.rfsim";
}

} // namespace

// ---------------------------------------------------------------------------
// Failed save: project stays dirty and the current path is preserved.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Failed save keeps project dirty and preserves the current path",
                 "[issue77][project]") {
    const auto good = uniqueTempFile("issue77_good");
    const auto good2 = uniqueTempFile("issue77_good2");
    const auto bad = unwritablePath("issue77_missing_parent");

    RfSimulatorApp app;

    REQUIRE(app.saveProject(good.str()));
    CHECK(app.testProjectOperationNoticeAt(ImGui::GetTime()) == "Project saved.");
    REQUIRE_FALSE(app.isDirty());
    REQUIRE(app.m_current_project_path == good.str());

    // A failed save (unwritable target) must leave both untouched.
    app.testMakeDirty();
    REQUIRE(app.isDirty());
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(bad.string()));
    const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
    CHECK(notice.find("Save failed: ") == 0);
    const auto &entries = LoggerCore::instance().entries();
    const auto diagnostic =
        std::find_if(entries.rbegin(), entries.rend(),
                     [](const LogEntry &entry) { return entry.level != Level::Info; });
    REQUIRE(diagnostic != entries.rend());
    const std::size_t excerpt_start =
        diagnostic->message.size() > 40 ? diagnostic->message.size() - 40 : 0;
    CHECK(notice.find(diagnostic->message.substr(excerpt_start)) != std::string::npos);
    REQUIRE(app.isDirty());
    REQUIRE(app.m_current_project_path == good.str());
    REQUIRE_FALSE(fs::exists(bad));

    // A later successful save still clears dirty state and adopts the path.
    app.saveProject(good2.str());
    REQUIRE_FALSE(app.isDirty());
    REQUIRE(app.m_current_project_path == good2.str());
}

// ---------------------------------------------------------------------------
// Successful save after a failed save still round-trips: the failure handling
// must not disturb the success path (the retried write loads back cleanly).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Successful save after a failed save still round-trips", "[issue77][project]") {
    const auto good = uniqueTempFile("issue77_good3");
    const auto bad = unwritablePath("issue77_missing_parent_c");
    {
        RfSimulatorApp app;
        app.testMakeDirty();
        app.saveProject(bad.string());
        REQUIRE(app.isDirty());
        REQUIRE(app.m_current_project_path.empty());

        // The retry succeeds and produces a loadable file.
        app.saveProject(good.str());
        REQUIRE_FALSE(app.isDirty());
        REQUIRE(app.m_current_project_path == good.str());
        REQUIRE(fs::exists(good.path));
    }
    {
        // The success path is unchanged: the written file loads back cleanly.
        RfSimulatorApp reload;
        reload.loadProject(good.str());
        REQUIRE_FALSE(reload.isDirty());
        REQUIRE(reload.componentCount() == 2); // default gen + amp
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Clean Save As failure leaves the existing project clean", "[issue77][project]") {
    const auto good = uniqueTempFile("issue77_clean_good");
    const auto bad = unwritablePath("issue77_clean_saveas");
    RfSimulatorApp app;
    REQUIRE(app.saveProject(good.str()));
    REQUIRE_FALSE(app.isDirty());

    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(bad.string()));
    CHECK_FALSE(app.isDirty());
    CHECK(app.m_current_project_path == good.str());
    CHECK(app.testProjectOperationNoticeAt(ImGui::GetTime()).find("Save failed: ") == 0);
}

#ifdef _WIN32
TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Save notice keeps the primary error when temp cleanup also fails",
                 "[issue77][project]") {
    struct DeleteBlocker {
        HANDLE handle = INVALID_HANDLE_VALUE;
        void close() {
            if (handle != INVALID_HANDLE_VALUE) {
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
            }
        }
        ~DeleteBlocker() { close(); }
    } blocker;
    struct ResetHooks {
        ~ResetHooks() { ProjectSerializer::testHooks() = {}; }
    } reset_hooks;

    const auto target = uniqueTempFile("issue77_primary_error");
    RfSimulatorApp app;
    REQUIRE(app.saveProject(target.str()));
    app.testMakeDirty();
    LoggerCore::instance().clear();
    ProjectSerializer::testHooks().failRename = [] { return true; };
    ProjectSerializer::testHooks().beforeFailureCleanup = [&](const fs::path &temp) {
        blocker.handle = CreateFileW(temp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    };

    REQUIRE_FALSE(app.saveProject(target.str()));
    REQUIRE(blocker.handle != INVALID_HANDLE_VALUE);
    const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
    CHECK(notice.find("Save failed: ") == 0);
    CHECK(notice.find("Input/output error") != std::string::npos);

    const auto &entries = LoggerCore::instance().entries();
    const auto hasError = [&](const std::string &text) {
        return std::any_of(entries.begin(), entries.end(), [&](const LogEntry &entry) {
            return entry.level == Level::Error && entry.message.find(text) != std::string::npos;
        });
    };
    CHECK(hasError("Failed to replace project file"));
    CHECK(hasError("Could not reopen project temp file"));
    CHECK(app.isDirty());
    CHECK(app.m_current_project_path == target.str());

    blocker.close();
    std::error_code ec;
    fs::path temp = target.path;
    temp += ".tmp";
    fs::remove(temp, ec);
}
#endif

TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Project save outcome renders when Node Editor is hidden", "[project][ui]") {
    const auto bad = unwritablePath("issue77_hidden_editor");
    RfSimulatorApp app;
    app.m_show_tutorial_first_run_prompt = false;
    app.m_show_node_editor = false;
    app.m_show_properties = false;
    app.m_show_spectrum = false;
    app.m_show_log = false;
    app.m_show_utility_space = false;
    app.testMakeDirty();
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(bad.string()));
    const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
    REQUIRE(notice.find("Save failed") != std::string::npos);
    const auto &entries = LoggerCore::instance().entries();
    const auto diagnostic =
        std::find_if(entries.rbegin(), entries.rend(),
                     [](const LogEntry &entry) { return entry.level != Level::Info; });
    REQUIRE(diagnostic != entries.rend());
    const std::size_t excerpt_start =
        diagnostic->message.size() > 24 ? diagnostic->message.size() - 24 : 0;
    CHECK(notice.find(diagnostic->message.substr(excerpt_start)) != std::string::npos);
    CHECK(app.testGraphWidget().noticeAt(ImGui::GetTime()).empty());

    ImGui::NewFrame();
    app.draw_ui();
    ImGui::Render();

    ImGuiViewport *viewport = ImGui::GetMainViewport();
    const ImDrawList *foreground = ImGui::GetForegroundDrawList(viewport);
    REQUIRE(foreground != nullptr);
    const std::size_t visible_characters =
        static_cast<std::size_t>(std::count_if(notice.begin(), notice.end(), [](unsigned char ch) {
            return ch != ' ' && (ch & 0xC0) != 0x80;
        }));
    CHECK(foreground->VtxBuffer.Size >= static_cast<int>(visible_characters * 4 + 4));

    ImVec2 vertex_min(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
    ImVec2 vertex_max(viewport->Pos.x, viewport->Pos.y);
    for (const ImDrawVert &vertex : foreground->VtxBuffer) {
        vertex_min.x = std::min(vertex_min.x, vertex.pos.x);
        vertex_min.y = std::min(vertex_min.y, vertex.pos.y);
        vertex_max.x = std::max(vertex_max.x, vertex.pos.x);
        vertex_max.y = std::max(vertex_max.y, vertex.pos.y);
    }
    CHECK(vertex_min.x >= viewport->Pos.x);
    CHECK(vertex_min.y >= viewport->Pos.y);
    CHECK(vertex_max.x <= viewport->Pos.x + viewport->Size.x);
    CHECK(vertex_max.y <= viewport->Pos.y + viewport->Size.y);
}

// ---------------------------------------------------------------------------
// Failed first save ("Save As" with no prior path): nothing is adopted and
// the project stays dirty, so Ctrl+S keeps offering the dialog instead of
// silently retargeting a path that was never written.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_issue77_save_failure,
                 "Failed save without a current path leaves the project dirty and untitled",
                 "[issue77][project]") {
    const auto bad = unwritablePath("issue77_missing_parent_b");

    RfSimulatorApp app;
    REQUIRE(app.m_current_project_path.empty());

    app.testMakeDirty();
    app.saveProject(bad.string());

    REQUIRE(app.isDirty());
    REQUIRE(app.m_current_project_path.empty());
    REQUIRE_FALSE(fs::exists(bad));
}

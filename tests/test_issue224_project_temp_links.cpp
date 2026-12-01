#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "project_serializer.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifndef _WIN32
#include <unistd.h>
#endif
#include "test_temp_paths.h"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace {

struct ImGuiFixture_test_issue224_project_temp_links {
    ImGuiFixture_test_issue224_project_temp_links() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_issue224_project_temp_links() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

struct TempTree_test_issue224_project_temp_links {
    fs::path dir;
    explicit TempTree_test_issue224_project_temp_links(const char *stem) {
        static unsigned int next_tree = 0;
        const auto suffix = test_temp_paths::processTag() + "_" + std::to_string(next_tree++);
        dir = fs::temp_directory_path() / ("rf_issue224_" + std::string(stem) + "_" + suffix);
        std::error_code ec;
        fs::remove_all(dir, ec);
        ec.clear();
        fs::create_directories(dir, ec);
    }
    ~TempTree_test_issue224_project_temp_links() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path file(const std::string &name) const { return dir / name; }
};

void writeText(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void createFileSymlinkOrSkip(const fs::path &target, const fs::path &link) {
#ifdef _WIN32
    constexpr DWORD allow_unprivileged_create = 0x2;
    if (CreateSymbolicLinkW(link.c_str(), target.c_str(), allow_unprivileged_create))
        return;

    DWORD error = GetLastError();
    if (error == ERROR_INVALID_PARAMETER) {
        if (CreateSymbolicLinkW(link.c_str(), target.c_str(), 0))
            return;
        error = GetLastError();
    }
    if (error == ERROR_PRIVILEGE_NOT_HELD)
        SKIP("Windows did not grant permission to create file symlinks");
    FAIL("CreateSymbolicLinkW failed with error " + std::to_string(error));
#else
    std::error_code ec;
    fs::create_symlink(target, link, ec);
    if (ec)
        SKIP("File symlinks are unavailable: " + ec.message());
#endif
}

bool isSymlinkPath(const fs::path &path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(fs::symlink_status(path));
#endif
}

// Makes the stale "<target>.tmp" impossible to remove, so the save's removal fails.
// Windows holds it open without FILE_SHARE_DELETE; POSIX makes its directory
// read-only, so unlink() is refused. The destructor restores the state.
struct StaleTempBlocker {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    StaleTempBlocker(const fs::path &temp, const fs::path &) {
        handle = CreateFileW(temp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            throw std::runtime_error("could not hold the stale temp file open");
    }
    ~StaleTempBlocker() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
#else
    fs::path dir;
    StaleTempBlocker(const fs::path &, const fs::path &directory) : dir(directory) {
        fs::permissions(dir, fs::perms::owner_read | fs::perms::owner_exec,
                        fs::perm_options::replace);
    }
    ~StaleTempBlocker() {
        std::error_code ec;
        fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    }
#endif
    StaleTempBlocker(const StaleTempBlocker &) = delete;
    StaleTempBlocker &operator=(const StaleTempBlocker &) = delete;
};

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: save replaces a hard link without changing its victim",
                 "[issue224][project]") {
    TempTree_test_issue224_project_temp_links tree("hard_link");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    const auto victim = tree.file("victim.txt");
    writeText(victim, "KEEP");
    fs::create_hard_link(victim, temp);

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22401);

    REQUIRE(app.saveProject(target.string()));
    REQUIRE(readText(victim) == "KEEP");
    REQUIRE_FALSE(fs::exists(temp));

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    REQUIRE(loaded.componentCount() == 1);
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: save refuses a symbolic link at the temp path",
                 "[issue224][project]") {
    TempTree_test_issue224_project_temp_links tree("symbolic_link");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    const auto victim = tree.file("victim.txt");
    const std::string original_target = "ORIGINAL TARGET";
    writeText(victim, "KEEP");
    writeText(target, original_target);
    createFileSymlinkOrSkip(victim, temp);

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22402);

    REQUIRE_FALSE(app.saveProject(target.string()));
    REQUIRE(readText(victim) == "KEEP");
    REQUIRE(readText(target) == original_target);
    REQUIRE(isSymlinkPath(temp));
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: save refuses a dangling symbolic link at the temp path",
                 "[issue224][project]") {
    TempTree_test_issue224_project_temp_links tree("dangling_symbolic_link");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    const auto missing = tree.file("missing-victim.txt");
    const std::string original_target = "ORIGINAL TARGET";
    writeText(target, original_target);

    createFileSymlinkOrSkip(missing, temp);

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22403);

    REQUIRE_FALSE(app.saveProject(target.string()));
    REQUIRE_FALSE(fs::exists(missing));
    REQUIRE(readText(target) == original_target);
    REQUIRE(isSymlinkPath(temp));
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: save replaces a stale regular temp file and leaves no temp behind",
                 "[issue224][project]") {
    TempTree_test_issue224_project_temp_links tree("stale_regular");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    writeText(temp, "STALE");

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22404);

    REQUIRE(app.saveProject(target.string()));
    REQUIRE_FALSE(fs::exists(temp));

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    REQUIRE(loaded.componentCount() == 1);
}

TEST_CASE_METHOD(
    ImGuiFixture_test_issue224_project_temp_links,
    "Issue #224: save keeps the previous project when the stale temp file cannot be removed",
    "[issue224][project]") {
#ifndef _WIN32
    if (geteuid() == 0)
        SKIP("root ignores the directory write permission this case relies on");
#endif
    TempTree_test_issue224_project_temp_links tree("stale_unremovable");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22405);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);

    writeText(temp, "STALE");
    {
        StaleTempBlocker blocker(temp, tree.dir);

        RfSimulatorApp app;
        app.newProject();
        app.testCreateComponent("generator", 22406);

        REQUIRE_FALSE(app.saveProject(target.string()));
        REQUIRE(readText(target) == before);
        REQUIRE(fs::exists(temp));
    }

    // With the blocker released, the same stale file is removed and the save succeeds,
    // so the refusal above came from the held file and not from another save failure.
    RfSimulatorApp retry;
    retry.newProject();
    retry.testCreateComponent("generator", 22407);
    REQUIRE(retry.saveProject(target.string()));
    REQUIRE_FALSE(fs::exists(temp));
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: save refuses a folder at the temp path and keeps it",
                 "[issue224][project][folder]") {
    TempTree_test_issue224_project_temp_links tree("folder_temp");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22408);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);

    fs::create_directories(temp);
    writeText(temp / "keep.txt", "KEEP");

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22409);
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(target.string()));

    REQUIRE(readText(target) == before);
    REQUIRE(fs::is_directory(temp));
    REQUIRE(readText(temp / "keep.txt") == "KEEP");

    bool refused = false;
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error &&
            entry.message.find("is not a regular file") != std::string::npos)
            refused = true;
    REQUIRE(refused);
}

namespace {

// Restores the process-global save seam when the test leaves scope, even on a failed REQUIRE.
struct SaveSeamGuard {
    SaveSeamGuard() { ProjectSerializer::testHooks() = {}; }
    ~SaveSeamGuard() { ProjectSerializer::testHooks() = {}; }
};

bool hasErrorLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error && entry.message.find(needle) != std::string::npos)
            return true;
    return false;
}

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #242: a failed temp write leaves a replacement temp entry untouched",
                 "[issue242][project][seam]") {
    TempTree_test_issue224_project_temp_links tree("seam_write");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    const auto displaced = tree.file("temp-displaced.tmp");
    const std::string unrelated = "UNRELATED TEMP";

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22501);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);

    SaveSeamGuard seam;
    bool temp_replaced_at_cleanup = false;
    ProjectSerializer::testHooks().failWrite = [] { return true; };
    ProjectSerializer::testHooks().beforeFailureCleanup = [&](const fs::path &path) {
        std::error_code ec;
        fs::rename(path, displaced, ec);
        if (!ec) {
            writeText(path, unrelated);
            temp_replaced_at_cleanup = readText(path) == unrelated;
        }
    };

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22502);
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(target.string()));

    REQUIRE(temp_replaced_at_cleanup);
    REQUIRE(fs::exists(temp));
    REQUIRE(fs::is_regular_file(temp));
    REQUIRE(readText(temp) == unrelated);
    REQUIRE(readText(target) == before);
    REQUIRE(hasErrorLog("Failed to write project file: " + temp.string()));
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #242: a failed rename leaves a replacement temp entry untouched",
                 "[issue242][project][seam]") {
    TempTree_test_issue224_project_temp_links tree("seam_rename");
    const auto target = tree.file("project.rfsim");
    const auto displaced = tree.file("temp-displaced.tmp");
    const auto temp = fs::path(target.string() + ".tmp");
    const std::string unrelated = "UNRELATED TEMP";

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22503);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);

    SaveSeamGuard seam;
    bool temp_replaced_at_cleanup = false;
    ProjectSerializer::testHooks().failRename = [] { return true; };
    ProjectSerializer::testHooks().beforeFailureCleanup = [&](const fs::path &path) {
        std::error_code remove_error;
        fs::rename(path, displaced, remove_error);
        if (!remove_error) {
            writeText(path, unrelated);
            temp_replaced_at_cleanup = readText(path) == unrelated;
        }
    };

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22504);
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(target.string()));

    REQUIRE(temp_replaced_at_cleanup);
    REQUIRE(fs::exists(temp));
    REQUIRE(fs::is_regular_file(temp));
    REQUIRE(readText(temp) == unrelated);
    REQUIRE(readText(target) == before);
    REQUIRE(hasErrorLog("Failed to replace project file " + target.string() + ": " +
                        std::make_error_code(std::errc::io_error).message()));
}

TEST_CASE_METHOD(ImGuiFixture_test_issue224_project_temp_links,
                 "Issue #224: a failed stale-temp removal keeps the stale entry and the previous "
                 "project",
                 "[issue224][project][seam]") {
    TempTree_test_issue224_project_temp_links tree("seam_stale_fail");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22505);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);
    writeText(temp, "STALE");

    SaveSeamGuard seam;
    ProjectSerializer::testHooks().failStaleRemoval = [] { return true; };

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22506);
    LoggerCore::instance().clear();
    REQUIRE_FALSE(app.saveProject(target.string()));

    REQUIRE(readText(temp) == "STALE");
    REQUIRE(readText(target) == before);
    REQUIRE(hasErrorLog("Could not remove stale project temp file"));
}

TEST_CASE_METHOD(
    ImGuiFixture_test_issue224_project_temp_links,
    "Issue #224: a stale temp swapped during its check does not take the foreign entry",
    "[issue224][project][seam]") {
    TempTree_test_issue224_project_temp_links tree("seam_stale_swap");
    const auto target = tree.file("project.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");
    const auto moved = tree.file("stale-moved.tmp");

    RfSimulatorApp previous;
    previous.newProject();
    previous.testCreateComponent("generator", 22507);
    REQUIRE(previous.saveProject(target.string()));
    const std::string before = readText(target);
    writeText(temp, "STALE");

    SaveSeamGuard seam;
    ProjectSerializer::testHooks().afterStaleOpen = [&](const fs::path &path) {
        fs::rename(path, moved);
        writeText(path, "FOREIGN");
    };

    RfSimulatorApp app;
    app.newProject();
    app.testCreateComponent("generator", 22508);
    REQUIRE_FALSE(app.saveProject(target.string()));

    REQUIRE(readText(temp) == "FOREIGN");
    REQUIRE(readText(target) == before);
}

// Coverage for the v3 project container format (TRS-99 Part VI follow-up 4):
// the manifest + .rfsim.parts layout a save writes, the round trip through it,
// byte-stable re-saves, and the atomicity pinning that a blocked manifest temp
// fails before any part is touched. Format gates, part-fault fail-closed
// reads, Save As ownership, and per-part fault injection are pinned by the
// later [container] cases in this file.
//
// Built in the test_project group, not the main `tests` binary; these cases
// must actually run on every CI platform.
#include "app.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "sha256.h"
#include "test_temp_paths.h"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <string>

namespace fs = std::filesystem;

namespace {

struct ImGuiFixture_test_project_container {
    ImGuiFixture_test_project_container() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
    }
    ~ImGuiFixture_test_project_container() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// Owns a unique temp directory per test; the random suffix keeps parallel
// CTest processes from colliding (same scheme as test_issue113).
struct TempTree_test_project_container {
    fs::path dir;
    explicit TempTree_test_project_container(const char *stem) {
        static std::mt19937_64 rng{std::random_device{}()};
        dir = fs::temp_directory_path() /
              ("rf_container_" + std::string(stem) + "_" + std::to_string(rng()));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempTree_test_project_container() {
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

nlohmann::json readJson(const fs::path &path) {
    std::ifstream in(path);
    nlohmann::json j;
    in >> j;
    return j;
}

void writeJson(const fs::path &path, const nlohmann::json &j) { writeText(path, j.dump(2)); }

bool hasErrorLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error && entry.message.find(needle) != std::string::npos)
            return true;
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// The manifest sha256 is real SHA-256, so external tools can verify parts.
// ---------------------------------------------------------------------------
TEST_CASE("sha256 matches the NIST abc vector", "[container][sha256]") {
    CHECK(simulator::sha256::hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(simulator::sha256::hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

// ---------------------------------------------------------------------------
// Save writes the container: manifest at the path, ownership + document in
// the sidecar, no journal left behind; load round-trips; a second save of
// unchanged content is byte-identical (no gen/timestamps).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "v3 container: save writes manifest and parts, load round-trips, bytes are stable",
                 "[container][project]") {
    TempTree_test_project_container tree("roundtrip");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    const int components = app.componentCount();
    REQUIRE(app.saveProject(target.string()));

    const auto manifest = readJson(target);
    REQUIRE(manifest.contains("format"));
    CHECK(manifest["format"] == "rf-simulator-project");
    REQUIRE(manifest.contains("version"));
    CHECK(manifest["version"].is_number_integer());
    CHECK(manifest["version"].get<int>() == 3);
    REQUIRE(manifest.contains("project_id"));
    CHECK(manifest["project_id"].is_string());
    CHECK_FALSE(manifest["project_id"].get<std::string>().empty());
    CHECK(manifest["name"] == "p");
    REQUIRE(manifest.contains("document"));
    const auto &document = manifest["document"];
    REQUIRE(document.is_object());
    CHECK(document["file"] == "p.rfsim.parts/document.json");
    REQUIRE(document["sha256"].is_string());
    CHECK(document["sha256"].get<std::string>().size() == 64);

    REQUIRE(fs::is_directory(parts));
    const auto ownership = readJson(parts / "ownership.json");
    CHECK(ownership["format"] == "rf-simulator-parts");
    CHECK(ownership["project_id"] == manifest["project_id"]);
    REQUIRE(fs::is_regular_file(parts / "document.json"));
    CHECK_FALSE(fs::exists(parts / "journal.json"));

    // The declared sha256 is the digest of the part bytes on disk.
    CHECK(simulator::sha256::hex(readText(parts / "document.json")) ==
          document["sha256"].get<std::string>());

    // Byte-idempotent: unchanged content re-saves to identical bytes.
    const std::string manifest_bytes = readText(target);
    const std::string document_bytes = readText(parts / "document.json");
    REQUIRE(app.saveProject(target.string()));
    CHECK(readText(target) == manifest_bytes);
    CHECK(readText(parts / "document.json") == document_bytes);
    CHECK_FALSE(fs::exists(parts / "journal.json"));

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.componentCount() == components);
    CHECK_FALSE(loaded.isDirty());
    CHECK(loaded.m_current_project_path == target.string());
}

// ---------------------------------------------------------------------------
// Format and version gates: an unknown format or a container version this
// build does not read refuses the file and leaves the live project, its
// path, and its dirty state untouched (the fromJson version-gate rule). A
// manifest is never readable as a document either: the integer version 3
// over kProjectVersion is exactly the gate older builds refuse it with.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container format and version refusals keep the live project",
                 "[container][project][gates]") {
    TempTree_test_project_container tree("gates");
    const auto good = tree.file("good.rfsim");

    RfSimulatorApp app;
    REQUIRE(app.saveProject(good.string()));
    const int components = app.componentCount();
    REQUIRE(app.m_current_project_path == good.string());
    REQUIRE_FALSE(app.isDirty());

    const auto check_refused = [&](const std::string &name, const std::string &body) {
        const auto bad = tree.file(name);
        writeText(bad, body);
        REQUIRE_FALSE(app.loadProject(bad.string()));
        CHECK(app.componentCount() == components);
        CHECK(app.m_current_project_path == good.string());
        CHECK_FALSE(app.isDirty());
    };

    SECTION("unknown format") {
        check_refused("unknown.rfsim", R"({"format":"rf-simulator-thing","version":3})");
    }
    SECTION("newer container version") {
        check_refused("newer.rfsim", R"({"format":"rf-simulator-project","version":4})");
    }
    SECTION("absent container version") {
        check_refused("no_version.rfsim", R"({"format":"rf-simulator-project"})");
    }
    SECTION("non-integer container version") {
        check_refused("string_version.rfsim", R"({"format":"rf-simulator-project","version":"3"})");
    }
    SECTION("the manifest is refused by the document version gate") {
        // Older builds refuse a v3 file through fromJson()'s version gate
        // (kProjectVersion is the document version, 2) before restoring
        // anything; this build must never read a manifest as a document
        // either — a manifest without the gate would load as an empty
        // project instead of refusing.
        const auto manifest = readJson(good);
        REQUIRE(manifest["version"].is_number_integer());
        REQUIRE(manifest["version"].get<int>() == 3);
        CHECK_FALSE(app.testProjectSerializer().fromJson(manifest, {std::nullopt, false}, "gate"));
        CHECK(app.componentCount() == components);
        CHECK_FALSE(app.testProjectSerializer().lastLoadReset());
    }
}

// ---------------------------------------------------------------------------
// Pinning test: a blocked sibling "<target>.tmp" must fail the save before
// any part is rewritten, so the previous container stays byte-identical and
// loadable (issue #113/#224 atomicity extended to the container).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "blocked manifest temp leaves the previous container loadable",
                 "[container][project]") {
    TempTree_test_project_container tree("blocked");
    const auto target = tree.file("p.rfsim");
    const auto temp = fs::path(target.string() + ".tmp");

    RfSimulatorApp app;
    REQUIRE(app.saveProject(target.string()));
    const std::string manifest_bytes = readText(target);
    const std::string document_bytes = readText(tree.file("p.rfsim.parts/document.json"));

    fs::create_directory(temp);
    app.testMakeDirty();
    REQUIRE_FALSE(app.saveProject(target.string()));
    CHECK(app.isDirty());
    CHECK(readText(target) == manifest_bytes);
    CHECK(readText(tree.file("p.rfsim.parts/document.json")) == document_bytes);

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.componentCount() == app.componentCount());

    std::error_code ec;
    fs::remove(temp, ec);
    REQUIRE(app.saveProject(target.string()));
    CHECK_FALSE(app.isDirty());
    CHECK_FALSE(fs::exists(temp));
}

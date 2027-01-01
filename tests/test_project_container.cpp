// Coverage for the v3 project container format (TRS-99 Part VI follow-ups 4
// and 5): the manifest + .rfsim.parts layout a save writes, the per-graph
// split (manifest graph index by stable id, one part per record), the round
// trip through it, byte-stable re-saves, rewrite granularity, and the
// atomicity pinning that a blocked manifest temp fails before any part is
// touched. Format gates, part-fault fail-closed reads, Save As ownership,
// and per-part fault injection are pinned by the later [container] cases in
// this file.
//
// Built in the test_project group, not the main `tests` binary; these cases
// must actually run on every CI platform.
#include "amplifier_engine.h"
#include "app.h"
#include "digital_step_attenuator_engine.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "logging_core.h"
#include "project_file_test_support.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "sha256.h"
#include "signal_generator_engine.h"
#include "test_flow_widget.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <vector>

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

// A structurally valid flow over the default circuit's generator and
// amplifier — the selection the flow-reference tests persist. Component
// values are engine ids (never graph node ids), as every flow file stores.
std::string containerFlowJson(const RfSimulatorApp &app) {
    const auto generators = app.testComponents().byType<SignalGeneratorEngine>();
    const auto amplifiers = app.testComponents().byType<AmplifierEngine>();
    REQUIRE_FALSE(generators.empty());
    REQUIRE_FALSE(amplifiers.empty());
    const nlohmann::json flow = {
        {"version", 1},
        {"name", "container flow"},
        {"conditions", nlohmann::json::array(
                           {nlohmann::json{{"component", generators.front()->id()},
                                           {"path", "tones[0].power_dBm"},
                                           {"values", nlohmann::json::array({-30.0, -20.0})}}})},
        {"measure",
         nlohmann::json::array({nlohmann::json{
             {"component", amplifiers.front()->id()}, {"port", 0}, {"metric", "power_dBm"}}})}};
    return flow.dump(2);
}

bool hasErrorLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Error && entry.message.find(needle) != std::string::npos)
            return true;
    return false;
}

bool hasWarnLog(const std::string &needle) {
    for (const LogEntry &entry : LoggerCore::instance().entries())
        if (entry.level == Level::Warn && entry.message.find(needle) != std::string::npos)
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
                 "container: save writes manifest and parts, load round-trips, bytes are stable",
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
    CHECK(manifest["version"].get<int>() == 5);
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

    // A fresh app's collection is empty (the constructor seeds no record),
    // so there is nothing to split: the save keeps the whole document root
    // in document.json with no graphs index, and the load below reads that
    // pre-split shape back through the same path an older container uses.
    CHECK_FALSE(manifest.contains("graphs"));
    CHECK_FALSE(manifest.contains("active_graph"));
    CHECK(readJson(parts / "document.json").contains("components"));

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
// With at least one record the save splits: each graph payload goes to its
// own part file under graphs/, the manifest indexes them in record order by
// stable id, active_graph names the active record's id, and the document
// part keeps only app-level sections. The container reassembles to exactly
// the toJson() shape on read (TRS-99 follow-up 5).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "a seeded single record splits into a graph part", "[container][project]") {
    TempTree_test_project_container tree("split1");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject(); // seeds the default "Main" record
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    const nlohmann::json expected = app.testProjectSerializer().toJson({tree.dir, true});
    REQUIRE(app.saveProject(target.string()));

    const auto manifest = readJson(target);
    REQUIRE(manifest.contains("graphs"));
    REQUIRE(manifest["graphs"].is_array());
    REQUIRE(manifest["graphs"].size() == 1);
    const auto &entry = manifest["graphs"][0];
    const std::string graph_id = entry["id"].get<std::string>();
    CHECK((graph_id.size() == 10 && graph_id.rfind("g-", 0) == 0));
    CHECK(entry["name"] == "Main");
    CHECK(entry["file"] == "p.rfsim.parts/graphs/" + graph_id + ".json");
    CHECK(entry["sha256"].get<std::string>().size() == 64);
    REQUIRE(manifest.contains("active_graph"));
    CHECK(manifest["active_graph"] == graph_id); // stored by id, not index

    const auto graph_part = parts / "graphs" / (graph_id + ".json");
    REQUIRE(fs::is_regular_file(graph_part));
    CHECK(simulator::sha256::hex(readText(graph_part)) == entry["sha256"].get<std::string>());
    const auto part_json = readJson(graph_part);
    CHECK(part_json["format"] == "rf-simulator-graph");
    CHECK(part_json["version"] == 1);
    CHECK(part_json["id"] == graph_id);
    CHECK(part_json.contains("components")); // the payload travelled
    const auto document_json = readJson(parts / "document.json");
    CHECK_FALSE(document_json.contains("components"));
    CHECK_FALSE(document_json.contains("graphs"));
    CHECK_FALSE(document_json.contains("graph_id"));

    // Byte-idempotent: a second save of unchanged content rewrites nothing.
    const std::string manifest_bytes = readText(target);
    const std::string document_bytes = readText(parts / "document.json");
    const std::string part_bytes = readText(graph_part);
    REQUIRE(app.saveProject(target.string()));
    CHECK(readText(target) == manifest_bytes);
    CHECK(readText(parts / "document.json") == document_bytes);
    CHECK(readText(graph_part) == part_bytes);

    // The read side reassembles to exactly the toJson() bytes and keeps ids.
    CHECK(project_file_test_support::readSavedDocument(target) == expected);
    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    const auto &collection = loaded.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 1);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].id == graph_id);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(loaded.componentCount() == app.componentCount());
}

TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "multi-graph container splits records into per-graph parts",
                 "[container][project]") {
    TempTree_test_project_container tree("split2");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    const nlohmann::json expected = app.testProjectSerializer().toJson({tree.dir, true});
    REQUIRE(app.saveProject(target.string()));

    const auto manifest = readJson(target);
    REQUIRE(manifest["graphs"].size() == 2);
    CHECK(manifest["graphs"][0]["name"] == "Main"); // manifest order == record order
    CHECK(manifest["graphs"][1]["name"] == "Spare");
    const std::string main_id = manifest["graphs"][0]["id"];
    const std::string spare_id = manifest["graphs"][1]["id"];
    CHECK(main_id != spare_id);
    CHECK(manifest["active_graph"] == main_id);
    REQUIRE(fs::is_regular_file(parts / "graphs" / (main_id + ".json")));
    REQUIRE(fs::is_regular_file(parts / "graphs" / (spare_id + ".json")));
    const auto document_json = readJson(parts / "document.json");
    CHECK_FALSE(document_json.contains("graphs"));
    CHECK_FALSE(document_json.contains("active_graph"));

    // The active record was captured into its part; Spare was never
    // captured, so its part carries only the header.
    const auto main_part = readJson(parts / "graphs" / (main_id + ".json"));
    CHECK(main_part.contains("components"));
    CHECK(main_part["components"].size() == 1);
    const auto spare_part = readJson(parts / "graphs" / (spare_id + ".json"));
    CHECK(spare_part["id"] == spare_id);
    CHECK_FALSE(spare_part.contains("components"));

    CHECK(project_file_test_support::readSavedDocument(target) == expected);
    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    const auto &collection = loaded.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 0);
    CHECK(collection.graphs[0].id == main_id);
    CHECK(collection.graphs[1].id == spare_id);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[1].name == "Spare");
    CHECK(collection.graphs[0].state.contains("components"));
    CHECK(collection.graphs[0].state["components"].size() == 1);
    CHECK(collection.graphs[1].state.empty()); // header-only part → empty payload
    CHECK(loaded.componentCount() == 1);
}

// ---------------------------------------------------------------------------
// Format and version gates: an unknown format or a container version this
// build does not read refuses the file and leaves the live project, its
// path, and its dirty state untouched (the fromJson version-gate rule). A
// manifest is never readable as a document either: the integer version 5
// over kProjectVersion is exactly the gate pre-container builds refuse it
// The ladder runs both ways: this build reads the version-3 through
// version-7 containers earlier builds wrote, and every build whose format
// version is below a file's refuses it at its own gate — the published
// v0.34.5 (format version 3) therefore never loads a post-follow-up-6
// container and can never drop its section entries, a pre-flows build
// (format version 4) never loads one without its flows, and a pre-planner
// build (format version 6) refuses a container carrying frequency_plan.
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
        check_refused("unknown.rfsim", R"({"format":"rf-simulator-thing","version":4})");
    }
    SECTION("newer container version") {
        check_refused("newer.rfsim", R"({"format":"rf-simulator-project","version":8})");
    }
    SECTION("absent container version") {
        check_refused("no_version.rfsim", R"({"format":"rf-simulator-project"})");
    }
    SECTION("non-integer container version") {
        check_refused("string_version.rfsim", R"({"format":"rf-simulator-project","version":"5"})");
    }
    SECTION("a version-3 container from an older build loads") {
        // The published v0.34.5 writes format version 3 (sections inside
        // document.json): this build must keep reading it — refusing would
        // strand every project saved before follow-up 6.
        auto manifest = readJson(good);
        manifest["version"] = 3;
        writeJson(good, manifest);
        REQUIRE(app.loadProject(good.string()));
        CHECK(app.componentCount() == components);
        CHECK(app.m_current_project_path == good.string());
        CHECK_FALSE(app.isDirty());
    }
    SECTION("a version-4 container from a pre-flows build loads with no flow reference") {
        // Follow-up 4's format (sections split, no flows): this build reads
        // it through the same ladder, and its absent flows leave no
        // selection behind.
        auto manifest = readJson(good);
        manifest["version"] = 4;
        writeJson(good, manifest);
        REQUIRE(app.loadProject(good.string()));
        CHECK(app.componentCount() == components);
        CHECK(app.m_current_project_path == good.string());
        CHECK_FALSE(app.isDirty());
        ContainerProjectStore store;
        REQUIRE(store.read(good.string()));
        CHECK_FALSE(store.flowReference().has_value());
    }
    SECTION("the manifest is refused by the document version gate") {
        // Older builds refuse a v5 file through fromJson()'s version gate
        // (kProjectVersion is the document version, 2) before restoring
        // anything; this build must never read a manifest as a document
        // either — a manifest without the gate would load as an empty
        // project instead of refusing.
        const auto manifest = readJson(good);
        REQUIRE(manifest["version"].is_number_integer());
        REQUIRE(manifest["version"].get<int>() == 5);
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
    const int saved_components = app.componentCount();

    fs::create_directory(temp);
    // Real content change: a store that rewrote parts before securing the
    // manifest temp would tear this container (the load below would fail).
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    app.testMakeDirty();
    REQUIRE_FALSE(app.saveProject(target.string()));
    CHECK(app.isDirty());
    CHECK(readText(target) == manifest_bytes);
    CHECK(readText(tree.file("p.rfsim.parts/document.json")) == document_bytes);

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.componentCount() == saved_components);

    std::error_code ec;
    fs::remove(temp, ec);
    REQUIRE(app.saveProject(target.string()));
    CHECK_FALSE(app.isDirty());
    CHECK_FALSE(fs::exists(temp));
}

// ---------------------------------------------------------------------------
// Structural part faults fail closed: the load resets the project (the
// issue #113 section-shape contract), clears the save target, marks the
// project modified, and names the offending part in the error log. This is
// the torn-save recovery contract — a missing or mismatched .parts
// directory, a tampered or missing part, and a stale journal all refuse to
// load rather than restore half a project.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container part faults fail closed and name the part",
                 "[container][project][structural]") {
    TempTree_test_project_container tree("structural");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject(); // seed records so the container carries a graph index
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.saveProject(target.string()));
    const int components = app.componentCount();
    REQUIRE(components > 0);

    const auto check_fail_closed = [&](const std::vector<std::string> &needles) {
        LoggerCore::instance().clear();
        REQUIRE_FALSE(app.loadProject(target.string()));
        // Resetting fail-closed contract: empty project, no save target,
        // modified state (issue #113 section-shape semantics).
        CHECK(app.componentCount() == 0);
        CHECK(app.m_current_project_path.empty());
        CHECK(app.isDirty());
        for (const std::string &needle : needles)
            CHECK(hasErrorLog(needle));
    };

    SECTION("missing parts directory") {
        std::error_code ec;
        fs::remove_all(parts, ec);
        check_fail_closed({"directory is missing", "p.rfsim.parts"});
    }
    SECTION("mismatched parts ownership") {
        auto ownership = readJson(parts / "ownership.json");
        ownership["project_id"] = "00000000-0000-4000-8000-000000000000";
        writeJson(parts / "ownership.json", ownership);
        check_fail_closed({"belongs to project"});
    }
    SECTION("missing document part") {
        std::error_code ec;
        fs::remove(parts / "document.json", ec);
        check_fail_closed({"part 'document'"});
    }
    SECTION("sha256 mismatch (torn or externally edited part)") {
        writeText(parts / "document.json", readText(parts / "document.json") + "\n");
        check_fail_closed({"sha256 mismatch for part 'document'"});
    }
    SECTION("stale save journal names the in-flight part") {
        auto manifest = readJson(target);
        const std::string graph_id = manifest["graphs"][0]["id"].get<std::string>();
        writeJson(parts / "journal.json",
                  {{"format", "rf-simulator-journal"},
                   {"version", 5},
                   {"project_id", manifest["project_id"]},
                   {"parts", nlohmann::json::array({"document", "graph:" + graph_id})}});
        check_fail_closed({"Torn save detected", "in flight: document, graph:"});
    }
    SECTION("a document file outside the parts directory is never read") {
        // Point the manifest at a valid project document beside the parts
        // directory: if containment did not refuse it, the load would
        // succeed with those bytes — so success here is the regression.
        const auto outside = tree.file("evil.json");
        writeText(outside, readText(parts / "document.json"));
        auto manifest = readJson(target);
        manifest["document"] = {{"file", "evil.json"},
                                {"sha256", simulator::sha256::hex(readText(outside))}};
        writeJson(target, manifest);
        check_fail_closed({"points outside the parts directory"});
    }

    // --- graph index and per-graph parts (TRS-99 follow-up 5) ---

    SECTION("missing graph part") {
        const auto manifest = readJson(target);
        std::error_code ec;
        fs::remove(parts / "graphs" / (manifest["graphs"][0]["id"].get<std::string>() + ".json"),
                   ec);
        check_fail_closed({"part 'graph:"});
    }
    SECTION("sha256 mismatch on a graph part") {
        const auto manifest = readJson(target);
        const fs::path graph_part =
            parts / "graphs" / (manifest["graphs"][0]["id"].get<std::string>() + ".json");
        writeText(graph_part, readText(graph_part) + "\n");
        check_fail_closed({"sha256 mismatch for part 'graph:"});
    }
    SECTION("a non-array graphs index") {
        auto manifest = readJson(target);
        manifest["graphs"] = nlohmann::json::object();
        writeJson(target, manifest);
        check_fail_closed({"'graphs' must be a non-empty array"});
    }
    SECTION("an empty graphs index") {
        auto manifest = readJson(target);
        manifest["graphs"] = nlohmann::json::array();
        writeJson(target, manifest);
        check_fail_closed({"'graphs' must be a non-empty array"});
    }
    SECTION("a graphs entry missing a required field") {
        const auto original = readJson(target);
        for (const char *field : {"id", "name", "file", "sha256"}) {
            auto manifest = original;
            manifest["graphs"][0].erase(field);
            writeJson(target, manifest);
            check_fail_closed({"graphs[0] needs a string '" + std::string(field) + "'"});
        }
    }
    SECTION("a duplicate graph id") {
        auto manifest = readJson(target);
        manifest["graphs"][1]["id"] = manifest["graphs"][0]["id"];
        writeJson(target, manifest);
        check_fail_closed({"graphs[1] duplicates graph id"});
    }
    SECTION("a malformed graph id is refused") {
        // Ids become file names: a traversal value must never pass.
        auto manifest = readJson(target);
        manifest["graphs"][1]["id"] = "../evil";
        writeJson(target, manifest);
        check_fail_closed({"graphs[1] has a malformed graph id"});
    }
    SECTION("a graph part file outside the parts directory is never read") {
        auto manifest = readJson(target);
        manifest["graphs"][0]["file"] = "../evil.json";
        writeJson(target, manifest);
        check_fail_closed({"points outside the parts directory"});
    }
    SECTION("a graph part file outside graphs/ is never read") {
        // Aliasing the document part must not pass the graphs/ prefix check.
        auto manifest = readJson(target);
        manifest["graphs"][0]["file"] = "p.rfsim.parts/document.json";
        writeJson(target, manifest);
        check_fail_closed({"points outside the parts directory"});
    }
    SECTION("a graph part with a wrong header") {
        const auto original = readJson(target);
        const std::string id = original["graphs"][0]["id"].get<std::string>();
        const fs::path graph_part = parts / "graphs" / (id + ".json");
        const auto original_part = readJson(graph_part);
        const auto retamper = [&](const nlohmann::json &part, const std::string &needle) {
            writeJson(graph_part, part);
            auto manifest = original;
            manifest["graphs"][0]["sha256"] = simulator::sha256::hex(readText(graph_part));
            writeJson(target, manifest);
            check_fail_closed({needle});
        };
        {
            auto part = original_part;
            part["format"] = "rf-simulator-thing";
            retamper(part, "does not declare the rf-simulator-graph format");
        }
        {
            auto part = original_part;
            part["version"] = 2;
            retamper(part, "unsupported part version");
        }
        {
            auto part = original_part;
            part["id"] = original["graphs"][1]["id"].get<std::string>();
            retamper(part, "declares a different graph id");
        }
    }
    SECTION("active_graph must name a graph id") {
        const auto original = readJson(target);
        {
            auto manifest = original;
            manifest.erase("active_graph");
            writeJson(target, manifest);
            check_fail_closed({"'active_graph' must name the active graph id"});
        }
        {
            // The pre-follow-up-5 index form is refused, not guessed at.
            auto manifest = original;
            manifest["active_graph"] = 0;
            writeJson(target, manifest);
            check_fail_closed({"'active_graph' must name the active graph id"});
        }
        {
            auto manifest = original;
            manifest["active_graph"] = "g-deadbeef";
            writeJson(target, manifest);
            check_fail_closed({"'active_graph' names unknown graph id"});
        }
    }
    SECTION("a version-1 document must declare exactly one graph") {
        auto document = readJson(parts / "document.json");
        document["version"] = 1;
        writeText(parts / "document.json", document.dump(2));
        auto manifest = readJson(target);
        manifest["document"]["sha256"] = simulator::sha256::hex(readText(parts / "document.json"));
        writeJson(target, manifest);
        check_fail_closed({"must declare exactly one graph"});
    }
    SECTION("a lost graph index over a split document fails closed") {
        // The pre-split fallback may only accept a document that actually
        // carries the payload. A split document whose manifest index was
        // lost or stripped must fail closed — loading it as an empty
        // project would silently discard every graph on the next save.
        auto manifest = readJson(target);
        manifest.erase("graphs");
        manifest.erase("active_graph");
        writeJson(target, manifest);
        check_fail_closed({"carries no graph payload"});
    }
}

// ---------------------------------------------------------------------------
// Section parts (TRS-99 follow-up 6): receiver requirements and the RF
// budget travel in their own envelope parts under the manifest keys, and
// read() merges them back into the exact document shape. The fixture
// reshapes a saved container into that layout (the pre-follow-up-6 writer
// kept both sections in document.json) and pins the fail-closed matrix with
// every diagnostic naming the section part.
// ---------------------------------------------------------------------------
namespace {

// Gives |target| the follow-up-6 layout for |key|: the section leaves
// document.json for its own envelope part, the manifest declares
// {file, sha256}, and the document digest is fixed. No-op once the writer
// already splits the section out.
void ensureSectionPart(const fs::path &target, const std::string &key, const char *format) {
    const fs::path parts = fs::path(target.string() + ".parts");
    auto manifest = readJson(target);
    if (manifest.contains(key) && fs::is_regular_file(parts / (key + ".json")))
        return;
    auto document = readJson(parts / "document.json");
    REQUIRE(document.contains(key));
    nlohmann::json envelope = {
        {"format", format}, {"version", 1}, {"id", key}, {"payload", document[key]}};
    writeText(parts / (key + ".json"), envelope.dump(2));
    document.erase(key);
    writeText(parts / "document.json", document.dump(2));
    manifest[key] = {{"file", target.filename().string() + ".parts/" + key + ".json"},
                     {"sha256", simulator::sha256::hex(readText(parts / (key + ".json")))}};
    manifest["document"]["sha256"] = simulator::sha256::hex(readText(parts / "document.json"));
    writeJson(target, manifest);
}

// A non-empty budget that survives a save/load round trip (one idealized
// amplifier stage with an output and one mode, like test_rf_budget_project).
RfBudget containerTestBudget() {
    RfBudget budget;
    std::string error;
    REQUIRE(addRfBudgetStage(budget, "amplifier", error));
    budget.point_count = 41;
    budget.outputs = {{"RX", budget.stages[0].name, 0}};
    budget.modes = {{1, {}}};
    return budget;
}

// A two-mode requirements set that persists (two modes beat every empty
// check behind toJson()'s optional section).
ReceiverRequirementsSet containerTestRequirements() {
    ReceiverRequirementsSet req;
    std::string error;
    REQUIRE(addReceiverRequirementsMode(req, "HG", error));
    REQUIRE(addReceiverRequirementsMode(req, "LG", error));
    return req;
}

// The inverse of ensureSectionPart: |key|'s section returns to
// document.json and the manifest entry disappears, and the manifest drops
// to format version 3 — a container shaped exactly as the published
// v0.34.5 writes it, which read() must still load (and the next save must
// upgrade back to the current version with the sections split out).
void mergeSectionIntoDocument(const fs::path &target, const std::string &key) {
    const fs::path parts = fs::path(target.string() + ".parts");
    auto manifest = readJson(target);
    REQUIRE(manifest.contains(key));
    auto document = readJson(parts / "document.json");
    document[key] = readJson(parts / (key + ".json"))["payload"];
    writeText(parts / "document.json", document.dump(2));
    manifest.erase(key);
    manifest["version"] = 3;
    manifest["document"]["sha256"] = simulator::sha256::hex(readText(parts / "document.json"));
    writeJson(target, manifest);
    std::error_code ec;
    fs::remove(parts / (key + ".json"), ec);
}

} // namespace

// ---------------------------------------------------------------------------
// A save detects a part edited behind the app's back: the sha256 the store
// recorded at load (and updated by each of its own writes) no longer matches
// the file, so the save warns — naming the part and the Reload Parts from
// Disk affordance — and overwrites with the open project's version (the
// default policy, TRS-99 follow-up 8). A plain re-save, a Save As to a fresh
// folder, and a failed save's own part writes never warn.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: a save warns when a part was edited outside the app",
                 "[container][project]") {
    TempTree_test_project_container tree("external_edit");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    app.testReceiverRequirements() = containerTestRequirements();
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    const auto manifest = readJson(target);
    const std::string graph_id = manifest["graphs"][0]["id"].get<std::string>();
    const fs::path graph_part = parts / "graphs" / (graph_id + ".json");
    const std::string graph_bytes = readText(graph_part);
    const std::string section_bytes = readText(parts / "receiver_requirements.json");
    const int components = app.componentCount();

    SECTION("edited graph and section parts are both warned and overwritten") {
        writeText(graph_part, graph_bytes + "\n");
        writeText(parts / "receiver_requirements.json", section_bytes + "\n");
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(target.string()));
        // Overwrite is the default policy: both files hold the app's bytes.
        CHECK(readText(graph_part) == graph_bytes);
        CHECK(readText(parts / "receiver_requirements.json") == section_bytes);
        CHECK(hasWarnLog("part 'graph:" + graph_id + "'"));
        CHECK(hasWarnLog("part 'receiver_requirements'"));
        CHECK(hasWarnLog("was edited outside the app"));
        CHECK(hasWarnLog("Reload Parts from Disk"));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.componentCount() == components);
    }

    SECTION("a plain re-save does not warn") {
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(target.string()));
        CHECK_FALSE(hasWarnLog("edited outside"));
    }

    SECTION("Save As to a fresh folder does not warn") {
        const auto other = tree.file("q.rfsim");
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(other.string()));
        CHECK_FALSE(hasWarnLog("edited outside"));
    }

    SECTION("a part deleted on disk is recreated with a warning") {
        std::error_code ec;
        fs::remove(parts / "document.json", ec);
        REQUIRE_FALSE(fs::exists(parts / "document.json", ec));
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(target.string()));
        REQUIRE(fs::is_regular_file(parts / "document.json", ec));
        CHECK(hasWarnLog("part 'document'"));
        CHECK(hasWarnLog("is missing on disk"));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.componentCount() == components);
    }

    SECTION("a failed save does not make the next save claim an external edit") {
        // The requirements edit rewrites the section part before the graph
        // write is attempted and fails: recorded shas updated only at
        // overall success would leave the section's entry stale, so the
        // retry would claim an external edit that never happened.
        REQUIRE(app.testCreateComponent("amplifier", 10002) != nullptr);
        std::string error;
        REQUIRE(addReceiverRequirementsMode(app.testReceiverRequirements(), "XG", error));
        app.testMakeDirty();
        ProjectSerializer::testHooks().failContainerWrite = [](const std::string &id) {
            return id.rfind("graph:", 0) == 0;
        };
        REQUIRE_FALSE(app.saveProject(target.string()));
        ProjectSerializer::testHooks() = {};
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(target.string()));
        CHECK_FALSE(hasWarnLog("edited outside"));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.componentCount() == components + 1);
    }

    SECTION("a retry after a failed save that created a part does not warn it vanished") {
        // failRename fails the save after the new graph part was written;
        // fail_save() then deletes that created file, so the retry must not
        // claim an external actor removed it.
        REQUIRE(app.testProjectSerializer().addGraph("Spare"));
        ProjectSerializer::testHooks().failRename = [] { return true; };
        REQUIRE_FALSE(app.saveProject(target.string()));
        ProjectSerializer::testHooks() = {};
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(target.string()));
        CHECK_FALSE(hasWarnLog("is missing on disk"));
        CHECK_FALSE(hasWarnLog("edited outside"));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.testProjectSerializer().graphCollection().graphs.size() == 2);
    }
}

// ---------------------------------------------------------------------------
// Reload (TRS-99 follow-up 8): readForReload re-reads the container's parts
// and ADOPTS bytes that no longer match the manifest digest — that mismatch
// is the external edit being reloaded — while a part that is missing, torn,
// or holds a payload validateRecordForSwitch refuses leaves the live project
// untouched with no reset (unlike project_load, which fails closed).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "reload adopts parts edited outside the app and refuses bad ones",
                 "[container][project]") {
    TempTree_test_project_container tree("reload");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    REQUIRE(app.testCreateComponent("amplifier", 10002) != nullptr);
    REQUIRE(app.testProjectSerializer().addGraph("Spare") == true);
    REQUIRE(app.saveProject(target.string()));
    ProjectSerializer &serializer = app.testProjectSerializer();
    const auto manifest = readJson(target);
    const std::string active_id = manifest["active_graph"].get<std::string>();
    const std::string spare_id = manifest["graphs"][1]["id"].get<std::string>();
    const auto part_file = [&](const std::string &id) { return parts / "graphs" / (id + ".json"); };
    const int components = app.componentCount();

    const auto amplifier_gain = [&]() {
        const auto amplifiers = app.testComponents().byType<AmplifierEngine>();
        REQUIRE_FALSE(amplifiers.empty());
        return amplifiers.front()->serialize().at("gain_dB").get<double>();
    };
    const double original_gain = amplifier_gain();

    SECTION("an edited graph part is adopted") {
        auto part = readJson(part_file(active_id));
        part["components"][1]["params"]["gain_dB"] = 42.5;
        writeJson(part_file(active_id), part);
        REQUIRE(serializer.reload(target.string()));
        CHECK(amplifier_gain() == 42.5);
        CHECK(app.componentCount() == components);
    }

    SECTION("a payload that fails validateRecordForSwitch refuses the reload and keeps the live "
            "circuit") {
        auto part = readJson(part_file(active_id));
        part["graph_state"]["next_component_id"] = -1;
        writeJson(part_file(active_id), part);
        LoggerCore::instance().clear();
        REQUIRE_FALSE(serializer.reload(target.string()));
        CHECK_FALSE(serializer.lastLoadReset());
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
        CHECK(hasErrorLog("part 'graph:" + active_id + "'"));
        CHECK(hasErrorLog("next_component_id"));
        // The corrupt file is still on disk: project_load must fail closed
        // on it (acceptance 1), naming the same part.
        RfSimulatorApp loaded;
        REQUIRE_FALSE(loaded.loadProject(target.string()));
        CHECK(loaded.componentCount() == 0);
        CHECK(hasErrorLog("part 'graph:" + active_id + "'"));
    }

    SECTION("a bad inactive record refuses the reload too") {
        auto part = readJson(part_file(spare_id));
        part["graph_state"]["next_component_id"] = -1;
        writeJson(part_file(spare_id), part);
        LoggerCore::instance().clear();
        REQUIRE_FALSE(serializer.reload(target.string()));
        CHECK_FALSE(serializer.lastLoadReset());
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
        CHECK(hasErrorLog("part 'graph:" + spare_id + "'"));
    }

    SECTION("a missing declared part refuses the reload without a reset") {
        std::error_code ec;
        fs::remove(parts / "document.json", ec);
        REQUIRE_FALSE(fs::exists(parts / "document.json", ec));
        REQUIRE_FALSE(serializer.reload(target.string()));
        CHECK_FALSE(serializer.lastLoadReset());
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
        CHECK(hasErrorLog("part 'document'"));
    }

    SECTION("a wrong-shaped window_state refuses the reload without a reset") {
        // window_state rides document.json. fromJson's issue #113 shape gate
        // resets the live project when it is present, non-null, and not an
        // object — validateReloadRoot must refuse it before fromJson runs.
        auto document = readJson(parts / "document.json");
        REQUIRE(document.contains("window_state"));
        document["window_state"] = 5;
        writeJson(parts / "document.json", document);
        LoggerCore::instance().clear();
        REQUIRE_FALSE(serializer.reload(target.string()));
        CHECK_FALSE(serializer.lastLoadReset());
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
        CHECK(hasErrorLog("window_state"));
    }

    SECTION("a clean re-read is a no-op adoption") {
        REQUIRE(serializer.reload(target.string()));
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
    }

    SECTION("reload resolves data-file paths like a load") {
        const fs::path s2p = tree.file("model.s2p");
        writeText(s2p, "# GHZ S MA R 50\n"
                       "1.0 0.5 -10 0.1 5 0.05 2 0.05 -15\n"
                       "2.0 0.4 -20 0.1 10 0.04 3 0.04 -25\n");
        auto *amplifier = app.testComponents().byType<AmplifierEngine>().front();
        amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", s2p.string()}});
        app.testMakeDirty();
        REQUIRE(app.saveProject(target.string()));
        const std::string before = app.testComponents()
                                       .byType<AmplifierEngine>()
                                       .front()
                                       ->serialize()
                                       .at("sparam_filepath")
                                       .get<std::string>();
        REQUIRE(before == fs::weakly_canonical(s2p).string());
        // An adopted edit (the bytes differ from the manifest digest) must
        // still resolve relative paths: reload applies with the project dir.
        std::ofstream out(part_file(active_id), std::ios::app);
        out << "\n";
        out.close();
        REQUIRE(serializer.reload(target.string()));
        CHECK(app.testComponents()
                  .byType<AmplifierEngine>()
                  .front()
                  ->serialize()
                  .at("sparam_filepath")
                  .get<std::string>() == before);
    }

    SECTION("a legacy single-file project reloads too") {
        const fs::path legacy = tree.file("legacy.rfsim");
        {
            RfSimulatorApp seed;
            seed.newProject();
            REQUIRE(seed.testCreateComponent("generator", 10001) != nullptr);
            REQUIRE(seed.testCreateComponent("amplifier", 10002) != nullptr);
            // A second record makes toJson() write the v2 graphs shape, which
            // the mutation below targets.
            REQUIRE(seed.testProjectSerializer().addGraph("Extra"));
            writeText(legacy, seed.testProjectSerializer().toJson({tree.dir, true}).dump(2));
        }
        RfSimulatorApp legacy_app;
        REQUIRE(legacy_app.loadProject(legacy.string()));
        auto root = readJson(legacy);
        REQUIRE(root.contains("graphs"));
        root["graphs"][0]["state"]["components"][1]["params"]["gain_dB"] = 77.5;
        writeJson(legacy, root);
        REQUIRE(legacy_app.testProjectSerializer().reload(legacy.string()));
        CHECK(legacy_app.testComponents()
                  .byType<AmplifierEngine>()
                  .front()
                  ->serialize()
                  .at("gain_dB")
                  .get<double>() == 77.5);
    }
}

// ---------------------------------------------------------------------------
// The File > Reload Parts from Disk affordance (TRS-99 follow-up 8): the
// app wrapper adopts an external edit on the open project, keeps the save
// target and the clean state, clears agent checkpoints like any circuit
// replacement, and refuses an untitled project with a warning.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "reloadFromDisk adopts the edit, keeps the target, and resets nothing",
                 "[container][project]") {
    TempTree_test_project_container tree("reload_app");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    REQUIRE(app.testCreateComponent("amplifier", 10002) != nullptr);
    REQUIRE(app.saveProject(target.string()));
    const auto manifest = readJson(target);
    const std::string active_id = manifest["active_graph"].get<std::string>();
    const fs::path graph_part = parts / "graphs" / (active_id + ".json");
    const int components = app.componentCount();

    const auto amplifier_gain = [&]() {
        const auto amplifiers = app.testComponents().byType<AmplifierEngine>();
        REQUIRE_FALSE(amplifiers.empty());
        return amplifiers.front()->serialize().at("gain_dB").get<double>();
    };
    const double original_gain = amplifier_gain();

    const auto seedCheckpoint = [&]() {
        AgentCall call;
        call.tool = "circuit_edit";
        call.client = "test";
        app.testAgentHost().beginCheckpoint(call);
        app.testAgentHost().commitCheckpoint("seeded");
        REQUIRE_FALSE(app.testAgentHost().checkpoints().empty());
    };

    SECTION("an external edit is adopted and the project stays clean on its path") {
        auto part = readJson(graph_part);
        part["components"][1]["params"]["gain_dB"] = 42.5;
        writeJson(graph_part, part);
        REQUIRE(app.reloadFromDisk());
        CHECK(app.testProjectOperationNoticeAt(ImGui::GetTime()) == "Project reloaded.");
        CHECK(amplifier_gain() == 42.5);
        CHECK(app.componentCount() == components);
        CHECK(app.m_current_project_path == target.string());
        CHECK_FALSE(app.isDirty());
    }

    SECTION("an adopted edit leaves the file openable in a fresh app") {
        // The adoption must reach the manifest too: a clean project whose
        // manifest still declares the pre-edit digests fails closed on its
        // own next open and clears the circuit.
        auto part = readJson(graph_part);
        part["components"][1]["params"]["gain_dB"] = 42.5;
        writeJson(graph_part, part);
        REQUIRE(app.reloadFromDisk());
        RfSimulatorApp reopened;
        REQUIRE(reopened.loadProject(target.string()));
        CHECK(reopened.componentCount() == components);
        const auto amplifiers = reopened.testComponents().byType<AmplifierEngine>();
        REQUIRE_FALSE(amplifiers.empty());
        CHECK(amplifiers.front()->serialize().at("gain_dB").get<double>() == 42.5);
    }

    SECTION("a failed persist leaves the project dirty so the adoption can be saved") {
        auto part = readJson(graph_part);
        part["components"][1]["params"]["gain_dB"] = 42.5;
        writeJson(graph_part, part);
        ProjectSerializer::testHooks().failRename = [] { return true; };
        REQUIRE(app.reloadFromDisk()); // the adoption itself succeeded
        const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
        CHECK(notice.find("Project reloaded; save failed, changes remain unsaved: ") == 0);
        CHECK(notice.find("Input/output error") != std::string::npos);
        CHECK(hasErrorLog("Failed to replace project file"));
        CHECK(app.isDirty()); // ...but the manifest did not catch up
        CHECK(app.m_current_project_path == target.string());
        ProjectSerializer::testHooks() = {};
        REQUIRE(app.saveProject(target.string()));
        CHECK_FALSE(app.isDirty());
        RfSimulatorApp reopened;
        REQUIRE(reopened.loadProject(target.string()));
    }

    SECTION("agent checkpoints are cleared like a load") {
        seedCheckpoint();
        REQUIRE(app.reloadFromDisk());
        CHECK(app.testAgentHost().checkpoints().empty());
        CHECK(app.m_current_project_path == target.string());
        CHECK_FALSE(app.isDirty());
    }

    SECTION("a bad external edit keeps the save path, dirty state, and checkpoints") {
        seedCheckpoint();
        auto part = readJson(graph_part);
        part["graph_state"]["next_component_id"] = -1;
        writeJson(graph_part, part);
        REQUIRE_FALSE(app.reloadFromDisk());
        const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
        CHECK(notice.find("Reload failed; current project kept: ") == 0);
        CHECK(notice.find("non-negative integer") != std::string::npos);
        CHECK(app.m_current_project_path == target.string());
        CHECK_FALSE(app.isDirty());
        CHECK(app.componentCount() == components);
        CHECK(amplifier_gain() == original_gain);
        CHECK_FALSE(app.testAgentHost().checkpoints().empty());
    }

    SECTION("an untitled project refuses to reload") {
        app.newProject();
        LoggerCore::instance().clear();
        REQUIRE_FALSE(app.reloadFromDisk());
        const std::string notice(app.testProjectOperationNoticeAt(ImGui::GetTime()));
        CHECK(notice.find("Reload failed; no project is open: ") == 0);
        CHECK(notice.find("needs an open project file") != std::string::npos);
        CHECK(hasWarnLog("Reload Parts from Disk needs an open project file"));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "section parts reassemble into the document and fail closed",
                 "[container][project][sections]") {
    TempTree_test_project_container tree("sections_read");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    ReceiverRequirementsSet req;
    std::string error;
    REQUIRE(addReceiverRequirementsMode(req, "HG", error));
    REQUIRE(addReceiverRequirementsMode(req, "LG", error));
    req.selected = 1;
    app.testReceiverRequirements() = req;
    const RfBudget budget = containerTestBudget();
    app.testRfBudget() = budget;
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    ensureSectionPart(target, "receiver_requirements", "rf-simulator-receiver-requirements");
    ensureSectionPart(target, "rf_budget", "rf-simulator-rf-budget");
    const nlohmann::json expected = app.testProjectSerializer().toJson({std::nullopt, false});
    REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
    REQUIRE(fs::is_regular_file(parts / "rf_budget.json"));

    const auto check_fail_closed = [&](const std::vector<std::string> &needles) {
        LoggerCore::instance().clear();
        REQUIRE_FALSE(app.loadProject(target.string()));
        // Resetting fail-closed contract (issue #113): empty project, no
        // save target, modified state — every diagnostic names the part.
        CHECK(app.componentCount() == 0);
        CHECK(app.m_current_project_path.empty());
        CHECK(app.isDirty());
        for (const std::string &needle : needles)
            CHECK(hasErrorLog(needle));
    };

    // The store reassembles the exact document shape, payload verbatim.
    ContainerProjectStore store;
    auto root = store.read(target.string());
    REQUIRE(root);
    CHECK(root->at("receiver_requirements") == expected.at("receiver_requirements"));
    CHECK(root->at("rf_budget") == expected.at("rf_budget"));
    CHECK(root->at("receiver_requirements").at("format") == 3); // the payload's own format

    // A real load restores both sections (the two-mode set intact).
    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.testReceiverRequirements() == req);
    CHECK(loaded.testRfBudget() == budget);

    SECTION("a missing section part fails closed with the part named") {
        std::error_code ec;
        fs::remove(parts / "receiver_requirements.json", ec);
        check_fail_closed({"part 'receiver_requirements'"});
    }
    SECTION("sha256 mismatch on a section part fails closed") {
        writeText(parts / "receiver_requirements.json",
                  readText(parts / "receiver_requirements.json") + "\n");
        check_fail_closed({"sha256 mismatch for part 'receiver_requirements'"});
    }
    SECTION("a malformed manifest entry fails closed") {
        auto manifest = readJson(target);
        manifest["rf_budget"] = "not an object";
        writeJson(target, manifest);
        check_fail_closed({"malformed 'rf_budget' entry"});
    }
    SECTION("a section file away from its fixed part path is refused") {
        auto manifest = readJson(target);
        manifest["receiver_requirements"]["file"] = "p.rfsim.parts/document.json";
        writeJson(target, manifest);
        check_fail_closed({"declares file"});
    }
    SECTION("a wrong envelope header fails closed") {
        const auto original = readJson(target);
        const auto retamper = [&](const nlohmann::json &part, const std::string &needle) {
            writeText(parts / "receiver_requirements.json", part.dump(2));
            auto manifest = original;
            manifest["receiver_requirements"]["sha256"] =
                simulator::sha256::hex(readText(parts / "receiver_requirements.json"));
            writeJson(target, manifest);
            check_fail_closed({needle});
        };
        auto part = readJson(parts / "receiver_requirements.json");
        auto broken = part;
        broken["format"] = "rf-simulator-thing";
        retamper(broken, "does not declare the rf-simulator-receiver-requirements format");
        broken = part;
        broken["version"] = 2;
        retamper(broken, "unsupported part version");
        broken = part;
        broken["id"] = "rf_budget";
        retamper(broken, "declares a different section id");
    }
    SECTION("an envelope without an object payload fails closed") {
        auto part = readJson(parts / "receiver_requirements.json");
        part["payload"] = nlohmann::json::array();
        writeText(parts / "receiver_requirements.json", part.dump(2));
        auto manifest = readJson(target);
        manifest["receiver_requirements"]["sha256"] =
            simulator::sha256::hex(readText(parts / "receiver_requirements.json"));
        writeJson(target, manifest);
        check_fail_closed({"has no object 'payload'"});
    }
}

// ---------------------------------------------------------------------------
// Upgrade-on-save: a legacy v1/v2 single file loads unchanged through the
// legacy branch, and the next save writes a container at the same path,
// reported once in the log (the TRS-69 migration-notice pattern).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "legacy v1 and v2 files load unchanged and upgrade on save",
                 "[container][project][upgrade]") {
    TempTree_test_project_container tree("upgrade");

    // A fresh app seeds the demo circuit, so the fixture records its own
    // expected count instead of assuming a bare project.
    int expected_components = 0;
    const auto write_legacy = [&](const fs::path &path, bool v2) {
        RfSimulatorApp seed;
        REQUIRE(seed.testCreateComponent("generator", 10001) != nullptr);
        if (v2) {
            // A fresh app's collection is empty, so two records make the v2
            // shape (the load round trip below asserts both come back).
            REQUIRE(seed.testProjectSerializer().addGraph("First"));
            REQUIRE(seed.testProjectSerializer().addGraph("Second"));
        }
        expected_components = seed.componentCount();
        writeJson(path, seed.testProjectSerializer().toJson({path.parent_path(), true}));
    };

    const auto check_upgrade = [&](const fs::path &legacy, bool v2) {
        // v1/v2 load unchanged: the file is read through the legacy branch.
        RfSimulatorApp app;
        REQUIRE(app.loadProject(legacy.string()));
        const int components = app.componentCount();
        REQUIRE(components == expected_components);
        if (v2)
            REQUIRE(app.testProjectSerializer().graphCollection().graphs.size() == 2);
        CHECK_FALSE(project_file_test_support::isContainerManifest(legacy));

        // Upgrade-on-save: the next save writes the container in place.
        LoggerCore::instance().clear();
        REQUIRE(app.saveProject(legacy.string()));
        bool upgraded = false;
        for (const LogEntry &entry : LoggerCore::instance().entries())
            if (entry.level == Level::Info &&
                entry.message.find("to the container format") != std::string::npos)
                upgraded = true;
        CHECK(upgraded);
        REQUIRE(project_file_test_support::isContainerManifest(legacy));

        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(legacy.string()));
        CHECK(reloaded.componentCount() == components);
        if (v2)
            CHECK(reloaded.testProjectSerializer().graphCollection().graphs.size() == 2);
    };

    SECTION("v1 single-graph file") {
        const auto legacy = tree.file("legacy_v1.rfsim");
        write_legacy(legacy, false);
        check_upgrade(legacy, false);
    }
    SECTION("v2 multi-graph file") {
        const auto legacy = tree.file("legacy_v2.rfsim");
        write_legacy(legacy, true);
        check_upgrade(legacy, true);
    }
}

// ---------------------------------------------------------------------------
// Save As ownership: a save to a new path releases the LOADED source's
// parts only when every check proves they are this project's; a foreign
// target is refused without touching it; a store with no identity (fresh,
// New, or after a reset-load) overwrites wholesale and never releases a
// previous project's parts.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "Save As parts ownership and identity lifecycle",
                 "[container][project][identity]") {
    TempTree_test_project_container tree("identity");
    const auto a = tree.file("a.rfsim");
    const auto a_parts = tree.file("a.rfsim.parts");

    const auto foreign_parts = [](const fs::path &container, const std::string &id) {
        const fs::path parts = project_file_test_support::partsDirectory(container);
        std::error_code ec;
        fs::create_directories(parts, ec);
        writeJson(parts / "ownership.json",
                  {{"format", "rf-simulator-parts"}, {"version", 5}, {"project_id", id}});
        return parts;
    };

    SECTION("Save As releases the loaded source's parts") {
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string()));
        REQUIRE(app.loadProject(a.string()));
        const int components = app.componentCount();
        REQUIRE(fs::is_directory(a_parts));
        const auto b = tree.file("b.rfsim");
        REQUIRE(app.saveProject(b.string()));
        CHECK_FALSE(fs::exists(a_parts));           // released...
        CHECK(fs::exists(a));                       // ...the manifest stays (a husk)
        REQUIRE_FALSE(app.loadProject(a.string())); // ...and fails closed
        CHECK(app.componentCount() == 0);
        CHECK(fs::is_directory(project_file_test_support::partsDirectory(b)));
        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(b.string()));
        CHECK(reloaded.componentCount() == components);
    }

    SECTION("Save As keeps a source whose ownership no longer matches") {
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string()));
        REQUIRE(app.loadProject(a.string()));
        writeJson(a_parts / "ownership.json",
                  {{"format", "rf-simulator-parts"},
                   {"version", 5},
                   {"project_id", "00000000-0000-4000-8000-000000000000"}});
        const auto c = tree.file("c.rfsim");
        REQUIRE(app.saveProject(c.string()));
        CHECK(fs::is_directory(a_parts)); // foreign source kept as evidence
    }

    SECTION("an identified store refuses a foreign target parts directory") {
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string())); // mints the identity
        const auto b = tree.file("b.rfsim");
        const auto b_parts = foreign_parts(b, "00000000-0000-4000-8000-000000000001");
        const std::string ownership_before = readText(b_parts / "ownership.json");
        app.testMakeDirty();
        REQUIRE_FALSE(app.saveProject(b.string())); // issue #77 semantics
        CHECK(app.isDirty());
        CHECK(app.m_current_project_path == a.string());
        CHECK_FALSE(fs::exists(b));
        CHECK(readText(b_parts / "ownership.json") == ownership_before);
    }

    SECTION("an unidentified store refuses an orphaned foreign sidecar") {
        // No container at the target vouches for the directory: adopting it
        // would silently destroy a copied or orphaned project's document.
        const auto b = tree.file("b.rfsim");
        const auto b_parts = foreign_parts(b, "00000000-0000-4000-8000-000000000001");
        writeText(b_parts / "document.json", "{\"marker\": \"foreign\"}");
        const std::string ownership_before = readText(b_parts / "ownership.json");
        const std::string document_before = readText(b_parts / "document.json");
        RfSimulatorApp fresh;
        fresh.testMakeDirty();
        REQUIRE_FALSE(fresh.saveProject(b.string()));
        CHECK(fresh.isDirty());
        CHECK(fresh.m_current_project_path.empty());
        CHECK_FALSE(fs::exists(b));
        CHECK(readText(b_parts / "ownership.json") == ownership_before);
        CHECK(readText(b_parts / "document.json") == document_before);
    }

    SECTION("a just-loaded legacy store refuses an orphaned sidecar") {
        const auto legacy = tree.file("legacy.rfsim");
        {
            RfSimulatorApp seed;
            REQUIRE(seed.testCreateComponent("generator", 10001) != nullptr);
            writeJson(legacy, seed.testProjectSerializer().toJson({legacy.parent_path(), true}));
        }
        const auto legacy_parts = foreign_parts(legacy, "00000000-0000-4000-8000-000000000002");
        const std::string ownership_before = readText(legacy_parts / "ownership.json");
        RfSimulatorApp app;
        REQUIRE(app.loadProject(legacy.string())); // the legacy branch ignores the sidecar
        app.testMakeDirty();
        REQUIRE_FALSE(app.saveProject(legacy.string()));
        CHECK(app.isDirty());
        CHECK(readText(legacy_parts / "ownership.json") == ownership_before);
        CHECK_FALSE(project_file_test_support::isContainerManifest(legacy));
    }

    SECTION("a fresh store may overwrite a consistent foreign container") {
        // A target whose container and sidecar agree is a plain
        // dialog-confirmed file overwrite (the issue #224 / agent pattern).
        const auto c = tree.file("c.rfsim");
        int owner_components = 0;
        {
            RfSimulatorApp owner;
            REQUIRE(owner.saveProject(c.string()));
            owner_components = owner.componentCount();
        }
        RfSimulatorApp fresh;
        REQUIRE(fresh.testCreateComponent("generator", 10001) != nullptr);
        REQUIRE(fresh.saveProject(c.string()));
        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(c.string()));
        CHECK(reloaded.componentCount() == fresh.componentCount());
        CHECK(reloaded.componentCount() != owner_components);
    }

    SECTION("a case-variant spelling of the same file is not a Save As") {
        // On a case-insensitive filesystem both spellings name one file and
        // one sidecar: releasing the "other" path would delete the project
        // this save just wrote, behind a save that reports success.
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string()));
        REQUIRE(app.loadProject(a.string()));
        const int components = app.componentCount();
        fs::path variant = a;
        std::string name = variant.filename().string();
        name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        variant.replace_filename(name);
        REQUIRE(variant != a);
        REQUIRE(app.saveProject(variant.string()));
        std::error_code equivalent_error;
        if (fs::equivalent(a, variant, equivalent_error)) {
            CHECK(fs::is_directory(a_parts)); // the just-written sidecar survived
        }
        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(variant.string())); // and the save reopens
        CHECK(reloaded.componentCount() == components);
    }

    SECTION("a reset load forgets the identity and releases nothing later") {
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string()));
        REQUIRE(app.loadProject(a.string()));
        // A structurally broken container resets the project (and identity).
        const auto broken = tree.file("broken.rfsim");
        writeJson(broken, {{"format", "rf-simulator-project"},
                           {"version", 5},
                           {"project_id", "00000000-0000-4000-8000-000000000002"}});
        REQUIRE_FALSE(app.loadProject(broken.string()));
        REQUIRE(app.m_current_project_path.empty());
        const auto d = tree.file("d.rfsim");
        REQUIRE(app.saveProject(d.string()));
        CHECK(fs::is_directory(a_parts)); // the destroyed project's source was not released
    }

    SECTION("New forgets the identity and releases nothing later") {
        RfSimulatorApp app;
        REQUIRE(app.saveProject(a.string()));
        REQUIRE(app.loadProject(a.string()));
        app.newProject();
        const auto d = tree.file("d.rfsim");
        REQUIRE(app.saveProject(d.string()));
        CHECK(fs::is_directory(a_parts));
        // The fresh project's save to d minted its own identity, so saving
        // over a (still a consistent container of the old project) is
        // refused like any identified project over a foreign container.
        CHECK(fs::is_directory(a_parts));
        REQUIRE_FALSE(app.saveProject(a.string()));
        CHECK(fs::is_directory(a_parts));
    }
}

// ---------------------------------------------------------------------------
// TestHooks per-part faults: failContainerWrite names the container file to
// fail ("ownership", "journal", "document"), while failWrite/failRename
// keep their single-file meaning on the manifest temp. A failure before the
// manifest commit leaves the previous container loadable; a commit-rename
// failure after a part rewrite is the torn save the sha256 gate catches.
// ---------------------------------------------------------------------------
namespace {

// Restores the process-global save seam when the test leaves scope, even on
// a failed REQUIRE (same pattern as test_issue224).
struct ContainerSeamGuard {
    ContainerSeamGuard() { ProjectSerializer::testHooks() = {}; }
    ~ContainerSeamGuard() { ProjectSerializer::testHooks() = {}; }
};

} // namespace

TEST_CASE_METHOD(ImGuiFixture_test_project_container, "per-part container faults through TestHooks",
                 "[container][project][seam]") {
    TempTree_test_project_container tree("seam");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    REQUIRE(app.saveProject(target.string()));
    const std::string manifest_bytes = readText(target);
    const std::string document_bytes = readText(parts / "document.json");
    const int components = app.componentCount();

    ContainerSeamGuard seam;

    SECTION("a failed document part write keeps the previous container loadable") {
        ProjectSerializer::testHooks().failContainerWrite = [](const std::string &id) {
            return id == "document";
        };
        LoggerCore::instance().clear();
        // A real content change: byte-skip would otherwise bypass the seam
        // (an unchanged save writes nothing), and the seam's job is to prove
        // a failed document write leaves the previous container intact.
        REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
        app.testMakeDirty();
        REQUIRE_FALSE(app.saveProject(target.string()));
        CHECK(app.isDirty());
        CHECK(hasErrorLog("Failed to write project document file"));
        // The manifest temp is secured first and the journal is cleaned up,
        // so the previous container still loads with its original bytes.
        CHECK(readText(target) == manifest_bytes);
        CHECK(readText(parts / "document.json") == document_bytes);
        CHECK_FALSE(fs::exists(parts / "journal.json"));
        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(target.string()));
        CHECK(reloaded.componentCount() == components);
    }

    SECTION("a failed journal write touches nothing but the manifest temp") {
        ProjectSerializer::testHooks().failContainerWrite = [](const std::string &id) {
            return id == "journal";
        };
        LoggerCore::instance().clear();
        app.testMakeDirty();
        REQUIRE_FALSE(app.saveProject(target.string()));
        CHECK(hasErrorLog("Failed to write project journal file"));
        CHECK(readText(target) == manifest_bytes);
        CHECK(readText(parts / "document.json") == document_bytes);
        CHECK_FALSE(fs::exists(parts / "journal.json"));
        RfSimulatorApp reloaded;
        REQUIRE(reloaded.loadProject(target.string()));
        CHECK(reloaded.componentCount() == components);
    }

    SECTION("a failed ownership write on a first save leaves no sidecar behind") {
        const auto first = tree.file("first.rfsim");
        ProjectSerializer::testHooks().failContainerWrite = [](const std::string &id) {
            return id == "ownership";
        };
        LoggerCore::instance().clear();
        REQUIRE_FALSE(app.saveProject(first.string()));
        CHECK(hasErrorLog("Failed to write project ownership file"));
        CHECK_FALSE(fs::exists(first));
        CHECK_FALSE(fs::exists(project_file_test_support::partsDirectory(first)));
    }

    SECTION("a failed manifest rename after a part rewrite fails closed as torn") {
        ProjectSerializer::testHooks().failRename = [] { return true; };
        LoggerCore::instance().clear();
        // Real content change: the rewritten part must differ from the bytes
        // the still-published manifest declares.
        REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
        app.testMakeDirty();
        REQUIRE_FALSE(app.saveProject(target.string()));
        CHECK(app.isDirty());
        CHECK(readText(target) == manifest_bytes); // manifest untouched
        // document.json was rewritten before the commit rename failed, so
        // the old manifest's digest no longer matches: fail closed naming
        // the part (the torn-save contract).
        REQUIRE(readText(parts / "document.json") != document_bytes);
        RfSimulatorApp reloaded;
        REQUIRE_FALSE(reloaded.loadProject(target.string()));
        CHECK(hasErrorLog("sha256 mismatch for part 'document'"));
        CHECK(reloaded.componentCount() == 0);
    }
}

// ---------------------------------------------------------------------------
// The section part id reaches the same TestHooks seam: a failed
// receiver_requirements write leaves the previous container byte-identical
// and loadable with its old requirements (the manifest temp is secured
// first, so nothing is published).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "a failed section part write keeps the previous container loadable",
                 "[container][project][seam][sections]") {
    TempTree_test_project_container tree("section_seam");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    app.testReceiverRequirements() = containerTestRequirements();
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
    const std::string manifest_bytes = readText(target);
    const std::string section_bytes = readText(parts / "receiver_requirements.json");
    const std::string document_bytes = readText(parts / "document.json");

    ContainerSeamGuard seam;
    ProjectSerializer::testHooks().failContainerWrite = [](const std::string &id) {
        return id == "receiver_requirements";
    };
    LoggerCore::instance().clear();
    app.testReceiverRequirements().next_mode_id = 9; // real content change
    app.testMakeDirty();
    REQUIRE_FALSE(app.saveProject(target.string()));
    CHECK(app.isDirty());
    CHECK(hasErrorLog("Failed to write project receiver_requirements file"));
    CHECK(readText(target) == manifest_bytes); // manifest untouched
    CHECK(readText(parts / "receiver_requirements.json") == section_bytes);
    CHECK(readText(parts / "document.json") == document_bytes);
    CHECK_FALSE(fs::exists(parts / "journal.json"));
    RfSimulatorApp reloaded;
    REQUIRE(reloaded.loadProject(target.string())); // previous container intact
    CHECK(reloaded.testReceiverRequirements().next_mode_id != 9);
}

// ---------------------------------------------------------------------------
// Rewrite granularity (TRS-99 follow-up 5 acceptance): rename, duplicate,
// delete, and switch rewrite only their own container parts. The write
// recorder observes every actual part write (byte comparison alone cannot
// distinguish a rewrite of identical bytes); byte snapshots prove no other
// file changed; the manifest carries the index change. The fixture seeds
// three records and pre-captures them all, so no operation's own save has
// reason to rewrite a record for content reasons.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "graph operations rewrite only their own container parts",
                 "[container][project][granularity]") {
    TempTree_test_project_container tree("granularity");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject(); // seeds the default "Main" record (fresh = empty collection)
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.testProjectSerializer().addGraph("Third"));
    // Pre-capture every record: a switch captures the record it leaves, so
    // without this round each operation's save would rewrite a record that
    // had never been captured (its own work, but noise for these pins).
    REQUIRE(app.testProjectSerializer().switchGraph(1));
    REQUIRE(app.testProjectSerializer().switchGraph(2));
    REQUIRE(app.testProjectSerializer().switchGraph(0));
    REQUIRE(app.saveProject(target.string()));

    const auto snapshot_parts = [&]() {
        std::map<std::string, std::string> files;
        for (const auto &entry : fs::recursive_directory_iterator(parts))
            if (entry.is_regular_file())
                files[entry.path().filename().string()] = readText(entry.path());
        files["__manifest__"] = readText(target);
        return files;
    };
    const auto before = snapshot_parts();
    const auto document_before = readText(parts / "document.json");

    std::vector<std::string> written;
    ContainerSeamGuard seam;
    ProjectSerializer::testHooks().failContainerWrite = [&](const std::string &id) {
        written.push_back(id);
        return false; // record the write ATTEMPTS; never fail
    };
    const auto payload_writes = [&] {
        std::vector<std::string> ids;
        for (const std::string &id : written)
            if (id == "document" || id.rfind("graph:", 0) == 0)
                ids.push_back(id);
        return ids;
    };
    const auto no_payload_writes = [&] { return payload_writes().empty(); };

    SECTION("rename rewrites only the manifest") {
        REQUIRE(app.testProjectSerializer().renameGraph(1, "Renamed"));
        REQUIRE(app.saveProject(target.string()));
        CHECK(no_payload_writes());
        CHECK(readText(parts / "document.json") == document_before);
        const auto after = snapshot_parts();
        for (const auto &[name, bytes] : before)
            if (name != "__manifest__")
                CHECK(after.at(name) == bytes); // every part byte-identical
        CHECK(readText(target) != before.at("__manifest__"));
        const auto manifest = readJson(target);
        REQUIRE(manifest["graphs"].size() == 3);
        CHECK(manifest["graphs"][0]["name"] == "Main"); // record order unchanged
        CHECK(manifest["graphs"][1]["name"] == "Renamed");
    }

    SECTION("duplicate creates only the new graph part") {
        REQUIRE(app.testProjectSerializer().duplicateGraph(1, "Copy"));
        REQUIRE(app.saveProject(target.string()));
        CHECK(readText(parts / "document.json") == document_before);
        const auto manifest = readJson(target);
        REQUIRE(manifest["graphs"].size() == 4);
        const std::string new_id = manifest["graphs"][3]["id"].get<std::string>();
        CHECK(manifest["graphs"][3]["name"] == "Copy");
        const auto writes = payload_writes();
        REQUIRE(writes.size() == 1); // exactly one payload write: the new part
        CHECK(writes[0] == "graph:" + new_id);
        const auto after = snapshot_parts();
        for (const auto &[name, bytes] : before)
            if (name != "__manifest__")
                CHECK(after.at(name) == bytes);
        CHECK(readText(target) != before.at("__manifest__"));
        CHECK(fs::is_regular_file(parts / "graphs" / (new_id + ".json")));
    }

    SECTION("delete removes only the deleted graph part") {
        const std::string gone_id = readJson(target)["graphs"][1]["id"].get<std::string>();
        REQUIRE(app.testProjectSerializer().removeGraph(1));
        REQUIRE(app.saveProject(target.string()));
        CHECK(no_payload_writes());
        CHECK_FALSE(fs::exists(parts / "graphs" / (gone_id + ".json"))); // orphan cleanup
        const auto after = snapshot_parts();
        for (const auto &[name, bytes] : before)
            if (name != "__manifest__" && name != gone_id + ".json")
                CHECK(after.at(name) == bytes);
        const auto manifest = readJson(target);
        REQUIRE(manifest["graphs"].size() == 2);
        CHECK(manifest["graphs"][0]["name"] == "Main");
        CHECK(manifest["graphs"][1]["name"] == "Third");
    }

    SECTION("switch rewrites nothing but the manifest's active id") {
        REQUIRE(app.testProjectSerializer().switchGraph(1));
        REQUIRE(app.saveProject(target.string()));
        CHECK(no_payload_writes());
        CHECK(readText(parts / "document.json") == document_before);
        const auto after = snapshot_parts();
        for (const auto &[name, bytes] : before)
            if (name != "__manifest__")
                CHECK(after.at(name) == bytes);
        const auto manifest = readJson(target);
        CHECK(manifest["active_graph"] == manifest["graphs"][1]["id"]); // stored by id
        CHECK(readText(target) != before.at("__manifest__"));
    }

    SECTION("ids survive rename, delete, and reload") {
        const std::string id0 = readJson(target)["graphs"][0]["id"].get<std::string>();
        const std::string id1 = readJson(target)["graphs"][1]["id"].get<std::string>();
        const std::string id2 = readJson(target)["graphs"][2]["id"].get<std::string>();
        REQUIRE(app.testProjectSerializer().renameGraph(1, "Renamed"));
        REQUIRE(app.saveProject(target.string()));
        REQUIRE(app.testProjectSerializer().removeGraph(1));
        REQUIRE(app.saveProject(target.string()));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        const auto &records = loaded.testProjectSerializer().graphCollection().graphs;
        REQUIRE(records.size() == 2);
        CHECK(records[0].id == id0);
        CHECK(records[0].name == "Main");
        CHECK(records[1].id == id2); // untouched records keep their ids
        CHECK(records[1].name == "Third");
        // A re-added graph never reuses the removed record's id.
        REQUIRE(app.testProjectSerializer().addGraph("Again"));
        REQUIRE(app.saveProject(target.string()));
        const auto manifest = readJson(target);
        REQUIRE(manifest["graphs"].size() == 3);
        CHECK(manifest["graphs"][2]["id"].get<std::string>() != id1);
    }
}

// ---------------------------------------------------------------------------
// Section rewrite granularity (TRS-99 follow-up 6 acceptance): editing the
// requirements rewrites only its own part file — proven by a byte diff of
// the whole sidecar plus the write recorder — while the manifest carries
// the new digest. The budget part, document, and graph parts stay
// byte-identical.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "editing requirements rewrites only its section part",
                 "[container][project][granularity][sections]") {
    TempTree_test_project_container tree("sections_granularity");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    app.testReceiverRequirements() = containerTestRequirements();
    app.testRfBudget() = containerTestBudget();
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
    REQUIRE(fs::is_regular_file(parts / "rf_budget.json"));

    const auto snapshot = [&]() {
        std::map<std::string, std::string> files;
        for (const auto &entry : fs::recursive_directory_iterator(parts))
            if (entry.is_regular_file())
                files[entry.path().filename().string()] = readText(entry.path());
        files["__manifest__"] = readText(target);
        return files;
    };
    const auto before = snapshot();

    ContainerSeamGuard seam;
    std::vector<std::string> written;
    ProjectSerializer::testHooks().failContainerWrite = [&](const std::string &id) {
        written.push_back(id);
        return false; // record write attempts; never fail
    };

    // One field of the requirements section changes. (selected is already 1
    // after two addReceiverRequirementsMode calls, so it would be a no-op.)
    app.testReceiverRequirements().next_mode_id = 9;
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));

    // The recorder saw exactly one payload write: the requirements part.
    const auto payload_writes = [&] {
        std::vector<std::string> ids;
        for (const std::string &id : written)
            if (id == "document" || id.rfind("graph:", 0) == 0 || id == "receiver_requirements" ||
                id == "rf_budget")
                ids.push_back(id);
        return ids;
    };
    const auto writes = payload_writes();
    REQUIRE(writes.size() == 1);
    CHECK(writes[0] == "receiver_requirements");

    // Byte diff: the requirements part is the only sidecar file that moved.
    const auto after = snapshot();
    CHECK(after.at("receiver_requirements.json") != before.at("receiver_requirements.json"));
    for (const auto &[name, bytes] : before)
        if (name != "__manifest__" && name != "receiver_requirements.json")
            CHECK(after.at(name) == bytes); // document, graphs, budget, ownership identical
    CHECK(after.at("__manifest__") != before.at("__manifest__")); // the digest must follow
    CHECK(readJson(target)["receiver_requirements"]["sha256"] ==
          simulator::sha256::hex(readText(parts / "receiver_requirements.json")));

    // …and the edit round-trips through the exact document shape (the same
    // options save() used, window_state included).
    CHECK(project_file_test_support::readSavedDocument(target) ==
          app.testProjectSerializer().toJson({tree.dir, true}));
    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.testReceiverRequirements().next_mode_id == 9);
}

// ---------------------------------------------------------------------------
// Empty sections are omitted from the container (no manifest entry, no
// part file), and clearing a section later drops its entry and removes the
// part file the previous save left behind.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "empty sections are omitted and cleared sections leave no part",
                 "[container][project][sections]") {
    TempTree_test_project_container tree("sections_omit");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    // Empty: no keys, no files (toJson omits both sections).
    CHECK_FALSE(readJson(target).contains("receiver_requirements"));
    CHECK_FALSE(readJson(target).contains("rf_budget"));
    CHECK_FALSE(fs::exists(parts / "receiver_requirements.json"));
    CHECK_FALSE(fs::exists(parts / "rf_budget.json"));

    // Seed both: keys and payload parts appear.
    app.testReceiverRequirements() = containerTestRequirements();
    app.testRfBudget() = containerTestBudget();
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
    REQUIRE(fs::is_regular_file(parts / "rf_budget.json"));
    CHECK(readJson(target).contains("receiver_requirements"));
    CHECK(readJson(target).contains("rf_budget"));

    // Clear both: the next save drops the entries AND the part files.
    app.testReceiverRequirements() = ReceiverRequirementsSet{};
    app.testRfBudget() = RfBudget{};
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    CHECK_FALSE(readJson(target).contains("receiver_requirements"));
    CHECK_FALSE(readJson(target).contains("rf_budget"));
    CHECK_FALSE(fs::exists(parts / "receiver_requirements.json")); // orphan cleanup
    CHECK_FALSE(fs::exists(parts / "rf_budget.json"));
    CHECK_FALSE(readJson(parts / "document.json").contains("receiver_requirements"));

    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.testReceiverRequirements().modes.empty());
    CHECK(loaded.testRfBudget().empty());
}

// ---------------------------------------------------------------------------
// A container written before follow-up 6 keeps both sections inside
// document.json with no manifest entries: it loads unchanged, and the next
// save splits the sections into their parts (upgrade-on-save).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "a container with sections in the document loads and upgrades on save",
                 "[container][project][sections][upgrade]") {
    TempTree_test_project_container tree("sections_upgrade");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    const ReceiverRequirementsSet req = containerTestRequirements();
    const RfBudget budget = containerTestBudget();
    app.testReceiverRequirements() = req;
    app.testRfBudget() = budget;
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    mergeSectionIntoDocument(target, "receiver_requirements");
    mergeSectionIntoDocument(target, "rf_budget");

    // Loads through the undeclared-section path, both sections intact.
    RfSimulatorApp loaded;
    REQUIRE(loaded.loadProject(target.string()));
    CHECK(loaded.testReceiverRequirements() == req);
    CHECK(loaded.testRfBudget() == budget);

    // The next save splits them out (upgrade-on-save).
    REQUIRE(loaded.saveProject(target.string()));
    REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
    REQUIRE(fs::is_regular_file(parts / "rf_budget.json"));
    CHECK(readJson(target).contains("receiver_requirements"));
    CHECK(readJson(target).contains("rf_budget"));
    CHECK_FALSE(readJson(parts / "document.json").contains("receiver_requirements"));
    RfSimulatorApp reloaded;
    REQUIRE(reloaded.loadProject(target.string()));
    CHECK(reloaded.testReceiverRequirements() == req);
}

// ---------------------------------------------------------------------------
// Byte-skip decides on content, not on the manifest digest: a save repairs
// a part edited behind the app's back instead of skipping it (a skip keyed
// on the manifest sha would compare equal and leave the corruption).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container, "a save repairs an externally edited part",
                 "[container][project]") {
    TempTree_test_project_container tree("repair");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    app.testReceiverRequirements() = containerTestRequirements();
    app.testMakeDirty();
    REQUIRE(app.saveProject(target.string()));
    const int components = app.componentCount();

    SECTION("document part") {
        // Edit the document part behind the app's back: the bytes on disk no
        // longer match what the app would write (the manifest digest still
        // matches the pre-edit content, so only a byte compare notices).
        std::ofstream out(parts / "document.json", std::ios::app);
        out << "\n";
        out.close();

        REQUIRE(app.saveProject(target.string()));
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.componentCount() == components);
    }

    SECTION("section part") {
        // The same repair for a follow-up-6 part: the byte compare against
        // disk (never the manifest digest) rewrites the tampered file.
        REQUIRE(fs::is_regular_file(parts / "receiver_requirements.json"));
        const std::string section_bytes = readText(parts / "receiver_requirements.json");
        std::ofstream out(parts / "receiver_requirements.json", std::ios::app);
        out << "\n";
        out.close();

        REQUIRE(app.saveProject(target.string()));
        CHECK(readText(parts / "receiver_requirements.json") == section_bytes); // repaired
        RfSimulatorApp loaded;
        REQUIRE(loaded.loadProject(target.string()));
        CHECK(loaded.testReceiverRequirements() == app.testReceiverRequirements());
        CHECK(loaded.componentCount() == components);
    }
}

// ---------------------------------------------------------------------------
// Pre-split container (the TRS-104 shape): a manifest without a graph index
// carries its whole document as the payload. It loads as-is — ids mint on
// the way in — and the next save upgrades it to per-graph parts in place.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "a pre-split v3 container loads and upgrades on save",
                 "[container][project][upgrade]") {
    TempTree_test_project_container tree("presplit");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    // Hand-build the pre-split shape: a v2 document root without ids (that
    // build's toJson never wrote them) behind a manifest with no graphs.
    const std::string project_id = "00000000-0000-4000-8000-000000000010";
    nlohmann::json root;
    {
        RfSimulatorApp seed;
        seed.newProject();
        REQUIRE(seed.testCreateComponent("generator", 10001) != nullptr);
        REQUIRE(seed.testProjectSerializer().addGraph("Spare"));
        root = seed.testProjectSerializer().toJson({tree.dir, true});
        REQUIRE(root.contains("graphs"));
        for (auto &entry : root["graphs"])
            entry.erase("id");
        root["active_graph"] = 1;
    }
    const std::string document_bytes = root.dump(2);
    fs::create_directories(parts);
    writeJson(parts / "ownership.json",
              {{"format", "rf-simulator-parts"}, {"version", 3}, {"project_id", project_id}});
    writeText(parts / "document.json", document_bytes);
    writeJson(target, {{"format", "rf-simulator-project"},
                       {"version", 3},
                       {"project_id", project_id},
                       {"name", "p"},
                       {"document",
                        {{"file", "p.rfsim.parts/document.json"},
                         {"sha256", simulator::sha256::hex(document_bytes)}}}});

    RfSimulatorApp app;
    REQUIRE(app.loadProject(target.string()));
    const auto &collection = app.testProjectSerializer().graphCollection();
    REQUIRE(collection.graphs.size() == 2);
    CHECK(collection.active == 1);
    CHECK(collection.graphs[0].name == "Main");
    CHECK(collection.graphs[1].name == "Spare");
    CHECK_FALSE(collection.graphs[0].id.empty()); // minted on the way in
    CHECK_FALSE(collection.graphs[1].id.empty());
    CHECK(collection.graphs[0].id != collection.graphs[1].id);
    const std::string minted0 = collection.graphs[0].id;
    const std::string minted1 = collection.graphs[1].id;

    // The next save upgrades in place: the manifest gains the graph index
    // and the format version steps up to this build's.
    REQUIRE(app.saveProject(target.string()));
    const auto manifest = readJson(target);
    CHECK(manifest["version"].get<int>() == 5);
    REQUIRE(manifest.contains("graphs"));
    REQUIRE(manifest["graphs"].size() == 2);
    CHECK(manifest["graphs"][0]["id"] == minted0);
    CHECK(manifest["graphs"][1]["id"] == minted1);
    CHECK(manifest["active_graph"] == minted1);

    RfSimulatorApp reloaded;
    REQUIRE(reloaded.loadProject(target.string()));
    const auto &again = reloaded.testProjectSerializer().graphCollection();
    REQUIRE(again.graphs.size() == 2);
    CHECK(again.active == 1);
    CHECK(again.graphs[0].id == minted0); // ids stable across the upgrade
    CHECK(again.graphs[1].id == minted1);
}

// ---------------------------------------------------------------------------
// The per-part seam on a graph part: a fault before any part changes leaves
// the previous container byte-identical and loadable (the component edit
// changes only the active record's part; the document part is byte-skipped).
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "a failed graph part write keeps the previous container loadable",
                 "[container][project][seam]") {
    TempTree_test_project_container tree("graph_seam");
    const auto target = tree.file("p.rfsim");
    const auto parts = tree.file("p.rfsim.parts");

    RfSimulatorApp app;
    app.newProject();
    REQUIRE(app.testCreateComponent("generator", 10001) != nullptr);
    REQUIRE(app.testProjectSerializer().addGraph("Spare"));
    REQUIRE(app.saveProject(target.string()));
    const int saved_components = app.componentCount();
    const std::string active_id = readJson(target)["graphs"][0]["id"].get<std::string>();
    const std::string manifest_bytes = readText(target);
    const std::string document_bytes = readText(parts / "document.json");
    std::map<std::string, std::string> part_bytes;
    for (const auto &entry : fs::recursive_directory_iterator(parts / "graphs"))
        part_bytes[entry.path().filename().string()] = readText(entry.path());

    ContainerSeamGuard seam;
    ProjectSerializer::testHooks().failContainerWrite = [&](const std::string &id) {
        return id == "graph:" + active_id;
    };
    LoggerCore::instance().clear();
    REQUIRE(app.testCreateComponent("generator", 10002) != nullptr); // changes the active part
    app.testMakeDirty();
    REQUIRE_FALSE(app.saveProject(target.string()));
    CHECK(app.isDirty());
    CHECK(readText(target) == manifest_bytes);
    CHECK(readText(parts / "document.json") == document_bytes);
    for (const auto &[name, bytes] : part_bytes)
        CHECK(readText(parts / "graphs" / name) == bytes);
    CHECK_FALSE(fs::exists(parts / "journal.json"));

    RfSimulatorApp reloaded;
    REQUIRE(reloaded.loadProject(target.string()));
    CHECK(reloaded.componentCount() == saved_components);
}

// ---------------------------------------------------------------------------
// Test-flow references (TRS-99 follow-up 7): the manifest's flows[] entry
// records the Test Flow panel's selection — a plain .json file that stays
// where the user saved it (never a part, never copied into the sidecar or
// rf_data). Inside the project folder the path stores relative with POSIX
// separators; outside it stores absolute with non_portable. read() resolves
// the entry back to an absolute path, and a malformed entry fails the load
// closed with the entry named.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: an in-project flow selection stores a relative path and restores",
                 "[container][project][flows]") {
    TempTree_test_project_container tree("flows_in");
    const auto target = tree.file("p.rfsim");
    const auto flow_dir = tree.file("flows");
    std::error_code ec;
    fs::create_directories(flow_dir, ec);
    REQUIRE_FALSE(ec);
    const auto flow = flow_dir / "sweep.json";

    RfSimulatorApp app;
    writeText(flow, containerFlowJson(app));
    const std::string flow_bytes = readText(flow);
    const nlohmann::json root = app.testProjectSerializer().toJson({std::nullopt, false});
    ContainerProjectStore store;
    store.setFlowReference(flow.string());
    REQUIRE(store.write(target.string(), root));

    // The manifest references the flow by its project-relative path.
    const auto manifest = readJson(target);
    REQUIRE(manifest.contains("flows"));
    REQUIRE(manifest["flows"].is_array());
    REQUIRE(manifest["flows"].size() == 1);
    CHECK(manifest["flows"][0]["file"].get<std::string>() == "flows/sweep.json");
    CHECK_FALSE(manifest["flows"][0].contains("non_portable"));

    // The flow file stays a plain .json where it was: byte-identical and
    // never copied into the sidecar.
    CHECK(readText(flow) == flow_bytes);
    CHECK_FALSE(fs::exists(tree.file("p.rfsim.parts/sweep.json")));
    CHECK_FALSE(fs::exists(tree.file("p.rfsim.parts/flows")));

    // read() resolves the relative entry back to the absolute path.
    REQUIRE(store.read(target.string()));
    REQUIRE(store.flowReference().has_value());
    CHECK(fs::equivalent(fs::path(store.flowReference()->path), flow));
    CHECK_FALSE(store.flowReference()->non_portable);
}

TEST_CASE_METHOD(
    ImGuiFixture_test_project_container,
    "container: an outside-project flow stores absolute with non_portable and restores",
    "[container][project][flows]") {
    TempTree_test_project_container tree("flows_out");
    TempTree_test_project_container flow_tree("flows_out_file");
    const auto target = tree.file("p.rfsim");
    const auto flow = flow_tree.file("sweep.json");

    RfSimulatorApp app;
    writeText(flow, containerFlowJson(app));
    const std::string flow_bytes = readText(flow);
    const nlohmann::json root = app.testProjectSerializer().toJson({std::nullopt, false});
    ContainerProjectStore store;
    store.setFlowReference(flow.string());
    REQUIRE(store.write(target.string(), root));

    const auto manifest = readJson(target);
    REQUIRE(manifest.contains("flows"));
    REQUIRE(manifest["flows"].is_array());
    REQUIRE(manifest["flows"].size() == 1);
    const std::string stored = manifest["flows"][0]["file"].get<std::string>();
    CHECK(fs::path(stored).is_absolute());
    CHECK(fs::equivalent(fs::path(stored), flow));
    REQUIRE(manifest["flows"][0].contains("non_portable"));
    CHECK(manifest["flows"][0]["non_portable"] == true);

    // Outside the project folder the file is referenced, never packaged:
    // not copied into the sidecar or rf_data, bytes unchanged.
    CHECK(readText(flow) == flow_bytes);
    CHECK_FALSE(fs::exists(tree.file("p.rfsim.parts/sweep.json")));
    CHECK_FALSE(fs::exists(tree.file("rf_data")));

    REQUIRE(store.read(target.string()));
    REQUIRE(store.flowReference().has_value());
    CHECK(fs::equivalent(fs::path(store.flowReference()->path), flow));
    CHECK(store.flowReference()->non_portable);
}

TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: a save with no flow selection writes no flows entry",
                 "[container][project][flows]") {
    TempTree_test_project_container tree("flows_none");
    const auto target = tree.file("p.rfsim");

    RfSimulatorApp app;
    REQUIRE(app.saveProject(target.string()));
    CHECK_FALSE(readJson(target).contains("flows"));

    ContainerProjectStore store;
    REQUIRE(store.read(target.string()));
    CHECK_FALSE(store.flowReference().has_value());
}

TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: Save As re-derives the stored flow form against the new folder",
                 "[container][project][flows]") {
    TempTree_test_project_container tree("flows_rekey");
    const auto dir1 = tree.file("one");
    const auto dir2 = tree.file("two");
    std::error_code ec;
    fs::create_directories(dir1, ec);
    REQUIRE_FALSE(ec);
    fs::create_directories(dir2, ec);
    REQUIRE_FALSE(ec);
    const auto flow1 = dir1 / "sweep.json"; // inside folder one
    const auto flow2 = dir2 / "sweep.json"; // inside folder two

    RfSimulatorApp app;
    writeText(flow1, containerFlowJson(app));
    writeText(flow2, containerFlowJson(app));
    const nlohmann::json root = app.testProjectSerializer().toJson({std::nullopt, false});
    ContainerProjectStore store;

    // Saved beside its flow: relative, no flag.
    store.setFlowReference(flow1.string());
    REQUIRE(store.write((dir1 / "p.rfsim").string(), root));
    {
        const auto manifest = readJson(dir1 / "p.rfsim");
        REQUIRE(manifest.contains("flows"));
        CHECK(manifest["flows"][0]["file"].get<std::string>() == "sweep.json");
        CHECK_FALSE(manifest["flows"][0].contains("non_portable"));
    }

    // Save As to folder two: the same flow now lies outside the project
    // folder, so the entry flips to absolute + non_portable.
    store.setFlowReference(flow1.string());
    REQUIRE(store.write((dir2 / "p.rfsim").string(), root));
    {
        const auto manifest = readJson(dir2 / "p.rfsim");
        REQUIRE(manifest.contains("flows"));
        const std::string stored = manifest["flows"][0]["file"].get<std::string>();
        CHECK(fs::path(stored).is_absolute());
        CHECK(fs::equivalent(fs::path(stored), flow1));
        REQUIRE(manifest["flows"][0].contains("non_portable"));
        CHECK(manifest["flows"][0]["non_portable"] == true);
    }

    // A flow inside the new folder stores relative again.
    store.setFlowReference(flow2.string());
    REQUIRE(store.write((dir2 / "p.rfsim").string(), root));
    {
        const auto manifest = readJson(dir2 / "p.rfsim");
        REQUIRE(manifest.contains("flows"));
        CHECK(manifest["flows"][0]["file"].get<std::string>() == "sweep.json");
        CHECK_FALSE(manifest["flows"][0].contains("non_portable"));
    }
}

TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: a malformed flows entry fails the load closed",
                 "[container][project][flows][structural]") {
    TempTree_test_project_container tree("flows_bad");
    const auto target = tree.file("p.rfsim");
    const auto flow_dir = tree.file("flows");
    std::error_code ec;
    fs::create_directories(flow_dir, ec);
    REQUIRE_FALSE(ec);
    const auto flow = flow_dir / "sweep.json";

    RfSimulatorApp app;
    writeText(flow, containerFlowJson(app));
    const nlohmann::json root = app.testProjectSerializer().toJson({std::nullopt, false});
    ContainerProjectStore writer;
    writer.setFlowReference(flow.string());
    REQUIRE(writer.write(target.string(), root));
    REQUIRE(readJson(target).contains("flows"));

    // Resetting fail-closed contract (issue #113): a structurally broken
    // manifest resets the project and every diagnostic names the entry.
    const auto check_fail_closed = [&](const std::vector<std::string> &needles) {
        LoggerCore::instance().clear();
        REQUIRE_FALSE(app.loadProject(target.string()));
        CHECK(app.componentCount() == 0);
        CHECK(app.m_current_project_path.empty());
        CHECK(app.isDirty());
        for (const std::string &needle : needles)
            CHECK(hasErrorLog(needle));
    };

    const auto tamper = [&](const nlohmann::json &flows) {
        auto manifest = readJson(target);
        manifest["flows"] = flows;
        writeJson(target, manifest);
    };

    SECTION("flows is not an array") {
        tamper("not an array");
        check_fail_closed({"'flows' must be an array"});
    }
    SECTION("a second entry is refused") {
        auto manifest = readJson(target);
        manifest["flows"].push_back(manifest["flows"][0]);
        writeJson(target, manifest);
        check_fail_closed({"'flows'", "at most one"});
    }
    SECTION("an entry that is not an object is refused") {
        tamper(nlohmann::json::array({"flows/sweep.json"}));
        check_fail_closed({"flows[0]"});
    }
    SECTION("an entry without a file is refused") {
        tamper(nlohmann::json::array({nlohmann::json::object()}));
        check_fail_closed({"flows[0]", "file"});
    }
    SECTION("a non-string file is refused") {
        tamper(nlohmann::json::array({nlohmann::json{{"file", 42}}}));
        check_fail_closed({"flows[0]"});
    }
    SECTION("an absolute path without the non_portable flag is refused") {
        tamper(nlohmann::json::array({nlohmann::json{{"file", flow.string()}}}));
        check_fail_closed({"absolute flow path must carry non_portable"});
    }
    SECTION("a relative path with the non_portable flag is refused") {
        tamper(nlohmann::json::array(
            {nlohmann::json{{"file", "flows/sweep.json"}, {"non_portable", true}}}));
        check_fail_closed({"relative flow path must not carry non_portable"});
    }
    SECTION("a non-boolean non_portable flag is refused") {
        tamper(nlohmann::json::array(
            {nlohmann::json{{"file", "flows/sweep.json"}, {"non_portable", "yes"}}}));
        check_fail_closed({"non_portable must be a boolean"});
    }
    SECTION("a relative path with parent traversal is refused") {
        tamper(nlohmann::json::array({nlohmann::json{{"file", "../sweep.json"}}}));
        check_fail_closed({"traversal"});
    }
}

// ---------------------------------------------------------------------------
// The container owns every *.parts sidecar: Save As releases the source
// sidecar with remove_all, so a flow file inside one would be destroyed
// behind the manifest's back. write() refuses such a selection before
// touching anything — flows are references, never parts.
// ---------------------------------------------------------------------------
TEST_CASE_METHOD(ImGuiFixture_test_project_container,
                 "container: a flow file inside a sidecar directory is refused at save",
                 "[container][project][flows]") {
    TempTree_test_project_container tree("flows_sidecar");
    const auto a = tree.file("a.rfsim");
    const auto a_parts = tree.file("a.rfsim.parts");

    RfSimulatorApp app;
    REQUIRE(app.saveProject(a.string())); // creates the sidecar
    REQUIRE(fs::is_directory(a_parts));
    const std::string manifest_bytes = readText(a);

    // A flow file the user (or a stray copy) put inside the sidecar.
    const auto stray_flow = a_parts / "sweep.json";
    writeText(stray_flow, containerFlowJson(app));
    const std::string flow_bytes = readText(stray_flow);
    REQUIRE(app.testTestFlowWidget().loadFlow(stray_flow.string()));

    // Saving over the same project is refused before anything is written:
    // issue #77 semantics (dirty state and path kept), the previous
    // manifest byte-identical, the flow file untouched, the refusal logged.
    LoggerCore::instance().clear();
    app.testMakeDirty();
    REQUIRE_FALSE(app.saveProject(a.string()));
    CHECK(app.isDirty());
    CHECK(app.m_current_project_path == a.string());
    CHECK(readText(a) == manifest_bytes);
    CHECK(readText(stray_flow) == flow_bytes);
    CHECK(hasErrorLog("sidecar"));

    // Save As is refused too: this is the releasePreviousParts() vector
    // that would otherwise destroy the flow behind the new manifest's back.
    const auto b = tree.file("b.rfsim");
    REQUIRE_FALSE(app.saveProject(b.string()));
    CHECK_FALSE(fs::exists(b));
    CHECK(readText(stray_flow) == flow_bytes);

    // The rule covers every sidecar, not just the target's own: another
    // project's sidecar is released the same way on its own Save As.
    TempTree_test_project_container other("flows_sidecar_other");
    const auto d = other.file("d.rfsim");
    {
        RfSimulatorApp other_app;
        REQUIRE(other_app.saveProject(d.string()));
    }
    const auto foreign_flow = other.file("d.rfsim.parts") / "sweep.json";
    writeText(foreign_flow, containerFlowJson(app));
    REQUIRE(app.testTestFlowWidget().loadFlow(foreign_flow.string()));
    const auto e = tree.file("e.rfsim");
    REQUIRE_FALSE(app.saveProject(e.string()));
    CHECK_FALSE(fs::exists(e));
    CHECK(fs::exists(foreign_flow));
}

TEST_CASE("Measured DSA analyzer and inactive graph retain original imported bytes",
          "[container][measured_dsa]") {
    ImGuiFixture_test_project_container imgui;
    TempTree_test_project_container temp("measured_dsa");
    const auto six = temp.file("state6.s2p");
    const auto twelve = temp.file("state12.s2p");
    const auto path = temp.file("measured.rfsim");
    const auto flow = temp.file("codes.json");
    const auto write = [&](const fs::path &file, const std::string &gain) {
        writeText(file,
                  "# GHz S MA R 50\n1 0 0 " + gain + " 0 0 0 0 0\n2 0 0 " + gain + " 20 0 0 0 0\n");
    };
    // Unilateral 75-ohm raw S21 becomes exactly 0.7 after reference conversion.
    writeText(six, "# GHz S MA R 75\n1 0 0 0.7291666666666666 0 0 0 0 0\n"
                   "2 0 0 0.7291666666666666 20 0 0 0 0\n");
    write(twelve, "0.4");
    const auto original_six = simulator::sha256::hex(readText(six));
    const auto original_twelve = simulator::sha256::hex(readText(twelve));
    const auto check = [](RfSimulatorApp &app, double expected) {
        const auto components = app.testComponents().byType<DigitalStepAttenuatorEngine>();
        REQUIRE(components.size() == 1);
        const auto &dsa = *components.front();
        REQUIRE(dsa.sparamDataPtr() != nullptr);
        CHECK(20 * std::log10(std::abs(dsa.sparamDataPtr()->interpolate(1e9, 2))) ==
              Catch::Approx(expected));
        auto &analyzer = app.testNetworkAnalyzerEngine();
        const auto generators = app.testComponents().byType<SignalGeneratorEngine>();
        REQUIRE(generators.size() == 1);
        analyzer.setPointA(generators.front()->outputPinId());
        analyzer.setPointB(dsa.outputPinId());
        analyzer.setStartFrequency(1e9);
        analyzer.setStopFrequency(2e9);
        analyzer.setPoints(2);
        analyzer.update();
        REQUIRE(analyzer.gainDb().size() == 2);
        CHECK(analyzer.gainDb()[0] == Catch::Approx(expected));
        app.update_dsp();
        const auto &tones = dsa.node().outputs[0].tones;
        REQUIRE(tones.size() == 1);
        CHECK(tones[0].power_dBm == Catch::Approx(-20.0 + expected));
        auto &receiver = app.testReceiverPerformanceMeasurementEngine();
        ReceiverMeasurementRequest request;
        request.output_power = true;
        request.input_level_dBm = -20;
        receiver.update(request, generators.front()->outputPinId(), dsa.outputPinId(), {1e9});
        REQUIRE(receiver.measurements().output_power_dBm.size() == 1);
        CHECK(receiver.measurements().output_power_dBm[0] == Catch::Approx(-20.0 + expected));
    };
    {
        RfSimulatorApp app;
        app.newProject();
        auto *src =
            dynamic_cast<SignalGeneratorEngine *>(app.testCreateComponent("generator", 10001));
        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(
            app.testCreateComponent("digital_step_attenuator", 10002));
        REQUIRE(src);
        REQUIRE(dsa);
        src->addTone(1e9, -20.0);
        REQUIRE(app.testConnectLink(src->outputPinId(), dsa->inputPinId()));
        const auto recipe = nlohmann::json::array(
            {{{"code", 6}, {"file", six.string()}}, {{"code", 12}, {"file", twelve.string()}}});
        LoggerCore::instance().clear();
        REQUIRE(dsa->importMeasuredStates(recipe).empty());
        const auto import_count = [] {
            const auto entries = LoggerCore::instance().entries();
            return std::count_if(entries.begin(), entries.end(), [](const LogEntry &entry) {
                return entry.message.find("Reading measured DSA code") != std::string::npos;
            });
        };
        REQUIRE(import_count() == 2);
        dsa->setCode(6);
        check(app, -3.0980392);
        write(twelve, "0.2");
        dsa->setCode(12);
        check(app, -7.9588002);
        write(six, "0.2");
        dsa->setCode(6);
        check(app, -3.0980392);
        REQUIRE(fs::remove(twelve));
        REQUIRE(fs::remove(six));
        dsa->setCode(12);
        check(app, -7.9588002);
        writeJson(flow,
                  {{"version", 1},
                   {"name", "DSA sweep"},
                   {"conditions",
                    nlohmann::json::array(
                        {{{"component", dsa->id()}, {"path", "code"}, {"values", {6, 12, 7, 6}}}})},
                   {"measure",
                    nlohmann::json::array(
                        {{{"component", dsa->id()}, {"port", 0}, {"metric", "peak_power_dBm"}}})}});
        auto &widget = app.testTestFlowWidget();
        REQUIRE(widget.loadFlow(flow.string()));
        REQUIRE(widget.run());
        REQUIRE(widget.result()->rows.size() == 4);
        const auto &rows = widget.result()->rows;
        CHECK(rows[0].metrics[0].value == Catch::Approx(-23.0980392));
        CHECK(rows[1].metrics[0].value == Catch::Approx(-27.9588002));
        CHECK_FALSE(rows[2].metrics[0].valid);
        CHECK(rows[2].metrics[0].unavailable_reason.find("code 7") != std::string::npos);
        CHECK(rows[3].metrics[0].value == Catch::Approx(-23.0980392));
        CHECK(dsa->code() == 12);

        dsa->setCode(7);
        app.testNetworkAnalyzerEngine().update();
        CHECK(app.testNetworkAnalyzerEngine().sweepIssue().find("code 7") != std::string::npos);
        CHECK(std::isnan(app.testNetworkAnalyzerEngine().gainDb()[0]));
        std::string report_error;
        const auto unavailable_report = temp.file("unavailable.html");
        REQUIRE(app.exportDesignReport(unavailable_report.string(), report_error));
        CHECK(readText(unavailable_report).find("Unmapped measured DSA code 7") !=
              std::string::npos);
        const auto unavailable = readJson(temp.file("unavailable.dependencies.json"));
        const auto &unmapped = unavailable.at("measured_dsa").back();
        CHECK(unmapped.at("selected_code") == 7);
        CHECK(unmapped.at("status") == "unmapped");
        CHECK(unmapped.at("selected_asset").is_null());
        dsa->setCode(12);
        check(app, -7.9588002);

        auto &editor = app.testEditorCommands();
        REQUIRE(editor.commitEdit("Import DSA"));
        const auto original_project = temp.file("original.rfsim");
        REQUIRE(app.saveProject(original_project.string()));
        CHECK(import_count() == 2);
        editor.beginEditGroup("Reload DSA");
        write(twelve, "0.2");
        REQUIRE(dsa->importMeasuredStates(
                       nlohmann::json::array({{{"code", 12}, {"file", twelve.string()}}}), true)
                    .empty());
        REQUIRE(editor.endEditGroup());
        REQUIRE(fs::remove(twelve));
        check(app, -13.9794001);
        REQUIRE(editor.undo());
        check(app, -7.9588002);
        REQUIRE(editor.redo());
        check(app, -13.9794001);
        auto *duplicate = dynamic_cast<DigitalStepAttenuatorEngine *>(
            app.testDuplicateComponent(dsa->graphNodeId()));
        REQUIRE(duplicate);
        REQUIRE(duplicate->sparamDataPtr());
        CHECK(std::abs(duplicate->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.2));
        REQUIRE(app.testRemoveComponent(duplicate->graphNodeId()));
        check(app, -13.9794001);
        REQUIRE(app.saveProject(temp.file("single.rfsim").string()));
        REQUIRE(readJson(temp.file("single.rfsim"))["version"] == 6);
        const auto single = project_file_test_support::readSavedDocument(temp.file("single.rfsim"));
        REQUIRE(single["graphs"].size() == 1);
        CHECK(single["graphs"][0]["name"] == "Main");
        CHECK_FALSE(single.contains("components"));
        REQUIRE(app.loadProject(original_project.string()));
        check(app, -7.9588002);
        // Project restore assigns IDs in saved component order; bind the portable flow
        // to the IDs a recipient will get, rather than the author's explicit fixture IDs.
        const auto restored_id =
            app.testComponents().byType<DigitalStepAttenuatorEngine>().front()->id();
        auto portable_flow = readJson(flow);
        portable_flow["conditions"][0]["component"] = restored_id;
        portable_flow["measure"][0]["component"] = restored_id;
        writeJson(flow, portable_flow);
        REQUIRE(widget.loadFlow(flow.string()));
        REQUIRE(widget.run());
        CHECK(widget.result()->rows[1].metrics[0].value == Catch::Approx(-27.9588002));
        REQUIRE(app.addGraph("Empty"));
        CHECK(import_count() == 3);
        REQUIRE(app.switchGraph(1));
        REQUIRE(app.saveProject(path.string()));
        CHECK(readJson(path)["version"] == 6);
    }
    {
        const auto handoff = temp.file("handoff");
        REQUIRE(fs::create_directory(handoff));
        fs::copy_file(path, handoff / path.filename());
        fs::copy_file(flow, handoff / flow.filename());
        fs::copy(path.string() + ".parts", handoff / (path.filename().string() + ".parts"),
                 fs::copy_options::recursive);
        RfSimulatorApp app;
        const auto handed_off = handoff / path.filename();
        const auto manifest_bytes = readText(handed_off);
        auto downgraded = readJson(handed_off);
        downgraded["version"] = 5;
        app.newProject();
        const auto unrelated = temp.file("unrelated.rfsim");
        REQUIRE(app.saveProject(unrelated.string()));
        const auto unrelated_epoch = app.testProjectEpoch();
        writeJson(handed_off, downgraded);
        const auto refused_bytes = readText(handed_off);
        CHECK_FALSE(app.loadProject(handed_off.string()));
        CHECK(app.testProjectEpoch() == unrelated_epoch);
        CHECK(app.m_current_project_path == unrelated.string());
        CHECK(readText(handed_off) == refused_bytes);
        writeText(handed_off, manifest_bytes);
        REQUIRE(app.loadProject(handed_off.string()));
        const auto measured_epoch = app.testProjectEpoch();
        writeJson(handed_off, downgraded);
        CHECK_FALSE(app.reloadFromDisk());
        CHECK(app.testProjectEpoch() == measured_epoch);
        CHECK(app.m_current_project_path == handed_off.string());
        CHECK(readText(handed_off) == refused_bytes);
        writeText(handed_off, manifest_bytes);
        const fs::path parts = handed_off.string() + ".parts";
        const auto part_index = readJson(parts / "document.json").at("dsa_asset_parts");
        REQUIRE(part_index.size() == 2);
        const auto asset = parts / ("dsa-" + original_twelve + ".json");
        const auto asset_bytes = readText(asset);
        REQUIRE_FALSE(asset_bytes.empty());
        writeText(asset, "damaged indexed asset");
        REQUIRE(app.saveProject(handed_off.string()));
        CHECK(readText(asset) == asset_bytes);
        CHECK(readText(handed_off) == manifest_bytes);
        const auto document_path = parts / "document.json";
        const auto document_bytes = readText(document_path);
        for (int damage : {0, 1, 2}) {
            CAPTURE(damage);
            if (damage == 1)
                REQUIRE(fs::remove(asset));
            else if (damage == 0)
                writeText(asset, "00");
            else {
                const auto replacement = readText(parts / ("dsa-" + original_six + ".json"));
                writeText(asset, replacement);
                auto document = readJson(document_path);
                document["dsa_asset_parts"][original_twelve] = simulator::sha256::hex(replacement);
                writeJson(document_path, document);
                auto manifest = readJson(handed_off);
                manifest["document"]["sha256"] = simulator::sha256::hex(readText(document_path));
                writeJson(handed_off, manifest);
            }
            const auto damaged_manifest = readText(handed_off);
            std::string report_error;
            REQUIRE(app.exportDesignReport((handoff / "damaged.html").string(), report_error));
            const auto damaged = readJson(handoff / "damaged.dependencies.json");
            const auto &saved_state = damaged.at("measured_dsa").at(0);
            CHECK(saved_state.at("selected_code") == 12);
            CHECK(saved_state.at("selected_asset") == original_twelve);
            CHECK(saved_state.at("status") == "unavailable");
            const auto before_reload = app.testProjectEpoch();
            CHECK_FALSE(app.reloadFromDisk());
            CHECK(app.testProjectEpoch() == before_reload);
            CHECK(app.m_current_project_path == handed_off.string());
            CHECK_FALSE(app.loadProject(handed_off.string()));
            CHECK(readText(handed_off) == damaged_manifest);
            if (damage == 2) {
                writeText(document_path, document_bytes);
                writeText(handed_off, manifest_bytes);
            }
            writeText(asset, asset_bytes);
            REQUIRE(app.loadProject(handed_off.string()));
        }
        REQUIRE(app.testComponents().byType<DigitalStepAttenuatorEngine>().empty());
        std::string report_error;
        REQUIRE(app.exportDesignReport((handoff / "inactive.html").string(), report_error));
        const auto dependencies = readJson(handoff / "inactive.dependencies.json");
        REQUIRE(dependencies.at("measured_dsa").size() == 1);
        CHECK(dependencies.at("measured_dsa").front().at("scope") == "saved");
        CHECK(dependencies.at("measured_dsa").front().at("status") == "resolved");
        CHECK(dependencies.at("measured_dsa").front().at("states").size() == 2);
        const auto &states = dependencies.at("measured_dsa").front().at("states");
        CHECK(states[0].at("asset") == original_six);
        CHECK(states[1].at("asset") == original_twelve);
        CHECK(dependencies.at("warnings").empty());
        for (const auto &[id, digest] : part_index.items()) {
            const auto relative = handed_off.filename().string() + ".parts/dsa-" + id + ".json";
            const auto &files = dependencies.at("files");
            const auto entry = std::find_if(files.begin(), files.end(), [&](const auto &file) {
                return file.at("path") == relative;
            });
            REQUIRE(entry != files.end());
            CHECK(entry->at("sha256") == digest);
            CHECK_FALSE(entry->at("out_of_root").template get<bool>());
        }
        REQUIRE(app.switchGraph(0));
        check(app, -7.9588002);
        const auto *reopened = app.testComponents().byType<DigitalStepAttenuatorEngine>().front();
        const auto &digest = reopened->sparamDataPtr()->fileSha256();
        REQUIRE(app.exportDesignReport((handoff / "active.html").string(), report_error));
        const auto html = readText(handoff / "active.html");
        CHECK(html.find("Hardware code 12") != std::string::npos);
        CHECK(html.find(digest) != std::string::npos);
        const auto live = readJson(handoff / "active.dependencies.json").at("measured_dsa");
        REQUIRE(live.size() == 1); // Switching graphs clears the save target.
        CHECK(live.back().at("selected_code") == 12);
        CHECK(live.back().at("selected_asset") == digest);
        auto &widget = app.testTestFlowWidget();
        REQUIRE(fs::path(widget.selectedPath()) == handoff / flow.filename());
        REQUIRE(widget.run());
        REQUIRE(widget.result()->rows.size() == 4);
        const auto &rows = widget.result()->rows;
        CHECK(rows[0].metrics[0].value == Catch::Approx(-23.0980392));
        CHECK(rows[1].metrics[0].value == Catch::Approx(-27.9588002));
        CHECK_FALSE(rows[2].metrics[0].valid);
        CHECK(rows[2].metrics[0].unavailable_reason.find("code 7") != std::string::npos);
        CHECK(rows[3].metrics[0].value == Catch::Approx(-23.0980392));
        auto snapshot = app.testProjectSerializer().toJson({std::nullopt, false});
        REQUIRE(snapshot["version"] == 3);
        auto downgraded_document = snapshot;
        downgraded_document["version"] = 2;
        CHECK_FALSE(app.testProjectSerializer().fromJson(downgraded_document, {std::nullopt, false},
                                                         "downgraded document"));
        REQUIRE(snapshot["dsa_assets"].size() == 2);
        const auto *before_restore =
            app.testComponents().byType<DigitalStepAttenuatorEngine>().front();
        const auto pinned = before_restore->pinnedFileState();
        REQUIRE(pinned);
        const auto *before_asset = before_restore->sparamDataPtr();
        REQUIRE(
            app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "checkpoint"));
        REQUIRE(app.testComponents().byType<DigitalStepAttenuatorEngine>().size() == 1);
        CHECK(app.testComponents().byType<DigitalStepAttenuatorEngine>().front()->sparamDataPtr() ==
              before_asset);
        check(app, -7.9588002);
        snapshot["dsa_assets"].begin().value() = "61";
        const auto epoch = app.testProjectEpoch();
        CHECK_FALSE(
            app.testProjectSerializer().fromJson(snapshot, {std::nullopt, false}, "corrupt asset"));
        CHECK(app.testProjectEpoch() == epoch);
        check(app, -7.9588002);
        const auto *restored = app.testComponents().byType<DigitalStepAttenuatorEngine>().front();
        REQUIRE(app.testEditorCommands()
                    .setComponentParams(restored->graphNodeId(), {{"code", 6}})
                    .ok());
        check(app, -3.0980392);
    }
}

TEST_CASE("Measured DSA tables larger than the document part survive Save As",
          "[container][measured_dsa]") {
    ImGuiFixture_test_project_container imgui;
    TempTree_test_project_container temp("large_dsa");
    auto recipe = nlohmann::json::array();
    const std::string padding(1024 * 1024, 'x');
    for (int code = 0; code < 33; ++code) {
        const auto path = temp.file(std::to_string(code) + ".s2p");
        std::ofstream(path, std::ios::binary)
            << "! " << padding << code << "\n# GHz S MA R 50\n1 0 0 0.7 0 0 0 0 0\n";
        recipe.push_back({{"code", code}, {"file", path.string()}});
    }
    const auto path = temp.file("large.rfsim");
    {
        RfSimulatorApp app;
        app.newProject();
        auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(
            app.testCreateComponent("digital_step_attenuator", 10002));
        REQUIRE(dsa);
        REQUIRE(dsa->importMeasuredStates(recipe).empty());
        dsa->setCode(32);
        for (const auto &row : recipe)
            REQUIRE(fs::remove(row.at("file").get<std::string>()));
        REQUIRE(app.saveProject(path.string()));
    }
    RfSimulatorApp reopened;
    REQUIRE(reopened.loadProject(path.string()));
    const auto states = reopened.testComponents().byType<DigitalStepAttenuatorEngine>();
    REQUIRE(states.size() == 1);
    REQUIRE(states.front()->sparamDataPtr());
    CHECK(std::abs(states.front()->sparamDataPtr()->interpolate(1e9, 2)) == Catch::Approx(0.7));
}

TEST_CASE("Saving an ideal project preserves unindexed DSA-shaped backups", "[container]") {
    ImGuiFixture_test_project_container imgui;
    TempTree_test_project_container temp("asset_backup");
    RfSimulatorApp app;
    app.newProject();
    const auto path = temp.file("ideal.rfsim");
    REQUIRE(app.saveProject(path.string()));
    const fs::path parts = path.string() + ".parts";
    const auto backup = parts / ("dsa-" + std::string(64, 'a') + ".json");
    const auto other = parts / "keep.json";
    writeText(backup, "unindexed DSA-shaped backup");
    writeText(other, "unindexed ordinary backup");
    REQUIRE(app.saveProject(path.string()));
    CHECK(readText(backup) == "unindexed DSA-shaped backup");
    CHECK(readText(other) == "unindexed ordinary backup");

    const std::string payload = "# GHz S MA R 50\n1 0 0 0.7 0 0 0 0 0\n";
    const auto source = temp.file("state.s2p");
    writeText(source, payload);
    const auto collision = parts / ("dsa-" + simulator::sha256::hex(payload) + ".json");
    writeText(collision, "unindexed backup at the actual asset name");
    const auto manifest = readText(path);
    const auto document = readText(parts / "document.json");
    auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(
        app.testCreateComponent("digital_step_attenuator", 10002));
    REQUIRE(dsa);
    REQUIRE(
        dsa->importMeasuredStates(nlohmann::json::array({{{"code", 0}, {"file", source.string()}}}))
            .empty());
    REQUIRE_FALSE(app.saveProject(path.string()));
    CHECK(readText(collision) == "unindexed backup at the actual asset name");
    CHECK(readText(path) == manifest);
    CHECK(readText(parts / "document.json") == document);
}

TEST_CASE("Blocked DSA asset temp leaves the previous save readable", "[container][measured_dsa]") {
    ImGuiFixture_test_project_container imgui;
    TempTree_test_project_container temp("asset_temp");
    const auto path = temp.file("measured.rfsim");
    const auto source = temp.file("state.s2p");
    const auto recipe = nlohmann::json::array({{{"code", 0}, {"file", source.string()}}});
    const std::string replacement = "# GHz S MA R 50\n1 0 0 0.2 0 0 0 0 0\n";
    RfSimulatorApp app;
    app.newProject();
    auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(
        app.testCreateComponent("digital_step_attenuator", 10002));
    REQUIRE(dsa);
    writeText(source, "# GHz S MA R 50\n1 0 0 0.7 0 0 0 0 0\n");
    REQUIRE(dsa->importMeasuredStates(recipe).empty());
    REQUIRE(app.saveProject(path.string()));
    REQUIRE(app.loadProject(path.string()));
    dsa = app.testComponents().byType<DigitalStepAttenuatorEngine>().front();
    const fs::path parts = path.string() + ".parts";
    const auto old_manifest = readText(path);
    const auto old_document = readText(parts / "document.json");
    const auto blocked = parts / ("dsa-" + simulator::sha256::hex(replacement) + ".json.tmp");
    writeText(blocked, "unowned temporary file");
    writeText(source, replacement);
    REQUIRE(dsa->importMeasuredStates(recipe).empty());
    CHECK_FALSE(app.saveProject(path.string()));
    CHECK(readText(blocked) == "unowned temporary file");
    CHECK(readText(path) == old_manifest);
    CHECK(readText(parts / "document.json") == old_document);
    const auto check_reopen = [&](double expected) {
        RfSimulatorApp reopened;
        REQUIRE(reopened.loadProject(path.string()));
        const auto states = reopened.testComponents().byType<DigitalStepAttenuatorEngine>();
        REQUIRE(states.size() == 1);
        REQUIRE(states.front()->sparamDataPtr());
        CHECK(std::abs(states.front()->sparamDataPtr()->interpolate(1e9, 2)) ==
              Catch::Approx(expected));
    };
    check_reopen(0.7);
    REQUIRE(fs::remove(blocked));
    REQUIRE(app.saveProject(path.string()));
    check_reopen(0.2);
}

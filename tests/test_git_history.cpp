#include "git_history_model.h"

#include "sha256.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

using namespace simulator::git_history;

namespace {

class TempTree_test_git_history {
  public:
    TempTree_test_git_history() {
        static std::atomic<unsigned> sequence{0};
        root = fs::temp_directory_path() / ("rfsim_git_history_" + test_temp_paths::processTag() +
                                            "_" + std::to_string(sequence.fetch_add(1)));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root);
    }

    ~TempTree_test_git_history() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    fs::path root;
};

void runGitCommand(const fs::path &directory, std::string_view arguments) {
    const std::string original = fs::current_path().string();
    fs::current_path(directory);
    const std::string command = "git " + std::string(arguments);
    const int status = std::system(command.c_str());
    fs::current_path(original);
    REQUIRE(status == 0);
}

void writeFile(const fs::path &path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    REQUIRE(output.is_open());
    output << contents;
    REQUIRE(output.good());
}

void initializeRepository(const fs::path &directory) {
    fs::create_directories(directory);
    runGitCommand(directory, "init --quiet");
    runGitCommand(directory, "config user.name \"TRS-63 Test\"");
    runGitCommand(directory, "config user.email trs63@example.test");
    runGitCommand(directory, "config commit.gpgsign false");
}

// v1 project with one amplifier and one generator, straight from the
// ProjectSerializer encoding: type + params at the root, links by array index.
std::string v1Project(int amplitude, int link_from, int link_to) {
    return R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": )" +
           std::to_string(amplitude) +
           R"(, "frequency": 1000000000.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}}
  ],
  "links": [
    {"from": )" +
           std::to_string(link_from) + R"(, "from_port": 0, "to": )" + std::to_string(link_to) +
           R"(, "to_port": 0}
  ]
})";
}

// v2 project with two named graphs.
std::string v2Project(int amp_gain, bool include_main_link) {
    std::string main_link =
        include_main_link ? R"(, "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}])"
                          : "";
    return R"({
  "version": 2,
  "graphs": [
    {"name": "Main", "state": {"components": [
        {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0}},
        {"type": "Amplifier", "params": {"gain_db": )" +
           std::to_string(amp_gain) + R"(}}])" + main_link + R"(}},
    {"name": "Scratch", "state": {"components": [
        {"type": "Mixer", "params": {"lo_hz": 2000000000.0}}]}}
  ],
  "active_graph": 0
})";
}

const HistoryDiff &diffOf(GitHistoryModel &model, const DiffRequest &request) {
    REQUIRE(model.runDiff(request));
    return model.diff();
}

} // namespace

TEST_CASE("Git history commit list is capped and parsed", "[git_history][log]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");

    SECTION("no commits yet") {
        REQUIRE(model.refreshCommits());
        REQUIRE(model.repositoryAvailable());
        CHECK(model.commits().empty());
    }

    for (int i = 0; i < 5; ++i) {
        writeFile(repository / "project.rfsim", "rev " + std::to_string(i));
        runGitCommand(repository, "add project.rfsim");
        runGitCommand(repository, "commit --quiet -m rev" + std::to_string(i));
    }
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 5);
    CHECK(model.commits().front().subject == "rev4"); // newest first
    CHECK(model.commits().front().sha.size() == 40);
    CHECK(model.commits().front().short_sha.size() == 7);
    CHECK(model.commits().back().subject == "rev0");
}

TEST_CASE("Git history commit list caps at kMaxCommits", "[git_history][log]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    writeFile(repository / "project.rfsim", "seed");
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m seed");
    // 250 commits exceeds the cap of 200. Each touches the project file so the
    // panel's pathspec keeps the whole list.
    for (int i = 0; i < 249; ++i) {
        writeFile(repository / "project.rfsim", "fill " + std::to_string(i));
        runGitCommand(repository, "add project.rfsim");
        runGitCommand(repository, "commit --quiet -m fill" + std::to_string(i));
    }
    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    CHECK(model.commits().size() == GitHistoryModel::kMaxCommits);
}

TEST_CASE("Structural diff reports added, removed, and changed components", "[git_history][diff]") {
    // Old: generator -10 dBm + amplifier 12 dB, linked. New: generator -5 dBm
    // (parameter change), amplifier removed, mixer added.
    const std::string old_json = v1Project(-10, 0, 1);
    const std::string new_json = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -5.0, "frequency": 1000000000.0}},
    {"type": "Mixer", "params": {"lo_hz": 1500000000.0}}
  ],
  "links": []
})";
    const auto graphs = diffProjectJson(old_json, new_json);
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].name == "Main");
    REQUIRE(graphs[0].added_components.size() == 1);
    CHECK(graphs[0].added_components[0].type == "Mixer");
    REQUIRE(graphs[0].removed_components.size() == 1);
    CHECK(graphs[0].removed_components[0].type == "Amplifier");
    REQUIRE(graphs[0].changed_components.size() == 1);
    CHECK(graphs[0].changed_components[0].type == "SignalGenerator");
    const auto &changed = graphs[0].changed_components[0];
    REQUIRE(changed.changed_params.size() == 1);
    CHECK(changed.changed_params[0].key == "amplitude");
    CHECK(changed.changed_params[0].old_value == "-10");
    CHECK(changed.changed_params[0].new_value == "-5.0");
    // The link to the removed amplifier disappeared; nothing new replaced it.
    REQUIRE(graphs[0].removed_links.size() == 1);
    CHECK(graphs[0].removed_links[0].to.index == 1);
    CHECK(graphs[0].added_links.empty());
}

TEST_CASE("Structural diff reports a position-only move as one moved component",
          "[git_history][diff]") {
    // The same generator at a different editor position: one "moved" row, not
    // removed+added, and not a changed row.
    const std::string old_json = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 100.0, "y": 200.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 400.0, "y": 200.0}}
  ],
  "links": []
})";
    const std::string new_json = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 150.0, "y": 260.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 450.0, "y": 260.0}}
  ],
  "links": []
})";
    const auto graphs = diffProjectJson(old_json, new_json);
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].added_components.empty());
    CHECK(graphs[0].removed_components.empty());
    CHECK(graphs[0].changed_components.empty());
    REQUIRE(graphs[0].moved_components.size() == 2);
    CHECK(graphs[0].moved_components[0].type == "SignalGenerator");
    CHECK(graphs[0].moved_components[0].old_index == 0);
    CHECK(graphs[0].moved_components[0].new_index == 0);
    CHECK(graphs[0].moved_components[0].old_pos == "100.0, 200.0");
    CHECK(graphs[0].moved_components[0].new_pos == "150.0, 260.0");
}

TEST_CASE("A moved component with changed parameters stays a changed row", "[git_history][diff]") {
    const std::string old_json = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 100.0, "y": 200.0}}
  ],
  "links": []
})";
    const std::string new_json = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -5.0, "frequency": 1000000000.0},
     "pos": {"x": 150.0, "y": 260.0}}
  ],
  "links": []
})";
    const auto graphs = diffProjectJson(old_json, new_json);
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].moved_components.empty());
    REQUIRE(graphs[0].changed_components.size() == 1);
    CHECK(graphs[0].changed_components[0].changed_params.size() == 1);
    CHECK(graphs[0].changed_components[0].changed_params[0].key == "amplitude");
}

TEST_CASE("A pair with no position on either side is not a move", "[git_history][diff]") {
    // pos-less components (a hand-written or future file shape) compare equal
    // when their parameters match: no moved row, no changed row.
    const auto graphs = diffProjectJson(v1Project(-10, 0, 1), v1Project(-10, 0, 1));
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].moved_components.empty());
    CHECK(graphs[0].changed_components.empty());
    CHECK(graphs[0].added_components.empty());
    CHECK(graphs[0].removed_components.empty());
}

TEST_CASE("Structural diff keeps a moved component's links", "[git_history][diff]") {
    // Old: gen(0) -> amp(1). New: mixer inserted at 0, gen moved to 1 with the
    // same parameters; the link survives as gen -> amp after re-matching.
    const std::string old_json = v1Project(-10, 0, 1);
    const std::string new_json = R"({
  "version": 1,
  "components": [
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}},
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}}
  ],
  "links": [
    {"from": 1, "from_port": 0, "to": 2, "to_port": 0}
  ]
})";
    const auto graphs = diffProjectJson(old_json, new_json);
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].added_components.size() == 1);
    CHECK(graphs[0].added_components[0].type == "Mixer");
    CHECK(graphs[0].removed_components.empty());
    CHECK(graphs[0].changed_components.empty());
    CHECK(graphs[0].added_links.empty());
    CHECK(graphs[0].removed_links.empty());
}

TEST_CASE("Legacy amp reorder preserves links with omitted params", "[git_history][diff]") {
    const std::string old_text = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {}},
    {"type": "Amplifier", "pos": {"x": 100, "y": 0}},
    {"type": "Amplifier", "params": {}, "pos": {"x": 200, "y": 0}}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]
})";
    auto new_doc = nlohmann::json::parse(old_text);
    std::swap(new_doc["components"][1], new_doc["components"][2]);
    new_doc["links"][0]["to"] = 2;
    const auto graphs = diffProjectJson(old_text, new_doc.dump());
    REQUIRE(graphs.size() == 1);
    CHECK(graphs[0].added_links.empty());
    CHECK(graphs[0].removed_links.empty());
    CHECK(graphs[0].moved_components.empty());
}

TEST_CASE("Structural diff handles v2 graph records", "[git_history][diff]") {
    const auto graphs = diffProjectJson(v2Project(12.0, true), v2Project(20.0, false));
    REQUIRE(graphs.size() == 2);
    REQUIRE(graphs[0].name == "Main");
    CHECK(graphs[0].changed_components.size() == 1);
    CHECK(graphs[0].changed_components[0].type == "Amplifier");
    CHECK(graphs[0].removed_links.size() == 1);
    REQUIRE(graphs[1].name == "Scratch");
    CHECK(graphs[1].added_components.empty());
}

TEST_CASE("Structural diff reports a graph added or removed wholesale", "[git_history][diff]") {
    // v1 -> v2 where every record is renamed: the implicit Main disappears and
    // two new graphs appear.
    const std::string renamed = R"({
  "version": 2,
  "graphs": [
    {"name": "Shifted", "state": {"components": [
        {"type": "Mixer", "params": {"lo_hz": 1000000000.0}}]}}
  ],
  "active_graph": 0
})";
    const auto graphs = diffProjectJson(v1Project(-10, 0, 1), renamed);
    REQUIRE(graphs.size() == 2);
    CHECK(graphs[0].name == "Main");
    CHECK(!graphs[0].removed_components.empty());
    CHECK(graphs[1].name == "Shifted");
    CHECK(!graphs[1].added_components.empty());
}

TEST_CASE("Structural diff of empty inputs is empty", "[git_history][diff]") {
    CHECK(diffProjectJson("", "{}").empty());
    CHECK(diffProjectJson("{}", "not json").empty());
}

TEST_CASE("Git history diff runs against real commits and the worktree", "[git_history][query]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    writeFile(repository / "project.rfsim", v1Project(-10, 0, 1));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m first");
    writeFile(repository / "project.rfsim", v1Project(-5, 0, 1));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m second");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1; // "first"
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0; // "second"
    REQUIRE(model.runDiff(request));
    CHECK(model.diff().old_label == model.commits()[1].short_sha);
    CHECK(model.diff().new_label == model.commits()[0].short_sha);
    REQUIRE(model.diff().graphs.size() == 1);
    REQUIRE(model.diff().graphs[0].changed_components.size() == 1);
    CHECK(model.diff().graphs[0].changed_components[0].changed_params[0].key == "amplitude");
    CHECK(model.diff().note.empty());

    // Unsaved in-memory edits are outside the tab's scope: the note names the
    // on-disk file whenever a side is the worktree.
    DiffRequest worktree_request = request;
    worktree_request.new_side = DiffSide::Worktree;
    REQUIRE(model.runDiff(worktree_request));
    CHECK(model.diff().new_label == "worktree");
    CHECK(!model.diff().note.empty());
}

TEST_CASE("Git history reports its failure modes", "[git_history][errors]") {
    GitHistoryModel untitled;
    untitled.setProjectPath({});
    DiffRequest request;
    CHECK_FALSE(untitled.runDiff(request));
    CHECK(untitled.lastError().code == DiffError::NoProjectFile);

    TempTree_test_git_history tree;
    const fs::path plain = tree.root / "plain";
    fs::create_directories(plain);
    GitHistoryModel outside;
    outside.setProjectPath(plain / "project.rfsim");
    CHECK_FALSE(outside.refreshCommits());
    CHECK_FALSE(outside.repositoryAvailable());
    CHECK_FALSE(outside.runDiff(request));
    CHECK(outside.lastError().code == DiffError::NotARepository);

    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    GitHistoryModel empty;
    empty.setProjectPath(repository / "project.rfsim");
    REQUIRE(empty.refreshCommits());
    CHECK(empty.repositoryAvailable());
    CHECK(empty.commits().empty());
    CHECK_FALSE(empty.runDiff(request));
    CHECK(empty.lastError().code == DiffError::EmptyRevision);
}

TEST_CASE("Git history distinguishes a missing blob from unusable git", "[git_history][errors]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    // The file only exists from the second commit on.
    runGitCommand(repository, "commit --quiet --allow-empty -m noproject");
    writeFile(repository / "project.rfsim", v1Project(-10, 0, 1));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m withfile");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1; // the commit without the file
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0;
    CHECK_FALSE(model.runDiff(request));
    CHECK(model.lastError().code == DiffError::BlobMissing);

    SECTION("a project change re-proves the repository") {
        // setProjectPath must reset m_repository_available: a stale true would
        // let runDiff() skip the NotARepository guard, a stale false would pin
        // the not-a-repository warning after moving back into a real repository.
        REQUIRE(model.repositoryAvailable());
        model.setProjectPath(tree.root / "plain.rfsim");
        CHECK_FALSE(model.repositoryAvailable());
        CHECK(model.commits().empty());
        CHECK(model.diff().graphs.empty());
    }
}

TEST_CASE("Git history reads a project in a repository subdirectory", "[git_history][query]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    const fs::path subdirectory = repository / "circuits" / "nested";
    fs::create_directories(subdirectory);
    // Committed under its subdirectory path, so a repo-root-relative pathspec
    // would read as BlobMissing.
    writeFile(subdirectory / "project.rfsim", v1Project(-10, 0, 1));
    runGitCommand(repository, "add circuits/nested/project.rfsim");
    runGitCommand(repository, "commit --quiet -m nested");
    writeFile(subdirectory / "project.rfsim", v1Project(-5, 0, 1));
    runGitCommand(repository, "add circuits/nested/project.rfsim");
    runGitCommand(repository, "commit --quiet -m nested2");

    GitHistoryModel model;
    model.setProjectPath(subdirectory / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1;
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0;
    REQUIRE(model.runDiff(request));
    REQUIRE(model.diff().graphs.size() == 1);
    REQUIRE(model.diff().graphs[0].changed_components.size() == 1);
    CHECK(model.diff().graphs[0].changed_components[0].changed_params[0].key == "amplitude");
}

TEST_CASE("Git history refuses identical sides", "[git_history][errors]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    writeFile(repository / "project.rfsim", v1Project(-10, 0, 1));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m first");
    writeFile(repository / "project.rfsim", v1Project(-5, 0, 1));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m second");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());

    DiffRequest same_commit;
    same_commit.old_side = DiffSide::OldRevision;
    same_commit.old_commit_index = 0;
    same_commit.new_side = DiffSide::OldRevision;
    same_commit.new_commit_index = 0;
    CHECK_FALSE(model.runDiff(same_commit));
    CHECK(model.lastError().code == DiffError::EmptyRevision);

    DiffRequest both_worktree;
    both_worktree.old_side = DiffSide::Worktree;
    both_worktree.new_side = DiffSide::Worktree;
    CHECK_FALSE(model.runDiff(both_worktree));
    CHECK(model.lastError().code == DiffError::EmptyRevision);
}

// ---- Overlay seam (TRS-68): exported parse + match for the graphical overlay ----

TEST_CASE("parseGraphsJson parses v1 and v2 shapes and exposes components, links, and positions",
          "[git_history][overlay]") {
    const std::vector<ParsedGraphData> v1 = parseGraphsJson(v1Project(-5, 0, 1));
    REQUIRE(v1.size() == 1);
    CHECK(v1[0].name == "Main");
    REQUIRE(v1[0].components.size() == 2);
    CHECK(v1[0].components[0].type == "SignalGenerator");
    CHECK(v1[0].components[0].params["amplitude"] == -5.0);
    CHECK_FALSE(v1[0].components[0].has_pos);
    CHECK(v1[0].components[1].type == "Amplifier");
    REQUIRE(v1[0].links.size() == 1);
    CHECK(v1[0].links[0].from == 0);
    CHECK(v1[0].links[0].to == 1);

    const std::vector<ParsedGraphData> v2 = parseGraphsJson(v2Project(7.0, true));
    REQUIRE(v2.size() == 2);
    CHECK(v2[0].name == "Main");
    CHECK(v2[1].name == "Scratch");
    CHECK(v2[0].components[1].params["gain_db"] == 7.0);
}

TEST_CASE("parseGraphsJson returns parsed positions from the pos field", "[git_history][overlay]") {
    const std::string text = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {}, "pos": {"x": 120.5, "y": -8.0}},
    {"type": "Amplifier", "params": {}, "pos": {"x": "bad", "y": 4.0}}
  ],
  "links": []
})";
    const std::vector<ParsedGraphData> graphs = parseGraphsJson(text);
    REQUIRE(graphs.size() == 1);
    REQUIRE(graphs[0].components.size() == 2);
    CHECK(graphs[0].components[0].has_pos);
    CHECK(graphs[0].components[0].pos_x == 120.5f);
    CHECK(graphs[0].components[0].pos_y == -8.0f);
    // A non-numeric coordinate reads as "no position", like the diff's move rule.
    CHECK_FALSE(graphs[0].components[1].has_pos);
}

TEST_CASE("parseGraphsJson tolerates malformed input", "[git_history][overlay]") {
    CHECK(parseGraphsJson("not json").empty());
    CHECK(parseGraphsJson("[1,2,3]").empty());
    // Valid JSON with no components array: an empty "Main" graph.
    const std::vector<ParsedGraphData> empty = parseGraphsJson("{\"version\": 1}");
    REQUIRE(empty.size() == 1);
    CHECK(empty[0].components.empty());
}

TEST_CASE("matchParsedComponents pairs identical params first then nearest positions",
          "[git_history][overlay]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}},
    {"type": "Amplifier", "params": {"gain_db": 30.0}},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}}
  ]
})";
    const std::string new_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}},
    {"type": "Amplifier", "params": {"gain_db": 33.0}},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}}
  ]
})";
    const std::vector<ParsedGraphData> old_graphs = parseGraphsJson(old_text);
    const std::vector<ParsedGraphData> new_graphs = parseGraphsJson(new_text);
    const MatchResultData match =
        matchParsedComponents(old_graphs[0].components, new_graphs[0].components);
    REQUIRE(match.pairs.size() == 3);
    CHECK(match.pairs.at(0) == 0); // exact params
    CHECK(match.pairs.at(2) == 2); // exact params
    CHECK(match.pairs.at(1) == 1); // positional fallback
}

TEST_CASE("matchParsedComponents pairs by GUID before any heuristic",
          "[git_history][overlay][guid]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "guid": "aaaa0000-0000-4000-8000-000000000001"},
    {"type": "Amplifier", "params": {"gain_db": 30.0}, "guid": "aaaa0000-0000-4000-8000-000000000002"},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}, "guid": "aaaa0000-0000-4000-8000-000000000003"}
  ]
})";
    // Both amplifiers moved one slot and changed params completely: the
    // heuristic would call each removed-and-added, GUIDs pair them exactly.
    const std::string new_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 44.0}, "guid": "aaaa0000-0000-4000-8000-000000000002"},
    {"type": "Amplifier", "params": {"gain_db": 99.0}, "guid": "aaaa0000-0000-4000-8000-000000000001"},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}, "guid": "aaaa0000-0000-4000-8000-000000000003"}
  ]
})";
    const std::vector<ParsedGraphData> old_graphs = parseGraphsJson(old_text);
    const std::vector<ParsedGraphData> new_graphs = parseGraphsJson(new_text);
    const MatchResultData match =
        matchParsedComponents(old_graphs[0].components, new_graphs[0].components);
    REQUIRE(match.pairs.size() == 3);
    CHECK(match.pairs.at(0) == 1);
    CHECK(match.pairs.at(1) == 0);
    CHECK(match.pairs.at(2) == 2);
}

TEST_CASE("a revision pair where one side predates GUIDs falls back to the heuristic",
          "[git_history][overlay][guid]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}}
  ]
})";
    const std::string new_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "guid": "aaaa0000-0000-4000-8000-000000000001"},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0}, "guid": "aaaa0000-0000-4000-8000-000000000002"}
  ]
})";
    const std::vector<ParsedGraphData> old_graphs = parseGraphsJson(old_text);
    const std::vector<ParsedGraphData> new_graphs = parseGraphsJson(new_text);
    const MatchResultData match =
        matchParsedComponents(old_graphs[0].components, new_graphs[0].components);
    REQUIRE(match.pairs.size() == 2); // exact-params heuristic still pairs both
    CHECK(match.pairs.at(0) == 0);
    CHECK(match.pairs.at(1) == 1);
}

TEST_CASE("a component replaced with a new GUID of identical params reads as removed and added",
          "[git_history][overlay][guid]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "guid": "aaaa0000-0000-4000-8000-000000000001"}
  ]
})";
    const std::string new_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "guid": "aaaa0000-0000-4000-8000-000000000002"}
  ]
})";
    const std::vector<ParsedGraphData> old_graphs = parseGraphsJson(old_text);
    const std::vector<ParsedGraphData> new_graphs = parseGraphsJson(new_text);
    const MatchResultData match =
        matchParsedComponents(old_graphs[0].components, new_graphs[0].components);
    CHECK(match.pairs.empty());
    CHECK(match.old_matched[0] == false);
    CHECK(match.new_matched[0] == false);
}

TEST_CASE("runDiff remembers the fetched texts for the overlay", "[git_history][overlay]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    const fs::path file = repository / "project.rfsim";
    writeFile(file, v1Project(-10, 0, 1));
    runGitCommand(repository, "config commit.gpgsign false");
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m first");
    GitHistoryModel model;
    model.setProjectPath(file);
    REQUIRE(model.refreshCommits());

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 0;
    request.new_side = DiffSide::Worktree;
    CHECK(model.runDiff(request));
    CHECK(model.lastOldText() == v1Project(-10, 0, 1));
    CHECK(model.lastNewText() == v1Project(-10, 0, 1));

    GitHistoryModel fresh;
    CHECK(fresh.lastOldText().empty());
}

// ---- Container expansion (TRS-109): manifests read through their parts ----

namespace {

// The manifest of a split container declaring one graph part. The refusal
// cases vary the version, format, or declared file verbatim; digests are
// arbitrary strings because the viewer never verifies them (git hashes
// committed bytes, and the load path owns the torn-save gate).
std::string
splitManifest(const std::string &version = "5",
              const std::string &format = "\"rf-simulator-project\"",
              const std::string &graph_file = "\"project.rfsim.parts/graphs/g-1111aaaa.json\"") {
    return std::string(R"({
  "format": )" + format +
                       R"(,
  "version": )" + version +
                       R"(,
  "project_id": "6f9d2c1e-8a44-4b7f-9c21-2f5a0d1e77aa",
  "name": "project",
  "document": {"file": "project.rfsim.parts/document.json", "sha256": "aaaa"},
  "graphs": [
    {"id": "g-1111aaaa", "name": "Main", "file": )" +
                       graph_file + R"(, "sha256": "bbbb"}
  ],
  "active_graph": "g-1111aaaa"
})");
}

// The manifest of a pre-split container: no graph index, the whole document
// behind the declared document part.
std::string
preSplitManifest(const std::string &document_file = "\"project.rfsim.parts/document.json\"") {
    return std::string(R"({
  "format": "rf-simulator-project",
  "version": 5,
  "project_id": "6f9d2c1e-8a44-4b7f-9c21-2f5a0d1e77aa",
  "name": "project",
  "document": {"file": )" +
                       document_file + R"(, "sha256": "aaaa"}
})");
}

// The Main graph state every container/v2 fixture shares: a generator and an
// amplifier at grid positions, one link. The container part carries it minus
// its header; a legacy v2 record carries it verbatim.
std::string mainState(double gain, const std::string &amp_pos) {
    return R"({"components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 100.0, "y": 80.0}},
    {"type": "Amplifier", "params": {"gain_db": )" +
           std::to_string(gain) + R"(}, "pos": )" + amp_pos + R"(}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}],
  "graph_state": {"next_component_id": 2}})";
}

// The Main graph payload a container part carries (the unit fixtures' fixed
// revision: gain 12, amplifier at {500, 240}).
std::string mainPayload() { return mainState(12.0, R"({"x": 500.0, "y": 240.0})"); }

// One graph part's bytes: the payload plus the header the store writes.
std::string graphPartBytes(const std::string &id, const std::string &payload) {
    nlohmann::json part = nlohmann::json::parse(payload);
    part["format"] = "rf-simulator-graph";
    part["version"] = 1;
    part["id"] = id;
    return part.dump(2);
}

// The v2-shaped document a pre-split container's document part carries.
std::string preSplitDocument() {
    return R"({"version": 2,
  "graphs": [{"name": "Main", "state": )" +
           mainPayload() + R"(}],
  "active_graph": 0})";
}

// A fetcher over an in-memory part map that records every requested path.
struct MemoryFetcher {
    std::map<std::string, std::string> parts;
    std::vector<std::string> requested;

    PartFetcher fn() {
        return [this](const std::string &path) -> std::optional<std::string> {
            requested.push_back(path);
            const auto found = parts.find(path);
            if (found == parts.end())
                return std::nullopt;
            return found->second;
        };
    }
};

constexpr const char *kGraphPartPath = "project.rfsim.parts/graphs/g-1111aaaa.json";

} // namespace

TEST_CASE("expandProjectText reassembles a container into the document shape",
          "[git_history][container]") {
    SECTION("a split container yields a v2-shaped document with grid positions") {
        MemoryFetcher fetcher;
        fetcher.parts[kGraphPartPath] = graphPartBytes("g-1111aaaa", mainPayload());
        const ExpansionResult result = expandProjectText(splitManifest(), fetcher.fn());
        REQUIRE(result.ok);
        // The declared part is the only path ever requested.
        REQUIRE(fetcher.requested.size() == 1);
        CHECK(fetcher.requested[0] == kGraphPartPath);
        const std::vector<ParsedGraphData> graphs = parseGraphsJson(result.document);
        REQUIRE(graphs.size() == 1);
        CHECK(graphs[0].name == "Main");
        REQUIRE(graphs[0].components.size() == 2);
        REQUIRE(graphs[0].links.size() == 1);
        // Grid positions pass through verbatim: the frame the file carries
        // is the frame the diff and the overlay compare in.
        CHECK(graphs[0].components[1].has_pos);
        CHECK(graphs[0].components[1].pos_x == 500.0f);
        CHECK(graphs[0].components[1].pos_y == 240.0f);
    }

    SECTION("a pre-split manifest reads its document as-is") {
        MemoryFetcher fetcher;
        const std::string document = preSplitDocument();
        fetcher.parts["project.rfsim.parts/document.json"] = document;
        const ExpansionResult result = expandProjectText(preSplitManifest(), fetcher.fn());
        REQUIRE(result.ok);
        CHECK(result.document == document);
        const std::vector<ParsedGraphData> graphs = parseGraphsJson(result.document);
        REQUIRE(graphs.size() == 1);
        CHECK(graphs[0].components.size() == 2);
    }

    SECTION("a legacy single file passes through unchanged") {
        MemoryFetcher fetcher;
        const std::string legacy = v1Project(-10, 0, 1);
        const ExpansionResult result = expandProjectText(legacy, fetcher.fn());
        REQUIRE(result.ok);
        CHECK(result.document == legacy);
        CHECK(fetcher.requested.empty());
    }

    SECTION("a malformed manifest is refused") {
        MemoryFetcher fetcher;
        const ExpansionResult not_json = expandProjectText("not json", fetcher.fn());
        CHECK_FALSE(not_json.ok);
        CHECK(not_json.code == DiffError::InvalidProjectJson);

        const ExpansionResult no_payload =
            expandProjectText(R"({"format": "rf-simulator-project", "version": 5})", fetcher.fn());
        CHECK_FALSE(no_payload.ok);
        CHECK(no_payload.code == DiffError::InvalidProjectJson);
        CHECK(fetcher.requested.empty());
    }
}

TEST_CASE("expandProjectText refuses versions and formats outside the ladder",
          "[git_history][container]") {
    MemoryFetcher fetcher;

    const ExpansionResult newer = expandProjectText(splitManifest("7"), fetcher.fn());
    CHECK_FALSE(newer.ok);
    CHECK(newer.code == DiffError::InvalidProjectJson);
    CHECK(newer.detail.find("7") != std::string::npos);

    const ExpansionResult older = expandProjectText(splitManifest("2"), fetcher.fn());
    CHECK_FALSE(older.ok);
    CHECK(older.code == DiffError::InvalidProjectJson);

    const ExpansionResult unknown_format =
        expandProjectText(splitManifest("5", "\"something-else\""), fetcher.fn());
    CHECK_FALSE(unknown_format.ok);
    CHECK(unknown_format.code == DiffError::InvalidProjectJson);

    // A part header this build's ladder does not read is refused the same
    // way the store refuses it, with the part named.
    MemoryFetcher part_version;
    nlohmann::json part = nlohmann::json::parse(mainPayload());
    part["format"] = "rf-simulator-graph";
    part["version"] = 2;
    part["id"] = "g-1111aaaa";
    part_version.parts[kGraphPartPath] = part.dump(2);
    const ExpansionResult bad_part_version = expandProjectText(splitManifest(), part_version.fn());
    CHECK_FALSE(bad_part_version.ok);
    CHECK(bad_part_version.code == DiffError::InvalidProjectJson);
    CHECK(bad_part_version.detail.find(kGraphPartPath) != std::string::npos);

    MemoryFetcher part_id;
    part_id.parts[kGraphPartPath] = graphPartBytes("g-9999eeee", mainPayload());
    const ExpansionResult bad_part_id = expandProjectText(splitManifest(), part_id.fn());
    CHECK_FALSE(bad_part_id.ok);
    CHECK(bad_part_id.code == DiffError::InvalidProjectJson);
    CHECK(bad_part_id.detail.find(kGraphPartPath) != std::string::npos);
}

TEST_CASE("expandProjectText refuses part paths outside the project folder",
          "[git_history][container]") {
    MemoryFetcher fetcher;

    const ExpansionResult traversal = expandProjectText(
        splitManifest("5", "\"rf-simulator-project\"", "\"../outside.json\""), fetcher.fn());
    CHECK_FALSE(traversal.ok);
    CHECK(traversal.code == DiffError::InvalidProjectJson);

    const ExpansionResult absolute = expandProjectText(
        splitManifest("5", "\"rf-simulator-project\"", "\"/etc/passwd\""), fetcher.fn());
    CHECK_FALSE(absolute.ok);
    CHECK(absolute.code == DiffError::InvalidProjectJson);

    const ExpansionResult document_traversal =
        expandProjectText(preSplitManifest("\"../outside.json\""), fetcher.fn());
    CHECK_FALSE(document_traversal.ok);
    CHECK(document_traversal.code == DiffError::InvalidProjectJson);

    // No containment refusal may reach the fetcher with an escaping path.
    CHECK(fetcher.requested.empty());
}

TEST_CASE("expandProjectText names an unreadable part", "[git_history][container]") {
    SECTION("a part the fetcher cannot read is a missing blob") {
        MemoryFetcher fetcher; // empty map: every path misses
        const ExpansionResult result = expandProjectText(splitManifest(), fetcher.fn());
        CHECK_FALSE(result.ok);
        CHECK(result.code == DiffError::BlobMissing);
        CHECK(result.detail.find(kGraphPartPath) != std::string::npos);
    }

    SECTION("a part that is not JSON names the part") {
        MemoryFetcher fetcher;
        fetcher.parts[kGraphPartPath] = "not json";
        const ExpansionResult result = expandProjectText(splitManifest(), fetcher.fn());
        CHECK_FALSE(result.ok);
        CHECK(result.code == DiffError::InvalidProjectJson);
        CHECK(result.detail.find(kGraphPartPath) != std::string::npos);
    }
}

// ---- Container revisions in a real repository (TRS-109) ----

namespace {

// One revision of the container project as the app would save it: the Main
// graph (generator + amplifier at grid positions) behind its part, the
// document part, and a manifest whose graph digest is computed from the part
// bytes — so a content change rewrites the manifest and the commit list's
// `./project.rfsim` pathspec sees the revision.
struct ContainerRevision {
    std::string manifest;
    std::map<std::string, std::string> parts;
};

ContainerRevision containerRevision(double gain, const std::string &amp_pos) {
    const std::string graph_rel = "project.rfsim.parts/graphs/g-1111aaaa.json";
    const std::string document_rel = "project.rfsim.parts/document.json";
    const std::string part_bytes = graphPartBytes("g-1111aaaa", mainState(gain, amp_pos));
    const std::string document_bytes = R"({"version": 2})";
    nlohmann::json manifest = {
        {"format", "rf-simulator-project"},
        {"version", 5},
        {"project_id", "6f9d2c1e-8a44-4b7f-9c21-2f5a0d1e77aa"},
        {"name", "project"},
        {"document", {{"file", document_rel}, {"sha256", simulator::sha256::hex(document_bytes)}}},
        {"graphs", nlohmann::json::array({{{"id", "g-1111aaaa"},
                                           {"name", "Main"},
                                           {"file", graph_rel},
                                           {"sha256", simulator::sha256::hex(part_bytes)}}})},
        {"active_graph", "g-1111aaaa"}};
    return {manifest.dump(2), {{graph_rel, part_bytes}, {document_rel, document_bytes}}};
}

// Writes a container revision: the manifest at project.rfsim, every part at
// its relative path (directories created).
void writeContainer(const fs::path &repository, const ContainerRevision &revision) {
    writeFile(repository / "project.rfsim", revision.manifest);
    for (const auto &[relative, bytes] : revision.parts) {
        const fs::path path = repository / relative;
        fs::create_directories(path.parent_path());
        writeFile(path, bytes);
    }
}

// Commits the manifest and every part.
void commitContainer(const fs::path &repository, std::string_view message) {
    runGitCommand(repository, "add project.rfsim project.rfsim.parts");
    runGitCommand(repository, "commit --quiet -m " + std::string(message));
}

// The same Main graph as a legacy v2 single file: identical parameters and
// grid positions to containerRevision(gain, amp_pos), for the
// upgrade-on-save pair.
std::string legacyV2Project(double gain, const std::string &amp_pos) {
    return R"({"version": 2, "graphs": [{"name": "Main", "state": )" + mainState(gain, amp_pos) +
           R"(}], "active_graph": 0})";
}

constexpr const char *kGridPos = R"({"x": 500.0, "y": 240.0})";

} // namespace

TEST_CASE("Git history diffs container commits and the worktree", "[git_history][query]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    // Two saves of the same project: only the amplifier's gain changes.
    // The positions stay the grid values both saves carry — a pan between
    // them changes no bytes (grid-space saves, pinned in test_project_file.cpp).
    writeContainer(repository, containerRevision(12.0, kGridPos));
    commitContainer(repository, "first");
    writeContainer(repository, containerRevision(20.0, kGridPos));
    commitContainer(repository, "second");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1; // "first"
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0; // "second"
    REQUIRE(model.runDiff(request));
    REQUIRE(model.diff().graphs.size() == 1);
    const GraphDiff &graph = model.diff().graphs[0];
    CHECK(graph.name == "Main");
    REQUIRE(graph.changed_components.size() == 1);
    CHECK(graph.changed_components[0].type == "Amplifier");
    REQUIRE(graph.changed_components[0].changed_params.size() == 1);
    CHECK(graph.changed_components[0].changed_params[0].key == "gain_db");
    CHECK(graph.changed_components[0].changed_params[0].old_value == "12.0");
    CHECK(graph.changed_components[0].changed_params[0].new_value == "20.0");
    // No false moved pairs: both revisions carry the same grid positions.
    CHECK(graph.moved_components.empty());
    CHECK(graph.added_components.empty());
    CHECK(graph.removed_components.empty());

    // The overlay feed carries the expanded document with the parts' grid
    // positions, not the manifest.
    const std::vector<ParsedGraphData> old_side = parseGraphsJson(model.lastOldText());
    REQUIRE(old_side.size() == 1);
    REQUIRE(old_side[0].components.size() == 2);
    CHECK(old_side[0].components[1].has_pos);
    CHECK(old_side[0].components[1].pos_x == 500.0f);
    CHECK(old_side[0].components[1].pos_y == 240.0f);

    // Worktree: the same positions with a further gain edit — a pan plus a
    // save never rewrites a position, so this reports the edit and no move.
    writeContainer(repository, containerRevision(30.0, kGridPos));
    DiffRequest worktree_request = request;
    worktree_request.new_side = DiffSide::Worktree;
    REQUIRE(model.runDiff(worktree_request));
    CHECK(model.diff().new_label == "worktree");
    REQUIRE(model.diff().graphs.size() == 1);
    REQUIRE(model.diff().graphs[0].changed_components.size() == 1);
    CHECK(model.diff().graphs[0].changed_components[0].changed_params[0].new_value == "30.0");
    CHECK(model.diff().graphs[0].moved_components.empty());
}

TEST_CASE("A real move between container revisions reports one moved row", "[git_history][query]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    writeContainer(repository, containerRevision(12.0, kGridPos));
    commitContainer(repository, "first");
    writeContainer(repository, containerRevision(12.0, R"({"x": 560.0, "y": 240.0})"));
    commitContainer(repository, "moved");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1;
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0;
    REQUIRE(model.runDiff(request));
    REQUIRE(model.diff().graphs.size() == 1);
    const GraphDiff &graph = model.diff().graphs[0];
    // The part's pos flows into move detection: one moved row, and nothing
    // else changed.
    REQUIRE(graph.moved_components.size() == 1);
    CHECK(graph.moved_components[0].type == "Amplifier");
    CHECK(graph.moved_components[0].old_pos == "500.0, 240.0");
    CHECK(graph.moved_components[0].new_pos == "560.0, 240.0");
    CHECK(graph.changed_components.empty());
    CHECK(graph.added_components.empty());
    CHECK(graph.removed_components.empty());
}

TEST_CASE("Git history diffs a v2 revision against a container revision", "[git_history][query]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    // The upgrade-on-save pair: the legacy single file first, then the
    // container with the same components and the same position numbers.
    writeFile(repository / "project.rfsim", legacyV2Project(12.0, kGridPos));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m legacy");
    writeContainer(repository, containerRevision(20.0, kGridPos));
    commitContainer(repository, "upgraded");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1; // legacy
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0; // container
    REQUIRE(model.runDiff(request));
    REQUIRE(model.diff().graphs.size() == 1);
    const GraphDiff &graph = model.diff().graphs[0];
    CHECK(graph.name == "Main");
    // Components pair across the format boundary: the gain edit is the only
    // change, and identical position numbers are not a move.
    REQUIRE(graph.changed_components.size() == 1);
    CHECK(graph.changed_components[0].type == "Amplifier");
    CHECK(graph.changed_components[0].changed_params[0].key == "gain_db");
    CHECK(graph.changed_components[0].changed_params[0].old_value == "12.0");
    CHECK(graph.changed_components[0].changed_params[0].new_value == "20.0");
    CHECK(graph.moved_components.empty());
    CHECK(graph.added_components.empty());
    CHECK(graph.removed_components.empty());
}

TEST_CASE("Git history refuses a container revision with a missing graph part",
          "[git_history][errors]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    // First revision: the manifest alone — the part file was never added
    // (a hand-crafted or partially committed container).
    writeContainer(repository, containerRevision(12.0, kGridPos));
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m manifest-only");
    // Second revision: the complete container.
    writeContainer(repository, containerRevision(20.0, kGridPos));
    commitContainer(repository, "complete");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1; // manifest-only
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0;
    CHECK_FALSE(model.runDiff(request));
    CHECK(model.lastError().code == DiffError::BlobMissing);
    // The refusal names the missing part and the side it was missing from.
    CHECK(model.lastError().detail.find("graphs/g-1111aaaa.json") != std::string::npos);
    CHECK(model.lastError().detail.find(model.commits()[1].short_sha) != std::string::npos);
}

TEST_CASE("Git history refuses a container from a newer format version", "[git_history][errors]") {
    TempTree_test_git_history tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    writeContainer(repository, containerRevision(12.0, kGridPos));
    commitContainer(repository, "first");
    // A manifest from a future build: the version ladder refuses it before
    // any part is fetched, exactly as ContainerProjectStore does.
    writeFile(repository / "project.rfsim", R"({
  "format": "rf-simulator-project",
  "version": 7,
  "project_id": "6f9d2c1e-8a44-4b7f-9c21-2f5a0d1e77aa",
  "name": "project",
  "graphs": [{"id": "g-1111aaaa", "name": "Main",
              "file": "project.rfsim.parts/graphs/g-1111aaaa.json", "sha256": "bbbb"}],
  "active_graph": "g-1111aaaa"
})");
    runGitCommand(repository, "add project.rfsim");
    runGitCommand(repository, "commit --quiet -m future");

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    REQUIRE(model.commits().size() == 2);

    DiffRequest request;
    request.old_side = DiffSide::OldRevision;
    request.old_commit_index = 1;
    request.new_side = DiffSide::NewRevision;
    request.new_commit_index = 0;
    CHECK_FALSE(model.runDiff(request));
    CHECK(model.lastError().code == DiffError::InvalidProjectJson);
    CHECK(model.lastError().detail.find("7") != std::string::npos);
    CHECK(model.lastError().detail.find(model.commits()[0].short_sha) != std::string::npos);
}

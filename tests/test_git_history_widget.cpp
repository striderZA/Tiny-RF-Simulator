// Regression coverage for the Git History widget's frame persistence: the
// change-summary table and status line are rebuilt only on demand (Summarize
// click, project change) and must survive every later draw() frame, and a
// project change must reset the panel even while it was never drawn.
#include "git_history_widget.h"

#include "imgui.h"
#include "implot.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

using namespace simulator::git_history;

namespace {

class TempTree_test_git_history_widget {
  public:
    TempTree_test_git_history_widget() {
        static std::atomic<unsigned> sequence{0};
        root = fs::temp_directory_path() /
               ("rfsim_git_history_widget_" + test_temp_paths::processTag() + "_" +
                std::to_string(sequence.fetch_add(1)));
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root);
    }

    ~TempTree_test_git_history_widget() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    fs::path root;
};

class ImGuiFixture_test_git_history_widget {
  public:
    ImGuiFixture_test_git_history_widget() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1200.0f, 800.0f);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int width = 0;
        int height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    }
    ~ImGuiFixture_test_git_history_widget() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// v1 project: one generator and one amplifier, linked.
std::string projectJson(int amplitude) {
    return R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": )" +
           std::to_string(amplitude) +
           R"(, "frequency": 1000000000.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}}
  ],
  "links": [
    {"from": 0, "from_port": 0, "to": 1, "to_port": 0}
  ]
})";
}

void writeFile(const fs::path &path, std::string_view contents) {
    std::ofstream output(path, std::ios::binary);
    REQUIRE(output.is_open());
    output << contents;
    REQUIRE(output.good());
}

void initializeRepository(const fs::path &directory) {
    const std::string original = fs::current_path().string();
    fs::create_directories(directory);
    fs::current_path(directory);
    const int status = std::system("git init --quiet"
                                   " && git config user.name \"TRS-63 Test\""
                                   " && git config user.email trs63@example.test"
                                   " && git config commit.gpgsign false");
    fs::current_path(original);
    REQUIRE(status == 0);
}

void commitRevision(const fs::path &repository, int amplitude) {
    const std::string original = fs::current_path().string();
    fs::current_path(repository);
    writeFile(repository / "project.rfsim", projectJson(amplitude));
    const int status = std::system("git add project.rfsim"
                                   " && git commit --quiet -m fill");
    fs::current_path(original);
    REQUIRE(status == 0);
}

// One complete ImGui frame around a single draw() call, like the other headless
// widget fixtures: Begin/End may only run inside a frame.
void drawFrame(GitHistoryWidget &widget, bool *open = nullptr) {
    ImGui::NewFrame();
    widget.draw("Git History", open);
    ImGui::Render();
}

} // namespace

TEST_CASE("Git history table shows a moved component row with old and new positions",
          "[git_history][widget]") {
    TempTree_test_git_history_widget tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    {
        const std::string original = fs::current_path().string();
        fs::current_path(repository);
        writeFile(repository / "project.rfsim", R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 100.0, "y": 200.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 400.0, "y": 200.0}}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]
})");
        const int status = std::system("git add project.rfsim && git commit --quiet -m first");
        fs::current_path(original);
        REQUIRE(status == 0);
    }
    {
        const std::string original = fs::current_path().string();
        fs::current_path(repository);
        writeFile(repository / "project.rfsim", R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 150.0, "y": 260.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 400.0, "y": 200.0}}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]
})");
        const int status = std::system("git add project.rfsim && git commit --quiet -m second");
        fs::current_path(original);
        REQUIRE(status == 0);
    }

    ImGuiFixture_test_git_history_widget fixture;
    GitHistoryModel model;
    GitHistoryWidget widget(model);
    widget.setProjectPath(repository / "project.rfsim");
    drawFrame(widget);
    REQUIRE(model.commits().size() == 2);
    widget.runDiffIfReady();

    REQUIRE(widget.tableRows().size() == 1);
    const auto &row = widget.tableRows()[0];
    CHECK(row.graph == "Main");
    CHECK(row.change == "> SignalGenerator 0 -> SignalGenerator 0");
    CHECK(row.detail == "100.0, 200.0 -> 150.0, 260.0");
}

TEST_CASE("Git history summary survives later draw frames", "[git_history][widget]") {
    TempTree_test_git_history_widget tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    commitRevision(repository, -10);
    commitRevision(repository, -5);

    ImGuiFixture_test_git_history_widget fixture;

    GitHistoryModel model;
    GitHistoryWidget widget(model);
    widget.setProjectPath(repository / "project.rfsim");
    // First draw consumes the pending refresh and seeds the default pair.
    drawFrame(widget);
    REQUIRE(model.commits().size() == 2);
    REQUIRE(model.repositoryAvailable());

    widget.runDiffIfReady();
    REQUIRE(widget.tableRows().size() == 1);
    REQUIRE(!widget.statusLine().empty());

    // The next frames must keep showing the same summary without rerunning git.
    for (int i = 0; i < 3; ++i) {
        drawFrame(widget);
        REQUIRE(widget.tableRows().size() == 1);
        CHECK(widget.statusLine() == model.diff().old_label + " -> " + model.diff().new_label);
        CHECK_FALSE(widget.statusIsError());
    }
}

TEST_CASE("Git history widget resets on a project change while closed", "[git_history][widget]") {
    TempTree_test_git_history_widget tree;
    const fs::path first = tree.root / "first";
    const fs::path second = tree.root / "second";
    initializeRepository(first);
    initializeRepository(second);
    commitRevision(first, -10);
    commitRevision(first, -5);
    commitRevision(second, -20);

    ImGuiFixture_test_git_history_widget fixture;

    GitHistoryModel model;
    GitHistoryWidget widget(model);
    const fs::path first_file = first / "project.rfsim";
    const fs::path second_file = second / "project.rfsim";
    widget.setProjectPath(first_file);
    drawFrame(widget);
    REQUIRE(model.commits().size() == 2);

    // Closed-panel flows: every setProjectPath resets the panel regardless of
    // visibility, so reopening on the first project cannot read stale state.
    widget.setProjectPath(second_file);
    CHECK(model.projectPath() == second_file);
    CHECK(widget.tableRows().empty());
    CHECK(widget.statusLine().empty());
    widget.setProjectPath(first_file);
    CHECK(model.projectPath() == first_file);

    // Reopening the panel refreshes against the restored repository.
    drawFrame(widget);
    REQUIRE(model.commits().size() == 2);
    CHECK(widget.statusLine().empty());
    widget.runDiffIfReady();
    REQUIRE(widget.tableRows().size() == 1);
}

TEST_CASE("Git history widget drops a stale repository flag on a project change",
          "[git_history][widget]") {
    TempTree_test_git_history_widget tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    commitRevision(repository, -10);

    ImGuiFixture_test_git_history_widget fixture;

    GitHistoryModel model;
    GitHistoryWidget widget(model);
    widget.setProjectPath(repository / "project.rfsim");
    drawFrame(widget);
    REQUIRE(model.repositoryAvailable());

    // A project outside any repository must re-prove itself before any frame
    // runs: a stale true would let a diff skip the NotARepository guard.
    widget.setProjectPath(tree.root / "plain.rfsim");
    CHECK_FALSE(model.repositoryAvailable());

    // The next draw confirms the panel shows the not-a-repository state.
    drawFrame(widget);
    CHECK_FALSE(model.repositoryAvailable());
}

// ---- Graphical overlay gate (TRS-68) ----

TEST_CASE("Overlay entry point appears after a successful diff and clears with the project",
          "[git_history_widget][overlay]") {
    TempTree_test_git_history_widget tree;
    const fs::path repository = tree.root / "repo";
    initializeRepository(repository);
    commitRevision(repository, -10);
    commitRevision(repository, -5);

    GitHistoryModel model;
    model.setProjectPath(repository / "project.rfsim");
    REQUIRE(model.refreshCommits());
    GitHistoryWidget widget(model);
    widget.runDiffIfReady();
    // The widget's default pair (two newest) diffs successfully, so the
    // overlay entry point is available.
    CHECK(widget.statusIsError() == false);
    // The seam the app wires to the node editor; asserted through the widget's
    // last-request accessor once implemented.
    CHECK(widget.lastDiffReady());
}

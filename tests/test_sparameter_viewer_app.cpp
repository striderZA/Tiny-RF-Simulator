// App-level coverage of the S-Parameter Viewer's arbitrary-file source: the Add File request
// runs through the injected FileDialogService, the picked Touchstone file is added as view
// state (not project data), and refusals/load failures leave the project untouched.
#include "app.h"
#include "file_dialog_service.h"
#include "imgui.h"
#include "imnodes.h"
#include "implot.h"
#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

struct ViewerAppImGuiFixture {
    ViewerAppImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImNodes::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
    }
    ~ViewerAppImGuiFixture() {
        ImNodes::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

// Blocking-op backend: openFile returns the chosen paths immediately; the service's worker
// delivers them on the next pump().
class ImmediateViewerFileDialogBackend : public FileDialogBackend {
  public:
    std::vector<std::string> chosen;
    int open_calls = 0;
    std::string last_title;
    std::vector<std::string> last_filters;

    std::vector<std::string> openFile(const std::string &title,
                                      const std::vector<std::string> &filters) override {
        last_title = title;
        last_filters = filters;
        ++open_calls;
        return chosen;
    }
    std::vector<std::string> saveFile(const std::string &, const std::vector<std::string> &,
                                      const std::string &) override {
        return {};
    }
    std::vector<std::string> selectFolder(const std::string &, const std::string &) override {
        return {};
    }
};

template <typename Predicate> bool pumpUntil(RfSimulatorApp &app, Predicate done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        app.update_dsp();
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    app.update_dsp();
    return done();
}

std::string am1143Path() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/mercury-systems/AM1143.s2p";
}

} // namespace

TEST_CASE_METHOD(ViewerAppImGuiFixture,
                 "S-Parameter Viewer Add File uses the app dialog service and adds view state",
                 "[sparameter_viewer_app][file_dialog]") {
    auto backend = std::make_unique<ImmediateViewerFileDialogBackend>();
    auto *picker = backend.get();
    RfSimulatorApp app(std::make_unique<FileDialogService>(std::move(backend)));
    app.m_show_tutorial_first_run_prompt = false;

    auto &model = app.testSparamViewerModel();
    auto &widget = app.testSparamViewerWidget();
    const int revision = app.projectRevision();
    REQUIRE(model.components().empty());
    REQUIRE_FALSE(app.isDirty());

    // A valid arbitrary file: the Add File callback opens the dialog, and the completion adds
    // the file through the shared reader.
    const std::string valid = am1143Path();
    picker->chosen = {valid};
    widget.onAddFile();
    REQUIRE(pumpUntil(app, [&]() { return picker->open_calls == 1; }));
    CHECK(picker->last_title == "Open S-Parameter File");
    REQUIRE(!picker->last_filters.empty());
    CHECK(picker->last_filters.back().find("*.s1p") != std::string::npos);
    REQUIRE(pumpUntil(app, [&]() { return !model.components().empty(); }));
    REQUIRE(model.components().size() == 1);
    CHECK(model.components()[0].key == "file:" + valid);
    CHECK(model.components()[0].label == "AM1143.s2p (file)");
    CHECK(model.components()[0].source_path == valid);
    REQUIRE(model.components()[0].traces.size() == 4);
    CHECK(model.components()[0].traces[0].reflection);
    CHECK(model.components()[0].traces[0].return_loss_dB.size() ==
          model.components()[0].traces[0].frequencies_Hz.size());
    // Adding a viewer source is view state: no project dirty, revision, or undo record.
    CHECK_FALSE(app.isDirty());
    CHECK(app.projectRevision() == revision);

    // The same path picked again is refused, not duplicated.
    widget.onAddFile();
    REQUIRE(pumpUntil(app, [&]() { return picker->open_calls == 2; }));
    REQUIRE(pumpUntil(app, [&]() { return !widget.addError().empty(); }));
    CHECK(model.components().size() == 1);
    CHECK(widget.addError().find("Already added") != std::string::npos);

    // A missing file fails to load, adds nothing, and names the path.
    const std::string missing = (std::filesystem::temp_directory_path() /
                                 ("viewer_app_missing_" + test_temp_paths::processTag() + ".s2p"))
                                    .string();
    picker->chosen = {missing};
    widget.onAddFile();
    REQUIRE(pumpUntil(app, [&]() { return picker->open_calls == 3; }));
    REQUIRE(pumpUntil(app, [&]() { return widget.addError().find(missing) != std::string::npos; }));
    CHECK(model.components().size() == 1);
    CHECK_FALSE(app.isDirty());
    CHECK(app.projectRevision() == revision);
}

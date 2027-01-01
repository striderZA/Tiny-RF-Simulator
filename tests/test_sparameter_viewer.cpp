// Headless-frame coverage for the S-Parameter Viewer: adding two components fills the trace
// list and legend, and the visibility toggles hide a whole component or one S-parameter
// without removing entries, changing labels, or reassigning colours.
#include "amplifier_engine.h"
#include "component_interface.h"
#include "imgui.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "s_parameter_viewer_model.h"
#include "s_parameter_viewer_widget.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <set>
#include <string>
#include <vector>

namespace {

struct ImGuiFixture_sparameter_viewer {
    ImGuiFixture_sparameter_viewer() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~ImGuiFixture_sparameter_viewer() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

std::string am1143Path() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/mercury-systems/AM1143.s2p";
}

std::string admPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/marki/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

void drawViewerFrame(SParameterViewerWidget &widget) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(720.0f, 700.0f), ImGuiCond_Always);
    widget.draw("S-Parameter Viewer");
    ImGui::Render();
}

} // namespace

TEST_CASE("a placed component exposes its linked S-parameter data through the engine interface",
          "[sparameter_viewer]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(7, graph);
    IComponentEngine &base = amp;

    CHECK(base.sparamFilepath().empty());
    CHECK(base.sparamDataPtr() == nullptr);

    amp.setSParamFilepath(am1143Path());
    REQUIRE(base.sparamDataPtr() != nullptr);
    CHECK(base.sparamFilepath() == am1143Path());
    CHECK(base.sparamDataPtr()->numPorts() == 2);
    CHECK(base.sparamDataPtr()->loaded());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "adding two components lists each S-parameter trace and legend entry",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.components().size() == 2);
    const auto &am_info = model.components()[0].file_info;
    CHECK(am_info.loaded);
    CHECK(am_info.origin == TouchstoneOrigin::SyntheticPlaceholder);
    CHECK(am_info.num_ports == 2);
    CHECK(am_info.point_count == 5);
    CHECK(am_info.frequency_min_Hz == Catch::Approx(100e6));
    CHECK(am_info.frequency_max_Hz == Catch::Approx(10e9));
    const auto &adm_info = model.components()[1].file_info;
    CHECK(adm_info.loaded);
    CHECK(adm_info.origin == TouchstoneOrigin::Measured);
    CHECK(adm_info.num_ports == 2);
    CHECK(adm_info.point_count == 2650);
    CHECK(adm_info.frequency_min_Hz == Catch::Approx(10e6));
    CHECK(adm_info.frequency_max_Hz == Catch::Approx(26.5e9));
    CHECK(adm_info.reference_impedance_ohm == Catch::Approx(50.0));
    CHECK(adm_info.header.instrument == "Keysight Technologies N5247B");
    // A source already in the list is reported, not added twice.
    CHECK(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
          SParameterViewerModel::AddResult::AlreadyAdded);

    REQUIRE(model.components().size() == 2);
    REQUIRE(model.components()[0].traces.size() == 4);
    REQUIRE(model.components()[1].traces.size() == 4);
    CHECK(model.components()[0].traces[0].label == "S11");
    CHECK(model.components()[0].traces[1].label == "S12");
    CHECK(model.components()[0].traces[2].label == "S21");
    CHECK(model.components()[0].traces[3].label == "S22");

    SParameterViewerWidget widget(model);
    widget.setSources(
        {{"am", "AM1143 (library)", am1143Path()}, {"adm", "ADM-8344PSM (library)", admPath()}});
    drawViewerFrame(widget);

    const auto &entries = widget.legendEntries();
    REQUIRE(entries.size() == 8);
    CHECK(entries[0].component_key == "am");
    CHECK(entries[0].component_label == "AM1143 (library)");
    CHECK(entries[0].parameter_label == "S11");
    CHECK(entries[4].component_key == "adm");
    CHECK(entries[4].parameter_label == "S11");
    for (const auto &entry : entries)
        CHECK(entry.visible);

    std::set<int> slots;
    for (const auto &entry : entries) {
        REQUIRE(entry.color_slot >= 0);
        slots.insert(entry.color_slot);
    }
    CHECK(slots.size() == entries.size());
    CHECK(model.visibleEntries().size() == entries.size());

    // A second source with the same display name gets a suffix, so the legend text names one
    // component unambiguously.
    REQUIRE(model.addComponent("am-copy", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    CHECK(model.components()[2].label == "AM1143 (library) (2)");
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "toggling a component off keeps its entries and leaves the other traces "
                 "unchanged",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    drawViewerFrame(widget);

    const auto before = widget.legendEntries();
    REQUIRE(before.size() == 8);

    REQUIRE(model.setComponentVisible("adm", false));
    drawViewerFrame(widget);
    const auto &after = widget.legendEntries();

    // The hidden component stays in the list; only its visibility bit changes.
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].component_key == "adm") {
            CHECK_FALSE(after[i].visible);
            CHECK(after[i].component_label == before[i].component_label);
            CHECK(after[i].parameter_label == before[i].parameter_label);
            CHECK(after[i].color_slot == before[i].color_slot);
        } else {
            CHECK(after[i] == before[i]);
        }
    }
    CHECK(model.visibleEntries().size() == 4);
    for (const auto &entry : model.visibleEntries())
        CHECK(entry.component_key == "am");

    // Turning it back on restores exactly the original entries.
    REQUIRE(model.setComponentVisible("adm", true));
    drawViewerFrame(widget);
    CHECK(widget.legendEntries() == before);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "toggling one S-parameter off hides only that trace and keeps its colour",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    drawViewerFrame(widget);

    const auto before = widget.legendEntries();
    REQUIRE(before.size() == 8);

    // S21 is the third trace of the two-port file.
    REQUIRE(model.setParameterVisible("am", 2, false));
    drawViewerFrame(widget);
    const auto &after = widget.legendEntries();

    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].component_key == "am" && before[i].parameter_label == "S21") {
            CHECK_FALSE(after[i].visible);
            CHECK(after[i].color_slot == before[i].color_slot);
        } else {
            CHECK(after[i] == before[i]);
        }
    }

    const auto visible = model.visibleEntries();
    REQUIRE(visible.size() == 7);
    for (const auto &entry : visible)
        CHECK_FALSE((entry.component_key == "am" && entry.parameter_label == "S21"));
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "each trace carries magnitude and phase on its own grid",
                 "[sparameter_viewer][markers]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    const auto &trace = model.components()[0].traces[0];
    REQUIRE(trace.magnitude_dB.size() == trace.frequencies_Hz.size());
    REQUIRE(trace.phase_deg.size() == trace.frequencies_Hz.size());
    REQUIRE(trace.group_delay_s.size() == trace.frequencies_Hz.size());
    // Phase is unwrapped: consecutive points never jump by more than 180 degrees.
    for (std::size_t i = 1; i < trace.phase_deg.size(); ++i) {
        if (!std::isfinite(trace.phase_deg[i - 1]) || !std::isfinite(trace.phase_deg[i]))
            continue;
        CHECK(std::abs(trace.phase_deg[i] - trace.phase_deg[i - 1]) <= 180.0 + 1e-9);
    }
}

namespace {

// A 2-port delay line: S21 = exp(-j*2*pi*f*tau), port matched, reverse isolation.
std::filesystem::path writeDelayLineS2p(double delay_s) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("viewer_delay_" + test_temp_paths::processTag() + ".s2p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n";
    for (int i = 0; i < 21; ++i) {
        const double frequency = 0.5e9 + i * 0.1e9;
        const double phase = -2.0 * std::numbers::pi * frequency * delay_s;
        // 2-port Touchstone order is S11 S21 S12 S22.
        out << frequency << " 0 0 " << std::cos(phase) << ' ' << std::sin(phase) << " 0 0 0 0\n";
    }
    return path;
}

// A 2-port file with known reflections: S11 = 0.3 - j0.4 (|Gamma| = 0.5) at the first two
// points (the second replaced by a perfect match), S22 = 0.2 then a unit reflection, and zero
// transmission. Exercises finite, matched, and |Gamma| = 1 edges of return loss and VSWR.
std::filesystem::path writeReflectionS2p() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("viewer_reflection_" + test_temp_paths::processTag() + ".s2p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n";
    out << "1e9 0.3 -0.4 0 0 0 0 0.2 0\n";
    out << "2e9 0 0 0 0 0 0 1 0\n";
    out << "3e9 0.5 0 0 0 0 0 0 0\n";
    return path;
}

std::filesystem::path writeOnePortS1p() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("viewer_oneport_" + test_temp_paths::processTag() + ".s1p");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# HZ S RI R 50\n1e9 0.5 0\n2e9 0 0\n";
    return path;
}

} // namespace

TEST_CASE("the viewer model derives reflection values, return loss, and VSWR",
          "[sparameter_viewer][reflection]") {
    const auto path = writeReflectionS2p();
    SParameterViewerModel model;
    REQUIRE(model.addComponent("file:" + path.string(), "reflection.s2p (file)", path.string()) ==
            SParameterViewerModel::AddResult::Added);
    std::filesystem::remove(path);

    const auto &traces = model.components()[0].traces;
    const auto find_trace = [&traces](const std::string &label) -> const auto & {
        const auto found = std::find_if(traces.begin(), traces.end(), [&label](const auto &trace) {
            return trace.label == label;
        });
        REQUIRE(found != traces.end());
        return *found;
    };
    const auto &s11 = find_trace("S11");
    const auto &s12 = find_trace("S12");
    const auto &s21 = find_trace("S21");
    const auto &s22 = find_trace("S22");

    CHECK(s11.reflection);
    CHECK(s22.reflection);
    CHECK_FALSE(s12.reflection);
    CHECK_FALSE(s21.reflection);
    CHECK(s12.gamma.empty());
    CHECK(s21.return_loss_dB.empty());
    CHECK(s21.vswr.empty());

    REQUIRE(s11.gamma.size() == 3);
    CHECK(s11.gamma[0].real() == Catch::Approx(0.3));
    CHECK(s11.gamma[0].imag() == Catch::Approx(-0.4));
    // |Gamma| = 0.5 -> return loss 6.0206 dB and VSWR 3.
    CHECK(s11.return_loss_dB[0] == Catch::Approx(-20.0 * std::log10(0.5)));
    CHECK(s11.vswr[0] == Catch::Approx(3.0));
    // A perfect match uses the shared magnitude floor (240 dB) and VSWR 1.
    CHECK(s11.return_loss_dB[1] == Catch::Approx(240.0));
    CHECK(s11.vswr[1] == Catch::Approx(1.0));
    CHECK(s11.vswr[2] == Catch::Approx(3.0));

    REQUIRE(s22.gamma.size() == 3);
    CHECK(s22.return_loss_dB[0] == Catch::Approx(-20.0 * std::log10(0.2)));
    CHECK(s22.vswr[0] == Catch::Approx((1.0 + 0.2) / (1.0 - 0.2)));
    // |Gamma| = 1: return loss 0 dB and VSWR undefined (+infinity).
    CHECK(s22.return_loss_dB[1] == Catch::Approx(0.0));
    CHECK(std::isinf(s22.vswr[1]));
    CHECK(s22.vswr[1] > 0.0);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "return loss, VSWR, and Smith chart plot reflection traces",
                 "[sparameter_viewer][reflection][smith]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    const auto &s11 = model.components()[0].traces[0];
    REQUIRE(s11.reflection);
    SParameterViewerWidget widget(model);

    widget.setPlotMode(SParameterViewerWidget::PlotMode::ReturnLoss);
    drawViewerFrame(widget);
    CHECK(widget.lastPlottedValues() == s11.return_loss_dB);

    widget.setPlotMode(SParameterViewerWidget::PlotMode::VSWR);
    drawViewerFrame(widget);
    CHECK(widget.lastPlottedValues() == s11.vswr);

    // Smith chart: only the 1-/2-port reflection traces S11 and S22 draw.
    widget.setPlotMode(SParameterViewerWidget::PlotMode::SmithChart);
    widget.markers().setEnabled(0, true);
    widget.markers().place(0, 2e9);
    drawViewerFrame(widget);
    CHECK(widget.plotMode() == SParameterViewerWidget::PlotMode::SmithChart);
    CHECK(widget.lastSmithTraceCount() == 2);
    CHECK(widget.readoutAxis() == s11.frequencies_Hz);
    CHECK(widget.readoutLabel().find("S11") != std::string::npos);
    CHECK(widget.markers()
              .readout(0, widget.readoutAxis(), widget.readoutMagnitude(), widget.readoutPhase())
              .valid);

    // Hiding every reflection trace leaves the selector usable and draws no reflection plot.
    REQUIRE(model.setParameterVisible("am", 0, false));
    REQUIRE(model.setParameterVisible("am", 3, false));
    drawViewerFrame(widget);
    CHECK(widget.lastSmithTraceCount() == 0);
    widget.setPlotMode(SParameterViewerWidget::PlotMode::ReturnLoss);
    drawViewerFrame(widget);
    CHECK(widget.lastPlottedValues().empty());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "VSWR drawing skips the undefined points of a reflection trace",
                 "[sparameter_viewer][reflection]") {
    const auto path = writeReflectionS2p();
    SParameterViewerModel model;
    REQUIRE(model.addComponent("file:" + path.string(), "reflection.s2p (file)", path.string()) ==
            SParameterViewerModel::AddResult::Added);
    std::filesystem::remove(path);
    const auto &s22 = model.components()[0].traces[3];
    REQUIRE(s22.reflection);
    REQUIRE(std::isinf(s22.vswr[1]));

    SParameterViewerWidget widget(model);
    REQUIRE(model.setParameterVisible("file:" + path.string(), 0, false));
    REQUIRE(model.setParameterVisible("file:" + path.string(), 3, true));
    widget.setPlotMode(SParameterViewerWidget::PlotMode::VSWR);
    drawViewerFrame(widget); // must not feed infinity into the plot scale
    REQUIRE(widget.lastPlottedValues().size() == s22.vswr.size());
    CHECK(widget.lastPlottedValues()[0] == Catch::Approx(s22.vswr[0]));
    CHECK(std::isnan(widget.lastPlottedValues()[1]));
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer, "the Smith chart draws a 1-port reflection trace",
                 "[sparameter_viewer][reflection][smith]") {
    const auto path = writeOnePortS1p();
    SParameterViewerModel model;
    REQUIRE(model.addComponent("one", "One-port", path.string()) ==
            SParameterViewerModel::AddResult::Added);
    std::filesystem::remove(path);
    REQUIRE(model.components()[0].num_ports == 1);
    REQUIRE(model.components()[0].traces.size() == 1);
    REQUIRE(model.components()[0].traces[0].reflection);
    REQUIRE(model.components()[0].traces[0].gamma.size() == 2);
    CHECK(model.components()[0].traces[0].gamma[0].real() == Catch::Approx(0.5));

    SParameterViewerWidget widget(model);
    widget.setPlotMode(SParameterViewerWidget::PlotMode::SmithChart);
    drawViewerFrame(widget);
    CHECK(widget.lastSmithTraceCount() == 1);
    CHECK(widget.readoutAxis() == model.components()[0].traces[0].frequencies_Hz);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "double-clicking the Smith chart keeps the unit-circle view",
                 "[sparameter_viewer][reflection][smith]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    widget.setPlotMode(SParameterViewerWidget::PlotMode::SmithChart);
    drawViewerFrame(widget);
    REQUIRE(widget.lastSmithView().x_min == Catch::Approx(-1.05));
    REQUIRE(widget.lastSmithView().x_max == Catch::Approx(1.05));
    REQUIRE(widget.lastSmithView().y_min == Catch::Approx(-1.05));
    REQUIRE(widget.lastSmithView().y_max == Catch::Approx(1.05));

    ImGuiIO &io = ImGui::GetIO();
    io.AddMousePosEvent(widget.lastSmithPlotCenterX(), widget.lastSmithPlotCenterY());
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, true);
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, false);
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, true);
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, false);
    drawViewerFrame(widget);
    drawViewerFrame(widget);
    io.AddMousePosEvent(-1.0f, -1.0f);

    CHECK(widget.lastSmithView().x_min == Catch::Approx(-1.05));
    CHECK(widget.lastSmithView().x_max == Catch::Approx(1.05));
    CHECK(widget.lastSmithView().y_min == Catch::Approx(-1.05));
    CHECK(widget.lastSmithView().y_max == Catch::Approx(1.05));
    CHECK_FALSE(widget.smithZoomed());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "the Add File button calls its handler and addSource loads or refuses a file",
                 "[sparameter_viewer][file]") {
    const auto path = writeReflectionS2p();
    SParameterViewerModel model;
    SParameterViewerWidget widget(model);
    int add_file_requests = 0;
    widget.onAddFile = [&]() { ++add_file_requests; };

    // Click the Add File... button through the headless frame.
    drawViewerFrame(widget);
    const float cx = widget.lastAddFileButtonCx();
    const float cy = widget.lastAddFileButtonCy();
    REQUIRE(cx > 0.0f);
    REQUIRE(cy > 0.0f);
    ImGuiIO &io = ImGui::GetIO();
    io.AddMousePosEvent(cx, cy);
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, true);
    drawViewerFrame(widget);
    io.AddMouseButtonEvent(0, false);
    drawViewerFrame(widget);
    CHECK(add_file_requests == 1);

    const std::string key = "file:" + path.string();
    CHECK(widget.addSource(key, "reflection.s2p (file)", path.string()) ==
          SParameterViewerModel::AddResult::Added);
    CHECK(widget.addError().empty());
    REQUIRE(model.components().size() == 1);
    CHECK(model.components()[0].label == "reflection.s2p (file)");
    CHECK(model.components()[0].source_path == path.string());

    CHECK(widget.addSource(key, "reflection.s2p (file)", path.string()) ==
          SParameterViewerModel::AddResult::AlreadyAdded);
    CHECK(widget.addError().find("Already added") != std::string::npos);
    CHECK(model.components().size() == 1);

    const auto missing = path.parent_path() / ("missing_" + test_temp_paths::processTag() + ".s2p");
    CHECK(widget.addSource("file:" + missing.string(), "missing.s2p (file)", missing.string()) ==
          SParameterViewerModel::AddResult::LoadFailed);
    CHECK(widget.addError().find(missing.string()) != std::string::npos);
    CHECK(model.components().size() == 1);
    std::filesystem::remove(path);
}

TEST_CASE("the viewer model derives group delay from a known 1 ns delay line",
          "[sparameter_viewer][group_delay]") {
    const auto path = writeDelayLineS2p(1e-9);
    SParameterViewerModel model;
    REQUIRE(model.addComponent("delay", "Delay line", path.string()) ==
            SParameterViewerModel::AddResult::Added);
    std::filesystem::remove(path);

    const auto &component = model.components()[0];
    const auto found = std::find_if(component.traces.begin(), component.traces.end(),
                                    [](const auto &trace) { return trace.label == "S21"; });
    REQUIRE(found != component.traces.end());
    REQUIRE(found->group_delay_s.size() == found->frequencies_Hz.size());
    REQUIRE(!found->group_delay_s.empty());
    for (double delay : found->group_delay_s)
        CHECK(delay == Catch::Approx(1e-9).epsilon(1e-6));

    // The unwrapped phase follows the delay ramp, not the principal value: the total change is
    // -360 * tau * span, so the 0.5-2.5 GHz span drops 540 degrees.
    const double span_Hz = found->frequencies_Hz.back() - found->frequencies_Hz.front();
    CHECK(found->phase_deg.front() - found->phase_deg.back() ==
          Catch::Approx(360.0 * 1e-9 * span_Hz).epsilon(1e-9));
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "the plot selector draws magnitude, phase, or group delay",
                 "[sparameter_viewer][group_delay]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    const auto &first = model.components()[0].traces[0];

    drawViewerFrame(widget);
    CHECK(widget.plotMode() == SParameterViewerWidget::PlotMode::Magnitude);
    CHECK(widget.lastPlottedValues() == first.magnitude_dB);

    widget.setPlotMode(SParameterViewerWidget::PlotMode::Phase);
    drawViewerFrame(widget);
    CHECK(widget.lastPlottedValues() == first.phase_deg);

    widget.setPlotMode(SParameterViewerWidget::PlotMode::GroupDelay);
    drawViewerFrame(widget);
    CHECK(widget.lastPlottedValues() == first.group_delay_s);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "a zoom range replaces AutoFit and Reset Zoom returns to it",
                 "[sparameter_viewer][zoom]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    drawViewerFrame(widget);
    CHECK_FALSE(widget.zoomRangeSet());

    widget.setZoomRange(2e9, 6e9);
    CHECK(widget.zoomRangeSet());
    CHECK(widget.zoomRangeLo() == 2e9);
    CHECK(widget.zoomRangeHi() == 6e9);
    drawViewerFrame(widget); // must not assert with a fixed x axis and AutoFit y axis

    widget.markers().setEnabled(0, true);
    widget.markers().place(0, 3e9);
    drawViewerFrame(widget); // markers resolve inside a zoomed span
    CHECK(widget.markers()
              .readout(0, widget.readoutAxis(), widget.readoutMagnitude(), widget.readoutPhase())
              .valid);
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "marker lines draw as a hairline so the trace under them stays visible",
                 "[sparameter_viewer][markers]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    widget.markers().setEnabled(0, true);
    widget.markers().place(0, 3e9);

    drawViewerFrame(widget);
    // The frame emitted marker-coloured vertices in the plot: the M1 drag line,
    // point symbol, and label all draw in the M1 yellow.
    const ImU32 m1 = ImGui::ColorConvertFloat4ToU32(ImVec4(1.00f, 0.85f, 0.20f, 1.0f));
    const ImDrawData *draw_data = ImGui::GetDrawData();
    REQUIRE(draw_data != nullptr);
    bool marker_coloured_vertex = false;
    for (int l = 0; l < draw_data->CmdListsCount && !marker_coloured_vertex; ++l)
        for (int v = 0; v < draw_data->CmdLists[l]->VtxBuffer.Size; ++v)
            if (draw_data->CmdLists[l]->VtxBuffer[v].col == m1) {
                marker_coloured_vertex = true;
                break;
            }
    CHECK(marker_coloured_vertex);
    // The hairline default keeps the trace under the marker visible, selected or not.
    CHECK(SParameterViewerWidget::kMarkerLineWidthPx == 1.0f);
}

TEST_CASE("marker model resolves to the nearest axis point and reads the trace values",
          "[sparameter_viewer][markers]") {
    SParameterMarkerModel markers;
    const std::vector<double> axis = {1e6, 2e6, 3e6};
    const std::vector<double> mag = {-1.0, -3.0, -9.0};
    const std::vector<double> phase = {10.0, 20.0, 30.0};

    // An off marker resolves to nothing.
    CHECK(markers.readout(0, axis, mag, phase).valid == false);
    CHECK(markers.resolveIndex(0, axis) == -1);

    markers.setEnabled(0, true);
    markers.setEnabled(1, true);
    markers.place(0, 2.4e6);
    markers.place(1, 0.5e6); // below the first point: nearest is the edge point

    const auto m1 = markers.readout(0, axis, mag, phase);
    REQUIRE(m1.valid);
    CHECK(m1.frequency_Hz == 2e6);
    CHECK(m1.magnitude_dB == -3.0);
    CHECK(m1.phase_deg == 20.0);

    const auto m2 = markers.readout(1, axis, mag, phase);
    REQUIRE(m2.valid);
    CHECK(m2.frequency_Hz == 1e6);
    CHECK(m2.magnitude_dB == -1.0);

    // Exact tie prefers the lower point.
    markers.place(1, 2.5e6);
    CHECK(markers.readout(1, axis, mag, phase).frequency_Hz == 2e6);

    // Disabling drops the readout but keeps the position.
    markers.setEnabled(1, false);
    CHECK(markers.readout(1, axis, mag, phase).valid == false);
    markers.setEnabled(1, true);
    CHECK(markers.readout(1, axis, mag, phase).frequency_Hz == 2e6);
    CHECK(markers.enabledCount() == 2);
    CHECK(markers.anyEnabled());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "draw fills the marker readout from the first visible trace and retargets "
                 "when it is hidden",
                 "[sparameter_viewer][markers]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);
    SParameterViewerWidget widget(model);
    widget.markers().setEnabled(0, true);
    widget.markers().place(0, 1e9);
    drawViewerFrame(widget);

    const auto reading = widget.markers().readout(0, widget.readoutAxis(),
                                                  widget.readoutMagnitude(), widget.readoutPhase());
    REQUIRE(reading.valid);
    // The readout axis is the first visible trace's own grid: AM1143's, not a merged grid.
    CHECK(widget.readoutAxis() == model.components()[0].traces[0].frequencies_Hz);
    CHECK(widget.readoutLabel().find("AM1143") != std::string::npos);

    // Hiding the first component retargets the marker readout to the next visible trace.
    REQUIRE(model.setComponentVisible("am", false));
    drawViewerFrame(widget);
    CHECK(widget.readoutAxis() == model.components()[1].traces[0].frequencies_Hz);
    const auto retargeted = widget.markers().readout(
        0, widget.readoutAxis(), widget.readoutMagnitude(), widget.readoutPhase());
    CHECK(retargeted.valid);

    // No visible trace at all: the readout is empty and the strip has no source.
    REQUIRE(model.setComponentVisible("adm", false));
    drawViewerFrame(widget);
    CHECK(widget.readoutAxis().empty());
    CHECK(widget.readoutLabel().empty());
}

TEST_CASE_METHOD(ImGuiFixture_sparameter_viewer,
                 "the component list stacks horizontally and wraps when the width runs out",
                 "[sparameter_viewer]") {
    SParameterViewerModel model;
    REQUIRE(model.addComponent("am", "AM1143 (library)", am1143Path()) ==
            SParameterViewerModel::AddResult::Added);
    REQUIRE(model.addComponent("adm", "ADM-8344PSM (library)", admPath()) ==
            SParameterViewerModel::AddResult::Added);

    SParameterViewerWidget widget(model);
    widget.setSources(
        {{"am", "AM1143 (library)", am1143Path()}, {"adm", "ADM-8344PSM (library)", admPath()}});

    // The two components share one row: side by side, each in its own column.
    drawViewerFrame(widget);
    const ComponentListLayout wide = widget.lastComponentListLayout();
    REQUIRE(wide.columns.size() == 2);
    CHECK(wide.row_count == 1);
    CHECK(wide.columns[0].index == 0);
    CHECK(wide.columns[1].index == 1);
    CHECK(wide.columns[1].x > wide.columns[0].x + wide.columns[0].width);
    CHECK(wide.columns[0].y == wide.columns[1].y);

    // A panel too narrow for a second column wraps the next component to a second row
    // instead of overflowing: x stays at the content start, y increases once.
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(280.0f, 700.0f), ImGuiCond_Always);
    widget.draw("S-Parameter Viewer");
    ImGui::Render();
    const ComponentListLayout narrow = widget.lastComponentListLayout();
    REQUIRE(narrow.columns.size() == 2);
    CHECK(narrow.row_count == 2);
    CHECK(narrow.columns[0].x == narrow.columns[1].x);
    CHECK(narrow.columns[1].y > narrow.columns[0].y);
    CHECK(narrow.columns[0].width <= 280.0f - 40.0f - 40.0f);
}

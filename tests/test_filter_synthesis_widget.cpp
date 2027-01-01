// Headless-frame coverage of the Filter Designer panel: the default design's metrics, even
// Chebyshev and elliptic behavior, highpass and bandpass inputs, the Bessel table, the
// minimum-order hint, the response sweep, and the export request the button hands to the app.
#include "filter_synthesis_widget.h"

#include "imgui.h"
#include "implot.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using Catch::Approx;

namespace {

struct FilterSynthesisImGuiFixture {
    FilterSynthesisImGuiFixture() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImGui::GetIO().DisplaySize = ImVec2(1280, 720);
        ImGui::GetIO().IniFilename = nullptr;
        unsigned char *atlas_pixels = nullptr;
        int atlas_w = 0;
        int atlas_h = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas_pixels, &atlas_w, &atlas_h);
    }
    ~FilterSynthesisImGuiFixture() {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

void drawFrame(FilterSynthesisWidget &widget,
               const FilterSynthesisWidget::ExportCallback &callback = {}) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(900.0f, 800.0f), ImGuiCond_Always);
    widget.draw("Filter Designer", nullptr, callback);
    ImGui::Render();
}

} // namespace

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "the default Butterworth design reports its ladder and response",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    drawFrame(widget);

    const auto &design = widget.design();
    REQUIRE(design.valid);
    CHECK(design.order == 5);
    CHECK(design.elements.size() == 5);
    CHECK(widget.metrics().insertion_loss_db == Approx(3.0103).margin(1e-3));
    CHECK(widget.metrics().passband_ripple_db == Approx(0.0).margin(1e-9));
    CHECK(widget.metrics().passband_variation_db == Approx(3.0103).margin(1e-3));
    CHECK(widget.metrics().has_stopband);
    CHECK(widget.metrics().stopband_rejection_db > 0.0);
    CHECK(widget.responsePoints().size() == 401);
    CHECK(widget.suggestedOrder() == 7);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "a Chebyshev even order shows the ladder and transformer that are built",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().family = filter_synthesis::FilterFamily::Chebyshev;
    widget.inputs().order = 4;
    drawFrame(widget);

    REQUIRE(widget.design().valid);
    CHECK(widget.design().requested_order == 4);
    CHECK(widget.design().order == 4);
    REQUIRE_FALSE(widget.design().elements.empty());
    CHECK(widget.design().elements.back().kind == filter_synthesis::ElementKind::Transformer);
    CHECK_FALSE(widget.design().note.empty());
    CHECK(widget.metrics().passband_ripple_db == Approx(0.5).margin(0.02));
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "a stopband at or below the cutoff is not reported as a rejection",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().cutoff_Hz = 100e6;
    widget.inputs().stopband_Hz = 50e6;
    widget.inputs().rejection_dB = 40.0;
    drawFrame(widget);

    REQUIRE(widget.design().valid);
    CHECK_FALSE(widget.metrics().has_stopband);
    CHECK(widget.suggestedOrder() == 0);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture, "the Bessel table reaches order ten",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().family = filter_synthesis::FilterFamily::Bessel;
    widget.inputs().order = 10;
    drawFrame(widget);

    REQUIRE(widget.design().valid);
    CHECK(widget.design().order == 10);
    CHECK(widget.design().elements.size() == 10);
    CHECK(widget.metrics().insertion_loss_db == Approx(3.0103).margin(2e-3));
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "an invalid cutoff shows its reason instead of a design",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().cutoff_Hz = 0.0;
    drawFrame(widget);

    CHECK_FALSE(widget.design().valid);
    CHECK_FALSE(widget.design().error.empty());
    CHECK(widget.responsePoints().empty());
    CHECK(widget.suggestedOrder() == 0);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "the export request carries the current design and part metadata",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().part_number = "LPF-TEST";
    widget.inputs().manufacturer = "Acme";
    widget.inputs().description = "Third-order test lowpass";
    widget.inputs().order = 3;
    drawFrame(widget);

    FilterSynthesisWidget::ExportSnapshot seen;
    const auto callback = [&seen](const filter_synthesis::Design &design, const std::string &part,
                                  const std::string &manufacturer, const std::string &description,
                                  std::string &error) {
        seen.pressed = true;
        seen.design = design;
        seen.part_number = part;
        seen.manufacturer = manufacturer;
        seen.description = description;
        error.clear();
        return true;
    };
    CHECK(widget.runExport(callback));
    CHECK(seen.pressed);
    REQUIRE(seen.design.valid);
    CHECK(seen.design.order == 3);
    CHECK(seen.part_number == "LPF-TEST");
    CHECK(seen.manufacturer == "Acme");
    CHECK(seen.description == "Third-order test lowpass");
    CHECK(widget.exportSucceeded());
    CHECK_FALSE(widget.exportMessage().empty());
    CHECK(widget.exportSnapshot().pressed);
    CHECK(widget.exportSnapshot().part_number == "LPF-TEST");
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture, "a refused export reports the app's reason",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    drawFrame(widget);
    const auto refusing = [](const filter_synthesis::Design &, const std::string &,
                             const std::string &, const std::string &, std::string &error) {
        error = "part already exists";
        return false;
    };
    CHECK_FALSE(widget.runExport(refusing));
    CHECK_FALSE(widget.exportSucceeded());
    CHECK(widget.exportMessage().find("part already exists") != std::string::npos);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "the panel synthesizes highpass and bandpass responses",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().response = filter_synthesis::FilterResponse::Highpass;
    widget.inputs().cutoff_Hz = 100e6;
    widget.inputs().stopband_Hz = 50e6;
    drawFrame(widget);
    REQUIRE(widget.design().valid);
    CHECK(widget.design().response == filter_synthesis::FilterResponse::Highpass);
    CHECK(widget.metrics().insertion_loss_db == Approx(3.0103).margin(3e-3));
    CHECK(widget.metrics().has_stopband);
    CHECK(widget.suggestedOrder() == 7);
    CHECK(widget.responsePoints().size() == 401);

    widget.inputs().response = filter_synthesis::FilterResponse::Bandpass;
    widget.inputs().low_cutoff_Hz = 100e6;
    widget.inputs().high_cutoff_Hz = 200e6;
    widget.inputs().stopband_Hz = 50e6;
    drawFrame(widget);
    REQUIRE(widget.design().valid);
    CHECK(widget.design().response == filter_synthesis::FilterResponse::Bandpass);
    CHECK(widget.metrics().has_stopband);
    CHECK(widget.responsePoints().size() == 401);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "an elliptic request shows its stopband attenuation and order hint",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().family = filter_synthesis::FilterFamily::Elliptic;
    widget.inputs().order = 3;
    widget.inputs().cutoff_Hz = 100e6;
    widget.inputs().ripple_dB = 0.5;
    widget.inputs().stopband_attenuation_dB = 40.0;
    widget.inputs().stopband_Hz = 200e6;
    drawFrame(widget);
    REQUIRE(widget.design().valid);
    CHECK(widget.metrics().passband_ripple_db == Approx(0.5).margin(0.02));
    CHECK(widget.metrics().passband_variation_db == Approx(0.5).margin(0.05));
    CHECK(widget.metrics().has_stopband);
    CHECK(widget.suggestedOrder() > 0);
}

TEST_CASE_METHOD(FilterSynthesisImGuiFixture,
                 "an even-order elliptic design shows its modified-response note",
                 "[filter_synthesis_widget]") {
    FilterSynthesisWidget widget;
    widget.inputs().family = filter_synthesis::FilterFamily::Elliptic;
    widget.inputs().order = 4;
    widget.inputs().cutoff_Hz = 100e6;
    widget.inputs().ripple_dB = 0.5;
    widget.inputs().stopband_attenuation_dB = 40.0;
    drawFrame(widget);

    REQUIRE(widget.design().valid);
    CHECK(widget.design().order == 4);
    CHECK_FALSE(widget.design().note.empty());
    CHECK(widget.metrics().passband_ripple_db == Approx(0.5).margin(0.02));
}

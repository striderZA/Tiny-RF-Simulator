// Design-review report writer: escaping, NaN/infinity, section presence, CSV, and file output.
#include "design_report.h"
#include "receiver_requirements_widget.h"
#include "rf_budget_cascade.h"

#include "test_temp_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kInf = std::numeric_limits<double>::infinity();

RfBudgetSeries series(std::vector<double> values, std::uint16_t reason = 0) {
    RfBudgetSeries result;
    result.values = std::move(values);
    result.reasons.assign(result.values.size(), reason);
    return result;
}

ReceiverRequirementsConfig configuredMode() {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 100.0e6;
    config.band_stop_Hz = 300.0e6;
    config.gain = ReceiverGainLimits{5.0, 30.0};
    config.nf_max_dB = 3.0;
    config.output_power = ReceiverOutputPowerLimits{-10.0, 10.0};
    config.iip3_min_dBm = 0.0;
    config.snr = ReceiverSNRLimit{10.0, 1.0e6};
    config.measurement_conditions.input_level_dBm = -30.0;
    return config;
}

struct Fixture {
    ReceiverRequirementsSet requirements;
    RfBudgetEvaluation evaluation;
};

// A budgeted mode with one output whose gain series mixes a finite value, a
// blank (NaN with a reason), and an infinity that is not a usable readout.
Fixture budgetFixture() {
    Fixture fixture;
    ReceiverRequirementsMode mode;
    mode.name = "HF receive";
    mode.id = 7;
    mode.config = configuredMode();
    fixture.requirements.modes.push_back(mode);
    fixture.requirements.next_mode_id = 8;

    RfBudgetModeResult mode_result;
    mode_result.mode_id = 7;
    mode_result.mode_name = "HF receive";
    mode_result.status = RfBudgetModeStatus::Budgeted;

    RfBudgetCascade cascade;
    cascade.output = "IF out";
    cascade.frequencies_Hz = {100.0e6, 200.0e6, 300.0e6};

    const std::uint16_t no_value = fixture.evaluation.reasons.add("stage did not build");
    RfBudgetStageResult stage;
    stage.stage = "LNA";
    stage.input_port = 1;
    stage.output_port = 2;
    stage.gain_dB = series({10.0, kNaN, kInf}, no_value);
    stage.nf_dB = series({2.0, 2.0, 2.0});
    stage.oip3_dBm = series({kInf, kInf, kInf}, no_value);
    stage.cumulative_gain_dB = series({10.0, kNaN, 10.0}, no_value);
    stage.cumulative_nf_dB = series({2.0, 2.0, 2.0});
    stage.cumulative_iip3_dBm = series({10.0, 10.0, 10.0});
    stage.level_dBm = series({-20.0, -20.0, -20.0});
    stage.nf_share_percent = series({100.0, 100.0, 100.0});
    stage.p1db_headroom_dB = series({10.0, 10.0, 10.0});
    stage.mds_dBm = series({-110.0, -110.0, -110.0});
    stage.sfdr_dB = series({70.0, 70.0, 70.0});
    stage.dr3_dB = series({60.0, 60.0, 60.0});
    stage.oip3_out_dBm = series({30.0, 30.0, 30.0});
    stage.p1db_out_dBm = series({10.0, 10.0, 10.0});
    stage.is_antenna = true;
    stage.eirp_dBm = series({-8.0, -8.0, -8.0});
    cascade.stages.push_back(std::move(stage));

    cascade.verdict.gain.status = ReceiverRequirementStatus::Pass;
    cascade.verdict.gain.observed_min = 10.0;
    cascade.verdict.gain.observed_max = 10.0;
    cascade.verdict.noise_figure.status = ReceiverRequirementStatus::Pass;
    cascade.verdict.noise_figure.observed_min = 2.0;
    cascade.verdict.noise_figure.observed_max = 2.0;
    cascade.verdict.output_power.status = ReceiverRequirementStatus::Fail;
    cascade.verdict.output_power.observed_min = -20.0;
    cascade.verdict.output_power.observed_max = -20.0;
    cascade.verdict.overall = ReceiverRequirementStatus::Fail;

    RfBudgetFailure failure;
    failure.metric = "Output power";
    failure.unit = "dBm";
    failure.side = RfBudgetLimitSide::Minimum;
    failure.limit = -10.0;
    failure.worst_value = -20.0;
    failure.worst_frequency_Hz = 200.0e6;
    failure.stage = "LNA";
    failure.stage_value = -20.0;
    cascade.failures.push_back(failure);

    mode_result.cascades.push_back(std::move(cascade));
    fixture.evaluation.modes.push_back(std::move(mode_result));
    return fixture;
}

FlowResult flowFixture() {
    FlowResult flow;
    flow.ok = true;
    flow.name = "Gain sweep";
    FlowRow row;
    row.conditions.push_back(ConditionValue{3, "gain_dB", 12.0});
    MetricSample metric;
    metric.name = "power_dBm";
    metric.component = 3;
    metric.port = 0;
    metric.unit = "dBm";
    metric.value = -4.5;
    metric.valid = true;
    row.metrics.push_back(metric);
    CheckResult check;
    check.metric_ref = "3:0:power_dBm";
    check.metric = "power_dBm";
    check.component = 3;
    check.port = 0;
    check.unit = "dBm";
    check.value = -4.5;
    check.valid = true;
    check.has_min = true;
    check.min = -10.0;
    check.has_max = true;
    check.max = -1.0;
    check.passed = true;
    row.checks.push_back(check);
    flow.rows.push_back(std::move(row));
    return flow;
}

design_report::Inputs inputsFor(const Fixture &fixture, const FlowResult *flow = nullptr) {
    design_report::Inputs inputs;
    inputs.project_name = "Link budget";
    inputs.project_path = "C:/projects/link.rfsim";
    inputs.active_graph = "Main";
    inputs.app_version = "0.33.3";
    inputs.generated_at = "2026-12-04 10:00:00";
    inputs.requirements = &fixture.requirements;
    inputs.evaluation = &fixture.evaluation;
    inputs.flow = flow;
    return inputs;
}

std::string readFile(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

} // namespace

TEST_CASE("design report escapes HTML metacharacters", "[design_report]") {
    CHECK(design_report::htmlEscape("") == "");
    CHECK(design_report::htmlEscape("plain") == "plain");
    CHECK(design_report::htmlEscape("<script>&\"'") == "&lt;script&gt;&amp;&quot;&#39;");
}

TEST_CASE("design report quotes CSV fields only when required", "[design_report]") {
    CHECK(design_report::csvField("plain") == "plain");
    CHECK(design_report::csvField("a,b") == "\"a,b\"");
    CHECK(design_report::csvField("say \"hi\"") == "\"say \"\"hi\"\"\"");
    CHECK(design_report::csvField("line\nbreak") == "\"line\nbreak\"");
}

TEST_CASE("design report explains an unavailable live configuration", "[design_report]") {
    ReceiverRequirementsSet requirements;
    design_report::Inputs inputs;
    inputs.requirements = &requirements;
    SECTION("the selected mode has no limits") {
        requirements.modes.push_back({"Standby", std::nullopt, 1});
        CHECK(design_report::renderHtml(inputs).find("Standby: No requirements configured") !=
              std::string::npos);
        CHECK(design_report::renderCsv(inputs).find(
                  "Standby,Availability,No requirements configured") != std::string::npos);
    }
    SECTION("the stored configuration was rejected") {
        requirements.invalid_reason = "Invalid receiver configuration: bad band";
        const auto html = design_report::renderHtml(inputs);
        const auto measured = html.find("id=\"measured-requirements\"");
        REQUIRE(measured != std::string::npos);
        CHECK(html.find(requirements.invalid_reason, measured) < html.find("</section>", measured));
        CHECK(design_report::renderCsv(inputs).find(
                  ",Availability," + requirements.invalid_reason) != std::string::npos);
    }
}

TEST_CASE("design report still names its sections with no project data", "[design_report]") {
    design_report::Inputs inputs;
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("<!DOCTYPE html>") == 0);
    CHECK(html.find("Design Review Report") != std::string::npos);
    CHECK(html.find("Receiver requirements") != std::string::npos);
    CHECK(html.find("RF budget") != std::string::npos);
    CHECK(html.find("Frequency plan") != std::string::npos);
    CHECK(html.find("Phase noise and reciprocal mixing") != std::string::npos);
    CHECK(html.find("Test flow") != std::string::npos);
    CHECK(html.find("No receiver requirements") != std::string::npos);
    CHECK(html.find("No RF budget evaluation") != std::string::npos);
    CHECK(html.find("No frequency plan inputs are available.") != std::string::npos);
    CHECK(html.find("No phase-noise inputs are available.") != std::string::npos);
    CHECK(html.find("No test-flow result") != std::string::npos);
}

TEST_CASE("design report renders requirements, budget stages, failures and plots",
          "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));

    CHECK(html.find("HF receive") != std::string::npos);
    CHECK(html.find("IF out") != std::string::npos);
    CHECK(html.find("LNA") != std::string::npos);
    CHECK(html.find("Pass") != std::string::npos);
    CHECK(html.find("Fail") != std::string::npos);
    CHECK(html.find("Output power min -10.00 dBm") != std::string::npos);
    // NaN and +inf both read unavailable, with the interned reason.
    CHECK(html.find("unavailable") != std::string::npos);
    CHECK(html.find("stage did not build") != std::string::npos);
    CHECK(html.find("<svg") != std::string::npos);
    CHECK(html.find("Cumulative gain") != std::string::npos);
    CHECK(html.find("Noise floor") != std::string::npos);
    // The antenna stage's EIRP figure appears in the figures table.
    CHECK(html.find("<tr><td>EIRP</td><td>-8.00 dBm</td><td>-8.00 dBm</td></tr>") !=
          std::string::npos);
}

TEST_CASE("design report keeps model warnings under their predicted output", "[design_report]") {
    Fixture fixture = budgetFixture();
    fixture.evaluation.modes[0].cascades[0].warnings = {"Join <2:1>, unselected noise omitted"};
    const auto inputs = inputsFor(fixture);
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("<h4>Output: IF out</h4>\n"
                    "<p class=\"note\">Join &lt;2:1&gt;, unselected noise omitted</p>") !=
          std::string::npos);
    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find("# Model warnings (budget prediction)\nMode,Output,Warning\n"
                   "HF receive,IF out,\"Join <2:1>, unselected noise omitted\"") !=
          std::string::npos);
}

TEST_CASE("design report escapes project and stage text", "[design_report]") {
    Fixture fixture = budgetFixture();
    fixture.evaluation.modes[0].mode_name = "<b>HF</b> & \"co\"";
    fixture.evaluation.modes[0].cascades[0].stages[0].stage = "<script>";
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("&lt;script&gt;") != std::string::npos);
    CHECK(html.find("&lt;b&gt;HF&lt;/b&gt; &amp; &quot;co&quot;") != std::string::npos);
}

TEST_CASE("design report renders a test-flow result", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const FlowResult flow = flowFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture, &flow));
    CHECK(html.find("Gain sweep") != std::string::npos);
    CHECK(html.find("gain_dB = 12") != std::string::npos);
    CHECK(html.find("power_dBm") != std::string::npos);
    CHECK(html.find("-4.50") != std::string::npos);
    CHECK(html.find("Passed") != std::string::npos);
}

TEST_CASE("design report flow badge follows failed checks", "[design_report]") {
    FlowResult flow = flowFixture();
    flow.rows[0].checks[0].passed = false;
    design_report::Inputs inputs;
    inputs.flow = &flow;
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("Gain sweep <span class=\"status fail\">Fail</span>") != std::string::npos);
    CHECK(html.find("Failed") != std::string::npos);
}

TEST_CASE("design report requirements aggregate every output of a mode", "[design_report]") {
    Fixture fixture = budgetFixture();
    RfBudgetCascade first = fixture.evaluation.modes[0].cascades[0];
    first.verdict.overall = ReceiverRequirementStatus::Pass;
    first.verdict.gain.status = ReceiverRequirementStatus::Pass;
    first.verdict.gain.observed_min = 10.0;
    first.verdict.gain.observed_max = 10.0;
    first.failures.clear();

    RfBudgetCascade second = first;
    second.output = "Aux out";
    second.verdict.overall = ReceiverRequirementStatus::Fail;
    second.verdict.gain.status = ReceiverRequirementStatus::Fail;
    second.verdict.gain.observed_min = 20.0;
    second.verdict.gain.observed_max = 20.0;

    fixture.evaluation.modes[0].cascades = {first, second};
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The matrix shows the worst output, and its observed range spans both.
    CHECK(html.find("HF receive <span class=\"status fail\">Fail</span>") != std::string::npos);
    CHECK(html.find("10.00 to 20.00 dB") != std::string::npos);
}

TEST_CASE("design report all-pass outputs aggregate to pass", "[design_report]") {
    Fixture fixture;
    ReceiverRequirementsMode mode;
    mode.name = "HF receive";
    mode.id = 7;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 100.0e6;
    config.band_stop_Hz = 300.0e6;
    config.gain = ReceiverGainLimits{5.0, 30.0};
    mode.config = config;
    fixture.requirements.modes.push_back(mode);

    RfBudgetModeResult result;
    result.mode_id = 7;
    result.mode_name = "HF receive";
    result.status = RfBudgetModeStatus::Budgeted;
    for (int index = 0; index < 2; ++index) {
        RfBudgetCascade cascade;
        cascade.output = index == 0 ? "Main out" : "Aux out";
        cascade.verdict.gain.status = ReceiverRequirementStatus::Pass;
        cascade.verdict.gain.observed_min = index == 0 ? 10.0 : 20.0;
        cascade.verdict.gain.observed_max = cascade.verdict.gain.observed_min;
        cascade.verdict.overall = ReceiverRequirementStatus::Pass;
        result.cascades.push_back(std::move(cascade));
    }
    fixture.evaluation.modes.push_back(std::move(result));

    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("HF receive <span class=\"status pass\">Pass</span>") != std::string::npos);
    CHECK(html.find("10.00 to 20.00 dB") != std::string::npos);
}

TEST_CASE("design report keeps an unreached mode Incomplete", "[design_report]") {
    Fixture fixture = budgetFixture();
    fixture.evaluation.modes[0].cascades.clear();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("HF receive <span class=\"status incomplete\">Incomplete</span>") !=
          std::string::npos);
    CHECK(html.find("No output is reached") != std::string::npos);
}

TEST_CASE("design report carries analytic phase-noise figures and plots",
          "[design_report][phase_noise]") {
    Fixture fixture = budgetFixture();
    RfBudgetStageResult &last = fixture.evaluation.modes[0].cascades[0].stages.back();
    last.has_phase_noise_profile = true;
    last.phase_noise_snr_dB = series({37.0, 37.0, 37.0});
    last.reciprocal_mixing_floor_dBm = series({-46.0, -46.0, -46.0});
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(
        html.find("<tr><td>Phase-noise-limited SNR</td><td>37.00 dB</td><td>37.00 dB</td></tr>") !=
        std::string::npos);
    CHECK(html.find(
              "<tr><td>Reciprocal mixing floor</td><td>-46.00 dBm</td><td>-46.00 dBm</td></tr>") !=
          std::string::npos);
    CHECK(html.find("<tr><td>Phase-noise-limited SNR (dB)</td>") != std::string::npos);
    CHECK(html.find("<tr><td>Reciprocal mixing floor (dBm)</td>") != std::string::npos);
    CHECK(html.find("<figcaption>Phase-noise-limited SNR</figcaption>") != std::string::npos);
    CHECK(html.find("<figcaption>Reciprocal mixing floor</figcaption>") != std::string::npos);

    const std::string csv = design_report::renderCsv(inputsFor(fixture));
    CHECK(csv.find("Spur report,PN SNR (dB),RM floor (dBm)") != std::string::npos);
    CHECK(csv.find("Phase-noise-limited SNR,37.00,37.00,dB") != std::string::npos);
    CHECK(csv.find("Reciprocal mixing floor,-46.00,-46.00,dBm") != std::string::npos);
}

TEST_CASE("design report plots only the in-band sweep", "[design_report]") {
    Fixture fixture = budgetFixture();
    RfBudgetCascade &cascade = fixture.evaluation.modes[0].cascades[0];
    // The cascade grid appends out-of-band suppression samples; the plot and
    // band ranges must not widen to include them.
    cascade.frequencies_Hz.push_back(1.0e9);
    RfBudgetStageResult &stage = cascade.stages[0];
    stage.cumulative_gain_dB.values.push_back(15.0);
    stage.cumulative_gain_dB.reasons.push_back(0);
    stage.cumulative_nf_dB.values.push_back(2.0);
    stage.cumulative_nf_dB.reasons.push_back(0);
    stage.level_dBm.values.push_back(-15.0);
    stage.level_dBm.reasons.push_back(0);

    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("300 MHz") != std::string::npos);
    CHECK(html.find("1 GHz") == std::string::npos);
}

TEST_CASE("design report carries per-stage ADC zone and fold noise columns",
          "[design_report][adc]") {
    Fixture fixture = budgetFixture();
    RfBudgetStageResult &stage = fixture.evaluation.modes[0].cascades[0].stages[0];
    stage.is_adc = true;
    stage.nyquist_zone = series({1.0, 2.0, 2.0});
    stage.adc_output_frequency_Hz = series({100.0e6, -100.0e6, -200.0e6});
    stage.spectral_inversion = series({0.0, 1.0, 1.0});
    stage.alias_collision = series({1.0, 0.0, 1.0});
    stage.fold_noise_dB = series({3.0, kInf, 0.0});

    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("ADC Nyquist zone") != std::string::npos);
    CHECK(html.find("Fold noise (dB)") != std::string::npos);
    const std::string csv = design_report::renderCsv(inputsFor(fixture));
    CHECK(csv.find("ADC zone,ADC output (Hz),Spectral inversion,Alias collision,Fold noise (dB)") !=
          std::string::npos);
}

TEST_CASE("design report CSV carries every table and escapes text", "[design_report]") {
    Fixture fixture = budgetFixture();
    fixture.evaluation.modes[0].mode_name = "HF, receive";
    const FlowResult flow = flowFixture();
    const std::string csv = design_report::renderCsv(inputsFor(fixture, &flow));
    CHECK(csv.find("# Requirements") != std::string::npos);
    CHECK(csv.find("# Budget stages") != std::string::npos);
    CHECK(csv.find("# Failures") != std::string::npos);
    CHECK(csv.find("# Figures of merit") != std::string::npos);
    CHECK(csv.find("EIRP,-8.00,-8.00,dBm") != std::string::npos);
    CHECK(csv.find("# Flow") != std::string::npos);
    CHECK(csv.find("\"HF, receive\"") != std::string::npos);
    CHECK(csv.find("LNA") != std::string::npos);
    CHECK(csv.find("unavailable") != std::string::npos);
    CHECK(csv.find("Gain sweep") != std::string::npos);
}

TEST_CASE("design report does not let a csv save name overwrite the html", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "design_report_collide.csv";
    std::string error;
    REQUIRE(design_report::writeReport(path.string(), inputsFor(fixture), error));
    CHECK(error.empty());

    const std::string html = readFile(path);
    CHECK(html.find("<!DOCTYPE html>") == 0);

    const std::filesystem::path csv_path = path.parent_path() / "design_report_collide-report.csv";
    REQUIRE(std::filesystem::exists(csv_path));
    const std::string csv = readFile(csv_path);
    CHECK(csv.find("# Design Review Report") != std::string::npos);

    std::filesystem::remove(path);
    std::filesystem::remove(csv_path);
}

TEST_CASE("design report writes the HTML and its sibling CSV", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "design_report_test.html";
    std::string error;
    REQUIRE(design_report::writeReport(path.string(), inputsFor(fixture), error));
    CHECK(error.empty());

    const std::string html = readFile(path);
    CHECK(html.find("<!DOCTYPE html>") == 0);
    CHECK(html.find("<svg") != std::string::npos);

    const std::filesystem::path csv_path = path.parent_path() / "design_report_test.csv";
    REQUIRE(std::filesystem::exists(csv_path));
    const std::string csv = readFile(csv_path);
    CHECK(csv.find("# Budget stages") != std::string::npos);

    std::filesystem::remove(path);
    std::filesystem::remove(csv_path);
}

TEST_CASE("design report opens with an executive summary and table of contents",
          "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The summary section precedes the requirements section.
    CHECK(html.find("<section id=\"summary\">") < html.find("<section id=\"requirements\">"));
    CHECK(html.find("Executive summary") != std::string::npos);
    CHECK(html.find("Overall verdict") != std::string::npos);
    CHECK(html.find("HF receive") != std::string::npos);
    // TOC anchors target the three data sections.
    CHECK(html.find("<a href=\"#requirements\">") != std::string::npos);
    CHECK(html.find("<a href=\"#budget\">") != std::string::npos);
    CHECK(html.find("<a href=\"#flow\">") != std::string::npos);
}

TEST_CASE("design report summary headline follows the worst verdict", "[design_report]") {
    const Fixture fixture = budgetFixture();
    SECTION("an all-pass project reads Pass") {
        // budgetFixture() carries a failing output-power verdict, so build the
        // all-pass fixture the same way the all-pass aggregation test does.
        Fixture fixture;
        ReceiverRequirementsMode mode;
        mode.name = "HF receive";
        mode.id = 7;
        ReceiverRequirementsConfig config;
        config.band_start_Hz = 100.0e6;
        config.band_stop_Hz = 300.0e6;
        config.gain = ReceiverGainLimits{5.0, 30.0};
        mode.config = config;
        fixture.requirements.modes.push_back(mode);

        RfBudgetModeResult result;
        result.mode_id = 7;
        result.status = RfBudgetModeStatus::Budgeted;
        RfBudgetCascade cascade;
        cascade.verdict.overall = ReceiverRequirementStatus::Pass;
        result.cascades.push_back(cascade);
        fixture.evaluation.modes.push_back(result);

        const std::string html = design_report::renderHtml(inputsFor(fixture));
        CHECK(html.find("Overall verdict: <span class=\"status pass\">Pass</span>") !=
              std::string::npos);
    }
    SECTION("a failed flow check makes the headline Fail") {
        FlowResult flow = flowFixture();
        flow.rows[0].checks[0].passed = false;
        const std::string html = design_report::renderHtml(inputsFor(fixture, &flow));
        CHECK(html.find("Overall verdict: <span class=\"status fail\">Fail</span>") !=
              std::string::npos);
        CHECK(html.find("checks passed 0, failed 1") != std::string::npos);
    }
    SECTION("an empty project reads Not configured") {
        design_report::Inputs inputs;
        const std::string html = design_report::renderHtml(inputs);
        CHECK(html.find("Overall verdict: <span class=\"status neutral\">Not configured") !=
              std::string::npos);
    }
}

TEST_CASE("design report emits token-driven dark CSS with a print-light fallback",
          "[design_report]") {
    const Fixture fixture = budgetFixture();
    design_report::Inputs inputs;
    const std::string html = design_report::renderHtml(inputs);
    // Dark screen scheme: color-scheme dark and the canvas surface token as the page base.
    CHECK(html.find("color-scheme: dark") != std::string::npos);
    CHECK(html.find("--bg: #14141c") != std::string::npos);
    CHECK(html.find("--surface: #232330") != std::string::npos);
    // Status colours come from the shared tokens.
    CHECK(html.find("--pass-fg: #40d959") != std::string::npos);
    CHECK(html.find("--fail-fg: #ff5959") != std::string::npos);
    // Print swaps to the light token set on the same variables.
    CHECK(html.find("@media print") != std::string::npos);
    CHECK(html.find("color-scheme: light") != std::string::npos);
    CHECK(html.find("--bg: #f4f6f8") != std::string::npos);
    // SVG plot chrome rides the variables in style attributes, not fill attributes;
    // a plotted report carries the plot chrome.
    const std::string plotted = design_report::renderHtml(inputsFor(fixture));
    CHECK(plotted.find("style=\"fill:var(--plot-bg)") != std::string::npos);
    CHECK(plotted.find("fill=\"var(") == std::string::npos);
    CHECK(plotted.find("stroke=\"var(") == std::string::npos);
    // Series colours come from the shared tokens.
    CHECK(html.find("--plot-series-1: #6db3f2") != std::string::npos);
    CHECK(html.find("--plot-series-2: #f0a04b") != std::string::npos);
    CHECK(html.find("--plot-series-3: #58c98a") != std::string::npos);
}

TEST_CASE("design report plots draw requirement-limit reference lines", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // Gain min/max, NF max, and output-power limits render as dashed reference
    // lines labelled with their values.
    CHECK(html.find("Gain min 5 dB") != std::string::npos);
    CHECK(html.find("Gain max 30 dB") != std::string::npos);
    CHECK(html.find("NF max 3.0 dB") != std::string::npos);
    CHECK(html.find("Power min -10 dBm") != std::string::npos);
    CHECK(html.find("Power max 10 dBm") != std::string::npos);
    CHECK(html.find("stroke-dasharray:6 4") != std::string::npos);
    // A reference value outside the data widens the plotted y range: the gain
    // plot must include 30 dB even though the series reads 10 dB.
    CHECK(html.find(">30</text>") != std::string::npos);
}

TEST_CASE("design report plots keep the legend outside the plot", "[design_report]") {
    Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("<div class=\"plot-legend\">") != std::string::npos);
    CHECK(html.find("legend-item") != std::string::npos);
    // A series with no finite point draws nothing and appears in no legend.
    RfBudgetStageResult &stage = fixture.evaluation.modes[0].cascades[0].stages[0];
    stage.cumulative_nf_dB = series({kNaN, kNaN, kNaN}, 1);
    const std::string blanked = design_report::renderHtml(inputsFor(fixture));
    CHECK(blanked.find("Cumulative noise figure") == std::string::npos);
}

TEST_CASE("design report plots use dash patterns and tabular tick labels", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The noise-figure series is dashed so it reads apart from the gain line.
    CHECK(html.find("stroke-dasharray=\"7 4\"") != std::string::npos);
    // Axis tick labels carry tabular numerals.
    CHECK(html.find("svg text { font-variant-numeric: tabular-nums; }") != std::string::npos);
}

TEST_CASE("design report plots label round ticks at the step's resolution", "[design_report]") {
    // A narrow NF span with the 3.0 dB limit makes a 0.05 dB major step, whose
    // tick labels need two decimals to stay distinct.
    Fixture fixture = budgetFixture();
    ReceiverRequirementsConfig &config = *fixture.requirements.modes[0].config;
    config.nf_max_dB = 3.0;
    RfBudgetStageResult &stage = fixture.evaluation.modes[0].cascades[0].stages[0];
    stage.cumulative_nf_dB = series({2.9, 3.1, 2.9});
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find(">2.90</text>") != std::string::npos);
    CHECK(html.find(">3.10</text>") != std::string::npos);
    // No tick label ever repeats at one decimal: every printed value is distinct.
    // (Covered by the two-decimal labels above; a coarser format would print
    // 2.9 twice.)
}

TEST_CASE("design report plots label an off-grid limit at its own precision", "[design_report]") {
    // A 5.5 dB gain minimum is not on the 2 dB tick grid of the default
    // fixture; its label must print 5.5, not round to the step's decimals.
    Fixture fixture = budgetFixture();
    fixture.requirements.modes[0].config->gain = ReceiverGainLimits{5.5, 30.0};
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("Gain min 5.5 dB") != std::string::npos);
    // An on-grid limit on the same plot keeps the step's own form.
    CHECK(html.find("Gain max 30 dB") != std::string::npos);
}

TEST_CASE("design report schematic section renders overview and per-mode highlight views",
          "[design_report]") {
    Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);

    auto snapshot = std::make_shared<schematic_export::GraphSnapshot>();
    snapshot->graph.addNode("Generator 1", nullptr, 0, 1);
    snapshot->graph.addNode("LNA", nullptr, 1, 1);
    snapshot->graph.addLink(snapshot->graph.outputPinId(1), snapshot->graph.inputPinId(2));
    snapshot->positions[1] = {0.0f, 0.0f};
    snapshot->positions[2] = {192.0f, 0.0f};
    schematic_export::LabelStyle style;
    style.kind_for_label = [](const std::string &label) {
        return label.rfind("Amplifier", 0) == 0   ? NodeKind::Amplifier
               : label.rfind("Generator", 0) == 0 ? NodeKind::Generator
                                                  : NodeKind::Unknown;
    };
    style.abbreviated_label = [](const std::string &label) {
        return label.rfind("Amplifier", 0) == 0
                   ? "AMP" + label.substr(std::string("Amplifier").size())
                   : label;
    };
    snapshot->style = style;
    inputs.schematic = snapshot;

    const std::string html = design_report::renderHtml(inputs);
    // The section exists with an id, a TOC anchor, and the schematic class.
    CHECK(html.find("<section id=\"schematics\">") != std::string::npos);
    CHECK(html.find("<a href=\"#schematics\">Schematic</a>") != std::string::npos);
    // The overview comes first; the mode's figure follows, named for the mode.
    CHECK(html.find("<figure class=\"schematic\"><figcaption>Overview</figcaption>") !=
          std::string::npos);
    CHECK(html.find("<figure class=\"schematic\"><figcaption>HF receive</figcaption>") !=
          std::string::npos);
    // The snapshot's serialized positions drive the geometry.
    CHECK(html.find("<rect x=\"192\" y=\"0\"") != std::string::npos);
    // Highlighting: the "LNA" stage label matches a node, so its stroke
    // widens while the off-path generator dims.
    CHECK(html.find("stroke-width:2.5") != std::string::npos);
    CHECK(html.find("<g opacity=\"0.35\">") != std::string::npos);
    CHECK(html.find("</svg>") != std::string::npos);
}

TEST_CASE("design report print CSS paginates and keeps tables whole", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // A4/Letter-friendly @page margins with pre-punched room.
    CHECK(html.find("@page { size: A4; margin: 15mm 12mm 15mm 12mm;") != std::string::npos);
    // Running footer on every page: project name, then page numbers.
    CHECK(html.find("@bottom-left { content: ") != std::string::npos);
    CHECK(html.find("@bottom-right { content: \"Page \" counter(page) \" of \" counter(pages);") !=
          std::string::npos);
    // Figures and tables never split across pages; headings stay with what
    // follows them.
    CHECK(html.find("figure.plot, figure.schematic, table { break-inside: avoid; }") !=
          std::string::npos);
    CHECK(html.find("h2, h3, h4, h5 { break-after: avoid; }") != std::string::npos);
    CHECK(html.find("tr { break-inside: avoid; }") != std::string::npos);
    CHECK(html.find(".scroll { overflow: visible; }") != std::string::npos);
    // The plots and schematics keep their height instead of printing at the
    // responsive width's shorter box.
    CHECK(html.find(".plot, .schematic { height: auto; }") != std::string::npos);
}

TEST_CASE("design report prints a running document header with the project name",
          "[design_report]") {
    Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.project_name = "Front end";
    const std::string html = design_report::renderHtml(inputs);
    // The margin boxes sit outside the page content area, where nothing
    // paints a background, so their colour must be paper-visible on its own:
    // the light set's --muted (#55616d), never --cover-text, whose near-white
    // value is meant for text over the dark cover band and would vanish on
    // an ordinary Chromium Print-to-PDF.
    CHECK(html.find("--cover-text: #f5f6f8;") != std::string::npos);
    CHECK(html.find("color: var(--muted); font-family: var(--font-body); font-size: 8.5pt") !=
          std::string::npos);
    CHECK(html.find("color: var(--cover-text); font-family: var(--font-body); font-size: "
                    "8.5pt") == std::string::npos);
    // The running text names the document and the project, escaped. Pin both
    // the per-document variable and its use: the <title> also contains this
    // string, so a bare find() would pass even if the footer lost the name.
    CHECK(html.find(":root { --project: \"Front end\"; }") != std::string::npos);
    CHECK(html.find(' ' + std::string("@bottom-left { content: \"Design Review Report - \" "
                                      "var(--project);")) != std::string::npos);
    // A run with the header would shift the first page down by the running
    // header height; the reserve keeps layout identical on and off print.
    CHECK(html.find("margin-top: 0.75rem") != std::string::npos);
    // Screens do not paginate.
    CHECK(html.find("@media screen { body { margin-top: 0.75rem; } }") != std::string::npos);
}

TEST_CASE("design report shows an unavailable cell as an em-dash with a note", "[design_report]") {
    Fixture fixture = budgetFixture();
    RfBudgetCascade &cascade = fixture.evaluation.modes[0].cascades[0];
    cascade.stages[0].nf_dB = series({kNaN, kNaN, kNaN}, 1);
    fixture.evaluation.reasons.add("stage did not build");
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The stage cell collapses to the dash; the reason moves to a footnote
    // under the table, marked with the same superscript.
    CHECK(html.find("<td class=\"dash\" title=\"stage did not build\">&#8212;<sup>1</sup></td>") !=
          std::string::npos);
    CHECK(html.find("<li><sup>1</sup> stage did not build.</li>") != std::string::npos);
    CHECK(html.find("<ol class=\"notes\">") != std::string::npos);
    CHECK(html.find("title=\"stage did not build\"") != std::string::npos);
}

TEST_CASE("design report cover block bands title, project, date and version", "[design_report]") {
    Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.project_name = "Front end";
    inputs.app_version = "0.34.0";
    inputs.generated_at = "2026-12-06 10:00";
    const std::string html = design_report::renderHtml(inputs);
    // The cover rides the page background, not the surface panel, and bands in
    // the brand token.
    CHECK(html.find("<header class=\"cover\">") != std::string::npos);
    CHECK(html.find("background: var(--accent)") != std::string::npos);
    // Cover text rides --cover-text.
    CHECK(html.find("--cover-text: #f5f6f8;") != std::string::npos);
    CHECK(html.find("<h1>Design Review Report</h1>") != std::string::npos);
    CHECK(html.find("<h2>Front end</h2>") != std::string::npos);
    CHECK(html.find("<dl class=\"meta\">") != std::string::npos);
    // The document title interpolates the project, escaped.
    CHECK(html.find("<title>Design Review Report - Front end</title>") != std::string::npos);
}

TEST_CASE("design report cover band text is readable on a white page", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The print-light set keeps the band's text light on the dark accent, so
    // both the band and its text stay readable on a white page.
    CHECK(html.find("--accent: #3b3b58;") != std::string::npos);
    CHECK(html.find("--cover-text: #f5f6f8;") != std::string::npos);
    // The band paints the accent; the cover token stays defined for any
    // text that sits over the dark band, while the page margin boxes keep
    // their own paper-visible --muted colour.
    CHECK(html.find("background: var(--accent)") != std::string::npos);
    CHECK(html.find("color: var(--muted); font-family: var(--font-body); font-size: 8.5pt") !=
          std::string::npos);
}

TEST_CASE("design report cover escapes hostile project text", "[design_report]") {
    design_report::Inputs inputs;
    inputs.project_name = "<b>Co&\"x</b>";
    inputs.app_version = "1.0 <b>";
    inputs.generated_at = "today <b>";
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("<b>Co&\"x</b>") == std::string::npos);
    CHECK(html.find("&lt;b&gt;Co&amp;&quot;x&lt;/b&gt;</h2>") != std::string::npos);
    CHECK(html.find("<title>Design Review Report - &lt;b&gt;Co&amp;&quot;x&lt;/b&gt;</title>") !=
          std::string::npos);
}

TEST_CASE("design report transposes the stage table to one block per stage", "[design_report]") {
    Fixture fixture = budgetFixture();
    RfBudgetCascade &cascade = fixture.evaluation.modes[0].cascades[0];
    cascade.stages.push_back(cascade.stages[0]);
    cascade.stages[1].stage = "Mixer 2";
    cascade.stages[1].input_port = 3;
    cascade.stages[1].output_port = 4;

    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // The stage blocks replace the 18-column table.
    CHECK(html.find("<div class=\"stage\">") != std::string::npos);
    CHECK(html.find("<table class=\"stages\">") == std::string::npos);
    // One heading per stage with its ports.
    CHECK(html.find("<h4 class=\"stage-title\">LNA (Port 1 out to Port 2 in)</h4>") !=
          std::string::npos);
    CHECK(html.find("<h4 class=\"stage-title\">Mixer 2 (Port 3 out to Port 4 in)</h4>") !=
          std::string::npos);
    // The port labels come from the stage fields, escaped with the stage name.
    CHECK(html.find("Mixer 2 (Port 3 out to Port 4 in)") != std::string::npos);
    // One metric table per stage.
    CHECK(html.find("<table class=\"stage-metrics\">") != std::string::npos);
    {
        std::size_t count = 0;
        for (std::size_t pos = html.find("<table class=\"stage-metrics\">");
             pos != std::string::npos; pos = html.find("<table class=\"stage-metrics\">", pos + 1))
            ++count;
        CHECK(count == 2);
    }
}

TEST_CASE("design report stage table rows carry metric names", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    // Transposed: the column is "Metric | In-band range"; each metric is a row
    // and the label carries the unit the old column header had.
    CHECK(html.find("<th>Metric</th><th>In-band range</th>") != std::string::npos);
    CHECK(html.find("<td>Gain (dB)</td>") != std::string::npos);
    CHECK(html.find("<td>Cumulative NF (dB)</td>") != std::string::npos);
    CHECK(html.find("<td>P1dB headroom (dB)</td>") != std::string::npos);
    CHECK(html.find("<td>OIP3 out (dBm)</td>") != std::string::npos);
}

TEST_CASE("design report flow cells render structured lists", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const FlowResult flow = flowFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture, &flow));
    // Conditions read one per line as a list item.
    CHECK(html.find("<td><ul class=\"flow-list\"><li>3:gain_dB = 12.00</li></ul></td>") !=
          std::string::npos);
    // Metrics and checks list too.
    CHECK(html.find("<ul class=\"flow-list\">") != std::string::npos);
    CHECK(html.find("<li>power_dBm 3:0 = -4.50 dBm</li>") != std::string::npos);
    CHECK(html.find("<li>3:0:power_dBm min -10.00 max -1.00 passed</li>") != std::string::npos);
}

TEST_CASE("design report flow check failed state reads in its list item", "[design_report]") {
    const Fixture fixture = budgetFixture();
    FlowResult flow = flowFixture();
    flow.rows[0].checks[0].passed = false;
    const std::string html = design_report::renderHtml(inputsFor(fixture, &flow));
    CHECK(html.find("<li>3:0:power_dBm min -10.00 max -1.00 failed</li>") != std::string::npos);
}

TEST_CASE("design report typography uses tabular numerals everywhere", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("font-variant-numeric: tabular-nums;") != std::string::npos);
    CHECK(html.find("svg text { font-variant-numeric: tabular-nums; }") != std::string::npos);
    // The UI-font stack first with generic fallbacks, honouring the app font
    // setting; body and the SVG text ride --font-body.
    CHECK(html.find("font: 15px/1.55 var(--font-body)") != std::string::npos);
}

TEST_CASE("design report stylesheet exposes UI-font CSS variables", "[design_report]") {
    const Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("--font-body: -apple-system") != std::string::npos);
    CHECK(html.find("--font-mono: Consolas") != std::string::npos);
    // The page-family stack is declared once in :root, not per rule.
    std::size_t body_count = 0, mono_count = 0;
    for (std::size_t pos = html.find("--font-body: "); pos != std::string::npos;
         pos = html.find("--font-body: ", pos + 1))
        ++body_count;
    for (std::size_t pos = html.find("--font-mono: "); pos != std::string::npos;
         pos = html.find("--font-mono: ", pos + 1))
        ++mono_count;
    CHECK(body_count == 1);
    CHECK(mono_count == 1);
}

TEST_CASE("design report leads the font stack with the applied family", "[design_report]") {
    const Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.font_family = "JetBrains Mono";
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("--font-body: \"JetBrains Mono\", -apple-system") != std::string::npos);
    // An empty family keeps the default stack alone.
    const std::string plain = design_report::renderHtml(inputsFor(fixture));
    CHECK(plain.find("--font-body: -apple-system") != std::string::npos);
}

TEST_CASE("design report CSS-escapes hostile font families", "[design_report]") {
    const Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.font_family = "Evil\" \\ Name\x01\x7f";
    const std::string html = design_report::renderHtml(inputs);
    // Backslash and quote escaped; control characters dropped.
    CHECK(html.find("--font-body: \"Evil\\\" \\\\ Name\", -apple-system") != std::string::npos);
    CHECK(html.find('\x01') == std::string::npos);
    CHECK(html.find('\x7f') == std::string::npos);
}

TEST_CASE("design report CSS-escapes a style-block breakout in project names", "[design_report]") {
    const Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.project_name = "</style>x<img>";
    const std::string html = design_report::renderHtml(inputs);
    // The raw name never reaches the stylesheet: '<' is hex-escaped, so the
    // style block survives and the CSS cannot spill into the body. CSS
    // decodes the escape, so the footer still shows the name.
    CHECK(html.find("</style>") == html.rfind("</style>"));
    CHECK(html.find(":root { --project: \"\\3c /style>x\\3c img>\"; }") != std::string::npos);
}

TEST_CASE("design report notes a missing schematic snapshot inside the section",
          "[design_report]") {
    Fixture fixture = budgetFixture();
    const std::string html = design_report::renderHtml(inputsFor(fixture));
    CHECK(html.find("<section id=\"schematics\">") != std::string::npos);
    CHECK(html.find("No schematic snapshot is available.") != std::string::npos);
}

TEST_CASE("design report schematic section renders a snapshot without budget modes as overview",
          "[design_report]") {
    Fixture fixture;
    design_report::Inputs inputs = inputsFor(fixture);
    inputs.schematic = std::make_shared<schematic_export::GraphSnapshot>();
    const std::string html = design_report::renderHtml(inputs);
    // No budgeted modes: the plain overview figure, an empty but valid svg.
    CHECK(html.find("<figure class=\"schematic\"><figcaption>Overview</figcaption>") !=
          std::string::npos);
    CHECK(html.find("</svg>") != std::string::npos);
}

TEST_CASE("design report skips a mode figure when no output is reached", "[design_report]") {
    Fixture fixture = budgetFixture();
    design_report::Inputs inputs = inputsFor(fixture);
    // The default mode cascade in the fixture carries stages; strip them so
    // the mode has no reached output. `evaluation` points at the fixture's
    // member, so mutate through a non-const alias to the same object.
    Fixture &mutable_fixture = fixture;
    mutable_fixture.evaluation.modes[0].cascades[0].stages.clear();
    auto snapshot = std::make_shared<schematic_export::GraphSnapshot>();
    snapshot->style.kind_for_label = [](const std::string &) { return NodeKind::Unknown; };
    inputs.schematic = snapshot;
    const std::string html = design_report::renderHtml(inputs);
    // The overview still renders; no per-mode figure appears.
    CHECK(html.find("<figure class=\"schematic\"><figcaption>Overview</figcaption>") !=
          std::string::npos);
    CHECK(html.find("<figcaption>HF receive</figcaption>") == std::string::npos);
}

TEST_CASE("design report measured section includes measured SNR and OOB points",
          "[design_report]") {
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsMode mode;
    mode.name = "RX";
    mode.id = 1;
    ReceiverRequirementsConfig config = configuredMode();
    config.measurement_conditions.iip3 = ReceiverIIP3TestSettings{1.0e6, -60.0, -40.0, 2.0};
    config.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStart, -1.0e6, 15.0}};
    mode.config = config;
    requirements.modes.push_back(mode);

    ReceiverRequirementsState state{config, {}};
    const std::vector<double> frequencies{99.0e6, 100.0e6, 200.0e6, 300.0e6};
    const std::vector<double> gain{-10.0, 10.0, 12.0, 10.0};
    const std::vector<double> nf(4, 2.0);
    const std::vector<double> power(4, -4.0);
    const std::vector<double> iip3(4, 20.0);
    const std::vector<double> snr(4, 15.0);
    const auto result = evaluateReceiverRequirements(state, 99.0e6, 300.0e6, frequencies, gain, nf,
                                                     power, iip3, true, snr);
    REQUIRE(result.snr_measured);
    REQUIRE(result.snr.status == ReceiverRequirementStatus::Pass);
    REQUIRE(result.oob_suppression.status == ReceiverRequirementStatus::Pass);
    REQUIRE(result.overall == ReceiverRequirementStatus::Pass);

    ReceiverMeasurementSnapshot measured;
    measured.result = result;
    measured.context.point_a = "Generator OUT1";
    measured.context.point_b = "Amplifier OUT1";
    measured.context.sweep_start_Hz = 99.0e6;
    measured.context.sweep_stop_Hz = 300.0e6;
    measured.context.sweep_points = 4;

    design_report::Inputs inputs;
    inputs.requirements = &requirements;
    inputs.measured = &measured;
    const std::string html = design_report::renderHtml(inputs);
    const auto section = html.find("id=\"measured-requirements\"");
    REQUIRE(section != std::string::npos);
    const std::string measured_html =
        html.substr(section, html.find("</section>", section) - section);
    CHECK(measured_html.find("SNR bandwidth") != std::string::npos);
    CHECK(measured_html.find("Measured out-of-band at 99 MHz") != std::string::npos);
    CHECK(measured_html.find("Measured Overall covers: Gain, NF, Output power, IIP3, SNR, OOB "
                             "suppression.") != std::string::npos);
    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find(",SNR,Pass,") != std::string::npos);
    CHECK(csv.find(",Out-of-band suppression,Pass,") != std::string::npos);
}

TEST_CASE("design report includes the input P1dB limit and sweep", "[design_report][p1db]") {
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsMode mode;
    mode.name = "P1dB";
    mode.id = 1;
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 99.0e6;
    config.band_stop_Hz = 300.0e6;
    config.input_p1db_min_dBm = 5.0;
    config.measurement_conditions.p1db = ReceiverP1dBTestSettings{-30.0, 10.0, 1.0};
    mode.config = config;
    requirements.modes.push_back(mode);
    requirements.next_mode_id = 2;

    ReceiverRequirementsState state{config, {}};
    const std::vector<double> frequencies{99.0e6, 100.0e6, 200.0e6, 300.0e6};
    const std::vector<double> p1db{6.0, 7.0, 5.5, 8.0};
    const auto result = evaluateReceiverRequirements(state, 99.0e6, 300.0e6, frequencies, {}, {},
                                                     {}, {}, true, {}, p1db);
    REQUIRE(result.p1db.status == ReceiverRequirementStatus::Pass);

    ReceiverMeasurementSnapshot measured;
    measured.result = result;
    measured.context.point_a = "Generator OUT1";
    measured.context.point_b = "Amplifier OUT1";
    measured.context.sweep_start_Hz = 99.0e6;
    measured.context.sweep_stop_Hz = 300.0e6;
    measured.context.sweep_points = 4;

    RfBudgetCascade cascade;
    cascade.output = "OUT";
    cascade.verdict = result;
    RfBudgetModeResult budget_mode;
    budget_mode.mode_id = 1;
    budget_mode.mode_name = "P1dB";
    budget_mode.status = RfBudgetModeStatus::Budgeted;
    budget_mode.cascades.push_back(cascade);
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(budget_mode);

    design_report::Inputs inputs;
    inputs.requirements = &requirements;
    inputs.evaluation = &evaluation;
    inputs.measured = &measured;
    const std::string html = design_report::renderHtml(inputs);
    const auto requirements_section = html.find("id=\"requirements\"");
    REQUIRE(requirements_section != std::string::npos);
    const std::string budget_html = html.substr(
        requirements_section, html.find("</section>", requirements_section) - requirements_section);
    CHECK(budget_html.find("Input P1dB") != std::string::npos);
    const auto section = html.find("id=\"measured-requirements\"");
    REQUIRE(section != std::string::npos);
    const std::string measured_html =
        html.substr(section, html.find("</section>", section) - section);
    CHECK(measured_html.find("Input P1dB") != std::string::npos);
    CHECK(measured_html.find("P1dB input sweep") != std::string::npos);
    CHECK(measured_html.find("Measured Overall covers: P1dB.") != std::string::npos);
    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find(",Input P1dB,Pass,") != std::string::npos);
    CHECK(csv.find("P1dB input sweep") != std::string::npos);
}

TEST_CASE("design report renders the frequency plan, spur chart and phase-noise results",
          "[design_report][frequency_plan]") {
    FrequencyPlanWidget::Inputs planner;
    planner.rf_start_Hz = 2400e6;
    planner.rf_stop_Hz = 2401e6;
    planner.lo_Hz = 2000e6;
    planner.side = frequency_plan::ConversionSide::LowSide;
    planner.if_center_Hz = 400e6;
    planner.if_bandwidth_Hz = 10e6;
    planner.max_order = 5;
    planner.phase_noise.mask.points = {{100.0, -100.0}, {1.0e7, -100.0}};
    planner.phase_noise.blockers = {{1.0e6, -20.0}};
    planner.phase_noise.integration_low_Hz = 100.0;
    planner.phase_noise.integration_high_Hz = 1.0e7;
    planner.phase_noise.spot_offset_Hz = 1.0e6;

    design_report::Inputs inputs;
    inputs.frequency_plan = &planner;
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("<section id=\"frequency-plan\">") != std::string::npos);
    CHECK(html.find("Wanted RF 2.4 GHz, image 1.6 GHz, IF 400 MHz") != std::string::npos);
    CHECK(html.find("No in-band spurious responses") != std::string::npos);
    CHECK(html.find("High-side") == std::string::npos);
    CHECK(html.find("Low-side") != std::string::npos);
    CHECK(html.find("Half-IF") != std::string::npos);
    CHECK(html.find("<figcaption>Spurious responses</figcaption>") != std::string::npos);
    CHECK(html.find("<circle cx=") != std::string::npos);
    CHECK(html.find("</svg>") != std::string::npos);

    CHECK(html.find("<section id=\"phase-noise\">") != std::string::npos);
    CHECK(html.find("Carrier (LO): 2 GHz") != std::string::npos);
    CHECK(html.find("Channel bandwidth (IF): 10 MHz") != std::string::npos);
    CHECK(html.find("Integrated jitter") != std::string::npos);
    CHECK(html.find("Phase-noise-limited SNR") != std::string::npos);
    CHECK(html.find("Reciprocal mixing</td><td>-50.00</td><td>dBm") != std::string::npos);
    CHECK(html.find("<figcaption>Phase-noise mask</figcaption>") != std::string::npos);
    CHECK(html.find("stroke:var(--plot-series-1)") != std::string::npos);

    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find("\n# Frequency plan\n") != std::string::npos);
    CHECK(csv.find("Valid,2.4 GHz,1.6 GHz,400 MHz,2 GHz,Low-side,5,No in-band spurious "
                   "responses") != std::string::npos);
    CHECK(csv.find("Kind,Order,LO x,RF x,RF frequency,IF frequency,IF offset,RF in band") !=
          std::string::npos);
    CHECK(csv.find("Wanted,2,1,1,2.401 GHz,400.5 MHz,500 kHz,yes") != std::string::npos);
    CHECK(csv.find("\n# Phase noise and reciprocal mixing\n") != std::string::npos);
    CHECK(csv.find("Reciprocal mixing,-50.00,dBm") != std::string::npos);
    CHECK(csv.find("L(f) offset (Hz),L(f) (dBc/Hz)\n100 Hz,-100.00\n") != std::string::npos);
    CHECK(csv.find("Blocker offset (Hz),Blocker level (dBm),L(f) (dBc/Hz),Noise (dBm)\n"
                   "1 MHz,-20.00,-100.00,-50.00\n") != std::string::npos);
}

TEST_CASE("design report renders two-conversion chains and invalid plans",
          "[design_report][frequency_plan]") {
    FrequencyPlanWidget::Inputs planner;
    planner.rf_start_Hz = 1500e6;
    planner.rf_stop_Hz = 1800e6;
    planner.lo_Hz = 2200e6;
    planner.side = frequency_plan::ConversionSide::HighSide;
    planner.if_center_Hz = 400e6;
    planner.if_bandwidth_Hz = 20e6;
    planner.two_conversions = true;
    planner.lo2_Hz = 300e6;
    planner.side2 = frequency_plan::ConversionSide::LowSide;
    planner.if2_center_Hz = 100e6;
    planner.if2_bandwidth_Hz = 20e6;
    design_report::Inputs inputs;
    inputs.frequency_plan = &planner;

    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("Two-conversion chain") != std::string::npos);
    CHECK(html.find("Second LO") != std::string::npos);
    CHECK(html.find("Second side") != std::string::npos);

    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find("\n# Frequency plan chain\nKind,Total order,RF frequency,Final IF,Stages") !=
          std::string::npos);

    planner.rf_start_Hz = 2500e6;
    planner.rf_stop_Hz = 2400e6;
    const std::string invalid_html = design_report::renderHtml(inputs);
    CHECK(invalid_html.find("RF band must be an ordered, positive range") != std::string::npos);
    const std::string invalid_csv = design_report::renderCsv(inputs);
    const std::string invalid_row =
        "\nInvalid,,,,,,,\"RF band must be an ordered, positive range\"\n";
    INFO(invalid_csv);
    CHECK(invalid_csv.find(invalid_row) != std::string::npos);
    // The row must have exactly the eight columns of the header: seven unquoted delimiters
    // split Status and six empty columns from the quoted Summary error.
    const auto row_start = invalid_csv.find("\nInvalid");
    REQUIRE(row_start != std::string::npos);
    const auto row_end = invalid_csv.find('\n', row_start + 1);
    REQUIRE(row_end != std::string::npos);
    std::size_t delimiters = 0;
    bool quoted = false;
    for (auto index = row_start + 1; index < row_end; ++index) {
        if (invalid_csv[index] == '"')
            quoted = !quoted;
        else if (invalid_csv[index] == ',' && !quoted)
            ++delimiters;
    }
    CHECK(delimiters == 7);
}

TEST_CASE("design report carries the mixer spur report", "[design_report][mixer]") {
    Fixture fixture = budgetFixture();
    RfBudgetStageResult &stage = fixture.evaluation.modes[0].cascades[0].stages[0];
    stage.is_mixer = true;
    stage.spur_summary = "1 spurious response in band; first: order 3 at 1500.000 MHz (Spur)";
    const auto inputs = inputsFor(fixture);
    const std::string html = design_report::renderHtml(inputs);
    CHECK(html.find("<p class=\"note\">Mixer spurs: 1 spurious response in band; first: order 3 "
                    "at 1500.000 MHz (Spur)</p>") != std::string::npos);
    const std::string csv = design_report::renderCsv(inputs);
    CHECK(csv.find("Fold noise (dB),Spur report") != std::string::npos);
    CHECK(csv.find("1 spurious response in band; first: order 3 at 1500.000 MHz (Spur)") !=
          std::string::npos);
}

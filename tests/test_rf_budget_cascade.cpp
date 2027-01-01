// RF budget routes, cascade math, and per-mode verdicts (Plan 2, Task 7). Synthetic stage
// responses pin the math; real idealized and library stages pin the routes and verdicts.
#include "adc_engine.h"
#include "amplifier_engine.h"
#include "common.h"
#include "component_library.h"
#include "frequency_plan.h"
#include "ideal_filter_engine.h"
#include "mixer_engine.h"
#include "nonlinear_model.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_plot_metrics.h"
#include "rf_budget_stage.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_engine.h"
#include "sweep_response.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using Catch::Approx;

namespace {

constexpr double kMargin = 1e-9;
const double kInf = std::numeric_limits<double>::infinity();
const double kNaN = std::numeric_limits<double>::quiet_NaN();

std::vector<double> grid(double start_Hz, double stop_Hz, int points) {
    return linearSweepFrequencies(start_Hz, stop_Hz, points);
}

RfBudgetSeries series(std::vector<double> values, std::uint16_t reason = 0) {
    RfBudgetSeries result;
    result.values = std::move(values);
    result.reasons.assign(result.values.size(), reason);
    return result;
}

RfBudgetSeries flat(std::size_t count, double value, std::uint16_t reason = 0) {
    return series(std::vector<double>(count, value), reason);
}

RfBudgetStageResponse responseOf(std::string name, RfBudgetSeries gain, RfBudgetSeries nf,
                                 RfBudgetSeries oip3, int active_throw = -1,
                                 RfBudgetSeries oip2 = {}) {
    RfBudgetStageResponse response;
    response.stage = std::move(name);
    response.gain_dB.push_back(std::move(gain));
    response.nf_dB.push_back(std::move(nf));
    response.oip3_dBm = std::move(oip3);
    response.oip2_dBm = std::move(oip2);
    response.active_throw = active_throw;
    return response;
}

std::vector<std::string> stageNames(const RfBudgetCascade &cascade) {
    std::vector<std::string> names;
    for (const auto &stage : cascade.stages)
        names.push_back(stage.stage);
    return names;
}

std::optional<RfBudgetFeed> fromInput() { return RfBudgetFeed{std::nullopt, 0}; }

std::optional<RfBudgetFeed> fromStage(const std::string &stage, int port = 0) {
    return RfBudgetFeed{stage, port};
}

RfBudgetStage idealStage(const std::string &name, const std::string &type,
                         nlohmann::ordered_json params,
                         std::vector<std::optional<RfBudgetFeed>> inputs) {
    RfBudgetStage stage;
    stage.name = name;
    stage.type = type;
    stage.source = RfBudgetStageSource::Idealized;
    stage.params = params.is_null() ? nlohmann::ordered_json::object() : std::move(params);
    stage.inputs = std::move(inputs);
    return stage;
}

// Amplifier 20 dB / NF 3 dB / OIP3 30 dBm into a 6 dB attenuator, one output.
RfBudget chainBudget() {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}},
        {fromInput()}));
    budget.stages.push_back(
        idealStage("ATT", "attenuator", {{"atten_dB", 6.0}}, {fromStage("LNA")}));
    budget.outputs.push_back({"RX", "ATT", 0});
    return budget;
}

ReceiverRequirementsConfig bandConfig() {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.measurement_conditions.input_level_dBm = -30.0;
    return config;
}

ReceiverRequirementsMode requirementMode(std::uint32_t id, std::string name,
                                         ReceiverRequirementsConfig config) {
    ReceiverRequirementsMode mode;
    mode.id = id;
    mode.name = std::move(name);
    mode.config = std::move(config);
    return mode;
}

ReceiverRequirementsSet requirementSet() {
    ReceiverRequirementsSet set;
    set.modes.push_back(requirementMode(1, "Band 1", bandConfig()));
    set.next_mode_id = 2;
    return set;
}

RfBudgetModeRecord emptyRecord(std::uint32_t mode_id) {
    RfBudgetModeRecord record;
    record.mode_id = mode_id;
    return record;
}

// A per-process library folder, removed when the test ends.
class LibraryDir_test_rf_budget_cascade {
  public:
    LibraryDir_test_rf_budget_cascade()
        : m_root(std::filesystem::temp_directory_path() /
                 ("rfsim_budget_cascade_" + test_temp_paths::processTag() + "_" +
                  std::to_string(++s_count))) {
        std::filesystem::create_directories(m_root);
    }
    ~LibraryDir_test_rf_budget_cascade() {
        std::error_code ec;
        std::filesystem::remove_all(m_root, ec);
    }
    LibraryDir_test_rf_budget_cascade(const LibraryDir_test_rf_budget_cascade &) = delete;
    LibraryDir_test_rf_budget_cascade &
    operator=(const LibraryDir_test_rf_budget_cascade &) = delete;

    void writeFile(const std::string &name, const std::string &text) const {
        std::ofstream out(m_root / name, std::ios::binary);
        out << text;
    }

    void writeDefinition(const std::string &name, const nlohmann::json &definition) const {
        writeFile(name, definition.dump(2));
    }

    const std::filesystem::path &root() const { return m_root; }

  private:
    static inline int s_count = 0;
    std::filesystem::path m_root;
};

nlohmann::json amplifierDefinition(const std::string &part_number, const nlohmann::json &parameters,
                                   const nlohmann::json &data_files = nlohmann::json::array()) {
    return {{"schema_version", 2},
            {"type", "amplifier"},
            {"part_number", part_number},
            {"manufacturer", "Test"},
            {"description", "budget cascade fixture"},
            {"parameters", parameters},
            {"test_conditions", nlohmann::json::object()},
            {"data_files", data_files},
            {"notes", ""}};
}

RfBudgetStage libraryStage(const std::string &name, const std::string &type,
                           const std::string &part_number) {
    RfBudgetStage stage;
    stage.name = name;
    stage.type = type;
    stage.source = RfBudgetStageSource::Library;
    stage.part_number = part_number;
    stage.inputs = {fromInput()};
    return stage;
}

const RfBudgetModeResult &modeById(const RfBudgetEvaluation &evaluation, std::uint32_t id) {
    for (const auto &mode : evaluation.modes) {
        if (mode.mode_id == id)
            return mode;
    }
    static RfBudgetModeResult missing;
    return missing;
}

const RfBudgetStageResult *findStage(const RfBudgetCascade &cascade, std::string_view name) {
    for (const RfBudgetStageResult &stage : cascade.stages) {
        if (stage.stage == name)
            return &stage;
    }
    return nullptr;
}

// Standard Friis noise factor over the given stage gains and NFs in dB.
double friisNoiseFigure_dB(const std::vector<double> &gains_dB, const std::vector<double> &nfs_dB) {
    double f_total = 0.0;
    double gain_before = 1.0;
    for (std::size_t i = 0; i < gains_dB.size(); ++i) {
        const double f_stage = std::pow(10.0, nfs_dB[i] / 10.0);
        f_total += (f_stage - (i == 0 ? 0.0 : 1.0)) / gain_before;
        gain_before *= std::pow(10.0, gains_dB[i] / 10.0);
    }
    return 10.0 * std::log10(f_total);
}

ReceiverRequirementsConfig bandConfigAt(double start_Hz, double stop_Hz) {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = start_Hz;
    config.band_stop_Hz = stop_Hz;
    config.measurement_conditions.input_level_dBm = -30.0;
    return config;
}

} // namespace

TEST_CASE("stage plot metrics use the selected cascade point", "[rf_budget][plot]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->snr = ReceiverSNRLimit{10.0, 1.0e6};
    ComponentLibrary library;
    const auto evaluation = evaluateRfBudget(budget, requirements, library);
    const auto &cascade = evaluation.modes[0].cascades[0];
    const auto *config = &*requirements.modes[0].config;
    REQUIRE(stageNames(cascade) == std::vector<std::string>{"LNA", "ATT"});
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[0], cascade.stages[0], 2, config) == Approx(20));
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[0], cascade.stages[1], 2, config) == Approx(-6));
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[1], cascade.stages[1], 2, config) == Approx(14));
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[7], cascade.stages[1], 2, config) == Approx(-16));
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[8], cascade.stages[1], 2, config) ==
          Approx(-30 - cascade.stages[1].mds_dBm.values[2]));
    CHECK(std::isnan(rfBudgetPlotValue(kRfBudgetPlotMetrics[8], cascade.stages[1], 2, nullptr)));
    const auto &headroom = kRfBudgetPlotMetrics[10];
    CHECK(std::string(headroom.label).find("individual stage") != std::string::npos);
    CHECK(rfBudgetPlotValue(headroom, cascade.stages[0], 2, config) ==
          Approx(cascade.stages[0].p1db_headroom_dB.values[2]));
    CHECK(std::isnan(rfBudgetPlotValue(headroom, cascade.stages[1], 2, config)));
    CHECK(std::isnan(rfBudgetPlotValue(kRfBudgetPlotMetrics[0], cascade.stages[1], 99, config)));
}

TEST_CASE("Friis, IIP3, level, and headroom for an amplifier then an attenuator",
          "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ATT' is linear.");
    const std::size_t points = 5;
    const RfBudgetStageResponse amplifier =
        responseOf("LNA", flat(points, 20.0), flat(points, 3.0), flat(points, 30.0));
    const RfBudgetStageResponse attenuator =
        responseOf("ATT", flat(points, -6.0), flat(points, 6.0), flat(points, kInf, linear));

    const auto stages =
        cascadeRfBudgetPath({{&amplifier, 0, 0}, {&attenuator, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 2);
    CHECK(stages[0].stage == "LNA");
    CHECK(stages[0].input_port == 0);
    CHECK(stages[0].output_port == 0);

    const double f1 = std::pow(10.0, 3.0 / 10.0);
    const double f2 = std::pow(10.0, 6.0 / 10.0);
    const double expected_nf = 10.0 * std::log10(f1 + (f2 - 1.0) / 100.0);

    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].gain_dB.values[i] == Approx(20.0).margin(kMargin));
        CHECK(stages[0].nf_dB.values[i] == Approx(3.0).margin(kMargin));
        CHECK(stages[0].oip3_dBm.values[i] == Approx(30.0).margin(kMargin));
        CHECK(stages[0].cumulative_gain_dB.values[i] == Approx(20.0).margin(kMargin));
        CHECK(stages[0].cumulative_nf_dB.values[i] == Approx(3.0).margin(kMargin));
        CHECK(stages[0].cumulative_iip3_dBm.values[i] == Approx(10.0).margin(kMargin));
        CHECK(stages[0].level_dBm.values[i] == Approx(-10.0).margin(kMargin));

        CHECK(stages[1].cumulative_gain_dB.values[i] == Approx(14.0).margin(kMargin));
        CHECK(stages[1].cumulative_nf_dB.values[i] == Approx(expected_nf).margin(kMargin));
        CHECK(stages[1].cumulative_iip3_dBm.values[i] == Approx(10.0).margin(kMargin));
        CHECK(stages[1].level_dBm.values[i] == Approx(-16.0).margin(kMargin));

        const double expected_headroom =
            NonlinearModel::outputLevelForCompression_dBm(30.0, 1.0) + 10.0;
        CHECK(stages[0].p1db_headroom_dB.values[i] == Approx(expected_headroom).margin(kMargin));
        CHECK(std::isnan(stages[1].p1db_headroom_dB.values[i]));
        CHECK(stages[1].p1db_headroom_dB.reasons[i] == linear);
    }
}

TEST_CASE("two amplifiers combine IIP3 reciprocally", "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::size_t points = 3;
    const RfBudgetStageResponse first =
        responseOf("A1", flat(points, 20.0), flat(points, 2.0), flat(points, 30.0));
    const RfBudgetStageResponse second =
        responseOf("A2", flat(points, 10.0), flat(points, 2.0), flat(points, 20.0));

    const auto stages =
        cascadeRfBudgetPath({{&first, 0, 0}, {&second, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 2);

    const double first_contribution = 100.0 / 1000.0;
    const double second_contribution = 1000.0 / 100.0;
    const double expected = 10.0 * std::log10(1.0 / (first_contribution + second_contribution));
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].cumulative_iip3_dBm.values[i] == Approx(10.0).margin(kMargin));
        CHECK(stages[1].cumulative_iip3_dBm.values[i] == Approx(expected).margin(kMargin));
    }
}

TEST_CASE("NF shares sum to 100 percent", "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ATT' is linear.");
    const std::size_t points = 4;
    const RfBudgetStageResponse amplifier =
        responseOf("LNA", flat(points, 20.0), flat(points, 3.0), flat(points, 30.0));
    const RfBudgetStageResponse attenuator =
        responseOf("ATT", flat(points, -6.0), flat(points, 6.0), flat(points, kInf, linear));

    const auto stages =
        cascadeRfBudgetPath({{&amplifier, 0, 0}, {&attenuator, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 2);
    const double f1 = std::pow(10.0, 3.0 / 10.0);
    const double f2 = std::pow(10.0, 6.0 / 10.0);
    const double total = f1 + (f2 - 1.0) / 100.0;
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].nf_share_percent.values[i] ==
              Approx(100.0 * (f1 - 1.0) / (total - 1.0)).margin(kMargin));
        CHECK(stages[1].nf_share_percent.values[i] ==
              Approx(100.0 * ((f2 - 1.0) / 100.0) / (total - 1.0)).margin(kMargin));
        CHECK(stages[0].nf_share_percent.values[i] + stages[1].nf_share_percent.values[i] ==
              Approx(100.0).margin(kMargin));
    }
}

TEST_CASE("a missing gain point empties later cumulative values with its reason",
          "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t missing = reasons.add("Stage 'M' gain is missing.");
    const std::size_t points = 2;
    const RfBudgetStageResponse first =
        responseOf("A1", flat(points, 10.0), flat(points, 2.0), flat(points, 30.0));
    const RfBudgetStageResponse middle =
        responseOf("M", series(std::vector<double>(points, kNaN), missing), flat(points, 2.0),
                   flat(points, 30.0));
    const RfBudgetStageResponse last =
        responseOf("A2", flat(points, 10.0), flat(points, 2.0), flat(points, 30.0));

    const auto stages = cascadeRfBudgetPath({{&first, 0, 0}, {&middle, 0, 0}, {&last, 0, 0}}, -30.0,
                                            "Band 1", reasons);
    REQUIRE(stages.size() == 3);

    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].cumulative_gain_dB.values[i] == Approx(10.0).margin(kMargin));
        CHECK(std::isfinite(stages[0].cumulative_nf_dB.values[i]));

        CHECK(std::isnan(stages[1].cumulative_gain_dB.values[i]));
        CHECK(stages[1].cumulative_gain_dB.reasons[i] == missing);
        CHECK(std::isnan(stages[1].cumulative_iip3_dBm.values[i]));
        CHECK(stages[1].cumulative_iip3_dBm.reasons[i] == missing);
        CHECK(std::isnan(stages[1].level_dBm.values[i]));
        CHECK(stages[1].level_dBm.reasons[i] == missing);
        CHECK(std::isnan(stages[1].p1db_headroom_dB.values[i]));
        CHECK(stages[1].p1db_headroom_dB.reasons[i] == missing);

        CHECK(std::isnan(stages[2].cumulative_gain_dB.values[i]));
        CHECK(stages[2].cumulative_gain_dB.reasons[i] == missing);
        CHECK(std::isnan(stages[2].cumulative_nf_dB.values[i]));
        CHECK(stages[2].cumulative_nf_dB.reasons[i] == missing);
        CHECK(std::isnan(stages[2].cumulative_iip3_dBm.values[i]));
        CHECK(stages[2].cumulative_iip3_dBm.reasons[i] == missing);
        CHECK(std::isnan(stages[2].level_dBm.values[i]));
        CHECK(stages[2].level_dBm.reasons[i] == missing);
        CHECK(std::isnan(stages[2].nf_share_percent.values[i]));
        CHECK(stages[2].nf_share_percent.reasons[i] == missing);
        CHECK(std::isnan(stages[2].p1db_headroom_dB.values[i]));
        CHECK(stages[2].p1db_headroom_dB.reasons[i] == missing);
    }
}

TEST_CASE("the -100 dB floor blanks a readout, not the running path", "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::size_t points = 2;
    // A 110 dB pad takes the chain below the floor; a 20 dB amplifier after it brings it back.
    const RfBudgetStageResponse pad =
        responseOf("PAD", flat(points, -110.0), flat(points, 110.0), flat(points, kInf));
    // An antenna while the chain is still below the floor: its EIRP follows its level down.
    RfBudgetStageResponse antenna_low =
        responseOf("ANT LOW", flat(points, 5.0), flat(points, 0.0), flat(points, kInf));
    antenna_low.is_antenna = true;
    const RfBudgetStageResponse amp =
        responseOf("AMP", flat(points, 20.0), flat(points, 2.0), flat(points, 30.0));
    // An antenna after the amplifier: its EIRP is its level, finite again above the floor.
    RfBudgetStageResponse antenna =
        responseOf("ANT", flat(points, 25.0), flat(points, 0.0), flat(points, kInf));
    antenna.is_antenna = true;

    auto stages =
        cascadeRfBudgetPath({{&pad, 0, 0}, {&antenna_low, 0, 0}, {&amp, 0, 0}, {&antenna, 0, 0}},
                            -30.0, "Band 1", reasons);
    floorRfBudgetReadouts(stages, reasons);
    REQUIRE(stages.size() == 4);

    for (std::size_t i = 0; i < points; ++i) {
        CHECK(std::isnan(stages[0].cumulative_gain_dB.values[i]));
        CHECK(reasons.at(stages[0].cumulative_gain_dB.reasons[i]).find("below -100 dB") !=
              std::string::npos);
        CHECK(std::isnan(stages[0].cumulative_nf_dB.values[i]));
        CHECK(std::isnan(stages[0].level_dBm.values[i]));
        CHECK(std::isnan(stages[0].p1db_headroom_dB.values[i]));
        CHECK(stages[0].level_dBm.reasons[i] == stages[0].cumulative_gain_dB.reasons[i]);
        // A non-antenna stage has no EIRP value to blank: NaN with reason 0.
        CHECK(std::isnan(stages[0].eirp_dBm.values[i]));
        CHECK(stages[0].eirp_dBm.reasons[i] == 0);

        // The antenna below the floor: its EIRP is blanked with its level's reason.
        CHECK(stages[1].is_antenna);
        CHECK(std::isnan(stages[1].level_dBm.values[i]));
        CHECK(std::isnan(stages[1].eirp_dBm.values[i]));
        CHECK(stages[1].eirp_dBm.reasons[i] == stages[1].level_dBm.reasons[i]);
        CHECK(reasons.at(stages[1].eirp_dBm.reasons[i]).find("below -100 dB") != std::string::npos);

        CHECK(stages[2].cumulative_gain_dB.values[i] == Approx(-85.0).margin(kMargin));
        CHECK(stages[2].cumulative_gain_dB.reasons[i] == 0);
        CHECK(stages[2].level_dBm.values[i] == Approx(-115.0).margin(kMargin));

        // The antenna above the floor: its EIRP is its level, finite and unblanked.
        CHECK(stages[3].is_antenna);
        CHECK(stages[3].level_dBm.values[i] == Approx(-90.0).margin(kMargin));
        CHECK(stages[3].eirp_dBm.values[i] == Approx(-90.0).margin(kMargin));
        CHECK(stages[3].eirp_dBm.reasons[i] == stages[3].level_dBm.reasons[i]);
    }
}

TEST_CASE("no transmission stays infinite, never NaN", "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t stop = reasons.add("Stage 'BPF' passes no signal at this frequency.");
    const std::uint16_t linear = reasons.add("Stage 'BPF' is linear.");
    const std::size_t points = 2;
    const RfBudgetStageResponse first =
        responseOf("A1", flat(points, 10.0), flat(points, 2.0), flat(points, 30.0));
    const RfBudgetStageResponse filter = responseOf(
        "BPF", flat(points, -kInf, stop), flat(points, kInf, stop), flat(points, kInf, linear));
    const RfBudgetStageResponse last =
        responseOf("A2", flat(points, 10.0), flat(points, 2.0), flat(points, 30.0));

    const auto stages = cascadeRfBudgetPath({{&first, 0, 0}, {&filter, 0, 0}, {&last, 0, 0}}, -30.0,
                                            "Band 1", reasons);
    REQUIRE(stages.size() == 3);

    for (std::size_t i = 0; i < points; ++i) {
        for (std::size_t index : {std::size_t{1}, std::size_t{2}}) {
            CHECK(stages[index].cumulative_gain_dB.values[i] == -kInf);
            CHECK(stages[index].cumulative_gain_dB.reasons[i] == stop);
            CHECK(stages[index].cumulative_nf_dB.values[i] == kInf);
            CHECK(stages[index].cumulative_nf_dB.reasons[i] == stop);
            CHECK(stages[index].level_dBm.values[i] == -kInf);
            CHECK(stages[index].level_dBm.reasons[i] == stop);
            CHECK(stages[index].p1db_headroom_dB.values[i] == kInf);
            CHECK(stages[index].p1db_headroom_dB.reasons[i] == stop);
            CHECK_FALSE(std::isnan(stages[index].cumulative_gain_dB.values[i]));
            CHECK_FALSE(std::isnan(stages[index].cumulative_nf_dB.values[i]));
            CHECK_FALSE(std::isnan(stages[index].level_dBm.values[i]));
            CHECK_FALSE(std::isnan(stages[index].p1db_headroom_dB.values[i]));
        }
    }
}

TEST_CASE("a missing input level affects only level, output power, and headroom",
          "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ATT' is linear.");
    const std::size_t points = 3;
    const RfBudgetStageResponse amplifier =
        responseOf("LNA", flat(points, 20.0), flat(points, 3.0), flat(points, 30.0));
    const RfBudgetStageResponse attenuator =
        responseOf("ATT", flat(points, -6.0), flat(points, 6.0), flat(points, kInf, linear));

    const auto stages = cascadeRfBudgetPath({{&amplifier, 0, 0}, {&attenuator, 0, 0}}, std::nullopt,
                                            "Band 1", reasons);
    REQUIRE(stages.size() == 2);
    const std::string reason = "Mode 'Band 1' has no input level.";
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].cumulative_gain_dB.values[i] == Approx(20.0).margin(kMargin));
        CHECK(std::isfinite(stages[0].cumulative_nf_dB.values[i]));
        CHECK(std::isfinite(stages[0].cumulative_iip3_dBm.values[i]));
        CHECK(std::isfinite(stages[0].nf_share_percent.values[i]));
        CHECK(std::isnan(stages[0].level_dBm.values[i]));
        CHECK(reasons.at(stages[0].level_dBm.reasons[i]) == reason);
        CHECK(std::isnan(stages[0].p1db_headroom_dB.values[i]));
        CHECK(reasons.at(stages[0].p1db_headroom_dB.reasons[i]) == reason);
        CHECK(std::isnan(stages[1].level_dBm.values[i]));
        CHECK(reasons.at(stages[1].level_dBm.reasons[i]) == reason);
        CHECK(std::isnan(stages[1].p1db_headroom_dB.values[i]));
        CHECK(reasons.at(stages[1].p1db_headroom_dB.reasons[i]) == reason);
    }
}

TEST_CASE("path with no nonlinear stage has no IIP3 verdict", "[rf_budget][cascade]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ATT' is linear.");
    const std::size_t points = 2;
    const RfBudgetStageResponse attenuator =
        responseOf("ATT", flat(points, -6.0), flat(points, 6.0), flat(points, kInf, linear));

    const auto stages = cascadeRfBudgetPath({{&attenuator, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 1);
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].cumulative_iip3_dBm.values[i] == kInf);
        CHECK(reasons.at(stages[0].cumulative_iip3_dBm.reasons[i]) ==
              "No nonlinear stage up to 'ATT'.");
    }

    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("ATT", "attenuator", {{"atten_dB", 6.0}}, {fromInput()}));
    budget.outputs.push_back({"RX", "ATT", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->iip3_min_dBm = 0.0;
    requirements.modes[0].config->measurement_conditions.iip3 =
        ReceiverIIP3TestSettings{1.0e6, -30.0, -20.0, 5.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE_FALSE(cascade.stages.empty());
    CHECK(cascade.verdict.iip3.status == ReceiverRequirementStatus::Incomplete);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(std::isnan(cascade.stages.back().cumulative_iip3_dBm.values[i]));
        CHECK(evaluation.reasons.at(cascade.stages.back().cumulative_iip3_dBm.reasons[i]) ==
              "No nonlinear stage on the path; IIP3 cannot be measured.");
    }
}

TEST_CASE("switch overrides route each mode to its own output", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("SW", "rf_switch_spdt", {}, {fromInput()}));
    budget.stages.push_back(
        idealStage("A1", "amplifier", {{"gain_dB", 10.0}}, {fromStage("SW", 0)}));
    budget.stages.push_back(
        idealStage("A2", "amplifier", {{"gain_dB", 10.0}}, {fromStage("SW", 1)}));
    budget.outputs.push_back({"RX1", "A1", 0});
    budget.outputs.push_back({"RX2", "A2", 0});
    budget.modes.push_back(emptyRecord(1));
    budget.modes.push_back({2, {{"SW", {{"active_throw", 1.0}}}}});

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes.push_back(requirementMode(2, "Band 2", bandConfig()));
    requirements.next_mode_id = 3;
    for (auto &mode : requirements.modes)
        mode.config->gain = ReceiverGainLimits{5.0, 15.0};

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 2);

    const auto &default_mode = evaluation.modes[0];
    CHECK(default_mode.status == RfBudgetModeStatus::Budgeted);
    REQUIRE(default_mode.cascades.size() == 1);
    CHECK(default_mode.cascades[0].output == "RX1");
    CHECK(stageNames(default_mode.cascades[0]) == std::vector<std::string>{"SW", "A1"});
    REQUIRE(default_mode.unreached.size() == 1);
    CHECK(default_mode.unreached[0].output == "RX2");
    CHECK(default_mode.unreached[0].reason == "Switch 'SW' selects T1 in this mode.");
    CHECK(default_mode.cascades[0].verdict.gain.status == ReceiverRequirementStatus::Pass);

    const auto &thrown = evaluation.modes[1];
    REQUIRE(thrown.cascades.size() == 1);
    CHECK(thrown.cascades[0].output == "RX2");
    CHECK(stageNames(thrown.cascades[0]) == std::vector<std::string>{"SW", "A2"});
    REQUIRE(thrown.unreached.size() == 1);
    CHECK(thrown.unreached[0].output == "RX1");
    CHECK(thrown.unreached[0].reason == "Switch 'SW' selects T2 in this mode.");
}

TEST_CASE("An ambiguous library switch names its conflicting definitions on the output",
          "[rf_budget][cascade][library_precedence]") {
    RfBudget budget;
    auto &stage = budget.stages.emplace_back(idealStage("SW", "rf_switch_spdt", {}, {fromInput()}));
    stage.source = RfBudgetStageSource::Library;
    stage.part_number = "SW1";
    budget.outputs = {{"RX", "SW", 0}};
    budget.modes = {emptyRecord(1)};

    ComponentLibrary library;
    ComponentDefinition definition{};
    definition.type = stage.type;
    definition.part_number = stage.part_number;
    definition.source = DefinitionSource::Project;
    definition.parameters = {{"insertion_loss_dB", 0.5}};
    for (const auto *path : {"switch-a.json", "switch-b.json"}) {
        definition.source_path = path;
        library.upsert(definition);
    }

    const auto evaluation = evaluateRfBudget(budget, requirementSet(), library);
    const auto &result = evaluation.modes.at(0);
    CHECK(result.cascades.empty());
    REQUIRE(result.unreached.size() == 1);
    const auto &reason = result.unreached[0].reason;
    CHECK(reason.find("switch-a.json") != std::string::npos);
    CHECK(reason.find("switch-b.json") != std::string::npos);
    CHECK(reason.find("rename") != std::string::npos);
}

TEST_CASE("splitter feeds every output", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("SPLIT", "splitter", {}, {fromInput()}));
    budget.stages.push_back(
        idealStage("A1", "amplifier", {{"gain_dB", 10.0}}, {fromStage("SPLIT", 0)}));
    budget.stages.push_back(
        idealStage("A2", "amplifier", {{"gain_dB", 20.0}}, {fromStage("SPLIT", 1)}));
    budget.outputs.push_back({"RX1", "A1", 0});
    budget.outputs.push_back({"RX2", "A2", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    const auto &mode = evaluation.modes[0];
    REQUIRE(mode.cascades.size() == 2);
    CHECK(mode.unreached.empty());
    CHECK(mode.cascades[0].output == "RX1");
    CHECK(stageNames(mode.cascades[0]) == std::vector<std::string>{"SPLIT", "A1"});
    CHECK(mode.cascades[1].output == "RX2");
    CHECK(stageNames(mode.cascades[1]) == std::vector<std::string>{"SPLIT", "A2"});
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[0], mode.cascades[0].stages.back(), 0,
                            &*requirements.modes[0].config) == Approx(10.0));
    CHECK(rfBudgetPlotValue(kRfBudgetPlotMetrics[0], mode.cascades[1].stages.back(), 0,
                            &*requirements.modes[0].config) == Approx(20.0));
}

TEST_CASE("a superheterodyne chain matches Friis at the IF", "[rf_budget][cascade][mixer]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage(
        "BPF", "filter", {{"filter_type", 2}, {"fc_low_Hz", 0.5e9}, {"fc_high_Hz", 2.9e9}},
        {fromStage("LNA")}));
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 2.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 200.0},
                                        {"sideband", 1}},
                                       {fromStage("BPF")}));
    budget.stages.push_back(
        idealStage("IFA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX")}));
    budget.outputs.push_back({"IF", "IFA", 0});
    budget.modes.push_back(emptyRecord(1));

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    const auto &mode = modeById(evaluation, 1);
    REQUIRE(mode.cascades.size() == 1);
    const RfBudgetCascade &cascade = mode.cascades[0];
    REQUIRE(cascade.stages.size() == 4);
    CHECK(cascade.stages[0].plane == 0);
    CHECK(cascade.stages[1].plane == 0);
    CHECK(cascade.stages[2].plane == 0);
    CHECK(cascade.stages[3].plane == 1);

    const std::vector<double> gains{20.0, 0.0, -6.0, 20.0};
    const std::vector<double> nfs{3.0, 0.0, 10.0, 3.0};
    const double expected_nf = friisNoiseFigure_dB(gains, nfs);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(cascade.stages.back().cumulative_gain_dB.values[i] == Approx(34.0).margin(kMargin));
        CHECK(cascade.stages.back().cumulative_nf_dB.values[i] == Approx(expected_nf).margin(1e-9));
    }

    // The IF amplifier is evaluated on the converted plane, not the RF grid.
    const RfBudgetStageResult *ifa = findStage(cascade, "IFA");
    REQUIRE(ifa != nullptr);
    CHECK(ifa->input_frequency_Hz.values[0] == Approx(1.5e9).margin(1.0));
    CHECK(ifa->input_frequency_Hz.values.back() == Approx(0.5e9).margin(1.0));

    // Image frequency and its (negligible) noise contribution.
    const RfBudgetStageResult *mix = findStage(cascade, "MIX");
    REQUIRE(mix != nullptr);
    CHECK(mix->is_mixer);
    CHECK(mix->image_frequency_Hz.values[0] == Approx(4.0e9).margin(1.0));
    CHECK(mix->image_noise_dB.values[0] == -kInf);
    CHECK(mix->sideband == 1);
}

TEST_CASE("single conversion predicts matched circuit image noise", "[rf_budget][cascade][mixer]") {
    auto config = bandConfig();
    config.band_start_Hz = 140e6;
    config.band_stop_Hz = 160e6;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "RF", config));
    ComponentLibrary library;
    const Spectrum source = sweepStimulus(grid(0, 500e6, 501), -30.0);
    for (bool filtered : {false, true}) {
        for (double nf : {0.0, 6.0}) {
            CAPTURE(filtered, nf);
            NodeGraphEngine graph;
            IdealFilterEngine filter(0, graph);
            filter.deserialize({{"filter_type", 2}, {"fc_low_Hz", 139e6}, {"fc_high_Hz", 161e6}});
            filter.node().inputs[0] = &source;
            filter.update(0.0);
            MixerEngine mixer(1, graph);
            mixer.setLoFreq_Hz(100e6);
            mixer.setConversionGain_dB(-6.0);
            mixer.setNF_dB(nf);
            mixer.node().inputs[0] = filtered ? &filter.node().outputs[0] : &source;
            mixer.update(0.0);

            RfBudget budget;
            budget.point_count = 3;
            if (filtered)
                budget.stages.push_back(
                    idealStage("BPF", "filter",
                               {{"filter_type", 2}, {"fc_low_Hz", 139e6}, {"fc_high_Hz", 161e6}},
                               {fromInput()}));
            budget.stages.push_back(idealStage("MIX", "mixer",
                                               {{"lo_freq_Hz", 100e6},
                                                {"conv_gain_dB", -6.0},
                                                {"nf_dB", nf},
                                                {"image_rejection_dB", 0.0}},
                                               {filtered ? fromStage("BPF") : fromInput()}));
            budget.outputs.push_back({"IF", "MIX", 0});
            budget.modes.push_back(emptyRecord(1));
            for (int sideband : {0, 1}) {
                CAPTURE(sideband);
                budget.stages.back().params["sideband"] = sideband;
                const auto evaluation = evaluateRfBudget(budget, requirements, library);
                const auto &result = modeById(evaluation, 1).cascades.at(0).stages.back();
                CHECK(result.sideband == sideband);
                for (std::size_t i = 0; i < 3; ++i) {
                    const auto &out = mixer.node().outputs[0];
                    const double circuit_nf = 10.0 * std::log10(out.noise_total_W.at(40 + 10 * i) /
                                                                (k * T * std::pow(10.0, -0.6)));
                    const double expected = filtered ? nf : (nf == 0.0 ? 3.010299957 : 6.973227937);
                    CHECK(circuit_nf == Approx(expected).margin(1e-8));
                    CHECK(result.cumulative_nf_dB.values[i] == Approx(circuit_nf).margin(1e-8));
                    CHECK(result.cumulative_gain_dB.values[i] == Approx(-6.0));
                    CHECK(result.image_frequency_Hz.values[i] == Approx(60e6 - 10e6 * i));
                }
            }
        }
    }
}

TEST_CASE("single conversion predicts distinct images for negative RF",
          "[rf_budget][cascade][mixer]") {
    const Spectrum source = sweepStimulus(grid(-500e6, 500e6, 1001), -30.0);
    NodeGraphEngine graph;
    MixerEngine mixer(0, graph);
    mixer.setLoFreq_Hz(100e6);
    mixer.setConversionGain_dB(-6.0);
    mixer.setNF_dB(6.0);
    mixer.node().inputs[0] = &source;
    mixer.update(0.0);

    auto config = bandConfig();
    config.band_start_Hz = -160e6;
    config.band_stop_Hz = -140e6;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Signed RF", config));
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 100e6},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 6.0},
                                        {"image_rejection_dB", 0.0}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "MIX", 0});
    budget.modes.push_back(emptyRecord(1));
    ComponentLibrary library;
    const auto eval = evaluateRfBudget(budget, requirements, library);
    const auto &result = modeById(eval, 1).cascades.at(0).stages.back();
    for (std::size_t i = 0; i < 3; ++i) {
        const double circuit_nf =
            10.0 * std::log10(mixer.node().outputs[0].noise_total_W.at(240 + 10 * i) /
                              (k * T * std::pow(10.0, -0.6)));
        CHECK(circuit_nf == Approx(6.973227937).margin(1e-8));
        CHECK(result.image_frequency_Hz.values[i] == (360.0 - 10.0 * i) * 1e6);
        CHECK(result.cumulative_gain_dB.values[i] == Approx(-6.0));
        CHECK(result.cumulative_nf_dB.values[i] == Approx(circuit_nf).margin(1e-8));
    }

    // At zero LO the folded image and wanted magnitudes coincide on either side of DC.
    budget.modes[0].overrides["MIX"]["lo_freq_Hz"] = 0.0;
    const auto zero_lo = evaluateRfBudget(budget, requirements, library);
    const auto &degenerate = modeById(zero_lo, 1).cascades.at(0).stages.back();
    CHECK(std::isnan(degenerate.cumulative_nf_dB.values[1]));
    CHECK(degenerate.cumulative_nf_dB.reasons[1] != 0);
}

TEST_CASE("image noise includes passive thermal emission and requires coverage",
          "[rf_budget][cascade][mixer]") {
    LibraryDir_test_rf_budget_cascade dir;
    dir.writeFile("filter.s2p", "# MHz S DB R 50\n"
                                "40 -200 0 0 0 0 0 -200 0\n"
                                "50 -200 0 -10 0 -10 0 -200 0\n"
                                "60 -200 0 -20 0 -20 0 -200 0\n"
                                "140 -200 0 0 0 0 0 -200 0\n"
                                "160 -200 0 0 0 0 0 -200 0\n");
    auto definition = amplifierDefinition(
        "IMAGE-FILTER", {{"filter_type", "BPF"}, {"fc_low_Hz", 139e6}, {"fc_high_Hz", 161e6}},
        nlohmann::json::array({{{"type", "s_parameters"}, {"path", "filter.s2p"}}}));
    definition["type"] = "filter";
    dir.writeDefinition("filter.json", definition);
    ComponentLibrary library;
    library.scan(dir.root().string());

    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(libraryStage("BPF", "filter", "IMAGE-FILTER"));
    budget.stages.back().inputs = {fromStage("LNA")};
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 100e6},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 6.0},
                                        {"image_rejection_dB", 0.0}},
                                       {fromStage("BPF")}));
    budget.stages.push_back(
        idealStage("IF gain", "amplifier", {{"gain_dB", 2.0}, {"nf_dB", 0.0}}, {fromStage("MIX")}));
    budget.outputs = {{"IF", "MIX", 0}, {"Amplified IF", "IF gain", 0}};
    budget.modes.push_back(emptyRecord(1));
    auto config = bandConfig();
    config.band_start_Hz = 140e6;
    config.band_stop_Hz = 160e6;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "RF", config));

    const Spectrum source = sweepStimulus(grid(0, 500e6, 501), -30.0);
    NodeGraphEngine graph;
    AmplifierEngine amplifier(0, graph);
    amplifier.setGain_dB(20.0);
    amplifier.setNF_dB(3.0);
    amplifier.node().inputs[0] = &source;
    amplifier.update(0.0);
    IdealFilterEngine filter(1, graph);
    filter.setSParamFilepath((dir.root() / "filter.s2p").string());
    filter.setSParamMode(true);
    filter.node().inputs[0] = &amplifier.node().outputs[0];
    filter.update(0.0);
    MixerEngine mixer(2, graph);
    mixer.setLoFreq_Hz(100e6);
    mixer.setConversionGain_dB(-6.0);
    mixer.setNF_dB(6.0);
    mixer.node().inputs[0] = &filter.node().outputs[0];
    mixer.update(0.0);

    const auto eval = evaluateRfBudget(budget, requirements, library);
    const auto &cascades = modeById(eval, 1).cascades;
    REQUIRE(cascades.size() == 2);
    const double expected[] = {3.127961, 3.490053, 6.042623};
    for (std::size_t i = 0; i < 3; ++i) {
        const double circuit_nf =
            10.0 * std::log10(mixer.node().outputs[0].noise_total_W.at(40 + 10 * i) /
                              (k * T * std::pow(10.0, 1.4)));
        CHECK(circuit_nf == Approx(expected[i]).margin(1e-6));
        for (const auto &cascade : cascades)
            CHECK(cascade.stages.back().cumulative_nf_dB.values[i] ==
                  Approx(circuit_nf).margin(1e-8));
    }

    budget.modes[0].overrides["MIX"]["lo_freq_Hz"] = 99.5e6; // 39 MHz image at the last point
    const auto uncovered = evaluateRfBudget(budget, requirements, library);
    const auto &uncovered_cascades = modeById(uncovered, 1).cascades;
    REQUIRE(uncovered_cascades.size() == 2);
    for (const auto &cascade : uncovered_cascades) {
        const auto &out = cascade.stages.back();
        CHECK(std::isfinite(out.cumulative_gain_dB.values[2]));
        CHECK(std::isnan(out.cumulative_nf_dB.values[2]));
        CHECK(uncovered.reasons.at(out.cumulative_nf_dB.reasons[2]).find("BPF") !=
              std::string::npos);
    }
}

TEST_CASE("degenerate images make NF unavailable without hiding gain",
          "[rf_budget][cascade][mixer]") {
    ComponentLibrary library;
    for (double lo : {0.0, 1.0e9, 2.0e9}) {
        CAPTURE(lo);
        RfBudget budget;
        budget.point_count = 3;
        budget.stages.push_back(
            idealStage("LPF", "filter", {{"filter_type", 0}, {"fc_low_Hz", 3.0e9}}, {fromInput()}));
        budget.stages.push_back(idealStage("MIX", "mixer",
                                           {{"lo_freq_Hz", lo},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", 0.0},
                                            {"image_rejection_dB", 0.0}},
                                           {fromStage("LPF")}));
        budget.outputs.push_back({"IF", "MIX", 0});
        budget.modes.push_back(emptyRecord(1));
        const auto eval = evaluateRfBudget(budget, requirementSet(), library);
        const auto &stage = modeById(eval, 1).cascades.at(0).stages.back();
        const std::size_t point = lo == 1.0e9 ? 0 : 2;
        CHECK(stage.cumulative_gain_dB.values[point] == Approx(-6.0));
        CHECK(std::isnan(stage.cumulative_nf_dB.values[point]));
        CHECK(stage.cumulative_nf_dB.reasons[point] != 0);
        if (lo == 1.0e9) {
            CHECK(stage.cumulative_nf_dB.values[1] == Approx(3.010299957).margin(1e-8));
            CHECK(std::isnan(stage.cumulative_nf_dB.values[2])); // DC image
        }
    }
}

TEST_CASE("image rejection raises the image noise contribution by the IRR change",
          "[rf_budget][cascade][mixer]") {
    const auto budget_with_irr = [](double irr) {
        RfBudget budget;
        budget.point_count = 3;
        budget.stages.push_back(
            idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
        budget.stages.push_back(idealStage("MIX", "mixer",
                                           {{"lo_freq_Hz", 2.5e9},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", 10.0},
                                            {"image_rejection_dB", irr},
                                            {"sideband", 1}},
                                           {fromStage("LNA")}));
        budget.outputs.push_back({"IF", "MIX", 0});
        budget.modes.push_back(emptyRecord(1));
        return budget;
    };
    ComponentLibrary library;
    const RfBudgetEvaluation high =
        evaluateRfBudget(budget_with_irr(30.0), requirementSet(), library);
    const RfBudgetEvaluation low =
        evaluateRfBudget(budget_with_irr(10.0), requirementSet(), library);
    const auto &high_cascade = modeById(high, 1).cascades.at(0);
    const auto &low_cascade = modeById(low, 1).cascades.at(0);
    const RfBudgetStageResult *high_mix = findStage(high_cascade, "MIX");
    const RfBudgetStageResult *low_mix = findStage(low_cascade, "MIX");
    REQUIRE(high_mix != nullptr);
    REQUIRE(low_mix != nullptr);

    CHECK(high_mix->image_noise_dB.values[0] == Approx(3.0 - 30.0).margin(kMargin));
    CHECK(low_mix->image_noise_dB.values[0] == Approx(3.0 - 10.0).margin(kMargin));
    CHECK(low_mix->image_noise_dB.values[0] - high_mix->image_noise_dB.values[0] ==
          Approx(20.0).margin(1e-9));
    // Image rejection never changes the mixer's own noise figure.
    CHECK(high_mix->nf_dB.values[0] == Approx(10.0).margin(kMargin));
    CHECK(low_mix->nf_dB.values[0] == Approx(10.0).margin(kMargin));

    // The Friis update with the image term: F = F_before*(1 + i) + (F_mixer - 1)/G_before.
    const double f_before = std::pow(10.0, 3.0 / 10.0);
    const double g_before = 100.0;
    const double f_mixer = std::pow(10.0, 10.0 / 10.0);
    const auto expected_nf = [&](double irr) {
        const double image_scale = std::pow(10.0, -irr / 10.0);
        return 10.0 * std::log10(f_before * (1.0 + image_scale) + (f_mixer - 1.0) / g_before);
    };
    CHECK(high_cascade.stages.back().cumulative_nf_dB.values[0] ==
          Approx(expected_nf(30.0)).margin(1e-9));
    CHECK(low_cascade.stages.back().cumulative_nf_dB.values[0] ==
          Approx(expected_nf(10.0)).margin(1e-9));

    // The noise-figure shares still sum to the whole path.
    double share_sum = 0.0;
    for (const RfBudgetStageResult &stage : low_cascade.stages)
        share_sum += stage.nf_share_percent.values[0];
    CHECK(share_sum == Approx(100.0).margin(1e-6));
}

TEST_CASE("a first-stage mixer with no image rejection adds the source image term",
          "[rf_budget][cascade][mixer]") {
    for (double nf_dB : {0.0, 6.0}) {
        RfBudget budget;
        budget.point_count = 3;
        budget.stages.push_back(idealStage("MIX", "mixer",
                                           {{"lo_freq_Hz", 2.5e9},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", nf_dB},
                                            {"image_rejection_dB", 0.0},
                                            {"sideband", 1}},
                                           {fromInput()}));
        budget.outputs.push_back({"IF", "MIX", 0});
        budget.modes.push_back(emptyRecord(1));

        ComponentLibrary library;
        const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
        const auto &cascade = modeById(evaluation, 1).cascades.at(0);
        // Two equal 290 K images: G*k*T*(F+1), referred through the desired path G.
        const double expected = 10.0 * std::log10(std::pow(10.0, nf_dB / 10.0) + 1.0);
        for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i)
            CHECK(cascade.stages.back().cumulative_nf_dB.values[i] ==
                  Approx(expected).margin(1e-9));
        const RfBudgetStageResult *mix = findStage(cascade, "MIX");
        REQUIRE(mix != nullptr);
        CHECK(mix->image_noise_dB.values[0] == Approx(0.0).margin(1e-9));
    }
}

TEST_CASE("four-way splitter budget reaches all outputs", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("SPLIT", "splitter_1to4", {}, {fromInput()}));
    for (int port = 0; port < 4; ++port)
        budget.outputs.push_back({"OUT" + std::to_string(port), "SPLIT", port});
    budget.modes.push_back(emptyRecord(1));
    ComponentLibrary library;
    auto evaluation = evaluateRfBudget(budget, requirementSet(), library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 4);
    CHECK(evaluation.modes[0].unreached.empty());
    for (const auto &cascade : evaluation.modes[0].cascades)
        CHECK(cascade.stages.back().cumulative_gain_dB.values[0] ==
              Approx(-6.020599913).margin(1e-6));
}

TEST_CASE("SP4T budget routes active T4 in both graph directions", "[rf_budget][cascade]") {
    ComponentLibrary library;

    RfBudget one_to_four;
    one_to_four.point_count = 3;
    one_to_four.stages.push_back(idealStage("SW", "rf_switch_sp4t_1to4", {}, {fromInput()}));
    one_to_four.outputs.push_back({"T1", "SW", 0});
    one_to_four.outputs.push_back({"T4", "SW", 3});
    one_to_four.modes.push_back({1, {{"SW", {{"active_throw", 3}}}}});
    auto one_to_four_eval = evaluateRfBudget(one_to_four, requirementSet(), library);
    REQUIRE(one_to_four_eval.modes.size() == 1);
    REQUIRE(one_to_four_eval.modes[0].cascades.size() == 1);
    CHECK(one_to_four_eval.modes[0].cascades[0].output == "T4");
    CHECK(one_to_four_eval.modes[0].unreached.size() == 1);
    CHECK(one_to_four_eval.modes[0].unreached[0].output == "T1");

    RfBudget four_to_one;
    four_to_one.point_count = 3;
    four_to_one.stages.push_back(idealStage("SPLIT", "splitter", {}, {fromInput()}));
    four_to_one.stages.push_back(
        idealStage("B1", "amplifier", {{"gain_dB", 3.0}}, {fromStage("SPLIT", 0)}));
    four_to_one.stages.push_back(
        idealStage("B4", "amplifier", {{"gain_dB", 7.0}}, {fromStage("SPLIT", 1)}));
    four_to_one.stages.push_back(
        idealStage("SW", "rf_switch_sp4t_4to1", {},
                   {fromStage("B1"), std::nullopt, std::nullopt, fromStage("B4")}));
    four_to_one.outputs.push_back({"COM", "SW", 0});
    four_to_one.modes.push_back({1, {{"SW", {{"active_throw", 3}}}}});
    auto four_to_one_eval = evaluateRfBudget(four_to_one, requirementSet(), library);
    REQUIRE(four_to_one_eval.modes.size() == 1);
    REQUIRE(four_to_one_eval.modes[0].cascades.size() == 1);
    CHECK(stageNames(four_to_one_eval.modes[0].cascades[0]) ==
          std::vector<std::string>{"SPLIT", "B4", "SW"});
    CHECK(four_to_one_eval.modes[0].unreached.empty());
}

TEST_CASE("switched bank follows the selected 2:1 input", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("SW", "rf_switch_spdt", {}, {fromInput()}));
    budget.stages.push_back(
        idealStage("F1", "amplifier", {{"gain_dB", 3.0}}, {fromStage("SW", 0)}));
    budget.stages.push_back(
        idealStage("F2", "amplifier", {{"gain_dB", 7.0}}, {fromStage("SW", 1)}));
    budget.stages.push_back(
        idealStage("J", "rf_switch_spdt_2to1", {}, {fromStage("F1", 0), fromStage("F2", 0)}));
    budget.outputs.push_back({"RX", "J", 0});
    budget.modes.push_back(emptyRecord(1));
    budget.modes.push_back({2, {{"SW", {{"active_throw", 1.0}}}, {"J", {{"active_throw", 1.0}}}}});

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes.push_back(requirementMode(2, "Band 2", bandConfig()));
    requirements.next_mode_id = 3;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 2);

    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    CHECK(stageNames(evaluation.modes[0].cascades[0]) == std::vector<std::string>{"SW", "F1", "J"});
    REQUIRE(evaluation.modes[1].cascades.size() == 1);
    CHECK(stageNames(evaluation.modes[1].cascades[0]) == std::vector<std::string>{"SW", "F2", "J"});
    CHECK(evaluation.modes[0].unreached.empty());
    CHECK(evaluation.modes[1].unreached.empty());
}

TEST_CASE("switched filter bank flags the difference between budget and circuit NF",
          "[rf_budget][cascade][switched_bank]") {
    const auto frequencies = grid(1e9, 2e9, 3);
    const Spectrum source = sweepStimulus(frequencies, -30.0);
    const nlohmann::ordered_json low_pass{{"filter_type", 0}, {"fc_low_Hz", 2.4e9}};
    const nlohmann::ordered_json high_pass{{"filter_type", 1}, {"fc_low_Hz", 0.8e9}};
    const nlohmann::ordered_json gain_stage{{"gain_dB", 10.0}, {"nf_dB", 0.0}};
    auto requirements = requirementSet();
    requirements.modes.front().config->nf_max_dB = 1.2;
    ComponentLibrary library;
    for (const double isolation : {12.0, 60.0}) {
        CAPTURE(isolation);
        const nlohmann::ordered_json settings{
            {"active_throw", 0}, {"insertion_loss_dB", 0.5}, {"isolation_dB", isolation}};
        RfBudget budget;
        budget.point_count = 3;
        budget.stages = {idealStage("Select", "rf_switch_spdt", settings, {fromInput()}),
                         idealStage("LPF", "filter", low_pass, {fromStage("Select", 0)}),
                         idealStage("HPF", "filter", high_pass, {fromStage("Select", 1)}),
                         idealStage("HPF amp", "amplifier", gain_stage, {fromStage("HPF")}),
                         idealStage("Join", "rf_switch_spdt_2to1", settings,
                                    {fromStage("LPF"), fromStage("HPF amp")})};
        budget.outputs = {{"Before join", "LPF", 0}, {"RX", "Join", 0}};
        budget.modes.push_back(emptyRecord(1));
        const auto evaluation = evaluateRfBudget(budget, requirements, library);
        const auto &cascades = evaluation.modes.at(0).cascades;
        CHECK(cascades.at(0).warnings.empty());
        const auto &cascade = cascades.at(1);
        REQUIRE(cascade.output == "RX");
        CHECK(cascade.verdict.noise_figure.status == ReceiverRequirementStatus::Pass);

        NodeGraphEngine graph;
        RFSwitchEngine select(1, graph);
        IdealFilterEngine lpf(2, graph);
        IdealFilterEngine hpf(3, graph);
        AmplifierEngine hpf_amp(4, graph);
        RFSwitch2to1Engine join(5, graph);
        select.deserialize(settings);
        lpf.deserialize(low_pass);
        hpf.deserialize(high_pass);
        hpf_amp.deserialize(gain_stage);
        join.deserialize(settings);
        select.node().inputs[0] = &source;
        lpf.node().inputs[0] = &select.node().outputs[0];
        hpf.node().inputs[0] = &select.node().outputs[1];
        join.node().inputs[0] = &lpf.node().outputs[0];
        hpf_amp.node().inputs[0] = &hpf.node().outputs[0];
        join.node().inputs[1] = &hpf_amp.node().outputs[0];
        select.update(0.0);
        lpf.update(0.0);
        hpf.update(0.0);
        hpf_amp.update(0.0);
        join.update(0.0);

        const auto &out = join.node().outputs[0];
        const auto &prediction = cascade.stages.back();
        const double leakage_gain = dbToLinear(-isolation);
        const double insertion_gain = dbToLinear(-0.5);
        REQUIRE(insertion_gain + leakage_gain < 1.0); // Thermal term stays unclamped.
        // Both filters pass kT. The fan-in adds (1 - insertion_gain - leakage_gain)kT.
        // Thus the budget delivers (1 - leakage_gain)kT; the full bank adds 10*leakage_gain*kT.
        const double expected_budget_nf = 1.0 + 10.0 * std::log10(1.0 - leakage_gain);
        const double expected_circuit_nf = 1.0 + 10.0 * std::log10(1.0 + 9.0 * leakage_gain);
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            const auto &tone = out.tones.at(i); // Selected tones precede leakage tones.
            REQUIRE(tone.freq_Hz == frequencies[i]);
            const double gain = tone.power_dBm + 30.0;
            const double nf =
                10.0 * std::log10(out.noise_total_W.at(i) / (k * T * dbToLinear(gain)));
            const double predicted_nf = prediction.cumulative_nf_dB.values.at(i);
            const double delta = nf - predicted_nf;
            CAPTURE(gain, nf, predicted_nf, delta);
            CHECK(gain == Approx(-1.0).margin(kMargin));
            CHECK(prediction.cumulative_gain_dB.values.at(i) == Approx(gain).margin(kMargin));
            CHECK(predicted_nf == Approx(expected_budget_nf).margin(kMargin));
            CHECK(nf == Approx(expected_circuit_nf).margin(kMargin));
            CHECK((nf > *requirements.modes.front().config->nf_max_dB) == (isolation == 12.0));
        }
        REQUIRE(cascade.warnings.size() == 1);
        CHECK(cascade.warnings.front().find("Join") != std::string::npos);
        CHECK(cascade.warnings.front().find("unselected") != std::string::npos);

        budget.stages.back().inputs[1].reset();
        const auto single_feed = evaluateRfBudget(budget, requirements, library);
        CHECK(single_feed.modes.at(0).cascades.at(1).warnings.empty());
    }
}

TEST_CASE("a blocked branch does not claim an output that a live branch reaches",
          "[rf_budget][cascade]") {
    // SPLIT's first port feeds J's first input, which J blocks. Its second port feeds the input J
    // selects, so RX is reached through A2 and must not be reported unreached.
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("SPLIT", "splitter", {}, {fromInput()}));
    budget.stages.push_back(
        idealStage("A1", "amplifier", {{"gain_dB", 3.0}}, {fromStage("SPLIT", 0)}));
    budget.stages.push_back(
        idealStage("A2", "amplifier", {{"gain_dB", 7.0}}, {fromStage("SPLIT", 1)}));
    budget.stages.push_back(
        idealStage("J", "rf_switch_spdt_2to1", {}, {fromStage("A1", 0), fromStage("A2", 0)}));
    budget.outputs.push_back({"RX", "J", 0});
    budget.modes.push_back({1, {{"J", {{"active_throw", 1.0}}}}});

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    CHECK(stageNames(evaluation.modes[0].cascades[0]) ==
          std::vector<std::string>{"SPLIT", "A2", "J"});
    CHECK(evaluation.modes[0].unreached.empty());
}

TEST_CASE("a budget with no outputs is not evaluated", "[rf_budget][cascade]") {
    RfBudget budget = chainBudget();
    budget.outputs.clear();
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    CHECK(evaluation.not_evaluated_reason == "The budget has no outputs.");
    CHECK(evaluation.modes.empty());
}

TEST_CASE("mode without a record is not budgeted; a record for a removed mode is orphaned",
          "[rf_budget][cascade]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(2));
    budget.modes.push_back(emptyRecord(9));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes.push_back(requirementMode(2, "Band 2", bandConfig()));
    requirements.next_mode_id = 3;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 2);
    CHECK(evaluation.modes[0].status == RfBudgetModeStatus::NotBudgeted);
    CHECK(evaluation.modes[0].cascades.empty());
    CHECK(evaluation.modes[1].status == RfBudgetModeStatus::Budgeted);
    REQUIRE(evaluation.orphaned_mode_ids.size() == 1);
    CHECK(evaluation.orphaned_mode_ids[0] == 9);

    RfBudget unrecorded = chainBudget();
    unrecorded.modes.push_back(emptyRecord(2));
    const RfBudgetEvaluation not_budgeted = evaluateRfBudget(unrecorded, requirements, library);
    REQUIRE(not_budgeted.modes.size() == 2);
    CHECK(not_budgeted.modes[0].status == RfBudgetModeStatus::NotBudgeted);
    CHECK(not_budgeted.modes[0].cascades.empty());
}

TEST_CASE("renamed mode keeps its budget record", "[rf_budget][cascade]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].name = "Band A";

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    CHECK(evaluation.modes[0].status == RfBudgetModeStatus::Budgeted);
    CHECK(evaluation.modes[0].mode_name == "Band A");
    CHECK_FALSE(evaluation.modes[0].cascades.empty());
}

TEST_CASE("verdict passes and fails against the mode limits", "[rf_budget][cascade]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    budget.modes.push_back(emptyRecord(2));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{10.0, 20.0};
    requirements.modes.push_back(requirementMode(2, "Band 2", bandConfig()));
    requirements.modes[1].config->gain = ReceiverGainLimits{15.0, 20.0};
    requirements.next_mode_id = 3;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 2);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    REQUIRE(evaluation.modes[1].cascades.size() == 1);
    CHECK(evaluation.modes[0].cascades[0].verdict.gain.status == ReceiverRequirementStatus::Pass);
    CHECK(evaluation.modes[0].cascades[0].verdict.overall == ReceiverRequirementStatus::Pass);
    CHECK(evaluation.modes[1].cascades[0].verdict.gain.status == ReceiverRequirementStatus::Fail);
    CHECK(evaluation.modes[1].cascades[0].verdict.overall == ReceiverRequirementStatus::Fail);
}

TEST_CASE("BPF stopband inside the band fails gain", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("LNA", "amplifier", {{"gain_dB", 10.0}}, {fromInput()}));
    budget.stages.push_back(idealStage(
        "BPF", "filter", {{"filter_type", 2}, {"fc_low_Hz", 1.2e9}, {"fc_high_Hz", 1.8e9}},
        {fromStage("LNA")}));
    budget.outputs.push_back({"RX", "BPF", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{10.0, 20.0};

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const auto &verdict = evaluation.modes[0].cascades[0].verdict;
    CHECK(verdict.gain.status == ReceiverRequirementStatus::Fail);
    REQUIRE(verdict.gain.observed_min.has_value());
    CHECK(*verdict.gain.observed_min == -kInf);
    CHECK(verdict.overall == ReceiverRequirementStatus::Fail);
}

TEST_CASE("uncovered points make a passing verdict Incomplete", "[rf_budget][cascade]") {
    ComponentLibrary library;
    library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");

    RfBudget budget;
    budget.point_count = 21;
    RfBudgetStage lna;
    lna.name = "LNA";
    lna.type = "amplifier";
    lna.source = RfBudgetStageSource::Library;
    lna.part_number = "AM1143";
    lna.inputs = {fromInput()};
    budget.stages.push_back(lna);
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(emptyRecord(1));

    // 10% past the AM1143 file band (0.1-10 GHz) on each side.
    const double start_Hz = 0.09e9;
    const double stop_Hz = 11.0e9;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const RfBudgetStageResponse response = evaluator.evaluate(
        budget.stages[0], nullptr, grid(start_Hz, stop_Hz, budget.point_count), 0);
    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);

    double covered_min = kInf;
    double covered_max = -kInf;
    std::vector<std::size_t> uncovered;
    for (std::size_t i = 0; i < response.gain_dB[0].values.size(); ++i) {
        const double value = response.gain_dB[0].values[i];
        if (std::isnan(value)) {
            uncovered.push_back(i);
            continue;
        }
        covered_min = std::min(covered_min, value);
        covered_max = std::max(covered_max, value);
    }
    REQUIRE_FALSE(uncovered.empty());
    REQUIRE(std::isfinite(covered_min));
    REQUIRE(std::isfinite(covered_max));

    ReceiverRequirementsSet requirements = requirementSet();
    ReceiverRequirementsConfig config = bandConfig();
    config.band_start_Hz = start_Hz;
    config.band_stop_Hz = stop_Hz;
    config.gain = ReceiverGainLimits{covered_min - 1.0, covered_max + 1.0};
    requirements.modes[0].config = config;

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    CHECK(cascade.verdict.gain.status == ReceiverRequirementStatus::Incomplete);
    CHECK(cascade.verdict.overall == ReceiverRequirementStatus::Incomplete);
    REQUIRE(cascade.stages.size() == 1);
    for (std::size_t index : uncovered) {
        CHECK(std::isnan(cascade.stages[0].gain_dB.values[index]));
        CHECK(evaluation.reasons.at(cascade.stages[0].gain_dB.reasons[index]) ==
              "Stage 'LNA': S-parameter data does not cover this frequency.");
    }
    // The sweep outside the file band is surfaced once as a cascade warning.
    REQUIRE(cascade.warnings.size() == 1);
    CHECK(cascade.warnings.front().find("Stage 'LNA'") != std::string::npos);
    CHECK(cascade.warnings.front().find("100 MHz to 10 GHz") != std::string::npos);
    CHECK(cascade.warnings.front().find("90 MHz to 11 GHz") != std::string::npos);
}

TEST_CASE("a sweep inside the S-parameter band adds no band warning", "[rf_budget][cascade]") {
    ComponentLibrary library;
    library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");

    RfBudget budget;
    budget.point_count = 21;
    RfBudgetStage lna;
    lna.name = "LNA";
    lna.type = "amplifier";
    lna.source = RfBudgetStageSource::Library;
    lna.part_number = "ADM-8344PSM";
    lna.inputs = {fromInput()};
    budget.stages.push_back(lna);
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    ReceiverRequirementsConfig config = bandConfig();
    config.band_start_Hz = 0.5e9;
    config.band_stop_Hz = 5e9;
    requirements.modes[0].config = config;

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.stages.size() == 1);
    CHECK(cascade.warnings.empty());
}

TEST_CASE("a chain below the readout floor still fails its gain minimum", "[rf_budget][cascade]") {
    // A 130 dB pad takes the chain to -110 dB, below the -100 dB readout floor. The readout is
    // blank, but the 10 dB gain minimum is still violated, so the verdict must Fail.
    RfBudget budget = chainBudget();
    budget.stages[1].params["atten_dB"] = 130.0;
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{10.0, 20.0};
    ComponentLibrary library;

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];

    CHECK(cascade.verdict.gain.status == ReceiverRequirementStatus::Fail);
    CHECK(cascade.verdict.overall == ReceiverRequirementStatus::Fail);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i)
        CHECK(std::isnan(cascade.stages.back().cumulative_gain_dB.values[i]));
}

TEST_CASE("a chain below the readout floor still fails its NF and output power limits",
          "[rf_budget][cascade]") {
    // The 130 dB pad makes the NF about 110 dB and the output level about -140 dBm. Both limits
    // judge the unfloored values, so both must Fail rather than read Incomplete.
    RfBudget budget = chainBudget();
    budget.stages[1].params["atten_dB"] = 130.0;
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->nf_max_dB = 10.0;
    requirements.modes[0].config->output_power = ReceiverOutputPowerLimits{-50.0, 20.0};
    ComponentLibrary library;

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const ReceiverRequirementsEvaluation &verdict = evaluation.modes[0].cascades[0].verdict;

    CHECK(verdict.noise_figure.status == ReceiverRequirementStatus::Fail);
    CHECK(verdict.output_power.status == ReceiverRequirementStatus::Fail);
}

TEST_CASE("mode result lookup returns the evaluated mode or null", "[rf_budget][cascade]") {
    RfBudgetEvaluation evaluation;
    evaluation.modes.push_back(RfBudgetModeResult{});
    evaluation.modes.back().mode_id = 4;
    evaluation.modes.back().mode_name = "Band 1";

    REQUIRE(findRfBudgetModeResult(evaluation, 4) != nullptr);
    CHECK(findRfBudgetModeResult(evaluation, 4)->mode_name == "Band 1");
    CHECK(findRfBudgetModeResult(evaluation, 5) == nullptr);
}

TEST_CASE("out-of-band points join the budget cascade grid", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage(
        "BPF", "filter", {{"filter_type", "BPF"}, {"fc_low_Hz", 1.0e9}, {"fc_high_Hz", 2.0e9}},
        {fromInput()}));
    budget.outputs.push_back({"RX", "BPF", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{0.0, 0.0};
    requirements.modes[0].config->oob_suppression = {
        {ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 60.0}};

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];

    // The in-band grid is unchanged and the exact OOB point is inserted, not snapped.
    REQUIRE(cascade.frequencies_Hz.size() == 6);
    CHECK(cascade.frequencies_Hz.front() == 0.995e9);
    CHECK(cascade.frequencies_Hz[1] == 1.0e9);
    CHECK(cascade.frequencies_Hz.back() == 2.0e9);

    REQUIRE(cascade.verdict.oob_points.size() == 1);
    CHECK(cascade.verdict.oob_points[0].frequency_Hz == 0.995e9);
    CHECK(cascade.verdict.oob_points[0].status == ReceiverRequirementStatus::Pass);
    CHECK(cascade.verdict.oob_points[0].observed_gain_dB == -kInf);
    CHECK(cascade.verdict.oob_suppression.status == ReceiverRequirementStatus::Pass);
    CHECK(cascade.verdict.overall == ReceiverRequirementStatus::Pass);
}

TEST_CASE("out-of-band suppression judges unfloored gain below the readout floor",
          "[rf_budget][cascade]") {
    // The notch is -105 dB at 0.995 GHz and 10 dB in band. The published readout is floored to
    // NaN there, so the verdict must have captured the true value before flooring.
    LibraryDir_test_rf_budget_cascade dir;
    dir.writeFile("notch.s2p", "# GHz S RI R 50\n"
                               "0.995 0 0 5.6234133e-6 0 0 0 0 0\n"
                               "1.0 0 0 3.1622777 0 0 0 0 0\n"
                               "1.25 0 0 3.1622777 0 0 0 0 0\n"
                               "1.5 0 0 3.1622777 0 0 0 0 0\n"
                               "1.75 0 0 3.1622777 0 0 0 0 0\n"
                               "2.0 0 0 3.1622777 0 0 0 0 0\n");
    dir.writeDefinition(
        "notch.json",
        amplifierDefinition(
            "NOTCH-1", {{"gain_dB", 10.0}, {"nf_dB", 3.0}, {"enable_nonlinear", false}},
            nlohmann::json::array({{{"type", "s_parameters"}, {"path", "notch.s2p"}}})));
    ComponentLibrary library;
    library.scan(dir.root().string());

    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(libraryStage("LNA", "amplifier", "NOTCH-1"));
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{9.5, 10.5};
    requirements.modes[0].config->oob_suppression = {
        {ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 120.0}};

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].status == RfBudgetModeStatus::Budgeted);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];

    const auto point = std::find_if(cascade.frequencies_Hz.begin(), cascade.frequencies_Hz.end(),
                                    [](double f) { return std::abs(f - 0.995e9) < 1.0; });
    REQUIRE(point != cascade.frequencies_Hz.end());
    const std::size_t index =
        static_cast<std::size_t>(std::distance(cascade.frequencies_Hz.begin(), point));
    CHECK(std::isnan(cascade.stages.back().cumulative_gain_dB.values[index]));

    // gain_min 9.5 - 120 = -110.5 dB threshold; the true -105 dB fails.
    REQUIRE(cascade.verdict.oob_points.size() == 1);
    CHECK(cascade.verdict.oob_points[0].observed_gain_dB == Approx(-105.0).margin(1e-6));
    CHECK(cascade.verdict.oob_points[0].status == ReceiverRequirementStatus::Fail);
    CHECK(cascade.verdict.oob_suppression.status == ReceiverRequirementStatus::Fail);
    CHECK(cascade.verdict.gain.status == ReceiverRequirementStatus::Pass);
    CHECK(cascade.verdict.overall == ReceiverRequirementStatus::Fail);
}

TEST_CASE("SNR verdict is input level minus kTB at the config bandwidth and cumulative NF",
          "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}},
        {fromInput()}));
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->snr = ReceiverSNRLimit{80.0, 1.0e6};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    // kTB at 290 K over 1 MHz is -113.98 dBm and the LNA NF is 3 dB. With a -30 dBm input,
    // SNR = -30 - (-110.98) = 80.98 dB at every point; the 20 dB gain cancels.
    CHECK(cascade.verdict.snr.status == ReceiverRequirementStatus::Pass);
    REQUIRE(cascade.verdict.snr.observed_min.has_value());
    CHECK(*cascade.verdict.snr.observed_min == Approx(80.976).margin(0.01));
    CHECK(*cascade.verdict.snr.observed_max == Approx(80.976).margin(0.01));

    requirements.modes[0].config->snr = ReceiverSNRLimit{81.0, 1.0e6};
    const RfBudgetEvaluation strict = evaluateRfBudget(budget, requirements, library);
    CHECK(strict.modes[0].cascades[0].verdict.snr.status == ReceiverRequirementStatus::Fail);
    CHECK(strict.modes[0].cascades[0].verdict.overall == ReceiverRequirementStatus::Fail);
}

TEST_CASE("a missing input level leaves the SNR verdict Incomplete", "[rf_budget][cascade]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}},
        {fromInput()}));
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->snr = ReceiverSNRLimit{80.0, 1.0e6};
    requirements.modes[0].config->measurement_conditions.input_level_dBm.reset();
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    CHECK(evaluation.modes[0].cascades[0].verdict.snr.status ==
          ReceiverRequirementStatus::Incomplete);
    CHECK(evaluation.modes[0].cascades[0].verdict.overall == ReceiverRequirementStatus::Incomplete);
}

TEST_CASE("a passing cascade lists no failures", "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{10.0, 30.0};
    requirements.modes[0].config->nf_max_dB = 3.5;
    requirements.modes[0].config->output_power = ReceiverOutputPowerLimits{-20.0, 0.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    CHECK(evaluation.modes[0].cascades[0].verdict.overall == ReceiverRequirementStatus::Pass);
    CHECK(evaluation.modes[0].cascades[0].failures.empty());
}

TEST_CASE("a gain minimum names the first stage whose cumulative gain breaks it",
          "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{15.0, 30.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.gain.status == ReceiverRequirementStatus::Fail);

    // The LNA reads 20 dB, clear of the 15 dB minimum; the 6 dB attenuator takes the path to 14 dB.
    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "Gain");
    CHECK(failure.unit == "dB");
    CHECK(failure.side == RfBudgetLimitSide::Minimum);
    CHECK(failure.limit == Approx(15.0));
    CHECK(failure.worst_value == Approx(14.0).margin(1e-6));
    CHECK(failure.worst_frequency_Hz == Approx(1.0e9));
    CHECK(failure.stage == "ATT");
    CHECK(failure.stage_value == Approx(14.0).margin(1e-6));
}

TEST_CASE("a gain maximum names the first stage above it, not the path end",
          "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{5.0, 13.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.gain.status == ReceiverRequirementStatus::Fail);

    // The path ends at 14 dB, above the 13 dB maximum; the LNA's 20 dB broke it first.
    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.side == RfBudgetLimitSide::Maximum);
    CHECK(failure.limit == Approx(13.0));
    CHECK(failure.worst_value == Approx(14.0).margin(1e-6));
    CHECK(failure.stage == "LNA");
    CHECK(failure.stage_value == Approx(20.0).margin(1e-6));
}

TEST_CASE("an out-of-band point names the first stage that breaks its suppression",
          "[rf_budget][cascade][failures]") {
    // The notch holds -105 dB at 0.995 GHz. The bar is 9.5 dB minus 100 dB, so -90.5 dB. AMP2 adds
    // 20 dB and takes the point to -85 dB: AMP2 is the first stage past the bar.
    LibraryDir_test_rf_budget_cascade dir;
    dir.writeFile("notch.s2p", "# GHz S RI R 50\n"
                               "0.995 0 0 5.6234133e-6 0 0 0 0 0\n"
                               "1.0 0 0 3.1622777 0 0 0 0 0\n"
                               "1.25 0 0 3.1622777 0 0 0 0 0\n"
                               "1.5 0 0 3.1622777 0 0 0 0 0\n"
                               "1.75 0 0 3.1622777 0 0 0 0 0\n"
                               "2.0 0 0 3.1622777 0 0 0 0 0\n");
    dir.writeDefinition(
        "notch.json",
        amplifierDefinition(
            "NOTCH-1", {{"gain_dB", 10.0}, {"nf_dB", 3.0}, {"enable_nonlinear", false}},
            nlohmann::json::array({{{"type", "s_parameters"}, {"path", "notch.s2p"}}})));
    ComponentLibrary library;
    library.scan(dir.root().string());

    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(libraryStage("NOTCH", "amplifier", "NOTCH-1"));
    budget.stages.push_back(idealStage(
        "AMP2", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", false}},
        {fromStage("NOTCH")}));
    budget.outputs.push_back({"RX", "AMP2", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{9.5, 100.0};
    requirements.modes[0].config->oob_suppression = {
        {ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 100.0}};

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.oob_suppression.status == ReceiverRequirementStatus::Fail);

    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "Out-of-band suppression");
    CHECK(failure.unit == "dB");
    CHECK(failure.side == RfBudgetLimitSide::Minimum);
    CHECK(failure.limit == Approx(100.0));
    CHECK(failure.worst_value == Approx(94.5).margin(1e-6));
    CHECK(failure.worst_frequency_Hz == Approx(0.995e9).margin(1.0));
    CHECK(failure.stage == "AMP2");
    CHECK(failure.stage_value == Approx(94.5).margin(1e-6));
}

TEST_CASE("a noise figure maximum names the first stage above it",
          "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->nf_max_dB = 2.5;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.noise_figure.status == ReceiverRequirementStatus::Fail);

    // The LNA's 3 dB already exceeds 2.5 dB; the attenuator only adds to it (about 3.06 dB).
    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "Noise figure");
    CHECK(failure.side == RfBudgetLimitSide::Maximum);
    CHECK(failure.limit == Approx(2.5));
    CHECK(failure.worst_value == Approx(3.06).margin(0.02));
    CHECK(failure.stage == "LNA");
    CHECK(failure.stage_value == Approx(3.0).margin(0.01));
}

TEST_CASE("an output power minimum names the first stage below it",
          "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->output_power = ReceiverOutputPowerLimits{-12.0, 0.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.output_power.status == ReceiverRequirementStatus::Fail);

    // -30 dBm in: the LNA leaves -10 dBm, above the -12 dBm minimum; the attenuator leaves -16 dBm.
    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "Output power");
    CHECK(failure.unit == "dBm");
    CHECK(failure.side == RfBudgetLimitSide::Minimum);
    CHECK(failure.limit == Approx(-12.0));
    CHECK(failure.worst_value == Approx(-16.0).margin(1e-6));
    CHECK(failure.stage == "ATT");
    CHECK(failure.stage_value == Approx(-16.0).margin(1e-6));
}

TEST_CASE("an IIP3 minimum names the first stage below it", "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->iip3_min_dBm = 11.0;
    // An IIP3 minimum needs its two-tone test sweep; the validator refuses it without one.
    requirements.modes[0].config->measurement_conditions.iip3 =
        ReceiverIIP3TestSettings{1.0e6, -40.0, -20.0, 1.0};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.iip3.status == ReceiverRequirementStatus::Fail);

    // The LNA's OIP3 of 30 dBm at 20 dB gain is an input intercept of 10 dBm, below the 11 dBm
    // minimum from its first stage on.
    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "IIP3");
    CHECK(failure.unit == "dBm");
    CHECK(failure.side == RfBudgetLimitSide::Minimum);
    CHECK(failure.limit == Approx(11.0));
    CHECK(failure.stage == "LNA");
    CHECK(failure.stage_value == Approx(10.0).margin(1e-6));
}

TEST_CASE("an SNR minimum names the first stage whose output SNR breaks it",
          "[rf_budget][cascade][failures]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    // Output SNR is 80.98 dB after the LNA and 80.92 dB after the attenuator (cumulative NF 3.06).
    requirements.modes[0].config->snr = ReceiverSNRLimit{80.95, 1.0e6};
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.snr.status == ReceiverRequirementStatus::Fail);

    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    CHECK(failure.metric == "SNR");
    CHECK(failure.unit == "dB");
    CHECK(failure.side == RfBudgetLimitSide::Minimum);
    CHECK(failure.limit == Approx(80.95));
    CHECK(failure.worst_value == Approx(80.92).margin(0.02));
    CHECK(failure.stage == "ATT");
    CHECK(failure.stage_value == Approx(80.92).margin(0.02));
}

TEST_CASE("a failure reads as one sentence with its limit, worst value, and setting stage",
          "[rf_budget][cascade][failures]") {
    const RfBudgetFailure gain{"Gain", "dB", RfBudgetLimitSide::Minimum, 5.0, 0.0, 30.0e6,
                               "LNA",  0.0};
    CHECK(rfBudgetFailureText(gain) ==
          "Gain min 5.00 dB: worst 0.00 dB at 30 MHz, set by stage 'LNA' (0.00 dB).");

    const RfBudgetFailure oob{"Out-of-band suppression",
                              "dB",
                              RfBudgetLimitSide::Minimum,
                              20.0,
                              9.41,
                              70.0e6,
                              "Filter",
                              3.0};
    CHECK(rfBudgetFailureText(oob) ==
          "Out-of-band suppression min 20.00 dB: worst 9.41 dB at 70 MHz, "
          "set by stage 'Filter' (3.00 dB).");

    const RfBudgetFailure unstaged{"Gain", "dB", RfBudgetLimitSide::Maximum, 10.0, 12.0, 1.2e9,
                                   "",     0.0};
    CHECK(rfBudgetFailureText(unstaged) ==
          "Gain max 10.00 dB: worst 12.00 dB at 1.2 GHz, no stage breaks it.");

    const RfBudgetFailure unpowered{"Gain", "dB", RfBudgetLimitSide::Minimum, 5.0, -kInf, 250.0,
                                    "LNA",  -kInf};
    CHECK(rfBudgetFailureText(unpowered) ==
          "Gain min 5.00 dB: worst -inf dB at 250 Hz, set by stage 'LNA' (-inf dB).");
}

TEST_CASE("the cascade conditions line names the input level and SNR bandwidth",
          "[rf_budget][cascade][conditions]") {
    ReceiverRequirementsConfig config = bandConfig();
    CHECK(rfBudgetConditionsText(config) == "Input level -30.00 dBm.");

    config.snr = ReceiverSNRLimit{10.0, 1.0e6};
    CHECK(rfBudgetConditionsText(config) == "Input level -30.00 dBm, SNR bandwidth 1 MHz.");

    config.measurement_conditions.input_level_dBm = 12.5;
    config.snr = ReceiverSNRLimit{10.0, 250.0e3};
    CHECK(rfBudgetConditionsText(config) == "Input level 12.50 dBm, SNR bandwidth 250 kHz.");

    // With no input level, output power and SNR have no value, and the line says so.
    config.measurement_conditions.input_level_dBm.reset();
    config.snr = ReceiverSNRLimit{10.0, 30.0e6};
    CHECK(rfBudgetConditionsText(config) ==
          "Input level not set, SNR bandwidth 30 MHz. Output power and SNR are not predicted.");

    config.snr.reset();
    CHECK(rfBudgetConditionsText(config) ==
          "Input level not set. Output power and SNR are not predicted.");
}

TEST_CASE("the setting stage is judged at the path's worst point, not each stage's own worst",
          "[rf_budget][cascade][failures]") {
    // The front stage dips to 6 dB at 2.0 GHz, below the 8 dB minimum there, but reads 10 dB at
    // 1.0 GHz. The back stage is -10 dB at 1.0 GHz, so the path's worst point (0 dB at 1.0 GHz)
    // is broken by the back stage, not the front one.
    LibraryDir_test_rf_budget_cascade dir;
    bool tied = false;
    SECTION("the later front-stage breach is not the worst point") {}
    SECTION("a tie keeps the earlier grid index and its breaching stage") { tied = true; }
    dir.writeFile("front.s2p", "# GHz S RI R 50\n"
                               "1.0 0 0 3.1622777 0 0 0 0 0\n"
                               "1.25 0 0 3.1622777 0 0 0 0 0\n"
                               "1.5 0 0 3.1622777 0 0 0 0 0\n"
                               "1.75 0 0 3.1622777 0 0 0 0 0\n" +
                                   std::string(tied ? "2.0 0 0 0.5 0 0 0 0 0\n"
                                                    : "2.0 0 0 1.9952623 0 0 0 0 0\n"));
    dir.writeFile(
        "back.s2p",
        "# GHz S RI R 50\n" +
            std::string(tied ? "1.0 0 0 0.5 0 0 0 0 0\n" : "1.0 0 0 0.31622777 0 0 0 0 0\n") +
            "1.25 0 0 1.0 0 0 0 0 0\n"
            "1.5 0 0 1.0 0 0 0 0 0\n"
            "1.75 0 0 1.0 0 0 0 0 0\n" +
            (tied ? "2.0 0 0 3.1622777 0 0 0 0 0\n" : "2.0 0 0 1.0 0 0 0 0 0\n"));
    dir.writeDefinition(
        "front.json",
        amplifierDefinition(
            "FRONT-1", {{"gain_dB", 10.0}, {"nf_dB", 3.0}, {"enable_nonlinear", false}},
            nlohmann::json::array({{{"type", "s_parameters"}, {"path", "front.s2p"}}})));
    dir.writeDefinition(
        "back.json",
        amplifierDefinition(
            "BACK-1", {{"gain_dB", 0.0}, {"nf_dB", 3.0}, {"enable_nonlinear", false}},
            nlohmann::json::array({{{"type", "s_parameters"}, {"path", "back.s2p"}}})));
    ComponentLibrary library;
    library.scan(dir.root().string());

    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(libraryStage("FRONT", "amplifier", "FRONT-1"));
    budget.stages.push_back(libraryStage("BACK", "amplifier", "BACK-1"));
    budget.stages[1].inputs = {fromStage("FRONT")};
    budget.outputs.push_back({"RX", "BACK", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->gain = ReceiverGainLimits{8.0, 100.0};

    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.verdict.gain.status == ReceiverRequirementStatus::Fail);

    REQUIRE(cascade.failures.size() == 1);
    const RfBudgetFailure &failure = cascade.failures[0];
    if (tied) {
        const auto &front = cascade.stages.front().cumulative_gain_dB.values;
        const auto &final = cascade.stages.back().cumulative_gain_dB.values;
        REQUIRE(front.front() >= 8.0);
        REQUIRE(front.back() < 8.0);
        REQUIRE(final.front() == final.back());
        CHECK(failure.worst_value == final.front());
        CHECK(failure.stage_value == final.front());
    } else {
        CHECK(failure.worst_value == Approx(0.0).margin(1e-3));
        CHECK(failure.stage_value == Approx(0.0).margin(1e-3));
    }
    CHECK(failure.worst_frequency_Hz == Approx(1.0e9).margin(1.0));
    CHECK(failure.stage == "BACK");
}

TEST_CASE("cascade figures read MDS, SFDR, DR3, output IP3, and output P1dB",
          "[rf_budget][cascade][figures]") {
    RfBudgetReasonTable reasons;
    const std::size_t points = 3;
    const RfBudgetStageResponse amplifier = responseOf("LNA", flat(points, 20.0), flat(points, 3.0),
                                                       flat(points, 20.0), -1, flat(points, 40.0));

    const double bandwidth_Hz = 1.0e6;
    const auto stages =
        cascadeRfBudgetPath({{&amplifier, 0, 0}}, -30.0, "Band 1", reasons, bandwidth_Hz);
    REQUIRE(stages.size() == 1);
    const double kTB_dBm = 10.0 * std::log10(k * T) + 30.0 + 10.0 * std::log10(bandwidth_Hz);
    const double expected_mds = kTB_dBm + 3.0;
    const double expected_sfdr = (2.0 / 3.0) * (0.0 - expected_mds);

    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].noise_floor_dBm.values[i] == Approx(expected_mds).margin(kMargin));
        CHECK(stages[0].mds_dBm.values[i] == Approx(expected_mds).margin(kMargin));
        CHECK(stages[0].sfdr_dB.values[i] == Approx(expected_sfdr).margin(kMargin));
        CHECK(stages[0].dr3_dB.values[i] == Approx(expected_sfdr).margin(kMargin));
        // A single stage's input-referred IIP2 is its output OIP2 less its gain.
        CHECK(stages[0].cumulative_iip2_dBm.values[i] == Approx(20.0).margin(kMargin));
        CHECK(stages[0].dr2_dB.values[i] == Approx(0.5 * (20.0 - expected_mds)).margin(kMargin));
        CHECK(stages[0].oip3_out_dBm.values[i] == Approx(20.0).margin(kMargin));
        CHECK(stages[0].p1db_out_dBm.values[i] ==
              Approx(NonlinearModel::outputLevelForCompression_dBm(20.0, 1.0)).margin(kMargin));
        CHECK(stages[0].sfdr_dB.reasons[i] == 0);
    }
}

TEST_CASE("two stages combine IIP2 with a reciprocal square-root sum",
          "[rf_budget][cascade][figures]") {
    RfBudgetReasonTable reasons;
    const std::size_t points = 3;
    const RfBudgetStageResponse first = responseOf("A1", flat(points, 20.0), flat(points, 2.0),
                                                   flat(points, 30.0), -1, flat(points, 30.0));
    const RfBudgetStageResponse second = responseOf("A2", flat(points, 10.0), flat(points, 2.0),
                                                    flat(points, 20.0), -1, flat(points, 20.0));

    const auto stages =
        cascadeRfBudgetPath({{&first, 0, 0}, {&second, 0, 0}}, -30.0, "Band 1", reasons, 1.0e6);
    REQUIRE(stages.size() == 2);

    // 1/sqrt(IIP2) = sqrt(G1/OIP2_1) + sqrt(G1*G2/OIP2_2), gains and intercepts in power.
    const double inv_sqrt = std::sqrt(100.0 / 1000.0) + std::sqrt(1000.0 / 100.0);
    const double expected = -20.0 * std::log10(inv_sqrt);
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].cumulative_iip2_dBm.values[i] == Approx(10.0).margin(kMargin));
        CHECK(stages[1].cumulative_iip2_dBm.values[i] == Approx(expected).margin(kMargin));
    }
}

TEST_CASE("a linear chain has noise floor and MDS but no dynamic range",
          "[rf_budget][cascade][figures]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ATT' is linear.");
    const std::size_t points = 3;
    const RfBudgetStageResponse attenuator =
        responseOf("ATT", flat(points, -6.0), flat(points, 6.0), flat(points, kInf, linear), -1,
                   flat(points, kInf, linear));

    const auto stages = cascadeRfBudgetPath({{&attenuator, 0, 0}}, -30.0, "Band 1", reasons, 1.0e6);
    REQUIRE(stages.size() == 1);
    const double expected_mds = 10.0 * std::log10(k * T) + 30.0 + 10.0 * std::log10(1.0e6) + 6.0;
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].mds_dBm.values[i] == Approx(expected_mds).margin(kMargin));
        CHECK(std::isnan(stages[0].sfdr_dB.values[i]));
        CHECK(std::isnan(stages[0].dr2_dB.values[i]));
        CHECK(std::isnan(stages[0].dr3_dB.values[i]));
        CHECK(stages[0].oip3_out_dBm.values[i] == kInf);
        CHECK(stages[0].p1db_out_dBm.values[i] == kInf);
        CHECK(reasons.at(stages[0].sfdr_dB.reasons[i]) == "No nonlinear stage up to 'ATT'.");
        CHECK(reasons.at(stages[0].dr2_dB.reasons[i]) == "No nonlinear stage up to 'ATT'.");
    }
}

TEST_CASE("figures of merit need the mode's SNR bandwidth", "[rf_budget][cascade][figures]") {
    RfBudgetReasonTable reasons;
    const std::size_t points = 2;
    const RfBudgetStageResponse amplifier = responseOf("LNA", flat(points, 20.0), flat(points, 3.0),
                                                       flat(points, 20.0), -1, flat(points, 40.0));

    const auto stages = cascadeRfBudgetPath({{&amplifier, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 1);
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(std::isnan(stages[0].noise_floor_dBm.values[i]));
        CHECK(std::isnan(stages[0].mds_dBm.values[i]));
        CHECK(std::isnan(stages[0].sfdr_dB.values[i]));
        CHECK(std::isnan(stages[0].dr2_dB.values[i]));
        CHECK(std::isnan(stages[0].dr3_dB.values[i]));
        CHECK(stages[0].oip3_out_dBm.values[i] == Approx(20.0).margin(kMargin));
        CHECK(stages[0].p1db_out_dBm.values[i] ==
              Approx(NonlinearModel::outputLevelForCompression_dBm(20.0, 1.0)).margin(kMargin));
        CHECK(reasons.at(stages[0].mds_dBm.reasons[i]) ==
              "Mode 'Band 1' has no SNR bandwidth; MDS and dynamic range are not predicted.");
    }
}

TEST_CASE("figure summary uses finite in-band points of the last stage",
          "[rf_budget][cascade][figures]") {
    RfBudgetCascade cascade;
    cascade.frequencies_Hz = {1.0e9, 1.5e9, 2.5e9};
    RfBudgetStageResult stage;
    stage.mds_dBm = series({-100.0, -90.0, -80.0});
    stage.sfdr_dB = series({70.0, 60.0, 50.0});
    stage.oip3_out_dBm = series({20.0, 25.0, 30.0});
    cascade.stages.push_back(std::move(stage));

    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, config);
    REQUIRE(figures.mds_dBm.minimum.has_value());
    REQUIRE(figures.mds_dBm.maximum.has_value());
    CHECK(*figures.mds_dBm.minimum == Approx(-100.0));
    CHECK(*figures.mds_dBm.maximum == Approx(-90.0));
    REQUIRE(figures.sfdr_dB.minimum.has_value());
    REQUIRE(figures.sfdr_dB.maximum.has_value());
    CHECK(*figures.sfdr_dB.minimum == Approx(60.0));
    CHECK(*figures.sfdr_dB.maximum == Approx(70.0));
    REQUIRE(figures.oip3_out_dBm.minimum.has_value());
    CHECK(*figures.oip3_out_dBm.minimum == Approx(20.0));
    CHECK(*figures.oip3_out_dBm.maximum == Approx(25.0));
    CHECK_FALSE(figures.dr2_dB.minimum.has_value());
}

TEST_CASE("figure summary reports gain ripple as the in-band peak-to-peak",
          "[rf_budget][cascade][figures]") {
    RfBudgetCascade cascade;
    cascade.frequencies_Hz = {1.0e9, 1.5e9, 2.5e9};
    RfBudgetStageResult stage;
    stage.cumulative_gain_dB = series({10.0, 13.0, 20.0});
    cascade.stages.push_back(std::move(stage));

    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, config);
    REQUIRE(figures.gain_ripple_dB.has_value());
    CHECK(*figures.gain_ripple_dB == Approx(3.0));

    // A band with one in-band point has no ripple to report.
    config.band_stop_Hz = 1.2e9;
    const RfBudgetOutputFigures single = summarizeRfBudgetFigures(cascade, config);
    CHECK_FALSE(single.gain_ripple_dB.has_value());
}

TEST_CASE("two conversions produce two IF planes with the right totals",
          "[rf_budget][cascade][mixer]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("MIX1", "mixer",
                                       {{"lo_freq_Hz", 9.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"image_rejection_dB", 200.0},
                                        {"sideband", 0}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(
        idealStage("IFA1", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX1")}));
    budget.stages.push_back(idealStage("MIX2", "mixer",
                                       {{"lo_freq_Hz", 1.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"image_rejection_dB", 200.0},
                                        {"sideband", 1}},
                                       {fromStage("IFA1")}));
    budget.stages.push_back(
        idealStage("IFA2", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX2")}));
    budget.outputs.push_back({"IF2", "IFA2", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "RF", bandConfigAt(10.0e9, 11.0e9)));
    requirements.next_mode_id = 2;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const auto &mode = modeById(evaluation, 1);
    REQUIRE(mode.cascades.size() == 1);
    const RfBudgetCascade &cascade = mode.cascades[0];
    REQUIRE(cascade.stages.size() == 5);
    CHECK(cascade.stages[0].plane == 0);
    CHECK(cascade.stages[1].plane == 0);
    CHECK(cascade.stages[2].plane == 1);
    CHECK(cascade.stages[3].plane == 1);
    CHECK(cascade.stages[4].plane == 2);

    const std::vector<double> gains{20.0, -6.0, 20.0, -6.0, 20.0};
    const std::vector<double> nfs{3.0, 10.0, 3.0, 10.0, 3.0};
    const double expected_nf = friisNoiseFigure_dB(gains, nfs);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(cascade.stages.back().cumulative_gain_dB.values[i] == Approx(48.0).margin(kMargin));
        // At 10.5 GHz the first IF is 1.5 GHz, exactly MIX2's LO: wanted and image coincide, so
        // MIX2's image noise is unavailable instead of holding a fallback approximation.
        const double if1_Hz = std::abs(cascade.frequencies_Hz[i] - 9.0e9);
        if (std::abs(if1_Hz - 1.5e9) < 1.0) {
            CHECK(std::isnan(cascade.stages.back().cumulative_nf_dB.values[i]));
            CHECK(cascade.stages.back().cumulative_nf_dB.reasons[i] != 0);
        } else {
            CHECK(cascade.stages.back().cumulative_nf_dB.values[i] ==
                  Approx(expected_nf).margin(1e-9));
        }
    }

    // Plane frequencies trace the two conversions.
    const RfBudgetStageResult *ifa1 = findStage(cascade, "IFA1");
    const RfBudgetStageResult *mix2 = findStage(cascade, "MIX2");
    const RfBudgetStageResult *ifa2 = findStage(cascade, "IFA2");
    REQUIRE(ifa1 != nullptr);
    REQUIRE(mix2 != nullptr);
    REQUIRE(ifa2 != nullptr);
    CHECK(ifa1->input_frequency_Hz.values[0] == Approx(1.0e9).margin(1.0));
    CHECK(mix2->input_frequency_Hz.values[0] == Approx(1.0e9).margin(1.0));
    CHECK(ifa2->input_frequency_Hz.values[0] == Approx(0.5e9).margin(1.0));
    CHECK(mix2->image_frequency_Hz.values[0] == Approx(2.0e9).margin(1.0));

    // An IF1 readout at its LO crossing is unavailable; adding the IF1 output must not change
    // the IF2 model (both have the same unavailable LO-crossing point and the same other points).
    budget.modes[0].overrides["MIX1"]["lo_freq_Hz"] = 10.0e9;
    const auto without_if1 = evaluateRfBudget(budget, requirements, library);
    budget.outputs.push_back({"IF1", "IFA1", 0});
    const auto with_if1 = evaluateRfBudget(budget, requirements, library);
    const auto &with_outputs = modeById(with_if1, 1).cascades;
    REQUIRE(with_outputs.size() == 2);
    REQUIRE(with_outputs[0].output == "IF1");
    REQUIRE(with_outputs[1].output == "IF2");
    CHECK(std::isnan(with_outputs[0].stages.back().cumulative_nf_dB.values.front()));
    const auto &with_nf = with_outputs[1].stages.back().cumulative_nf_dB.values;
    const auto &without_nf =
        modeById(without_if1, 1).cascades.at(0).stages.back().cumulative_nf_dB.values;
    REQUIRE(with_nf.size() == without_nf.size());
    for (std::size_t i = 0; i < with_nf.size(); ++i) {
        if (std::isnan(without_nf[i])) {
            CHECK(std::isnan(with_nf[i]));
        } else {
            CHECK(with_nf[i] == Approx(without_nf[i]).margin(kMargin));
        }
    }
}

TEST_CASE("a stage after the mixer is evaluated on the converted plane",
          "[rf_budget][cascade][mixer]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 9.0e9},
                                        {"conv_gain_dB", 0.0},
                                        {"nf_dB", 10.0},
                                        {"image_rejection_dB", 200.0},
                                        {"sideband", 0}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(idealStage(
        "IF_BPF", "filter", {{"filter_type", 2}, {"fc_low_Hz", 1.25e9}, {"fc_high_Hz", 1.35e9}},
        {fromStage("MIX")}));
    budget.outputs.push_back({"IF", "IF_BPF", 0});
    budget.modes.push_back(emptyRecord(1));

    // 10.0, 10.1, 10.2, 10.3, 10.4 GHz convert to 1.0..1.4 GHz; only 10.3 GHz lands in the BPF.
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "RF", bandConfigAt(10.0e9, 10.4e9)));
    requirements.next_mode_id = 2;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const auto &mode = modeById(evaluation, 1);
    REQUIRE(mode.cascades.size() == 1);
    const RfBudgetCascade &cascade = mode.cascades[0];
    REQUIRE(cascade.stages.size() == 3);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        const double gain = cascade.stages.back().gain_dB.values[i];
        if (i == 3) {
            CHECK(gain == Approx(0.0).margin(kMargin));
        } else {
            CHECK(gain == -kInf);
        }
    }
}

TEST_CASE("a same-frequency chain keeps the RF plane and no image term",
          "[rf_budget][cascade][mixer]") {
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    const auto &cascade = modeById(evaluation, 1).cascades.at(0);
    REQUIRE(cascade.stages.size() == 2);
    for (const RfBudgetStageResult &stage : cascade.stages) {
        CHECK(stage.plane == 0);
        CHECK_FALSE(stage.is_mixer);
        for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
            CHECK(stage.input_frequency_Hz.values[i] ==
                  Approx(cascade.frequencies_Hz[i]).margin(1e-9));
            CHECK(std::isnan(stage.image_frequency_Hz.values[i]));
            CHECK(std::isnan(stage.image_noise_dB.values[i]));
        }
    }
    const double expected_nf = friisNoiseFigure_dB({20.0, -6.0}, {3.0, 6.0});
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i)
        CHECK(cascade.stages.back().cumulative_nf_dB.values[i] == Approx(expected_nf).margin(1e-9));
}

TEST_CASE("an ADC stage contributes its internal noise and caps the cascade SNR",
          "[rf_budget][cascade][adc]") {
    // A 20 dB / NF 3 dB amplifier into an ADC with NSD noise (-155 dBm/Hz by default). The band
    // sits inside the first Nyquist zone; the D = 2 ideal decimation filter keeps one real
    // image and rejects the conjugate, so the ADC stage gain is half power (-3.01 dB). Its own
    // factor enters Friis with G_before = 100, and the other 39 preimages across the source's
    // ±20 GHz default span fold into the surviving output bin.
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("ADC", "adc", {}, {fromStage("LNA")}));
    budget.outputs.push_back({"IF", "ADC", 0});
    budget.modes.push_back(emptyRecord(1));

    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Low band", bandConfigAt(0.1e9, 0.2e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.modes[0].config->snr = ReceiverSNRLimit{90.0, 1.0e6};
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.stages.size() == 2);
    CHECK(cascade.stages.back().stage == "ADC");

    // ADC NF: F = 1 + nsd_lin/kT with nsd = -155 dBm/Hz; gain is half power. The folded
    // preimage term through the LNA is 39 * F_lna (one surviving image, offset weights).
    const double nsd_lin = 0.001 * std::pow(10.0, -155.0 / 10.0);
    const double adc_nf = 10.0 * std::log10(1.0 + nsd_lin / (k * T));
    const double adc_gain = 10.0 * std::log10(0.5);
    const double f_lna = std::pow(10.0, 3.0 / 10.0);
    const double fold_term = 39.0 * f_lna;
    const double total_nf =
        10.0 * std::log10(f_lna + (std::pow(10.0, adc_nf / 10.0) - 1.0) / 100.0 + fold_term);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        const RfBudgetStageResult &adc = cascade.stages.back();
        CHECK(adc.gain_dB.values[i] == Approx(adc_gain).margin(1e-6));
        CHECK(adc.nf_dB.values[i] == Approx(adc_nf).margin(1e-6));
        CHECK(adc.nyquist_zone.values[i] == 1.0);
        CHECK(adc.spectral_inversion.values[i] == 0.0);
        CHECK(adc.alias_collision.values[i] == 0.0);
        CHECK(adc.adc_output_frequency_Hz.values[i] == Approx(cascade.frequencies_Hz[i] - 0.25e9));
        CHECK(adc.fold_noise_dB.values[i] == Approx(10.0 * std::log10(fold_term)).margin(1e-6));
        CHECK(adc.cumulative_nf_dB.values[i] == Approx(total_nf).margin(1e-6));
        CHECK(adc.cumulative_gain_dB.values[i] == Approx(20.0 + adc_gain).margin(1e-6));
        // Without the ADC the cascade NF would be 3 dB; the ADC must degrade it.
        CHECK(adc.cumulative_nf_dB.values[i] > 3.0);
    }

    // The SNR verdict carries the ADC-limited NF: -30 dBm input, kTB at 1 MHz.
    const double snr = -30.0 - (10.0 * std::log10(k * T) + 30.0 + 60.0) - total_nf;
    REQUIRE(cascade.verdict.snr.observed_min.has_value());
    CHECK(*cascade.verdict.snr.observed_min == Approx(snr).margin(0.01));
    CHECK(*cascade.verdict.snr.observed_max == Approx(snr).margin(0.01));
}

TEST_CASE("antenna stage reports its level as EIRP; earlier stages read none",
          "[rf_budget][cascade][antenna]") {
    // Input -30 dBm, amplifier 10 dB, antenna 13 dBi: the antenna's output level IS its EIRP,
    // since the antenna's output tones are already isotropic-equivalent radiated power.
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'AMP' is linear.");
    const std::size_t points = 3;
    const RfBudgetStageResponse amplifier =
        responseOf("AMP", flat(points, 10.0), flat(points, 3.0), flat(points, kInf, linear));
    RfBudgetStageResponse antenna =
        responseOf("ANT", flat(points, 13.0), flat(points, 0.0), flat(points, kInf, linear));
    antenna.is_antenna = true;

    const auto stages =
        cascadeRfBudgetPath({{&amplifier, 0, 0}, {&antenna, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 2);
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(stages[0].level_dBm.values[i] == Approx(-20.0).margin(kMargin));
        CHECK(std::isnan(stages[0].eirp_dBm.values[i]));
        CHECK(stages[0].eirp_dBm.reasons[i] == 0);
        CHECK(stages[0].is_antenna == false);

        CHECK(stages[1].level_dBm.values[i] == Approx(-7.0).margin(kMargin));
        CHECK(stages[1].is_antenna == true);
        CHECK(stages[1].eirp_dBm.values[i] == Approx(-7.0).margin(kMargin));
        CHECK(stages[1].eirp_dBm.reasons[i] == 0);
        // No added noise: the antenna's NF share and cumulative NF follow Friis with F = 1.
        CHECK(stages[1].cumulative_nf_dB.values[i] == Approx(3.0).margin(kMargin));
    }
}

TEST_CASE("without an input level an antenna's EIRP is unavailable",
          "[rf_budget][cascade][antenna]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'ANT' is linear.");
    const std::size_t points = 2;
    RfBudgetStageResponse antenna =
        responseOf("ANT", flat(points, 13.0), flat(points, 0.0), flat(points, kInf, linear));
    antenna.is_antenna = true;

    const auto stages = cascadeRfBudgetPath({{&antenna, 0, 0}}, std::nullopt, "Band 1", reasons);
    REQUIRE(stages.size() == 1);
    for (std::size_t i = 0; i < points; ++i) {
        CHECK(std::isnan(stages[0].eirp_dBm.values[i]));
        CHECK(stages[0].eirp_dBm.reasons[i] != 0); // the no-input-level reason
    }
}
TEST_CASE("RX antenna budget keeps received level out of the EIRP series",
          "[rf_budget][cascade][antenna]") {
    RfBudgetReasonTable reasons;
    const std::uint16_t linear = reasons.add("Stage 'RX ANT' is linear.");
    const RfBudgetStageResponse rx =
        responseOf("RX ANT", flat(2, 5.0), flat(2, 0.0), flat(2, kInf, linear));
    const auto stages = cascadeRfBudgetPath({{&rx, 0, 0}}, -30.0, "Band 1", reasons);
    REQUIRE(stages.size() == 1);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(stages[0].level_dBm.values[i] == Approx(-25.0).margin(kMargin));
        CHECK_FALSE(stages[0].is_antenna);
        CHECK(std::isnan(stages[0].eirp_dBm.values[i]));
        CHECK(stages[0].eirp_dBm.reasons[i] == 0);
    }
}

TEST_CASE("a real budget with an antenna stage carries EIRP through the output figures",
          "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage(
        "AMP", "amplifier",
        {{"gain_dB", 10.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}},
        {fromInput()}));
    budget.stages.push_back(idealStage(
        "ANT", "antenna", {{"gain_dBi", 13.0}, {"feed_loss_dB", 0.0}}, {fromStage("AMP")}));
    budget.outputs.push_back({"TX", "ANT", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});

    ReceiverRequirementsConfig config = bandConfig();
    config.measurement_conditions.input_level_dBm = -30.0;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Band 1", config));
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.stages.size() == 2);
    CHECK(cascade.stages[1].is_antenna);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i)
        CHECK(cascade.stages[1].eirp_dBm.values[i] == Approx(-7.0).margin(kMargin));

    const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, config);
    REQUIRE(figures.eirp_dBm.minimum);
    REQUIRE(figures.eirp_dBm.maximum);
    CHECK(*figures.eirp_dBm.minimum == Approx(-7.0).margin(kMargin));
    CHECK(*figures.eirp_dBm.maximum == Approx(-7.0).margin(kMargin));
}

TEST_CASE("RF budget prediction judges input P1dB from predicted output compression",
          "[rf_budget][cascade][p1db]") {
    ComponentLibrary library;
    RfBudget budget = chainBudget();
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements = requirementSet();
    requirements.modes[0].config->input_p1db_min_dBm = -10.0;
    requirements.modes[0].config->measurement_conditions.p1db =
        ReceiverP1dBTestSettings{-30.0, 10.0, 1.0};
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    const double p1db_out = cascade.stages.back().p1db_out_dBm.values.back();
    const double cumulative_gain = cascade.stages.back().cumulative_gain_dB.values.back();
    REQUIRE(std::isfinite(p1db_out));
    const double expected_input = p1db_out - cumulative_gain;
    CHECK(cascade.verdict.p1db.status == ReceiverRequirementStatus::Pass);
    REQUIRE(cascade.verdict.p1db.observed_min.has_value());
    CHECK(*cascade.verdict.p1db.observed_min == Approx(expected_input).margin(kMargin));

    requirements.modes[0].config->input_p1db_min_dBm = expected_input + 1.0;
    const RfBudgetEvaluation failing = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &failed = failing.modes[0].cascades[0];
    CHECK(failed.verdict.p1db.status == ReceiverRequirementStatus::Fail);
    REQUIRE(failed.failures.size() == 1);
    CHECK(failed.failures[0].metric == "Input P1dB");
    CHECK(failed.failures[0].worst_value == Approx(expected_input).margin(kMargin));

    RfBudget linear;
    linear.point_count = 5;
    linear.stages.push_back(idealStage("ATT", "attenuator", {{"atten_dB", 6.0}}, {fromInput()}));
    linear.outputs.push_back({"RX", "ATT", 0});
    linear.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet linear_requirements = requirementSet();
    linear_requirements.modes[0].config->input_p1db_min_dBm = -10.0;
    linear_requirements.modes[0].config->measurement_conditions.p1db =
        ReceiverP1dBTestSettings{-30.0, 10.0, 1.0};
    const RfBudgetEvaluation linear_evaluation =
        evaluateRfBudget(linear, linear_requirements, library);
    CHECK(linear_evaluation.modes[0].cascades[0].verdict.p1db.status ==
          ReceiverRequirementStatus::Incomplete);
}

TEST_CASE("two conversions propagate each mixer's image noise through the prefix",
          "[rf_budget][cascade][mixer]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("MIX1", "mixer",
                                       {{"lo_freq_Hz", 9.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 0.0},
                                        {"sideband", 1}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(
        idealStage("IFA1", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX1")}));
    budget.stages.push_back(idealStage("MIX2", "mixer",
                                       {{"lo_freq_Hz", 1.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 0.0},
                                        {"sideband", 1}},
                                       {fromStage("IFA1")}));
    budget.stages.push_back(
        idealStage("IFA2", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX2")}));
    budget.outputs.push_back({"IF2", "IFA2", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "X", bandConfigAt(10.0e9, 10.8e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const double f_lna = std::pow(10.0, 3.0 / 10.0);
    const double f_mix = std::pow(10.0, 10.0 / 10.0);
    const double g_lna = 100.0;
    const double g_mix = std::pow(10.0, -6.0 / 10.0);
    const double g_ifa = 100.0;
    // MIX1 sees the LNA's output noise at its image (2*9 - 10 = 8 GHz), referred through the
    // wanted pre-mixer gain: f_lna.
    const double f_before_mix1 = f_lna;
    const double f_after_mix1 = f_before_mix1 + (f_mix - 1.0) / g_lna + f_lna;
    const double f_after_ifa1 = f_after_mix1 + (f_lna - 1.0) / (g_lna * g_mix);
    // MIX2's image on the IF1 plane is 2*1.5 - 1 = 2 GHz. Two RF preimages (9 ± 2 GHz) pass the
    // LNA into MIX1 at that IF1 frequency; MIX1 adds its own noise, IFA1 amplifies both.
    double density_if1_image =
        g_mix * (2.0 * g_lna * f_lna * k * T) + g_mix * k * T * (f_mix - 1.0);
    density_if1_image = g_ifa * density_if1_image + g_ifa * k * T * (f_lna - 1.0);
    const double gain_before_mix2 = g_lna * g_mix * g_ifa;
    const double image_term2 = (density_if1_image / (k * T)) / gain_before_mix2;
    const double f_after_mix2 = f_after_ifa1 + (f_mix - 1.0) / gain_before_mix2 + image_term2;
    const double f_total = f_after_mix2 + (f_lna - 1.0) / (gain_before_mix2 * g_mix);

    const RfBudgetStageResult *mix1 = findStage(cascade, "MIX1");
    const RfBudgetStageResult *mix2 = findStage(cascade, "MIX2");
    const RfBudgetStageResult *ifa2 = findStage(cascade, "IFA2");
    REQUIRE(mix1 != nullptr);
    REQUIRE(mix2 != nullptr);
    REQUIRE(ifa2 != nullptr);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(mix1->image_noise_dB.values[i] == Approx(10.0 * std::log10(f_lna)).margin(1e-6));
        CHECK(mix2->image_noise_dB.values[i] ==
              Approx(10.0 * std::log10(image_term2)).margin(1e-6));
        CHECK(ifa2->cumulative_nf_dB.values[i] == Approx(10.0 * std::log10(f_total)).margin(1e-6));
    }
}

TEST_CASE("multi-conversion image above an earlier LO includes the sum preimage",
          "[rf_budget][cascade][mixer]") {
    RfBudget budget;
    budget.point_count = 2;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("MIX1", "mixer",
                                       {{"lo_freq_Hz", 1.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 0.0},
                                        {"sideband", 1}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(
        idealStage("IFA1", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX1")}));
    budget.stages.push_back(idealStage("MIX2", "mixer",
                                       {{"lo_freq_Hz", 3.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 0.0},
                                        {"sideband", 1}},
                                       {fromStage("IFA1")}));
    budget.stages.push_back(
        idealStage("IFA2", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX2")}));
    budget.outputs.push_back({"IF2", "IFA2", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "X", bandConfigAt(5.0e9, 5.1e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *mix2 = findStage(cascade, "MIX2");
    const RfBudgetStageResult *ifa2 = findStage(cascade, "IFA2");
    REQUIRE(mix2 != nullptr);
    REQUIRE(ifa2 != nullptr);
    const double f_lna = std::pow(10.0, 0.3);
    const double f_mix = std::pow(10.0, 1.0);
    const double g_lna = 100.0;
    const double g_mix = std::pow(10.0, -0.6);
    const double g_ifa = 100.0;
    // MIX1 input is 5 GHz, LO is 1 GHz: wanted IF1 is 4 GHz and IFA1/MIX2 see MIX2's image at
    // 2 GHz on IF1. That image is above MIX1's LO, so MIX1 produces it from both RF preimages:
    // 3 GHz (difference) and 1 GHz (sum). Both carry the LNA's output noise.
    const double f_before_mix1 = f_lna;
    const double f_after_mix1 = f_before_mix1 + (f_mix - 1.0) / g_lna + f_lna;
    const double f_after_ifa1 = f_after_mix1 + (f_lna - 1.0) / (g_lna * g_mix);
    double density_if1_image =
        g_mix * (2.0 * g_lna * f_lna * k * T) + g_mix * k * T * (f_mix - 1.0);
    density_if1_image = g_ifa * density_if1_image + g_ifa * k * T * (f_lna - 1.0);
    const double gain_before_mix2 = g_lna * g_mix * g_ifa;
    const double image_term2 = (density_if1_image / (k * T)) / gain_before_mix2;
    const double f_after_mix2 = f_after_ifa1 + (f_mix - 1.0) / gain_before_mix2 + image_term2;
    const double f_total = f_after_mix2 + (f_lna - 1.0) / (gain_before_mix2 * g_mix);

    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(mix2->image_noise_dB.values[i] ==
              Approx(10.0 * std::log10(image_term2)).margin(1e-6));
        CHECK(mix2->image_noise_dB.values[i] > 6.1);
        CHECK(ifa2->cumulative_nf_dB.values[i] == Approx(10.0 * std::log10(f_total)).margin(1e-6));
    }
}

TEST_CASE("a combiner follows its lowest wired input port and warns about the rest",
          "[rf_budget][cascade][combiner]") {
    RfBudget budget;
    budget.point_count = 2;
    budget.stages.push_back(idealStage("SPLIT", "splitter", {}, {fromInput()}));
    // Stage order and splitter port order both reach A1 (COMB input 1) first, but COMB input 0
    // (A2) is the lowest wired input and must win regardless of traversal order.
    budget.stages.push_back(idealStage("A1", "amplifier", {{"gain_dB", 10.0}, {"nf_dB", 3.0}},
                                       {fromStage("SPLIT", 0)}));
    budget.stages.push_back(idealStage("A2", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}},
                                       {fromStage("SPLIT", 1)}));
    budget.stages.push_back(
        idealStage("COMB", "combiner", {}, {fromStage("A2", 0), fromStage("A1", 0)}));
    budget.outputs.push_back({"RX", "COMB", 0});
    budget.modes.push_back(emptyRecord(1));

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    const auto &mode = modeById(evaluation, 1);
    REQUIRE(mode.cascades.size() == 1);
    const RfBudgetCascade &cascade = mode.cascades[0];
    CHECK(stageNames(cascade) == std::vector<std::string>{"SPLIT", "A2", "COMB"});
    const double split_gain = 10.0 * std::log10(0.5);
    const double comb_gain = 10.0 * std::log10(0.5);
    const double comb_nf = 10.0 * std::log10(2.0);
    const RfBudgetStageResult *comb = findStage(cascade, "COMB");
    REQUIRE(comb != nullptr);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(comb->gain_dB.values[i] == Approx(comb_gain).margin(1e-6));
        CHECK(comb->nf_dB.values[i] == Approx(comb_nf).margin(1e-6));
        CHECK(comb->cumulative_gain_dB.values[i] ==
              Approx(split_gain + 20.0 + comb_gain).margin(1e-6));
    }
    bool warned = false;
    for (const std::string &warning : cascade.warnings) {
        if (warning.find("Combiner 'COMB'") != std::string::npos &&
            warning.find("input port 0") != std::string::npos &&
            warning.find("excluded") != std::string::npos)
            warned = true;
    }
    CHECK(warned);
}

TEST_CASE("s21_profile drives a budget cascade from its gain table", "[rf_budget][cascade][s21]") {
    RfBudget budget;
    budget.point_count = 3;
    const nlohmann::ordered_json points = nlohmann::ordered_json::array(
        {{{"freq_Hz", 1.0e9}, {"gain_dB", 10.0}}, {{"freq_Hz", 2.0e9}, {"gain_dB", 0.0}}});
    budget.stages.push_back(
        idealStage("PROFILE", "s21_profile", {{"points", points}}, {fromInput()}));
    budget.outputs.push_back({"RX", "PROFILE", 0});
    budget.modes.push_back(emptyRecord(1));

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirementSet(), library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    REQUIRE(cascade.stages.size() == 1);
    const double mid = 20.0 * std::log10(0.5 * (std::pow(10.0, 10.0 / 20.0) + 1.0));
    CHECK(cascade.stages[0].cumulative_gain_dB.values[0] == Approx(10.0).margin(1e-6));
    CHECK(cascade.stages[0].cumulative_gain_dB.values[1] == Approx(mid).margin(1e-6));
    CHECK(cascade.stages[0].cumulative_gain_dB.values[2] == Approx(0.0).margin(1e-6));
}

TEST_CASE("multi-zone ADC folding doubles the prefix noise factor at folded bins",
          "[rf_budget][cascade][adc]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("ADC", "adc",
                                       {{"sample_rate_Hz", 1.0e9},
                                        {"decimation", 1.0},
                                        {"nco_fs_fraction", 0.0},
                                        {"nsd_dBm_per_Hz", -200.0}},
                                       {fromStage("LNA")}));
    budget.outputs.push_back({"IF", "ADC", 0});
    budget.modes.push_back(emptyRecord(1));

    // 0.2..0.9 GHz: 0.5 GHz zone 2, span 0.9 GHz. Every point's two output bins fold the other
    // 39 preimages across the source's ±20 GHz default span.
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Wide", bandConfigAt(0.2e9, 0.9e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *adc = findStage(cascade, "ADC");
    REQUIRE(adc != nullptr);
    const double f_prev = std::pow(10.0, 3.0 / 10.0);
    const double nsd_lin = 0.001 * std::pow(10.0, -200.0 / 10.0);
    const double f_adc = 1.0 + nsd_lin / (k * T);
    const double fold_term = 39.0 * f_prev;
    const double total_f = f_prev + (f_adc - 1.0) / 100.0 + fold_term;
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(adc->nyquist_zone.values[i] ==
              (cascade.frequencies_Hz[i] < 0.5e9 ? Approx(1.0) : Approx(2.0)));
        CHECK(adc->spectral_inversion.values[i] == (cascade.frequencies_Hz[i] < 0.5e9 ? 0.0 : 1.0));
        CHECK(adc->fold_noise_dB.values[i] == Approx(10.0 * std::log10(fold_term)).margin(1e-6));
        CHECK(adc->cumulative_nf_dB.values[i] == Approx(10.0 * std::log10(total_f)).margin(1e-6));
    }
}

TEST_CASE("an ADC before a mixer does not wrap the mixer image into the ADC output band",
          "[rf_budget][cascade][adc][mixer]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("ADC", "adc",
                                       {{"sample_rate_Hz", 1.0e9},
                                        {"decimation", 1.0},
                                        {"nco_fs_fraction", 0.0},
                                        {"nsd_dBm_per_Hz", -200.0}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 0.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 6.0},
                                        {"image_rejection_dB", 0.0},
                                        {"sideband", 0}},
                                       {fromStage("ADC")}));
    budget.outputs.push_back({"IF", "MIX", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Low", bandConfigAt(0.1e9, 0.2e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *adc = findStage(cascade, "ADC");
    const RfBudgetStageResult *mix = findStage(cascade, "MIX");
    REQUIRE(adc != nullptr);
    REQUIRE(mix != nullptr);
    const double f_mix = std::pow(10.0, 6.0 / 10.0);
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        // The mixer image (0.8..0.9 GHz) is outside the ADC output band ±0.5 GHz. No ADC
        // output bin exists there, so the image contributes no noise; it must not wrap to the
        // wanted frequency.
        CHECK(mix->image_frequency_Hz.values[i] > 0.5e9);
        CHECK(mix->image_noise_dB.values[i] == -kInf);
        const double f_prev = std::pow(10.0, adc->cumulative_nf_dB.values[i] / 10.0);
        const double g_prev = std::pow(10.0, adc->cumulative_gain_dB.values[i] / 10.0);
        const double expected = 10.0 * std::log10(f_prev + (f_mix - 1.0) / g_prev);
        CHECK(mix->cumulative_nf_dB.values[i] == Approx(expected).margin(1e-6));
    }
}

TEST_CASE("a mixer after an ADC is evaluated on the signed decimated output plane",
          "[rf_budget][cascade][adc][mixer]") {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("ADC", "adc",
                                       {{"sample_rate_Hz", 1.0e9},
                                        {"decimation", 1.0},
                                        {"nco_fs_fraction", 0.0},
                                        {"nsd_dBm_per_Hz", -200.0}},
                                       {fromInput()}));
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 0.1e9},
                                        {"conv_gain_dB", 0.0},
                                        {"nf_dB", 3.0},
                                        {"image_rejection_dB", 200.0},
                                        {"sideband", 0}},
                                       {fromStage("ADC")}));
    budget.stages.push_back(
        idealStage("AMP", "amplifier", {{"gain_dB", 10.0}, {"nf_dB", 3.0}}, {fromStage("MIX")}));
    budget.outputs.push_back({"IF", "AMP", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "High", bandConfigAt(0.6e9, 0.7e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *adc = findStage(cascade, "ADC");
    const RfBudgetStageResult *mix = findStage(cascade, "MIX");
    const RfBudgetStageResult *amp = findStage(cascade, "AMP");
    REQUIRE(adc != nullptr);
    REQUIRE(mix != nullptr);
    REQUIRE(amp != nullptr);
    REQUIRE(cascade.frequencies_Hz.size() == 3);
    // 0.6, 0.65, 0.7 GHz are zone 2: the ADC outputs -0.4, -0.35, -0.3 GHz.
    const double expected_adc_out[] = {-0.4e9, -0.35e9, -0.3e9};
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        CHECK(adc->adc_output_frequency_Hz.values[i] == Approx(expected_adc_out[i]).margin(1.0));
        CHECK(mix->input_frequency_Hz.values[i] == Approx(expected_adc_out[i]).margin(1.0));
        CHECK(std::abs(amp->input_frequency_Hz.values[i]) ==
              Approx(std::abs(expected_adc_out[i] - 0.1e9)).margin(1.0));
    }
}

TEST_CASE("ADC alias collisions are flagged and warned", "[rf_budget][cascade][adc]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("ADC", "adc",
                                       {{"sample_rate_Hz", 1.0e9},
                                        {"decimation", 1.0},
                                        {"nco_fs_fraction", 0.0},
                                        {"nsd_dBm_per_Hz", -200.0}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "ADC", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Aliasing", bandConfigAt(0.1e9, 0.9e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *adc = findStage(cascade, "ADC");
    REQUIRE(adc != nullptr);
    REQUIRE(cascade.frequencies_Hz.size() == 5);
    // 0.1/0.9, 0.3/0.7 share output bins; 0.5's two real images coincide on itself.
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i)
        CHECK(adc->alias_collision.values[i] == 1.0);
    std::vector<std::string> adc_warnings;
    for (const std::string &warning : cascade.warnings) {
        if (warning.find("ADC 'ADC'") != std::string::npos)
            adc_warnings.push_back(warning);
    }
    REQUIRE(adc_warnings.size() == 3);
    CHECK(adc_warnings[0].find("2 evaluated frequencies alias to a shared output frequency") !=
          std::string::npos);
    CHECK(adc_warnings[0].find("100 MHz and 900 MHz -> 100 MHz") != std::string::npos);
    CHECK(adc_warnings[1].find("300 MHz and 700 MHz -> 300 MHz") != std::string::npos);
    CHECK(adc_warnings[2].find("500 MHz and its conjugate image coincide") != std::string::npos);
}

namespace {

// Drive the live ADC model with the budget's own comb: kT at every grid bin and a full-scale
// tone at one point, returning the tone's output-to-input power gain and the summed output
// noise density at the distinct bins its surviving images land in.
struct LiveAdcProbe {
    double gain = 0.0;
    double noise_sum_W_per_Hz = 0.0;
};

LiveAdcProbe probeAdc(const nlohmann::ordered_json &params, const std::vector<double> &grid_Hz,
                      double tone_Hz, double tone_dBm, double input_noise_factor = 1.0) {
    NodeGraphEngine graph;
    AdcEngine adc(1, graph);
    adc.setFs_Hz(params.value("sample_rate_Hz", 1.0e9));
    adc.setNsd_dBm_per_Hz(params.value("nsd_dBm_per_Hz", -155.0));
    adc.setDecimation(params.value("decimation", 2.0));
    adc.setDecimationFilterEnabled(params.value("decimation_filter", false));
    adc.setDecimationStopband_dB(params.value("decimation_stopband_dB", 60.0));
    adc.setDecimationTransition_Hz(params.value("decimation_transition_Hz", 0.0));
    adc.setNcoFsFraction(params.value("nco_fs_fraction", 0.25));
    adc.setFullScale_dBm(params.value("full_scale_dBm", 10.0));
    adc.setEnob(params.value("enob", 0.0));
    adc.setApertureJitter_fs(params.value("aperture_jitter_fs", 0.0));

    Spectrum in;
    in.frequencies = grid_Hz;
    in.noise_W.assign(grid_Hz.size(), input_noise_factor * k * T);
    in.noise_added_W.assign(grid_Hz.size(), 0.0);
    in.noise_total_W = in.noise_W;
    in.phase_deg.assign(grid_Hz.size(), 0.0);
    in.tones.push_back({tone_Hz, tone_dBm, 0.0});
    in.bumpGeneration();
    adc.node().inputs[0] = &in;
    adc.update(0.0);
    const Spectrum &out = adc.node().outputs[0];

    LiveAdcProbe probe;
    double tone_out_W = 0.0;
    std::vector<std::size_t> bins;
    for (const auto &tone : out.tones) {
        tone_out_W += 0.001 * std::pow(10.0, tone.power_dBm / 10.0);
        if (out.frequencies.empty())
            continue;
        const auto nearest = std::min_element(
            out.frequencies.begin(), out.frequencies.end(), [&](double a, double b) {
                return std::abs(a - tone.freq_Hz) < std::abs(b - tone.freq_Hz);
            });
        const std::size_t index = static_cast<std::size_t>(nearest - out.frequencies.begin());
        if (std::find(bins.begin(), bins.end(), index) == bins.end())
            bins.push_back(index);
    }
    probe.gain = tone_out_W / (0.001 * std::pow(10.0, tone_dBm / 10.0));
    for (const std::size_t index : bins) {
        if (index < out.noise_total_W.size())
            probe.noise_sum_W_per_Hz += out.noise_total_W[index];
    }
    return probe;
}

} // namespace

TEST_CASE("RF budget ADC predictions match the live ADC over multiple zones",
          "[rf_budget][cascade][adc][validation]") {
    struct Case {
        nlohmann::ordered_json params;
        double start_Hz;
        double stop_Hz;
        int points;
        double tone_dBm;
        double min_f_Hz;
        double max_f_Hz;
    };
    const std::vector<Case> cases = {
        {{{"sample_rate_Hz", 1.0e9},
          {"decimation", 1.0},
          {"nco_fs_fraction", 0.0},
          {"nsd_dBm_per_Hz", -150.0},
          {"full_scale_dBm", 10.0},
          {"enob", 12.0}},
         0.2e9,
         0.8e9,
         101,
         -10.0,
         0.25e9,
         0.75e9},
        {{{"sample_rate_Hz", 1.0e9},
          {"decimation", 2.0},
          {"nco_fs_fraction", 0.25},
          {"nsd_dBm_per_Hz", -150.0},
          {"full_scale_dBm", 10.0},
          {"enob", 10.0},
          {"aperture_jitter_fs", 100.0}},
         0.1e9,
         0.4e9,
         61,
         10.0,
         0.1e9,
         0.4e9},
    };
    // The live circuit's source builds the default ±20 GHz grid; the budget folds the same
    // full span, not just the evaluated band.
    std::vector<double> live_grid;
    buildDefaultFrequencyGrid(live_grid);
    for (const Case &c : cases) {
        RfBudget budget;
        budget.point_count = c.points;
        budget.stages.push_back(idealStage("ADC", "adc", c.params, {fromInput()}));
        budget.outputs.push_back({"IF", "ADC", 0});
        budget.modes.push_back(emptyRecord(1));
        ReceiverRequirementsSet requirements;
        requirements.modes.push_back(
            requirementMode(1, "Band", bandConfigAt(c.start_Hz, c.stop_Hz)));
        requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
        requirements.next_mode_id = 2;
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
        const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
        REQUIRE(cascade.stages.size() == 1);
        const RfBudgetStageResult &adc = cascade.stages[0];
        double compared = 0.0;
        for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
            const double f_Hz = cascade.frequencies_Hz[i];
            if (f_Hz < c.min_f_Hz || f_Hz > c.max_f_Hz)
                continue;
            // At an exact Fs/2 pole the live ADC's two real images coincide on one output bin
            // (flagged as a collision), so the power-sum convention does not apply.
            if (std::abs(f_Hz - 0.5e9) < 0.02e9)
                continue;
            const LiveAdcProbe live = probeAdc(c.params, live_grid, f_Hz, c.tone_dBm);
            const double gain = std::pow(10.0, adc.gain_dB.values[i] / 10.0);
            const double noise_factor = std::pow(10.0, adc.cumulative_nf_dB.values[i] / 10.0);
            CHECK(live.gain == Approx(gain).epsilon(1e-4));
            CHECK(live.noise_sum_W_per_Hz == Approx(noise_factor * gain * k * T).epsilon(1e-4));
            compared += 1.0;
        }
        CHECK(compared > 20.0);
    }
}

TEST_CASE("RF budget ADC fold noise matches a live LNA+ADC on the default source grid",
          "[rf_budget][cascade][adc][validation]") {
    const nlohmann::ordered_json adc_params = {
        {"sample_rate_Hz", 1.0e9},  {"decimation", 1.0},      {"nco_fs_fraction", 0.0},
        {"nsd_dBm_per_Hz", -200.0}, {"full_scale_dBm", 10.0}, {"enob", 0.0}};
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("ADC", "adc", adc_params, {fromStage("LNA")}));
    budget.outputs.push_back({"IF", "ADC", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Low", bandConfigAt(0.1e9, 0.2e9)));
    requirements.modes[0].config->measurement_conditions.input_level_dBm = -30.0;
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const RfBudgetCascade &cascade = modeById(evaluation, 1).cascades[0];
    const RfBudgetStageResult *adc = findStage(cascade, "ADC");
    REQUIRE(adc != nullptr);

    std::vector<double> live_grid;
    buildDefaultFrequencyGrid(live_grid);
    const double lna_gain = 100.0;
    const double lna_f = std::pow(10.0, 3.0 / 10.0);
    const double lna_noise_factor = lna_gain * lna_f;
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        const double f_Hz = cascade.frequencies_Hz[i];
        const LiveAdcProbe live = probeAdc(adc_params, live_grid, f_Hz, -10.0, lna_noise_factor);
        const double adc_gain = std::pow(10.0, adc->gain_dB.values[i] / 10.0);
        const double total_gain = lna_gain * adc_gain;
        const double noise_factor = std::pow(10.0, adc->cumulative_nf_dB.values[i] / 10.0);
        CHECK(live.gain == Approx(adc_gain).epsilon(1e-4));
        CHECK(live.noise_sum_W_per_Hz == Approx(noise_factor * total_gain * k * T).epsilon(1e-4));
    }
    // The reviewer's D = 1 zone-1 probe: F_lna 1.995 plus 39 folded mirror-zone preimages
    // through the 20 dB LNA gives 19.02 dB, not the band-limited 3.00 dB.
    const double expected_nf = 10.0 * std::log10(40.0 * lna_f);
    CHECK(adc->cumulative_nf_dB.values[1] == Approx(expected_nf).margin(0.01));
}

TEST_CASE("budget reports a mixer's first in-band spur from frequency_plan",
          "[rf_budget][cascade][mixer][spur]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 1.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 0.0},
                                        {"spur_mode", true},
                                        {"spur_order_limit", 3},
                                        {"sideband", 0}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "MIX", 0});
    budget.modes.push_back(emptyRecord(1));
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Mixer band", bandConfigAt(1.5e9, 2.5e9)));
    requirements.next_mode_id = 2;

    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    const auto &cascade = modeById(evaluation, 1).cascades.at(0);
    const RfBudgetStageResult *mix = findStage(cascade, "MIX");
    REQUIRE(mix != nullptr);
    CHECK(mix->is_mixer);
    CHECK(mix->spur_mode);
    CHECK(mix->spur_order_limit == 3);
    CHECK(mix->spur_report_available);
    CHECK(mix->has_in_band_spur);
    // The 2x1 difference response lands at IF 0.5 GHz for RF 1.5 GHz and again for RF 2.5 GHz.
    CHECK(mix->in_band_spur_count == 2);
    CHECK(mix->first_spur_order == 3);
    CHECK(mix->first_spur_lo_multiple == 2);
    CHECK(mix->first_spur_rf_multiple == 1);
    CHECK(mix->first_spur_rf_Hz == Approx(1.5e9).margin(1.0));
    CHECK(mix->first_spur_if_Hz == Approx(0.5e9).margin(1.0));
    CHECK(mix->first_spur_kind == "Spur");

    frequency_plan::ConversionPlan plan;
    plan.rf_band = {1.5e9, 2.5e9};
    plan.lo_Hz = 1.0e9;
    plan.side = frequency_plan::ConversionSide::LowSide;
    plan.if_band = {0.5e9, 1.5e9};
    const auto analysis = frequency_plan::analyzeConversion(plan, 3);
    REQUIRE(analysis.valid);
    CHECK(analysis.has_spurious);
    CHECK(mix->spur_summary == analysis.summary);
    CHECK(mix->spur_summary.find("2 spurious responses in band") != std::string::npos);
    CHECK(mix->spur_summary.find("first: order 3") != std::string::npos);
    CHECK(mix->spur_summary.find("1500.000") != std::string::npos);
}

TEST_CASE("budget mixer spur report is off without spur mode and refuses a wrong-side band",
          "[rf_budget][cascade][mixer][spur]") {
    const auto make_budget = [](bool spur_mode, int sideband) {
        RfBudget budget;
        budget.point_count = 5;
        budget.stages.push_back(idealStage("MIX", "mixer",
                                           {{"lo_freq_Hz", 1.0e9},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", 0.0},
                                            {"spur_mode", spur_mode},
                                            {"spur_order_limit", 3},
                                            {"sideband", sideband}},
                                           {fromInput()}));
        budget.outputs.push_back({"IF", "MIX", 0});
        budget.modes.push_back(emptyRecord(1));
        return budget;
    };
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(requirementMode(1, "Mixer band", bandConfigAt(1.5e9, 2.5e9)));
    requirements.next_mode_id = 2;
    ComponentLibrary library;

    const auto off = evaluateRfBudget(make_budget(false, 0), requirements, library);
    const RfBudgetStageResult *off_mix = findStage(modeById(off, 1).cascades.at(0), "MIX");
    REQUIRE(off_mix != nullptr);
    CHECK_FALSE(off_mix->spur_mode);
    CHECK_FALSE(off_mix->spur_report_available);
    CHECK_FALSE(off_mix->has_in_band_spur);
    CHECK(off_mix->in_band_spur_count == 0);
    CHECK(off_mix->spur_summary.empty());

    const auto wrong_side = evaluateRfBudget(make_budget(true, 1), requirements, library);
    const RfBudgetStageResult *wrong_mix = findStage(modeById(wrong_side, 1).cascades.at(0), "MIX");
    REQUIRE(wrong_mix != nullptr);
    CHECK(wrong_mix->spur_mode);
    CHECK_FALSE(wrong_mix->spur_report_available);
    CHECK_FALSE(wrong_mix->has_in_band_spur);
    CHECK(wrong_mix->spur_summary ==
          "Spur analysis unavailable: High-side conversion needs the RF band below the LO");
}

TEST_CASE("a numeric per-mode override controls a mixer's spur mode",
          "[rf_budget][cascade][mixer][spur]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 1.0e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 0.0},
                                        {"spur_mode", true},
                                        {"spur_order_limit", 3},
                                        {"sideband", 0}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "MIX", 0});
    // Mode overrides are numeric; spur_mode uses 0 (off) or 1 (on).
    budget.modes.push_back(RfBudgetModeRecord{1, {{"MIX", {{"spur_mode", 0.0}}}}});
    budget.modes.push_back(RfBudgetModeRecord{2, {{"MIX", {{"spur_mode", 1.0}}}}});
    CHECK_FALSE(validateRfBudget(budget).has_value());

    ReceiverRequirementsSet requirements;
    for (std::uint32_t id : {1u, 2u})
        requirements.modes.push_back(
            requirementMode(id, "Mixer band " + std::to_string(id), bandConfigAt(1.5e9, 2.5e9)));
    requirements.next_mode_id = 3;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);

    const RfBudgetStageResult *disabled = findStage(modeById(evaluation, 1).cascades.at(0), "MIX");
    REQUIRE(disabled != nullptr);
    CHECK_FALSE(disabled->spur_mode);
    CHECK_FALSE(disabled->spur_report_available);
    CHECK_FALSE(disabled->has_in_band_spur);
    CHECK(disabled->spur_summary.empty());

    const RfBudgetStageResult *enabled = findStage(modeById(evaluation, 2).cascades.at(0), "MIX");
    REQUIRE(enabled != nullptr);
    CHECK(enabled->spur_mode);
    CHECK(enabled->spur_report_available);
    CHECK(enabled->has_in_band_spur);
    CHECK(enabled->first_spur_order == 3);
}

TEST_CASE("budget reports analytic phase-noise SNR and reciprocal mixing per output",
          "[rf_budget][cascade][mixer][phase_noise]") {
    auto make_budget = [] {
        RfBudget budget;
        budget.point_count = 5;
        budget.stages.push_back(
            idealStage("AMP", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
        budget.stages.push_back(idealStage("MIX", "mixer",
                                           {{"lo_freq_Hz", 2.5e9},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", 0.0},
                                            {"phase_noise_mask",
                                             {{{"offset_Hz", 1e3}, {"level_dBcPerHz", -100.0}},
                                              {{"offset_Hz", 1e6}, {"level_dBcPerHz", -100.0}}}},
                                            {"phase_noise_low_Hz", 1e3},
                                            {"phase_noise_high_Hz", 1e6}},
                                           {fromStage("AMP")}));
        budget.outputs.push_back({"IF", "MIX", 0});
        budget.modes.push_back(emptyRecord(1));
        budget.blockers.push_back({1e6, -20.0});
        return budget;
    };
    auto make_requirements = [](bool with_bandwidth) {
        ReceiverRequirementsSet requirements;
        ReceiverRequirementsConfig config = bandConfig();
        if (with_bandwidth)
            config.snr = ReceiverSNRLimit{10.0, 1e6};
        requirements.modes.push_back(requirementMode(1, "Mixer band", config));
        requirements.next_mode_id = 2;
        return requirements;
    };
    const double expected_snr = -10.0 * std::log10(2.0 * 1e-10 * (1e6 - 1e3));

    SECTION("one blocker and a flat mask") {
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(make_budget(), make_requirements(true), library);
        const auto &cascade = modeById(evaluation, 1).cascades.at(0);
        const RfBudgetStageResult *amp = findStage(cascade, "AMP");
        const RfBudgetStageResult *mix = findStage(cascade, "MIX");
        REQUIRE(amp != nullptr);
        REQUIRE(mix != nullptr);
        CHECK_FALSE(amp->has_phase_noise_profile);
        CHECK(mix->has_phase_noise_profile);
        REQUIRE(mix->phase_noise_snr_dB.values.size() == 5);
        REQUIRE(mix->reciprocal_mixing_floor_dBm.values.size() == 5);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(std::isnan(amp->phase_noise_snr_dB.values[i]));
            CHECK(std::isnan(amp->reciprocal_mixing_floor_dBm.values[i]));
            CHECK(evaluation.reasons.at(amp->phase_noise_snr_dB.reasons[i]) ==
                  "No mixer on this path has an LO phase-noise profile.");
            CHECK(mix->phase_noise_snr_dB.values[i] == Approx(expected_snr).margin(1e-9));
            // -20 dBm blocker + 14 dB cumulative gain - 100 dBc/Hz + 10log10(1 MHz).
            CHECK(mix->reciprocal_mixing_floor_dBm.values[i] == Approx(-46.0).margin(1e-9));
            CHECK(mix->phase_noise_snr_dB.reasons[i] == 0);
            CHECK(mix->reciprocal_mixing_floor_dBm.reasons[i] == 0);
        }
        const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, bandConfig());
        REQUIRE(figures.phase_noise_snr_dB.minimum.has_value());
        CHECK(*figures.phase_noise_snr_dB.minimum == Approx(expected_snr).margin(1e-9));
        CHECK(*figures.phase_noise_snr_dB.maximum == Approx(expected_snr).margin(1e-9));
        REQUIRE(figures.reciprocal_mixing_floor_dBm.minimum.has_value());
        CHECK(*figures.reciprocal_mixing_floor_dBm.minimum == Approx(-46.0).margin(1e-9));
        CHECK(*figures.reciprocal_mixing_floor_dBm.maximum == Approx(-46.0).margin(1e-9));
    }

    SECTION("two blockers add in linear power") {
        RfBudget budget = make_budget();
        budget.blockers.push_back({2e6, -20.0});
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(budget, make_requirements(true), library);
        const RfBudgetStageResult *mix = findStage(modeById(evaluation, 1).cascades.at(0), "MIX");
        REQUIRE(mix != nullptr);
        const double expected_floor = -46.0 + 10.0 * std::log10(2.0);
        for (double value : mix->reciprocal_mixing_floor_dBm.values)
            CHECK(value == Approx(expected_floor).margin(1e-9));
    }

    SECTION("no blockers leaves reciprocal mixing unavailable but SNR available") {
        RfBudget budget = make_budget();
        budget.blockers.clear();
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(budget, make_requirements(true), library);
        const RfBudgetStageResult *mix = findStage(modeById(evaluation, 1).cascades.at(0), "MIX");
        REQUIRE(mix != nullptr);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(std::isnan(mix->reciprocal_mixing_floor_dBm.values[i]));
            CHECK(evaluation.reasons.at(mix->reciprocal_mixing_floor_dBm.reasons[i]) ==
                  "The budget has no phase-noise blockers.");
            CHECK(mix->phase_noise_snr_dB.values[i] == Approx(expected_snr).margin(1e-9));
        }
    }

    SECTION("no SNR bandwidth leaves reciprocal mixing unavailable but SNR available") {
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(make_budget(), make_requirements(false), library);
        const RfBudgetStageResult *mix = findStage(modeById(evaluation, 1).cascades.at(0), "MIX");
        REQUIRE(mix != nullptr);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(std::isnan(mix->reciprocal_mixing_floor_dBm.values[i]));
            CHECK(evaluation.reasons.at(mix->reciprocal_mixing_floor_dBm.reasons[i]) ==
                  "Mode 'Mixer band' has no SNR bandwidth; reciprocal mixing is not predicted.");
            CHECK(mix->phase_noise_snr_dB.values[i] == Approx(expected_snr).margin(1e-9));
        }
    }

    SECTION("no profile leaves both figures unavailable") {
        RfBudget budget = make_budget();
        budget.stages[1].params.erase("phase_noise_mask");
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(budget, make_requirements(true), library);
        const RfBudgetStageResult *mix = findStage(modeById(evaluation, 1).cascades.at(0), "MIX");
        REQUIRE(mix != nullptr);
        CHECK_FALSE(mix->has_phase_noise_profile);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(std::isnan(mix->phase_noise_snr_dB.values[i]));
            CHECK(std::isnan(mix->reciprocal_mixing_floor_dBm.values[i]));
            CHECK(evaluation.reasons.at(mix->phase_noise_snr_dB.reasons[i]) ==
                  "No mixer on this path has an LO phase-noise profile.");
        }
    }

    SECTION("two phase-noise mixers combine phase error and mixing power") {
        RfBudget budget = make_budget();
        budget.stages.push_back(idealStage("MIX2", "mixer",
                                           {{"lo_freq_Hz", 2.5e9},
                                            {"conv_gain_dB", -6.0},
                                            {"nf_dB", 0.0},
                                            {"phase_noise_mask",
                                             {{{"offset_Hz", 1e3}, {"level_dBcPerHz", -100.0}},
                                              {{"offset_Hz", 1e6}, {"level_dBcPerHz", -100.0}}}},
                                            {"phase_noise_low_Hz", 1e3},
                                            {"phase_noise_high_Hz", 1e6}},
                                           {fromStage("MIX")}));
        budget.outputs = {{"IF", "MIX2", 0}};
        ComponentLibrary library;
        const RfBudgetEvaluation evaluation =
            evaluateRfBudget(budget, make_requirements(true), library);
        const RfBudgetStageResult *mix2 = findStage(modeById(evaluation, 1).cascades.at(0), "MIX2");
        REQUIRE(mix2 != nullptr);
        const double expected_combined_snr = expected_snr - 10.0 * std::log10(2.0);
        const double expected_combined_floor = -52.0 + 10.0 * std::log10(2.0);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(mix2->phase_noise_snr_dB.values[i] == Approx(expected_combined_snr).margin(1e-9));
            CHECK(mix2->reciprocal_mixing_floor_dBm.values[i] ==
                  Approx(expected_combined_floor).margin(1e-9));
        }
    }
}

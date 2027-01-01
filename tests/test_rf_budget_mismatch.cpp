#include "component_library.h"
#include "receiver_requirements.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_mismatch.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>

using Catch::Approx;

namespace {

namespace fs = std::filesystem;

struct TempLibraryDir {
    TempLibraryDir()
        : root(fs::temp_directory_path() / ("rf_budget_mismatch_" + test_temp_paths::processTag() +
                                            "_" + std::to_string(++s_counter))) {
        fs::create_directories(root);
    }
    ~TempLibraryDir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void write(const std::string &name, const std::string &contents) const {
        std::ofstream out(root / name, std::ios::binary);
        out << contents;
    }
    fs::path root;
    static inline int s_counter = 0;
};

std::string s2p(const double gain_linear, const double s11, const double s22) {
    std::ostringstream out;
    out << "# Hz S RI R 50\n" << std::fixed << std::setprecision(12);
    for (const double frequency : {1.0e9, 2.0e9}) {
        out << frequency << " " << s11 << " 0 " << gain_linear << " 0 0 0 " << s22 << " 0\n";
    }
    return out.str();
}

ReceiverRequirementsSet singleMode(double start_Hz, double stop_Hz) {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = start_Hz;
    config.band_stop_Hz = stop_Hz;
    config.measurement_conditions.input_level_dBm = -30.0;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back({"Band", config, 1});
    requirements.next_mode_id = 2;
    return requirements;
}

RfBudgetStage idealStage(const std::string &name, const std::string &type,
                         nlohmann::ordered_json params) {
    RfBudgetStage stage;
    stage.name = name;
    stage.type = type;
    stage.source = RfBudgetStageSource::Idealized;
    stage.params = std::move(params);
    stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
    return stage;
}

RfBudgetStage libraryStage(const std::string &name, const std::string &type,
                           const std::string &part_number) {
    RfBudgetStage stage;
    stage.name = name;
    stage.type = type;
    stage.source = RfBudgetStageSource::Library;
    stage.part_number = part_number;
    stage.inputs = {RfBudgetFeed{std::nullopt, 0}};
    return stage;
}

} // namespace

TEST_CASE("RF budget mismatch bridge cascades a library part's 2-port S-parameters",
          "[rf_budget][mismatch]") {
    TempLibraryDir dir;
    dir.write("amp.s2p", s2p(0.5, 0.2, 0.1));
    dir.write("amp.json", R"({
      "schema_version": 2,
      "type": "amplifier",
      "part_number": "MISMATCH-AMP",
      "parameters": {"gain_dB": 20.0, "nf_dB": 1.0},
      "data_files": [{"type": "s_parameters", "path": "amp.s2p"}],
      "noise_parameters": [
        {"frequency_Hz": 1e9, "fmin_dB": 1.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10},
        {"frequency_Hz": 2e9, "fmin_dB": 1.0, "gamma_opt_mag": 0.2, "gamma_opt_angle_deg": 0, "rn_ohm": 10}
      ]
    })");
    ComponentLibrary library;
    library.scan(dir.root.string(), DefinitionSource::BuiltIn);

    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(libraryStage("LNA", "amplifier", "MISMATCH-AMP"));
    std::string error;
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    ensureRfBudgetModeRecord(budget, 1);
    const ReceiverRequirementsSet requirements = singleMode(1.0e9, 2.0e9);
    const auto evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const auto &cascade = evaluation.modes[0].cascades[0];

    const auto result = analyzeRfBudgetMismatch(budget, cascade, evaluation.reasons, library, {});
    REQUIRE(result.available);
    REQUIRE(result.stages.size() == 1);
    CHECK(result.stages[0].used_two_port_data);
    CHECK(result.stages[0].has_s11);
    CHECK(result.stages[0].has_s22);
    CHECK(result.stages[0].has_noise);
    CHECK(result.stages[0].source.find("amp.s2p") != std::string::npos);
    REQUIRE(result.cascade.points.size() == 3);
    const auto &point = result.cascade.points.front();
    CHECK(point.transducer_gain_dB == Approx(20.0 * std::log10(0.5)).margin(1e-9));
    CHECK(point.input_return_loss_dB == Approx(-20.0 * std::log10(0.2)).margin(1e-9));
    CHECK(point.output_return_loss_dB == Approx(20.0).margin(1e-9));
    CHECK(point.input_vswr == Approx(1.5).margin(1e-9));
    CHECK(std::isfinite(point.noise_figure_dB));
    CHECK_FALSE(point.flags.missing_s11);
    CHECK_FALSE(point.flags.missing_s22);
}

TEST_CASE("RF budget mismatch bridge models a gain-only stage and flags missing S11/S22",
          "[rf_budget][mismatch]") {
    ComponentLibrary library;
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(
        idealStage("IdealAmp", "amplifier", nlohmann::ordered_json{{"gain_dB", 20.0}}));
    std::string error;
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));
    ensureRfBudgetModeRecord(budget, 1);
    const ReceiverRequirementsSet requirements = singleMode(1.0e9, 2.0e9);
    const auto evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);

    const auto result = analyzeRfBudgetMismatch(budget, evaluation.modes[0].cascades[0],
                                                evaluation.reasons, library, {});
    REQUIRE(result.available);
    REQUIRE(result.stages.size() == 1);
    CHECK_FALSE(result.stages[0].used_two_port_data);
    CHECK_FALSE(result.stages[0].has_s11);
    CHECK_FALSE(result.stages[0].has_s22);
    CHECK(result.stages[0].status.find("Gain-only") != std::string::npos);
    REQUIRE(result.cascade.points.size() == 3);
    for (const auto &point : result.cascade.points) {
        CHECK(point.transducer_gain_dB == Approx(20.0).margin(1e-4));
        CHECK(point.flags.missing_s11);
        CHECK(point.flags.missing_s22);
        CHECK(std::isinf(point.input_return_loss_dB));
        CHECK(point.input_vswr == Approx(1.0));
        CHECK(point.flags.noise_parameters_missing);
        CHECK(std::isnan(point.noise_figure_dB));
    }
}

TEST_CASE("RF budget mismatch bridge refuses a frequency-converting path",
          "[rf_budget][mismatch]") {
    ComponentLibrary library;
    RfBudget budget;
    budget.point_count = 2;
    budget.stages.push_back(idealStage(
        "Mixer", "mixer", nlohmann::ordered_json{{"lo_freq_Hz", 1.0e9}, {"conv_gain_dB", -6.0}}));
    std::string error;
    REQUIRE(addRfBudgetOutput(budget, 0, 0, error));

    RfBudgetCascade cascade;
    cascade.output = "OUT 1";
    cascade.frequencies_Hz = {1.0e9, 1.5e9};
    RfBudgetStageResult stage;
    stage.stage = "Mixer";
    stage.is_mixer = true;
    stage.plane = 1;
    cascade.stages.push_back(stage);
    const RfBudgetReasonTable reasons;

    const auto result = analyzeRfBudgetMismatch(budget, cascade, reasons, library, {});
    CHECK_FALSE(result.available);
    CHECK(result.unavailable_reason.find("same-frequency") != std::string::npos);
}

TEST_CASE("RF budget mismatch bridge fails with a clear reason for an unresolved library stage",
          "[rf_budget][mismatch]") {
    ComponentLibrary library;
    RfBudget budget;
    budget.point_count = 2;
    budget.stages.push_back(libraryStage("Missing", "amplifier", "NO-SUCH-PART"));

    RfBudgetReasonTable reasons;
    const std::uint16_t reason =
        reasons.add("Library part 'NO-SUCH-PART' (amplifier) is not in the component library.");
    RfBudgetCascade cascade;
    cascade.output = "OUT 1";
    cascade.frequencies_Hz = {1.0e9, 2.0e9};
    RfBudgetStageResult stage;
    stage.stage = "Missing";
    stage.gain_dB.values = {std::numeric_limits<double>::quiet_NaN(),
                            std::numeric_limits<double>::quiet_NaN()};
    stage.gain_dB.reasons = {reason, reason};
    cascade.stages.push_back(stage);

    const auto result = analyzeRfBudgetMismatch(budget, cascade, reasons, library, {});
    CHECK_FALSE(result.available);
    CHECK(result.unavailable_reason.find("NO-SUCH-PART") != std::string::npos);
}

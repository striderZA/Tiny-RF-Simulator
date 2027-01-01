#if __has_include("imgui.h") || __has_include("imnodes.h")
#error "agent_api tests must remain independent of the UI"
#endif

#include "agent_api.h"
#include "agent_catalog.h"
#include "agent_host.h"
#include "common.h"
#include "nonlinear_model.h"
#include "receiver_requirements.h"
#include "rf_budget.h"

#include "agent_api_test_support.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace {

using Json = nlohmann::json;
using Catch::Approx;

ReceiverRequirementsConfig bandConfig() {
    ReceiverRequirementsConfig config;
    config.band_start_Hz = 1.0e9;
    config.band_stop_Hz = 2.0e9;
    config.gain = ReceiverGainLimits{10.0, 20.0};
    config.measurement_conditions.input_level_dBm = -30.0;
    return config;
}

// Modes 1 and 2 both accept 10..20 dB of gain; only mode 1 has a budget record by default.
ReceiverRequirementsSet twoModeSet() {
    ReceiverRequirementsSet set;
    set.modes.push_back({"Band 1", bandConfig(), 1});
    set.modes.push_back({"Band 2", bandConfig(), 2});
    set.next_mode_id = 3;
    return set;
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

// One 14 dB amplifier into output RX, budgeted for mode 1; mode 2 has no record.
RfBudget stageBudget() {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 14.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}},
        {fromInput()}));
    budget.outputs.push_back({"RX", "LNA", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    return budget;
}

// LNA into a mixer with budget-only image settings into an IF amplifier.
RfBudget mixerBudget() {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(
        idealStage("LNA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromInput()}));
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 2.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 10.0},
                                        {"iip3_dBm", 15.0},
                                        {"image_rejection_dB", 20.0},
                                        {"sideband", 1}},
                                       {fromStage("LNA")}));
    budget.stages.push_back(
        idealStage("IFA", "amplifier", {{"gain_dB", 20.0}, {"nf_dB", 3.0}}, {fromStage("MIX")}));
    budget.outputs.push_back({"IF", "IFA", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    return budget;
}

// A band-pass filter that passes no signal at the first grid point.
RfBudget stopbandBudget() {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("LNA", "amplifier", {{"gain_dB", 10.0}}, {fromInput()}));
    budget.stages.push_back(idealStage(
        "BPF", "filter", {{"filter_type", 2}, {"fc_low_Hz", 1.2e9}, {"fc_high_Hz", 1.8e9}},
        {fromStage("LNA")}));
    budget.outputs.push_back({"RX", "BPF", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    return budget;
}

// A switch whose default throw reaches RX1 only; RX2 is unreached for mode 1.
RfBudget switchBudget() {
    RfBudget budget;
    budget.point_count = 3;
    budget.stages.push_back(idealStage("SW", "rf_switch_spdt", {}, {fromInput()}));
    budget.stages.push_back(
        idealStage("A1", "amplifier", {{"gain_dB", 10.0}}, {fromStage("SW", 0)}));
    budget.stages.push_back(
        idealStage("A2", "amplifier", {{"gain_dB", 10.0}}, {fromStage("SW", 1)}));
    budget.outputs.push_back({"RX1", "A1", 0});
    budget.outputs.push_back({"RX2", "A2", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    return budget;
}

// A 32-stage chain, 64 mode records, and 401 points: the largest budget the model allows.
struct CappedBudget {
    RfBudget budget;
    ReceiverRequirementsSet requirements;
};

CappedBudget cappedBudget() {
    CappedBudget capped;
    capped.budget.point_count = 401;
    for (int index = 0; index < 32; ++index) {
        const std::string name = "A" + std::to_string(index);
        capped.budget.stages.push_back(
            idealStage(name, "amplifier", {{"gain_dB", 0.5}, {"nf_dB", 1.0}}, {fromInput()}));
        if (index > 0) {
            const std::string previous = "A" + std::to_string(index - 1);
            capped.budget.stages.back().inputs = {fromStage(previous)};
        }
    }
    capped.budget.outputs.push_back({"RX", "A31", 0});
    for (std::uint32_t id = 1; id <= 64; ++id) {
        capped.budget.modes.push_back(RfBudgetModeRecord{id, {}});
        capped.requirements.modes.push_back({"Band " + std::to_string(id), bandConfig(), id});
    }
    capped.requirements.next_mode_id = 65;
    return capped;
}

double asNumber(const nlohmann::json &value) { return value.get<double>(); }

// A per-process library folder holding definitions the shipped library does not.
class TempLibrary {
  public:
    TempLibrary()
        : m_root(std::filesystem::temp_directory_path() /
                 ("agent_budget_library_" + test_temp_paths::processTag() + "_" +
                  std::to_string(++s_count))) {
        std::filesystem::create_directories(m_root);
    }
    ~TempLibrary() {
        std::error_code ec;
        std::filesystem::remove_all(m_root, ec);
    }
    TempLibrary(const TempLibrary &) = delete;
    TempLibrary &operator=(const TempLibrary &) = delete;

    void writeDefinition(const std::string &name, const nlohmann::json &definition) const {
        std::ofstream out(m_root / name, std::ios::binary);
        out << definition.dump(2);
    }

    const std::filesystem::path &root() const { return m_root; }

  private:
    static inline int s_count = 0;
    std::filesystem::path m_root;
};

nlohmann::json amplifierDefinition(const std::string &part_number,
                                   const nlohmann::json &parameters) {
    return {{"schema_version", 2},
            {"type", "amplifier"},
            {"part_number", part_number},
            {"manufacturer", "Test"},
            {"description", "budget agent fixture"},
            {"parameters", parameters},
            {"test_conditions", nlohmann::json::object()},
            {"data_files", nlohmann::json::array()},
            {"notes", ""}};
}

// One library amplifier stage with one output, budgeted for mode 1.
RfBudget libraryBudget(const std::string &part_number) {
    RfBudget budget;
    budget.point_count = 5;
    RfBudgetStage stage;
    stage.name = "BAD";
    stage.type = "amplifier";
    stage.source = RfBudgetStageSource::Library;
    stage.part_number = part_number;
    stage.inputs = {fromInput()};
    budget.stages.push_back(std::move(stage));
    budget.outputs.push_back({"RX", "BAD", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    return budget;
}

} // namespace

TEST_CASE("budget_get reports verdicts per mode and output", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();

    const auto result = fixture.call("budget_get");
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("revision") == fixture.commands.revision());
    CHECK(result.structured.at("dirty") == fixture.commands.isDirty());
    CHECK(result.structured.at("budget").at("format") == 1);
    CHECK(result.structured.at("invalid_reason").is_null());
    CHECK(result.structured.at("not_evaluated_reason").is_null());

    const auto &modes = result.structured.at("modes");
    REQUIRE(modes.size() == 2);
    CHECK(modes.at(0).at("mode_id") == 1);
    CHECK(modes.at(0).at("name") == "Band 1");
    CHECK(modes.at(0).at("status") == "budgeted");
    REQUIRE(modes.at(0).at("outputs").size() == 1);
    CHECK(modes.at(0).at("outputs").at(0).at("output") == "RX");
    const auto &figures = modes.at(0).at("outputs").at(0).at("figures");
    CHECK(figures.at("mds_dbm").at("min").is_null());
    const auto &verdict = modes.at(0).at("outputs").at(0).at("verdict");
    CHECK(verdict.at("overall") == "pass");
    CHECK(verdict.at("gain").at("status") == "pass");
    CHECK(asNumber(verdict.at("gain").at("min")) == 14.0);
    CHECK(asNumber(verdict.at("gain").at("max")) == 14.0);
    CHECK(verdict.at("noise_figure").at("status") == "not_configured");
    CHECK(verdict.at("snr").at("status") == "not_configured");
    CHECK(verdict.at("oob_suppression").at("status") == "not_configured");
    CHECK(verdict.at("oob_suppression").at("min").is_null());
    CHECK(verdict.at("oob_suppression").at("max").is_null());
    CHECK(modes.at(0).at("unreached").empty());

    CHECK(modes.at(1).at("mode_id") == 2);
    CHECK(modes.at(1).at("status") == "not_budgeted");
    CHECK(modes.at(1).at("outputs").empty());
    CHECK(result.structured.at("orphaned_mode_ids").empty());
}

TEST_CASE("budget_cascade pages per-frequency series", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();

    const auto first =
        fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX"}, {"count", 2}});
    REQUIRE_FALSE(first.is_error);
    CHECK(first.structured.at("mode_id") == 1);
    CHECK(first.structured.at("mode_name") == "Band 1");
    CHECK(first.structured.at("output") == "RX");
    CHECK(first.structured.at("point_count") == 5);
    CHECK(first.structured.at("start_index") == 0);
    CHECK(first.structured.at("next_index") == 2);
    CHECK(first.structured.at("frequencies_Hz").size() == 2);
    REQUIRE(first.structured.at("stages").size() == 1);
    const auto &stage = first.structured.at("stages").at(0);
    CHECK(stage.at("stage") == "LNA");
    CHECK(stage.at("gain_db").at("values").size() == 2);
    CHECK(stage.at("gain_db").at("reasons").size() == 2);
    CHECK(stage.at("oip2_dbm").at("values").size() == 2);
    CHECK(stage.at("cumulative_iip2_dbm").at("values").size() == 2);
    CHECK(stage.at("mds_dbm").at("values").at(0).is_null());
    CHECK(first.structured.at("verdict").at("gain").at("status") == "pass");
    CHECK_FALSE(first.structured.at("reasons").empty());

    const auto last = fixture.call(
        "budget_cascade", {{"mode_id", 1}, {"output", "RX"}, {"start_index", 4}, {"count", 2}});
    REQUIRE_FALSE(last.is_error);
    CHECK(last.structured.at("start_index") == 4);
    CHECK(last.structured.at("next_index").is_null());
    CHECK(last.structured.at("frequencies_Hz").size() == 1);
}

TEST_CASE("budget_cascade writes infinities as strings and NaN as null", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stopbandBudget();

    const auto result = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX"}});
    REQUIRE_FALSE(result.is_error);
    const auto &stages = result.structured.at("stages");
    REQUIRE(stages.size() == 2);
    const auto &bpf = stages.at(1);
    CHECK(bpf.at("stage") == "BPF");
    // A stopband point is a real -infinity, not an absent value.
    CHECK(bpf.at("gain_db").at("values").at(0) == "-Infinity");
    CHECK(bpf.at("nf_db").at("values").at(0) == "Infinity");
    // NaN still marks a point with no value, and its reason explains it.
    CHECK(bpf.at("nf_share_percent").at("values").at(0).is_null());
    const auto reason = bpf.at("gain_db").at("reasons").at(0).get<std::uint16_t>();
    CHECK(result.structured.at("reasons").at(reason) ==
          "Stage 'BPF' passes no signal at this frequency.");

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    const auto &gain =
        get.structured.at("modes").at(0).at("outputs").at(0).at("verdict").at("gain");
    CHECK(gain.at("min") == "-Infinity");
}

TEST_CASE("budget_get encodes a failing out-of-band suppression point", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.requirements->modes[0].config->oob_suppression = {
        {ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 60.0}};
    fixture.host.rf_budget = stageBudget();

    const auto result = fixture.call("budget_get");
    REQUIRE_FALSE(result.is_error);
    const auto &verdict = result.structured.at("modes").at(0).at("outputs").at(0).at("verdict");
    // The 14 dB stage sits 4 dB above gain_min_db, so 60 dB of suppression is not met.
    REQUIRE(verdict.at("oob_suppression").at("status") == "fail");
    CHECK(asNumber(verdict.at("oob_suppression").at("min")) == -4.0);
    CHECK(asNumber(verdict.at("oob_suppression").at("max")) == -4.0);
    CHECK(verdict.at("overall") == "fail");
}

TEST_CASE("budget_get passes a stopband out-of-band point as infinity", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.requirements->modes[0].config->oob_suppression = {
        {ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 60.0}};
    fixture.host.rf_budget = stopbandBudget();

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    const auto &verdict = get.structured.at("modes").at(0).at("outputs").at(0).at("verdict");
    REQUIRE(verdict.at("oob_suppression").at("status") == "pass");
    CHECK(verdict.at("oob_suppression").at("min") == "Infinity");
    CHECK(verdict.at("oob_suppression").at("max") == "Infinity");

    // The cascade grid is the in-band sweep plus the exact out-of-band point.
    const auto cascade = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX"}});
    REQUIRE_FALSE(cascade.is_error);
    CHECK(cascade.structured.at("point_count") == 6);
    const auto &frequencies = cascade.structured.at("frequencies_Hz");
    REQUIRE(frequencies.size() == 6);
    CHECK(asNumber(frequencies.at(0)) == Approx(0.995e9));
    CHECK(asNumber(frequencies.at(1)) == Approx(1.0e9));
}

TEST_CASE("budget_get reports a library part whose engine params throw", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    TempLibrary library_dir;
    // `enable_nonlinear` is unchecked by the library schema, so this definition loads but its
    // engine deserialize() throws; the budget must report a stage reason, not an INTERNAL error.
    library_dir.writeDefinition(
        "badnl.json",
        amplifierDefinition("BADNL-3", {{"gain_dB", 10.0}, {"enable_nonlinear", "yes"}}));
    fixture.library.scan(library_dir.root().string());
    fixture.host.rf_budget = libraryBudget("BADNL-3");

    const auto result = fixture.call("budget_get");
    REQUIRE_FALSE(result.is_error);
    const auto &mode = result.structured.at("modes").at(0);
    CHECK(mode.at("mode_id") == 1);
    CHECK(mode.at("outputs").empty());
    REQUIRE(mode.at("unreached").size() == 1);
    const auto reason = mode.at("unreached").at(0).at("reason").get<std::string>();
    CHECK(reason.find("Library part 'BADNL-3' did not load: ") == 0);
    CHECK(reason.find("type must be boolean") != std::string::npos);
}

TEST_CASE("budget_edit refuses an incomplete but well-formed budget", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();
    const auto before = fixture.commands.revision();

    Json payload = rfBudgetToJson(stageBudget());
    payload["outputs"] = Json::array();
    const auto result =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "INVALID_ARGUMENT");
    CHECK(error.at("details").at("path") == "/budget");
    CHECK(error.at("message") == "The budget needs at least one output.");
    CHECK(*fixture.host.rf_budget == stageBudget());
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
}

TEST_CASE("budget_edit treats an integer parameter equal to its float value", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();
    const auto before = fixture.commands.revision();

    Json payload = rfBudgetToJson(stageBudget());
    REQUIRE(payload["stages"][0]["params"]["gain_dB"] == 14.0);
    payload["stages"][0]["params"]["gain_dB"] = 14; // same number, integer JSON type
    const auto result =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    REQUIRE_FALSE(result.is_error);
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
    CHECK(fixture.host.checkpoint_commits == 0);
}

TEST_CASE("budget_cascade refuses an unreached output with NOT_REACHED", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = switchBudget();

    const auto result = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX2"}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "NO_MEASUREMENT");
    CHECK(error.at("details").at("reason") == "NOT_REACHED");
    CHECK(error.at("message") == "Switch 'SW' selects T1 in this mode.");
}

TEST_CASE("budget_cascade reports ADC alias fields and warnings", "[agent_budget][adc]") {
    ApiFixture fixture;
    ReceiverRequirementsSet requirements;
    ReceiverRequirementsConfig config = bandConfig();
    config.band_start_Hz = 0.1e9;
    config.band_stop_Hz = 0.9e9;
    requirements.modes.push_back({"Band 1", config, 1});
    requirements.next_mode_id = 2;
    fixture.host.requirements = requirements;
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("ADC", "adc",
                                       {{"sample_rate_Hz", 1.0e9},
                                        {"decimation", 1.0},
                                        {"nco_fs_fraction", 0.0},
                                        {"nsd_dBm_per_Hz", -200.0}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "ADC", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    fixture.host.rf_budget = budget;

    const auto result = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "IF"}});
    REQUIRE_FALSE(result.is_error);
    const auto &stages = result.structured.at("stages");
    REQUIRE(stages.size() == 1);
    CHECK(stages.at(0).at("is_adc") == true);
    CHECK(stages.at(0).at("nyquist_zone").at("values").size() == 5);
    CHECK(stages.at(0).at("nyquist_zone").at("values").at(0) == 1.0);
    CHECK(stages.at(0).at("nyquist_zone").at("values").at(2) == 2.0);
    CHECK(stages.at(0).at("spectral_inversion").at("values").at(0) == 0.0);
    CHECK(stages.at(0).at("spectral_inversion").at("values").at(2) == 1.0);
    CHECK(stages.at(0).at("alias_collision").at("values").at(0) == 1.0);
    CHECK(stages.at(0).at("fold_noise_db").at("values").at(0).is_number());
    const auto &warnings = result.structured.at("warnings");
    REQUIRE(warnings.is_array());
    REQUIRE_FALSE(warnings.empty());
    CHECK(warnings.at(0).get<std::string>().find("ADC 'ADC'") != std::string::npos);
}

TEST_CASE("budget_edit replaces the budget with one checkpoint", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = RfBudget{};
    const auto before = fixture.commands.revision();

    const auto result = fixture.call(
        "budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", rfBudgetToJson(stageBudget())}});
    REQUIRE_FALSE(result.is_error);
    REQUIRE(fixture.host.rf_budget.has_value());
    CHECK(*fixture.host.rf_budget == stageBudget());
    CHECK(fixture.commands.revision() == before + 1);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    CHECK(fixture.host.last_checkpoint_summary == "rf budget");
    // The edit answers with the budget_get shape.
    CHECK(result.structured.contains("modes"));
    CHECK(result.structured.at("budget").at("format") == 1);
}

TEST_CASE("an identical budget_edit changes nothing", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();
    const auto before = fixture.commands.revision();

    const auto result = fixture.call(
        "budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", rfBudgetToJson(stageBudget())}});
    REQUIRE_FALSE(result.is_error);
    CHECK(*fixture.host.rf_budget == stageBudget());
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
    CHECK(fixture.host.checkpoint_commits == 0);
}

TEST_CASE("budget_cascade reports a mixer's plane and image series", "[agent_budget][mixer]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = mixerBudget();

    const auto result = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "IF"}});
    REQUIRE_FALSE(result.is_error);
    const auto &stages = result.structured.at("stages");
    REQUIRE(stages.size() == 3);
    CHECK(stages.at(0).at("is_mixer") == false);
    CHECK(stages.at(0).at("plane") == 0);
    CHECK(stages.at(1).at("is_mixer") == true);
    CHECK(stages.at(1).at("plane") == 0);
    CHECK(stages.at(1).at("lo_freq_hz") == 2.5e9);
    CHECK(stages.at(1).at("image_rejection_db") == 20.0);
    CHECK(stages.at(1).at("sideband") == "high");
    CHECK(stages.at(1).at("image_noise_db").at("values").at(0) == Approx(3.0 - 20.0).margin(1e-9));
    CHECK(stages.at(2).at("plane") == 1);
    CHECK(stages.at(2).at("input_frequency_hz").at("values").at(0) == Approx(1.5e9).margin(1.0));
    CHECK(stages.at(0).at("image_noise_db").at("values").at(0).is_null());

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    const auto &params = get.structured.at("budget").at("stages").at(1).at("params");
    CHECK(params.at("image_rejection_dB") == 20.0);
    CHECK(params.at("sideband") == 1);
}

TEST_CASE("budget_edit accepts a mixer and refuses a bad image setting", "[agent_budget][mixer]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();

    const auto accepted = fixture.call(
        "budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", rfBudgetToJson(mixerBudget())}});
    REQUIRE_FALSE(accepted.is_error);
    REQUIRE(fixture.host.rf_budget.has_value());
    CHECK(*fixture.host.rf_budget == mixerBudget());

    Json payload = rfBudgetToJson(mixerBudget());
    payload["stages"][1]["params"]["image_rejection_dB"] = -1.0;
    const auto refused =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    const auto &error = errorFor(refused);
    CHECK(error.at("code") == "PARAM_REJECTED");
    CHECK(error.at("details").at("path") == "/budget/stages/1/params");
    CHECK(error.at("details").at("reason") == "TYPE_MISMATCH");
    CHECK(error.at("details").at("expected") == "a finite number from 0 to 200");
    CHECK(*fixture.host.rf_budget == mixerBudget());
}

TEST_CASE("budget_get and budget_edit keep a library mixer's settings", "[agent_budget][mixer]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget budget = mixerBudget();
    budget.stages[1].source = RfBudgetStageSource::Library;
    budget.stages[1].part_number = "ZAD-1-1+";
    budget.stages[1].params = {{"image_rejection_dB", 25.0}, {"sideband", 0.0}, {"iip3_dBm", 12.0}};
    fixture.host.rf_budget = budget;

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    const auto &get_params = get.structured.at("budget").at("stages").at(1).at("params");
    CHECK(get_params.at("image_rejection_dB") == 25.0);
    CHECK(get_params.at("sideband") == 0.0);
    CHECK(get_params.at("iip3_dBm") == 12.0);

    const auto edited = fixture.call(
        "budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", rfBudgetToJson(budget)}});
    REQUIRE_FALSE(edited.is_error);
    const auto &edited_params = edited.structured.at("budget").at("stages").at(1).at("params");
    CHECK(edited_params.at("image_rejection_dB") == 25.0);
    CHECK(edited_params.at("sideband") == 0.0);
    CHECK(edited_params.at("iip3_dBm") == 12.0);
}

TEST_CASE("budget_edit refuses bad params with PARAM_REJECTED at the stage", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget current = stageBudget();
    current.stages.push_back(
        idealStage("ATT", "attenuator", {{"atten_dB", 6.0}}, {fromStage("LNA")}));
    current.outputs[0] = {"RX", "ATT", 0};
    fixture.host.rf_budget = current;
    const auto before = fixture.commands.revision();

    Json payload = rfBudgetToJson(current);
    payload["stages"][1]["params"]["atten_db"] = 6.0;
    const auto result =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "PARAM_REJECTED");
    CHECK(error.at("details").at("path") == "/budget/stages/1/params");
    CHECK_FALSE(error.contains("op_index"));
    CHECK(*fixture.host.rf_budget == current);
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
}

TEST_CASE("budget_edit refuses an unknown mode id but keeps a stored orphan", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget current = stageBudget();
    current.modes.push_back(RfBudgetModeRecord{9, {}});
    fixture.host.rf_budget = current;
    const auto before = fixture.commands.revision();

    Json payload = rfBudgetToJson(current);
    payload["modes"].push_back({{"mode_id", 3}, {"overrides", Json::object()}});
    const auto result =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "INVALID_ARGUMENT");
    CHECK(error.at("details").at("path") == "/budget/modes/2/mode_id");
    CHECK(error.at("message") == "no requirements mode has id 3");
    CHECK(*fixture.host.rf_budget == current);
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
}

TEST_CASE("budget results stay under the protocol cap", "[agent_budget]") {
    ApiFixture fixture;
    CappedBudget capped = cappedBudget();
    fixture.host.requirements = capped.requirements;
    fixture.host.rf_budget = capped.budget;

    const auto fits = [](const nlohmann::json &structured) {
        const nlohmann::json envelope{
            {"jsonrpc", "2.0"},
            {"id", 1},
            {"result",
             {{"is_error", false}, {"structured", structured}, {"text", structured.dump()}}}};
        return envelope.dump().size() < (1 << 20);
    };

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    CHECK(fits(get.structured));

    const auto page =
        fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX"}, {"count", 50}});
    REQUIRE_FALSE(page.is_error);
    CHECK(page.structured.at("frequencies_Hz").size() == 50);
    CHECK(page.structured.at("next_index") == 50);
    CHECK(fits(page.structured));
}

TEST_CASE("budget_edit refuses a budget whose reply would not fit, and stores nothing",
          "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();
    const RfBudget stored = *fixture.host.rf_budget;
    const auto before = fixture.commands.revision();
    // The echo carries a part number in full. This one makes the reply larger than a protocol line,
    // which the server would turn into INTERNAL after the budget was already stored.
    const std::string long_part(600 * 1024, 'P');
    TempLibrary library_dir;
    library_dir.writeDefinition("long.json", amplifierDefinition(long_part, {{"gain_dB", 10.0}}));
    fixture.library.scan(library_dir.root().string());

    const auto result =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()},
                                     {"budget", rfBudgetToJson(libraryBudget(long_part))}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "INVALID_ARGUMENT");
    CHECK(error.at("details").at("path") == "/budget");
    CHECK(error.at("message").get<std::string>().find("too large") != std::string::npos);
    CHECK(*fixture.host.rf_budget == stored);
    CHECK(fixture.commands.revision() == before);
    CHECK(fixture.host.checkpoint_begins == 0);
}

TEST_CASE("budget_get summarises figures of merit per output", "[agent_budget][figures]") {
    ApiFixture fixture;
    ReceiverRequirementsSet requirements = twoModeSet();
    requirements.modes[0].config->snr = ReceiverSNRLimit{0.0, 1.0e6};
    fixture.host.requirements = requirements;
    fixture.host.rf_budget = stageBudget();

    const auto result = fixture.call("budget_get");
    REQUIRE_FALSE(result.is_error);
    const auto &figures = result.structured.at("modes").at(0).at("outputs").at(0).at("figures");

    // 14 dB gain, 3 dB NF, 30 dBm OIP3, and the 100 dBm scalar OIP2 at a 1 MHz bandwidth.
    const double mds = 10.0 * std::log10(k * T) + 30.0 + 60.0 + 3.0;
    const double sfdr = (2.0 / 3.0) * (16.0 - mds);
    const double dr2 = 0.5 * (86.0 - mds);
    const double p1db_out = NonlinearModel::outputLevelForCompression_dBm(30.0, 1.0);
    CHECK(asNumber(figures.at("mds_dbm").at("min")) == Approx(mds).margin(1e-3));
    CHECK(asNumber(figures.at("mds_dbm").at("max")) == Approx(mds).margin(1e-3));
    CHECK(asNumber(figures.at("noise_floor_dbm").at("max")) == Approx(mds).margin(1e-3));
    CHECK(asNumber(figures.at("sfdr_db").at("min")) == Approx(sfdr).margin(1e-3));
    CHECK(asNumber(figures.at("dr3_db").at("min")) == Approx(sfdr).margin(1e-3));
    CHECK(asNumber(figures.at("dr2_db").at("min")) == Approx(dr2).margin(1e-3));
    CHECK(asNumber(figures.at("oip3_out_dbm").at("min")) == Approx(30.0).margin(1e-3));
    CHECK(asNumber(figures.at("p1db_out_dbm").at("min")) == Approx(p1db_out).margin(1e-3));

    const auto cascade =
        fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "RX"}, {"count", 1}});
    REQUIRE_FALSE(cascade.is_error);
    const auto &stage = cascade.structured.at("stages").at(0);
    CHECK(asNumber(stage.at("mds_dbm").at("values").at(0)) == Approx(mds).margin(1e-3));
    CHECK(asNumber(stage.at("sfdr_db").at("values").at(0)) == Approx(sfdr).margin(1e-3));
    CHECK(asNumber(stage.at("dr2_db").at("values").at(0)) == Approx(dr2).margin(1e-3));
    CHECK(asNumber(stage.at("p1db_out_dbm").at("values").at(0)) == Approx(p1db_out).margin(1e-3));
}

TEST_CASE("budget_edit accepts an ADC stage", "[agent_budget]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget budget = stageBudget();
    budget.stages[0].type = "adc";
    budget.stages[0].params = {{"nsd_dBm_per_Hz", -155.0}};

    const auto accepted = fixture.call(
        "budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", rfBudgetToJson(budget)}});
    REQUIRE_FALSE(accepted.is_error);
    REQUIRE(fixture.host.rf_budget.has_value());
    CHECK(*fixture.host.rf_budget == budget);
}

TEST_CASE("budget_get reports EIRP for a budget ending in an antenna", "[agent_budget][antenna]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget budget = stageBudget();
    // The 14 dB amplifier becomes the TX chain into a 13 dBi antenna.
    budget.stages.push_back(idealStage(
        "ANT", "antenna", {{"gain_dBi", 13.0}, {"feed_loss_dB", 1.0}}, {fromStage("LNA")}));
    budget.outputs[0] = RfBudgetOutput{"TX", "ANT", 0};
    budget.stages[0].params["gain_dB"] = 10.0;
    fixture.host.rf_budget = budget;

    const auto result = fixture.call("budget_get");
    REQUIRE_FALSE(result.is_error);
    const auto &figures = result.structured.at("modes").at(0).at("outputs").at(0).at("figures");
    // Input -30 dBm + 10 dB amp + (13 dBi - 1 dB feed) = -8 dBm EIRP.
    CHECK(asNumber(figures.at("eirp_dbm").at("min")) == Approx(-8.0).margin(1e-3));
    CHECK(asNumber(figures.at("eirp_dbm").at("max")) == Approx(-8.0).margin(1e-3));

    const auto cascade =
        fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "TX"}, {"count", 1}});
    REQUIRE_FALSE(cascade.is_error);
    const auto &ant = cascade.structured.at("stages").at(1);
    CHECK(ant.at("is_antenna").get<bool>() == true);
    CHECK(asNumber(ant.at("eirp_dbm").at("values").at(0)) == Approx(-8.0).margin(1e-3));
    CHECK(cascade.structured.at("stages").at(0).at("is_antenna").get<bool>() == false);
}

TEST_CASE("the agent schema's budget stage types match the calculator", "[agent_budget][schema]") {
    const AgentToolDefinition *edit = nullptr;
    for (const auto &tool : agentToolCatalog()) {
        if (tool.name == "budget_edit") {
            edit = &tool;
            break;
        }
    }
    REQUIRE(edit != nullptr);

    const std::string description = edit->input_schema.at("properties")
                                        .at("budget")
                                        .at("properties")
                                        .at("stages")
                                        .at("items")
                                        .at("properties")
                                        .at("type")
                                        .at("description")
                                        .get<std::string>();
    const std::string prefix = "Supported budget stage type: ";
    REQUIRE(description.rfind(prefix, 0) == 0);
    std::string types = description.substr(prefix.size());
    if (!types.empty() && types.back() == '.')
        types.pop_back();

    std::vector<std::string> listed;
    std::size_t begin = 0;
    while (true) {
        const std::size_t comma = types.find(", ", begin);
        listed.push_back(types.substr(begin, comma == std::string::npos ? comma : comma - begin));
        if (comma == std::string::npos)
            break;
        begin = comma + 2;
    }

    std::vector<std::string> supported;
    for (const auto &type : rfBudgetStageTypes())
        supported.push_back(std::string(type.type));
    REQUIRE(listed == supported);
}

TEST_CASE("budget_cascade reports mixer spur settings and the first in-band spur",
          "[agent_budget][mixer][spur]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    RfBudget budget = mixerBudget();
    budget.stages[1].params["spur_mode"] = true;
    budget.stages[1].params["spur_order_limit"] = 4;
    budget.stages[1].params["lo_if_isolation_dB"] = 30.0;
    fixture.host.rf_budget = budget;

    const auto result = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "IF"}});
    REQUIRE_FALSE(result.is_error);
    const auto &stages = result.structured.at("stages");
    REQUIRE(stages.size() == 3);
    CHECK(stages.at(0).at("spur_mode") == false);
    CHECK(stages.at(0).at("spur_order_limit") == 0);
    CHECK(stages.at(0).at("spur_report_available") == false);
    CHECK(stages.at(0).at("spur_summary").is_null());
    CHECK(stages.at(1).at("spur_mode") == true);
    CHECK(stages.at(1).at("spur_order_limit") == 4);
    CHECK(stages.at(1).at("lo_if_isolation_db") == 30.0);
    CHECK(stages.at(1).at("rf_if_isolation_db") == 200.0);
    CHECK(stages.at(1).at("spur_report_available") == true);
    CHECK(stages.at(1).at("spur_summary").is_string());
    CHECK(stages.at(1).at("has_in_band_spur") == true);
    CHECK(stages.at(1).at("in_band_spur_count").get<int>() > 0);
    CHECK(stages.at(1).at("first_spur_order").get<int>() >= 3);
    CHECK(stages.at(1).at("first_spur_rf_hz").is_number());
    CHECK(stages.at(1).at("first_spur_if_hz").is_number());
    CHECK(stages.at(1).at("first_spur_kind").is_string());
}

TEST_CASE("budget tools expose blocker and analytic phase-noise fields",
          "[agent_budget][phase_noise]") {
    ApiFixture fixture;
    ReceiverRequirementsSet requirements = twoModeSet();
    requirements.modes[0].config->snr = ReceiverSNRLimit{10.0, 1e6};
    fixture.host.requirements = requirements;

    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("MIX", "mixer",
                                       {{"lo_freq_Hz", 2.5e9},
                                        {"conv_gain_dB", -6.0},
                                        {"nf_dB", 0.0},
                                        {"phase_noise_mask",
                                         {{{"offset_Hz", 1e3}, {"level_dBcPerHz", -100.0}},
                                          {{"offset_Hz", 1e6}, {"level_dBcPerHz", -100.0}}}},
                                        {"phase_noise_low_Hz", 1e3},
                                        {"phase_noise_high_Hz", 1e6}},
                                       {fromInput()}));
    budget.outputs.push_back({"IF", "MIX", 0});
    budget.modes.push_back(RfBudgetModeRecord{1, {}});
    budget.blockers.push_back({1e6, -20.0});
    fixture.host.rf_budget = budget;

    const double expected_snr = -10.0 * std::log10(2.0 * 1e-10 * (1e6 - 1e3));
    const auto cascade = fixture.call("budget_cascade", {{"mode_id", 1}, {"output", "IF"}});
    REQUIRE_FALSE(cascade.is_error);
    const auto &mix = cascade.structured.at("stages").at(0);
    CHECK(mix.at("is_mixer") == true);
    CHECK(mix.at("has_phase_noise_profile") == true);
    CHECK(mix.at("phase_noise_snr_db").at("values").at(0) == Approx(expected_snr).margin(1e-9));
    CHECK(mix.at("reciprocal_mixing_floor_dbm").at("values").at(0) == Approx(-66.0).margin(1e-9));

    const auto get = fixture.call("budget_get");
    REQUIRE_FALSE(get.is_error);
    REQUIRE(get.structured.at("budget").at("blockers").size() == 1);
    CHECK(get.structured.at("budget").at("blockers").at(0).at("offset_Hz") == 1e6);
    const auto &figures = get.structured.at("modes").at(0).at("outputs").at(0).at("figures");
    CHECK(figures.at("phase_noise_snr_db").at("min") == Approx(expected_snr).margin(1e-9));
    CHECK(figures.at("phase_noise_snr_db").at("max") == Approx(expected_snr).margin(1e-9));
    CHECK(figures.at("reciprocal_mixing_floor_dbm").at("min") == Approx(-66.0).margin(1e-9));

    Json payload = rfBudgetToJson(budget);
    payload["blockers"][0]["level_dBm"] = -10.0;
    const auto edited =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", payload}});
    REQUIRE_FALSE(edited.is_error);
    REQUIRE(fixture.host.rf_budget.has_value());
    CHECK(fixture.host.rf_budget->blockers.at(0).level_dBm == -10.0);

    Json bad = rfBudgetToJson(*fixture.host.rf_budget);
    bad["blockers"][0]["offset_Hz"] = 0.0;
    const auto refused =
        fixture.call("budget_edit", {{"epoch", fixture.api.epoch()}, {"budget", bad}});
    const auto &error = errorFor(refused);
    CHECK(error.at("code") == "INVALID_ARGUMENT");
    CHECK(error.at("details").at("path") == "/budget");
    CHECK(error.at("message") == "Blocker 1: Offset must be positive and finite.");
    CHECK(fixture.host.rf_budget->blockers.at(0).offset_Hz == 1e6);
}

TEST_CASE("budget_mismatch reports the separate 2-port cascade and flags missing data",
          "[agent_budget][mismatch]") {
    ApiFixture fixture;
    fixture.host.requirements = twoModeSet();
    fixture.host.rf_budget = stageBudget();

    const auto first =
        fixture.call("budget_mismatch", {{"mode_id", 1}, {"output", "RX"}, {"count", 2}});
    REQUIRE_FALSE(first.is_error);
    CHECK(first.structured.at("epoch") == fixture.api.epoch());
    CHECK(first.structured.at("mode_id") == 1);
    CHECK(first.structured.at("output") == "RX");
    CHECK(first.structured.at("point_count") == 5);
    CHECK(first.structured.at("start_index") == 0);
    CHECK(first.structured.at("next_index") == 2);
    CHECK(first.structured.at("source_resistance_ohm") == Approx(50.0));
    CHECK(first.structured.at("source_reactance_ohm") == Approx(0.0));
    CHECK(first.structured.at("frequencies_Hz").size() == 2);
    REQUIRE(first.structured.at("points").size() == 2);
    const auto &point = first.structured.at("points").at(0);
    CHECK(point.at("transducer_gain_db").get<double>() == Approx(14.0).margin(1e-3));
    CHECK(point.at("input_return_loss_db") == "Infinity");
    CHECK(point.at("input_vswr").get<double>() == Approx(1.0));
    CHECK(point.at("noise_figure_db").is_null());
    CHECK(point.at("flags").at("missing_s11") == true);
    CHECK(point.at("flags").at("missing_s22") == true);
    CHECK(point.at("flags").at("noise_parameters_missing") == true);
    REQUIRE(first.structured.at("stages").size() == 1);
    const auto &stage = first.structured.at("stages").at(0);
    CHECK(stage.at("stage") == "LNA");
    CHECK(stage.at("used_two_port_data") == false);
    CHECK(stage.at("has_s11") == false);
    CHECK(stage.at("has_s22") == false);
    CHECK(stage.at("has_noise_parameters") == false);

    const auto last = fixture.call("budget_mismatch", {{"mode_id", 1},
                                                       {"output", "RX"},
                                                       {"start_index", 4},
                                                       {"count", 2},
                                                       {"source_resistance_ohm", 75.0}});
    REQUIRE_FALSE(last.is_error);
    CHECK(last.structured.at("frequencies_Hz").size() == 1);
    CHECK(last.structured.at("next_index").is_null());
    CHECK(last.structured.at("source_resistance_ohm") == Approx(75.0));

    const auto beyond =
        fixture.call("budget_mismatch", {{"mode_id", 1}, {"output", "RX"}, {"start_index", 5}});
    CHECK(beyond.is_error);
    CHECK(errorFor(beyond).at("code") == "INVALID_ARGUMENT");

    const auto bad_source = fixture.call(
        "budget_mismatch", {{"mode_id", 1}, {"output", "RX"}, {"source_resistance_ohm", 0.0}});
    CHECK(bad_source.is_error);
    CHECK(errorFor(bad_source).at("code") == "INVALID_ARGUMENT");
}

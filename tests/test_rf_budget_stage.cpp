// RF budget stage evaluation (Plan 2, Task 6). Each stage is built as a real engine in a private
// scratch graph and driven with the Network Analyzer's own comb, so the budget cannot drift from
// the component models. The Network Analyzer reference run below pins that equivalence.
#include "amplifier_engine.h"
#include "circuit_runtime.h"
#include "component_library.h"
#include "component_params.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "graph_editor_actions.h"
#include "measurement_chain_runner.h"
#include "network_analyzer_engine.h"
#include "node_graph_engine.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_budget_stage.h"
#include "sweep_response.h"
#include "test_temp_paths.h"
#include "view_manager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using Catch::Approx;

namespace {

constexpr double kMargin = 1e-9;
const double kInf = std::numeric_limits<double>::infinity();
const double kNaN = std::numeric_limits<double>::quiet_NaN();

std::vector<double> grid(double start_Hz, double stop_Hz, int points) {
    return linearSweepFrequencies(start_Hz, stop_Hz, points);
}

std::optional<RfBudgetFeed> fromInput() { return RfBudgetFeed{std::nullopt, 0}; }

RfBudgetStage idealStage(const std::string &name, const std::string &type,
                         nlohmann::ordered_json params = nlohmann::ordered_json::object()) {
    RfBudgetStage stage;
    stage.name = name;
    stage.type = type;
    stage.source = RfBudgetStageSource::Idealized;
    stage.params = std::move(params);
    stage.inputs = {fromInput()};
    return stage;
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

std::string join(const std::vector<std::string> &parts) {
    std::string joined;
    for (const auto &part : parts)
        joined += (joined.empty() ? "" : " ") + part;
    return joined;
}

// A per-process library folder, removed when the test ends.
class LibraryDir_test_rf_budget_stage {
  public:
    LibraryDir_test_rf_budget_stage()
        : m_root(std::filesystem::temp_directory_path() /
                 ("rfsim_budget_stage_" + test_temp_paths::processTag() + "_" +
                  std::to_string(++s_count))) {
        std::filesystem::create_directories(m_root);
    }
    ~LibraryDir_test_rf_budget_stage() {
        std::error_code ec;
        std::filesystem::remove_all(m_root, ec);
    }
    LibraryDir_test_rf_budget_stage(const LibraryDir_test_rf_budget_stage &) = delete;
    LibraryDir_test_rf_budget_stage &operator=(const LibraryDir_test_rf_budget_stage &) = delete;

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
            {"description", "budget stage fixture"},
            {"parameters", parameters},
            {"test_conditions", nlohmann::json::object()},
            {"data_files", data_files},
            {"notes", ""}};
}

// The Network Analyzer's scratch clone factory: engines come from ComponentTypeRegistry, as
// RfSimulatorApp::NaScratch does.
class RegistryScratch final : public IMeasurementChainScratch {
  public:
    IComponentEngine *createClone(std::string_view type, int id) override {
        const auto *descriptor = ComponentTypeRegistry::instance().find(type);
        if (!descriptor)
            return nullptr;
        return descriptor->create(m_registry, m_graph, id);
    }

  private:
    NodeGraphEngine m_graph;
    ViewManager m_view;
    ComponentRegistry m_registry{m_graph, m_view};
};

class ChainHost final : public IMeasurementChainHost {
  public:
    ChainHost(std::initializer_list<IComponentEngine *> chain) {
        for (auto *component : chain)
            m_by_node[component->graphNodeId()] = component;
    }

    IComponentEngine *componentForNode(int graph_node_id) const override {
        const auto it = m_by_node.find(graph_node_id);
        return it == m_by_node.end() ? nullptr : it->second;
    }

    std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const override {
        return std::make_unique<RegistryScratch>();
    }

  private:
    std::map<int, IComponentEngine *> m_by_node;
};

const ComponentDefinition *findPart(const ComponentLibrary &library,
                                    const std::string &part_number) {
    for (const ComponentDefinition *definition : library.all()) {
        if (definition && definition->part_number == part_number)
            return definition;
    }
    return nullptr;
}

} // namespace

TEST_CASE("idealized amplifier gives its typed gain, NF, and OIP3", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage lna = idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(lna, nullptr, frequencies, 0);

    CHECK(response.stage == "LNA");
    CHECK(response.stage_reason == 0);
    CHECK(response.active_throw == -1);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    REQUIRE(response.oip3_dBm.values.size() == frequencies.size());
    REQUIRE(response.oip2_dBm.values.size() == frequencies.size());
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(20.0).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(3.0).margin(kMargin));
        CHECK(response.oip3_dBm.values[i] == Approx(30.0).margin(kMargin));
        // The scalar OIP2 default applies while no amp-f block overrides it.
        CHECK(response.oip2_dBm.values[i] == Approx(100.0).margin(kMargin));
        CHECK(response.gain_dB[0].reasons[i] == 0);
        CHECK(response.nf_dB[0].reasons[i] == 0);
        CHECK(response.oip3_dBm.reasons[i] == 0);
        CHECK(response.oip2_dBm.reasons[i] == 0);
    }
}

TEST_CASE("Switch budget uses its intercept without compressing the small-signal comb",
          "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto stage = idealStage("SW", "rf_switch_spdt",
                                  {{"active_throw", 1},
                                   {"insertion_loss_dB", 3.0},
                                   {"enable_nonlinear", true},
                                   {"oip3_dBm", -25.0}});
    const auto response = evaluator.evaluate(stage, nullptr, {100e6, 110e6}, 0);
    CAPTURE(reasons.at(response.stage_reason));
    REQUIRE(response.stage_reason == 0);
    CHECK(response.active_throw == 1);
    CHECK(response.gain_dB.at(1).values.at(0) == Approx(-3.0));
    CHECK(response.oip3_dBm.values.at(0) == Approx(-25.0));
    CHECK(response.oip2_dBm.values.at(0) == kInf);
}

TEST_CASE("attenuator NF equals its loss", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage att = idealStage("ATT", "attenuator", {{"atten_dB", 6.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(att, nullptr, frequencies, 0);

    CHECK(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(-6.0).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(6.0).margin(kMargin));
        CHECK(response.oip3_dBm.values[i] == kInf);
        CHECK(response.oip2_dBm.values[i] == kInf);
        CHECK(reasons.at(response.oip3_dBm.reasons[i]) == "Stage 'ATT' is linear.");
        CHECK(reasons.at(response.oip2_dBm.reasons[i]) == "Stage 'ATT' is linear.");
    }
}

TEST_CASE("digital step attenuator stage applies ref loss plus code times step",
          "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    // ZX76-31R5A-PN+ defaults: code 21 selects 1.4 + 21 * 0.5 = 11.9 dB,
    // so gain is -11.9 dB and the passive NF equals the loss.
    const RfBudgetStage dsa = idealStage("DSA", "digital_step_attenuator", {{"code", 21}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(dsa, nullptr, frequencies, 0);

    CHECK(response.stage == "DSA");
    CHECK(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(-11.9).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(11.9).margin(kMargin));
    }
}

TEST_CASE("Nonlinear DSA budget uses linear loss and the derived OIP3", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto stage = idealStage("DSA", "digital_step_attenuator",
                                  {{"enable_nonlinear", true}, {"p1db_dBm", -30.0}});
    const auto response = evaluator.evaluate(stage, nullptr, grid(1e9, 2e9, 2), 0);
    INFO(reasons.at(response.stage_reason));
    REQUIRE(response.stage_reason == 0);
    CHECK(response.gain_dB.at(0).values.at(0) == Approx(-1.4).margin(kMargin));
    CHECK(response.nf_dB.at(0).values.at(0) == Approx(1.4).margin(kMargin));
    CHECK(response.oip3_dBm.values.at(0) == Approx(-20.4));
    CHECK(response.oip2_dBm.values.at(0) == kInf);
}

TEST_CASE("Ideal DSA budget stage ignores unsupported Touchstone attachments",
          "[rf_budget][stage]") {
    ComponentLibrary library;
    ComponentDefinition definition;
    definition.type = "digital_step_attenuator";
    definition.part_number = "Ideal DSA";
    definition.parameters = {{"bit_depth", 6}, {"step_dB", 0.5}, {"ref_loss_dB", 1.4}};
    definition.data_files.push_back({"s_parameters", "ignored.s2p"});
    library.upsert(definition);

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto stage = libraryStage("DSA", definition.type, definition.part_number);
    const auto response = evaluator.evaluate(stage, nullptr, grid(1e9, 2e9, 2), 0);
    INFO(reasons.at(response.stage_reason));
    REQUIRE(response.stage_reason == 0);
    CHECK(response.gain_dB.at(0).values.at(0) == Approx(-1.4).margin(kMargin));
    CHECK(response.gain_dB.at(0).values.at(1) == Approx(-1.4).margin(kMargin));
}

TEST_CASE("Measured DSA budget stage refuses late-bound library data", "[rf_budget][stage]") {
    ComponentLibrary library;
    ComponentDefinition definition;
    definition.type = "digital_step_attenuator";
    definition.part_number = "Measured part";
    definition.parameters = {
        {"bit_depth", 6},
        {"step_dB", 0.5},
        {"ref_loss_dB", 1.4},
        {"sparam_states", nlohmann::json::array({{{"code", 6}, {"file", "six.s2p"}}})}};
    library.upsert(definition);
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto stage = libraryStage("Measured DSA", definition.type, definition.part_number);
    const auto response = evaluator.evaluate(stage, nullptr, grid(1e9, 2e9, 2), 0);
    REQUIRE(response.stage_reason != 0);
    CHECK(reasons.at(response.stage_reason).find("pinned project asset binding") !=
          std::string::npos);
}

TEST_CASE("splitter outputs read -3.0103 dB and NF 3.0103 dB on both ports", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage split = idealStage("SPLIT", "splitter");
    const auto frequencies = grid(1.0e9, 1.1e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(split, nullptr, frequencies, 0);

    CHECK(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 2);
    REQUIRE(response.nf_dB.size() == 2);
    const double expected_dB = 10.0 * std::log10(0.5);
    for (std::size_t port = 0; port < 2; ++port) {
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            CHECK(response.gain_dB[port].values[i] == Approx(expected_dB).margin(kMargin));
            CHECK(response.nf_dB[port].values[i] == Approx(-expected_dB).margin(kMargin));
        }
    }
}

TEST_CASE("idealized mixer gives flat conversion gain, NF, and IIP3", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"iip3_dBm", 15.0},
                                          {"image_rejection_dB", 20.0},
                                          {"sideband", 1}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    CHECK(response.stage_reason == 0);
    CHECK(response.is_mixer);
    CHECK(response.lo_freq_Hz == Approx(2.5e9).margin(kMargin));
    CHECK(response.image_rejection_dB == Approx(20.0).margin(kMargin));
    CHECK(response.sideband == 1);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(-6.0).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(10.0).margin(kMargin));
        // Input-referred IIP3 plus conversion gain is the output intercept.
        CHECK(response.oip3_dBm.values[i] == Approx(9.0).margin(kMargin));
        CHECK(response.gain_dB[0].reasons[i] == 0);
    }
}

TEST_CASE("a mixer without IIP3 reads linear with its reason", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage(
        "MIX", "mixer", {{"lo_freq_Hz", 2.5e9}, {"conv_gain_dB", -6.0}, {"nf_dB", 10.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.oip3_dBm.values.size() == frequencies.size());
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.oip3_dBm.values[i] == kInf);
        CHECK(reasons.at(response.oip3_dBm.reasons[i]) == "Stage 'MIX' has no IIP3 set.");
    }
}

TEST_CASE("a mode override sets the mixer image settings", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"image_rejection_dB", 20.0},
                                          {"sideband", 1}});
    const std::map<std::string, double> overrides{{"image_rejection_dB", 40.0}, {"sideband", 0.0}};
    const auto frequencies = grid(1.0e9, 2.0e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, &overrides, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    CHECK(response.image_rejection_dB == Approx(40.0).margin(kMargin));
    CHECK(response.sideband == 0);
    // The engine keys are untouched by the budget-only override.
    CHECK(response.gain_dB[0].values[0] == Approx(-6.0).margin(kMargin));
}

TEST_CASE("a bad mixer setting becomes a stage reason", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"image_rejection_dB", -1.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason != 0);
    CHECK(reasons.at(response.stage_reason) ==
          "Stage 'MIX' setting 'image_rejection_dB' must be a finite number from 0 to 200.");
    for (const double value : response.gain_dB[0].values)
        CHECK(std::isnan(value));
}

TEST_CASE("a library mixer supplies LO, conversion gain, and NF", "[rf_budget][stage]") {
    ComponentLibrary library;
    library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    RfBudgetStage mix = libraryStage("MIX", "mixer", "ZAD-1-1+");
    mix.params = {{"image_rejection_dB", 25.0}, {"sideband", 1}};
    const auto frequencies = grid(1.0e8, 2.0e8, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    CHECK(response.is_mixer);
    CHECK(response.lo_freq_Hz == Approx(1.0e8).margin(1.0));
    CHECK(response.gain_dB[0].values[0] == Approx(-4.83).margin(kMargin));
    CHECK(response.nf_dB[0].values[0] == Approx(5.3).margin(kMargin));
    CHECK(response.image_rejection_dB == Approx(25.0).margin(kMargin));
}

TEST_CASE("checkRfBudgetParams points at a bad mixer setting", "[rf_budget][stage]") {
    RfBudget budget;
    budget.point_count = 5;
    budget.stages.push_back(idealStage("MIX", "mixer", {{"lo_freq_Hz", 2.5e9}, {"sideband", 2.0}}));
    budget.outputs.push_back({"IF", "MIX", 0});
    const auto issue = checkRfBudgetParams(budget);
    REQUIRE(issue.has_value());
    CHECK(issue->path == "/budget/stages/0/params");
    CHECK(issue->result.path == "sideband");
    CHECK(paramWriteMessage(issue->result) == "'sideband' must be 0 (low side) or 1 (high side)");
}

TEST_CASE("ideal BPF stopband is no transmission", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage bpf = idealStage(
        "BPF", "filter", {{"filter_type", 2}, {"fc_low_Hz", 1.0e9}, {"fc_high_Hz", 2.0e9}});
    const auto frequencies = grid(0.5e9, 2.5e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(bpf, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    CHECK(response.gain_dB[0].values[0] == -kInf);
    CHECK(response.nf_dB[0].values[0] == kInf);
    CHECK(reasons.at(response.gain_dB[0].reasons[0]) ==
          "Stage 'BPF' passes no signal at this frequency.");
    CHECK(reasons.at(response.nf_dB[0].reasons[0]) ==
          "Stage 'BPF' passes no signal at this frequency.");
    CHECK(response.gain_dB[0].values[2] == Approx(0.0).margin(kMargin));
    CHECK(response.nf_dB[0].values[2] == Approx(0.0).margin(kMargin));
    CHECK(response.gain_dB[0].reasons[2] == 0);
}

TEST_CASE("override selects the switch throw", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage sw = idealStage("SW", "rf_switch_spdt");
    const std::map<std::string, double> overrides{{"active_throw", 1.0}};
    const auto frequencies = grid(1.0e9, 1.1e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(sw, &overrides, frequencies, 0);

    CHECK(response.stage_reason == 0);
    CHECK(response.active_throw == 1);
    REQUIRE(response.gain_dB.size() == 2);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[1].values[i] == Approx(-0.5).margin(kMargin));
        CHECK(response.gain_dB[0].values[i] == Approx(-40.0).margin(kMargin));
    }
}

TEST_CASE("Configured S-parameter amplifier noise figure reaches circuit and RF Budget",
          "[rf_budget][stage]") {
    LibraryDir_test_rf_budget_stage dir;
    dir.writeFile("example-gain.s2p", "# MHz S DB R 50\n"
                                      "40 -100 0 -6 0 -100 0 -100 0\n"
                                      "50 -100 0 15.822936 0 -100 0 -100 0\n"
                                      "60 -100 0 20 0 -100 0 -100 0\n");
    dir.writeDefinition(
        "amp.json", amplifierDefinition("AM1084-example", {{"gain_dB", 15.0}, {"nf_dB", 2.3}},
                                        nlohmann::json::array({{{"type", "s_parameters"},
                                                                {"path", "example-gain.s2p"}}})));
    ComponentLibrary library;
    library.scan(dir.root().string());
    const ComponentDefinition *definition = findPart(library, "AM1084-example");
    REQUIRE(definition);

    const auto frequencies = grid(30e6, 70e6, 5);

    // Reference: a Network Analyzer sweep from a generator through the instantiated part.
    CircuitRuntime runtime;
    GraphEditorActions editor_actions(runtime);
    const auto *generator_descriptor = ComponentTypeRegistry::instance().find("generator");
    REQUIRE(generator_descriptor);
    IComponentEngine *generator = runtime.createComponent(generator_descriptor->create);
    REQUIRE(generator);
    IComponentEngine *amp = library.instantiate(*definition, runtime, editor_actions);
    REQUIRE(amp);
    auto *amplifier = dynamic_cast<AmplifierEngine *>(amp);
    REQUIRE(amplifier);
    // Compression at -30 dBm is about 0.003 dB and would break the tolerance.
    amplifier->setEnableNonlinear(false);
    REQUIRE(runtime.connect(generator->outputPinId(), amp->inputPinId()).has_value());

    ChainHost host({generator, amp});
    NetworkAnalyzerEngine analyzer(runtime.graph(), host);
    analyzer.setStartFrequency(frequencies.front());
    analyzer.setStopFrequency(frequencies.back());
    analyzer.setPoints(static_cast<int>(frequencies.size()));
    analyzer.setStimulusPower(-30.0);
    analyzer.setPointA(generator->outputPinId());
    analyzer.setPointB(amp->outputPinId());
    analyzer.update();
    REQUIRE(analyzer.sweepFrequencies() == frequencies);
    REQUIRE(analyzer.gainDb().size() == frequencies.size());

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const RfBudgetStageResponse response = evaluator.evaluate(
        libraryStage("LNA", "amplifier", "AM1084-example"), nullptr, frequencies, 0);
    CHECK(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    CHECK(response.has_sparam_band);
    CHECK(response.sparam_min_Hz == Approx(40e6));
    CHECK(response.sparam_max_Hz == Approx(60e6));

    constexpr double expected_gains[] = {-6.0, 15.822936, 20.0};
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CAPTURE(frequencies[i]);
        if (i == 0 || i == 4) {
            CHECK(std::isnan(analyzer.gainDb()[i]));
            CHECK(std::isnan(response.gain_dB[0].values[i]));
            CHECK(std::isnan(response.nf_dB[0].values[i]));
            CHECK(std::isnan(analyzer.noiseFigureDb()[i]));
            CHECK(reasons.at(response.gain_dB[0].reasons[i]) ==
                  "Stage 'LNA': S-parameter data does not cover this frequency.");
            continue;
        }
        CHECK(analyzer.gainDb()[i] == Approx(expected_gains[i - 1]).margin(kMargin));
        CHECK(response.gain_dB[0].values[i] == Approx(expected_gains[i - 1]).margin(kMargin));
        CHECK(analyzer.noiseFigureDb()[i] == Approx(2.3).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(2.3).margin(kMargin));
        CHECK(response.gain_dB[0].reasons[i] == 0);
        CHECK(response.nf_dB[0].reasons[i] == 0);
    }
}

TEST_CASE("AM1084 budget handoff keeps project Touchstone with a global copy",
          "[rf_budget][stage][library_precedence]") {
    LibraryDir_test_rf_budget_stage project;
    LibraryDir_test_rf_budget_stage global;
    project.writeFile("AM1084.s2p", "# MHz S DB R 50\n"
                                    "40 -100 0 15 0 -100 0 -100 0\n"
                                    "50 -100 0 15.822936 0 -100 0 -100 0\n");
    project.writeDefinition("AM1084.json",
                            amplifierDefinition("AM1084", {{"gain_dB", 15.0}, {"nf_dB", 2.3}},
                                                nlohmann::json::array({{{"type", "s_parameters"},
                                                                        {"path", "AM1084.s2p"}}})));
    global.writeDefinition("AM1084.json", amplifierDefinition("AM1084", {{"gain_dB", 3.0}}));

    const int global_position = GENERATE(-1, 0, 1); // absent, before project, after project
    CAPTURE(global_position);
    ComponentLibrary library;
    if (global_position == 0)
        library.scan(global.root().string(), DefinitionSource::Global);
    library.scan(project.root().string(), DefinitionSource::Project);
    if (global_position == 1)
        library.scan(global.root().string(), DefinitionSource::Global);

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto response = evaluator.evaluate(libraryStage("LNA", "amplifier", "am1084"), nullptr,
                                             grid(40e6, 50e6, 2), 0);
    INFO(reasons.at(response.stage_reason));
    REQUIRE(response.stage_reason == 0);
    CHECK(response.gain_dB.at(0).values.at(1) == Approx(15.822936).margin(kMargin));
    CHECK(response.nf_dB.at(0).values.at(1) == Approx(2.3).margin(kMargin));
}

TEST_CASE("Budget ambiguity identifies both top-priority definitions",
          "[rf_budget][stage][library_precedence]") {
    LibraryDir_test_rf_budget_stage dir;
    dir.writeDefinition("first.json", amplifierDefinition("AM1084", {{"gain_dB", 12.0}}));
    dir.writeDefinition("second.json", amplifierDefinition("am1084", {{"gain_dB", 15.0}}));
    dir.writeDefinition("global.json", amplifierDefinition("AM1084", {{"gain_dB", 3.0}}));
    ComponentLibrary library;
    library.loadFile((dir.root() / "first.json").string(), DefinitionSource::Project);
    library.loadFile((dir.root() / "second.json").string(), DefinitionSource::Project);
    library.loadFile((dir.root() / "global.json").string(), DefinitionSource::Global);
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto response = evaluator.evaluate(libraryStage("LNA", "amplifier", "AM1084"), nullptr,
                                             grid(40e6, 50e6, 2), 0);
    REQUIRE(response.stage_reason != 0);
    const auto reason = reasons.at(response.stage_reason);
    CHECK(reason.find("Project") != std::string::npos);
    CHECK(reason.find("first.json") != std::string::npos);
    CHECK(reason.find("second.json") != std::string::npos);
    CHECK(reason.find("global.json") == std::string::npos);
    CHECK(reason.find("rename") != std::string::npos);
}

TEST_CASE("library part whose file does not load has no values", "[rf_budget][stage]") {
    LibraryDir_test_rf_budget_stage dir;
    dir.writeDefinition("missing.json",
                        amplifierDefinition("MISS-2", {{"gain_dB", 30.0}, {"nf_dB", 1.5}},
                                            nlohmann::json::array({{{"type", "s_parameters"},
                                                                    {"path", "missing.s2p"}}})));
    ComponentLibrary library;
    library.scan(dir.root().string());
    REQUIRE(findPart(library, "MISS-2"));

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response =
        evaluator.evaluate(libraryStage("MISS", "amplifier", "MISS-2"), nullptr, frequencies, 0);

    REQUIRE(response.stage_reason != 0);
    CHECK(reasons.at(response.stage_reason).find("did not load") != std::string::npos);
    REQUIRE(response.gain_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(std::isnan(response.gain_dB[0].values[i]));
        CHECK(response.gain_dB[0].reasons[i] == response.stage_reason);
        CHECK(response.gain_dB[0].values[i] != 30.0); // never the scalar fallback
    }
}

TEST_CASE("a library part whose engine params throw becomes a per-stage reason",
          "[rf_budget][stage]") {
    LibraryDir_test_rf_budget_stage dir;
    // `enable_nonlinear` is an engine-state key the library schema does not type-check, so a
    // hand-written definition can carry a string and make deserialize() throw.
    dir.writeDefinition(
        "badnl.json",
        amplifierDefinition("BADNL-1", {{"gain_dB", 10.0}, {"enable_nonlinear", "yes"}}));
    ComponentLibrary library;
    library.scan(dir.root().string());
    REQUIRE(findPart(library, "BADNL-1"));

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    RfBudgetStageResponse response;
    REQUIRE_NOTHROW(response = evaluator.evaluate(libraryStage("BAD", "amplifier", "BADNL-1"),
                                                  nullptr, frequencies, 0));

    REQUIRE(response.stage_reason != 0);
    const std::string reason = reasons.at(response.stage_reason);
    CHECK(reason.find("Library part 'BADNL-1' did not load: ") == 0);
    CHECK(reason.find("type must be boolean") != std::string::npos);
    REQUIRE(response.gain_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(std::isnan(response.gain_dB[0].values[i]));
        CHECK(response.gain_dB[0].reasons[i] == response.stage_reason);
    }
}

TEST_CASE("AMP intercept outside the file band has no OIP3 value", "[rf_budget][stage]") {
    LibraryDir_test_rf_budget_stage dir;
    dir.writeFile("table.amp", "S RI R 50\nFREQ GHZ\n1.0 0.5 0.0 2.0 0.0 0.0 0.0 0.3 0.0\n"
                               "OIP3 dBm\nFREQ GHZ\n1.0 10.0\n1.3 20.0\n");
    dir.writeDefinition("amp.json",
                        amplifierDefinition("AMP-BAND", {{"gain_dB", 20.0},
                                                         {"nf_dB", 2.0},
                                                         {"enable_nonlinear", true},
                                                         {"amp_filepath", "table.amp"}}));
    ComponentLibrary library;
    library.scan(dir.root().string());
    REQUIRE(findPart(library, "AMP-BAND"));

    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response =
        evaluator.evaluate(libraryStage("LNA2", "amplifier", "AMP-BAND"), nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.oip3_dBm.values.size() == frequencies.size());
    CHECK(response.oip3_dBm.values[0] == Approx(10.0).margin(kMargin));
    CHECK(response.oip3_dBm.reasons[0] == 0);
    for (std::size_t i = 2; i < frequencies.size(); ++i) {
        CHECK(std::isnan(response.oip3_dBm.values[i]));
        CHECK(reasons.at(response.oip3_dBm.reasons[i]) ==
              "Stage 'LNA2': AMP OIP3 data does not cover this frequency.");
    }
}

TEST_CASE("cached amplifier keeps its OIP3 across modes", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage lna = idealStage(
        "LNA", "amplifier",
        {{"gain_dB", 20.0}, {"nf_dB", 2.0}, {"enable_nonlinear", true}, {"oip3_dBm", 25.0}});
    const RfBudgetStageResponse first = evaluator.evaluate(lna, nullptr, grid(1.0e9, 2.0e9, 5), 0);
    const RfBudgetStageResponse second = evaluator.evaluate(lna, nullptr, grid(2.0e9, 3.0e9, 5), 0);

    REQUIRE(first.oip3_dBm.values.size() == 5);
    REQUIRE(second.oip3_dBm.values.size() == 5);
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(std::isfinite(first.oip3_dBm.values[i]));
        CHECK(std::isfinite(second.oip3_dBm.values[i]));
        CHECK(first.oip3_dBm.values[i] == Approx(25.0).margin(kMargin));
        CHECK(second.oip3_dBm.values[i] == Approx(25.0).margin(kMargin));
        CHECK(second.oip3_dBm.reasons[i] == 0);
    }
}

TEST_CASE("refused params and overrides name the key", "[rf_budget][stage]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 1.1e9, 3);

    const RfBudgetStage typo = idealStage("LNA", "amplifier", {{"gian_dB", 20.0}});
    const RfBudgetStageResponse typo_response = evaluator.evaluate(typo, nullptr, frequencies, 0);
    REQUIRE(typo_response.stage_reason != 0);
    CHECK(reasons.at(typo_response.stage_reason) ==
          "Stage 'LNA' params refused: unknown key 'gian_dB'");

    const RfBudgetStage coax = idealStage("COAX", "coax");
    const std::map<std::string, double> overrides{{"preset_index", 0.0}};
    const RfBudgetStageResponse coax_response =
        evaluator.evaluate(coax, &overrides, frequencies, 0);
    REQUIRE(coax_response.stage_reason != 0);
    const std::string &message = reasons.at(coax_response.stage_reason);
    CHECK(message.starts_with("Mode override 'COAX.preset_index' refused: "));
    CHECK(message.find("'preset_index'") != std::string::npos);
}

TEST_CASE("checkRfBudgetParams reports the JSON pointer", "[rf_budget][stage]") {
    RfBudget bad_params;
    bad_params.stages.push_back(idealStage("LNA", "amplifier", {{"gain_dB", 20.0}}));
    bad_params.stages.push_back(idealStage("ATT", "amplifier", {{"gian_dB", 6.0}}));
    bad_params.outputs.push_back({"RX", "ATT", 0});

    const auto params_issue = checkRfBudgetParams(bad_params);
    REQUIRE(params_issue.has_value());
    CHECK(params_issue->path == "/budget/stages/1/params");
    CHECK(params_issue->result.status == ParamWriteStatus::UnknownKey);

    RfBudget bad_override;
    bad_override.stages.push_back(idealStage("ATT", "coax"));
    bad_override.outputs.push_back({"RX", "ATT", 0});
    bad_override.modes.push_back({1, {{"ATT", {{"preset_index", 0.0}}}}});

    const auto override_issue = checkRfBudgetParams(bad_override);
    REQUIRE(override_issue.has_value());
    CHECK(override_issue->path == "/budget/modes/0/overrides/ATT");
    CHECK(override_issue->result.status == ParamWriteStatus::TypeMismatch);
    CHECK(override_issue->result.path == "preset_index");
}

TEST_CASE("antenna RX budget applies receive transfer without reporting EIRP",
          "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const std::vector<double> frequencies{1.0e9, 2.0e9};

    const RfBudgetStage rx = idealStage("RX ANT", "antenna",
                                        {{"role", "RX"},
                                         {"gain_dBi", 12.0},
                                         {"feed_loss_dB", 2.0},
                                         {"path_loss_mode", "Explicit dB loss"},
                                         {"path_loss_dB", 3.0}});
    const RfBudgetStageResponse rx_response = evaluator.evaluate(rx, nullptr, frequencies, 0);

    REQUIRE(rx_response.stage_reason == 0);
    REQUIRE_FALSE(rx_response.is_antenna);
    REQUIRE(rx_response.gain_dB.size() == 1);
    REQUIRE(rx_response.nf_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(rx_response.gain_dB[0].values[i] == Approx(7.0).margin(kMargin));
        CHECK(rx_response.nf_dB[0].values[i] == Approx(0.0).margin(1e-6));
    }

    const auto rx_cascade =
        cascadeRfBudgetPath({{&rx_response, 0, 0, frequencies, 0}}, -20.0, "RX mode", reasons);
    REQUIRE(rx_cascade.size() == 1);
    REQUIRE_FALSE(rx_cascade[0].is_antenna);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(rx_cascade[0].level_dBm.values[i] == Approx(-13.0).margin(kMargin));
        CHECK(std::isnan(rx_cascade[0].eirp_dBm.values[i]));
    }
    const RfBudgetStage tx =
        idealStage("TX ANT", "antenna", {{"gain_dBi", 12.0}, {"feed_loss_dB", 2.0}});
    const RfBudgetStageResponse tx_response = evaluator.evaluate(tx, nullptr, frequencies, 0);
    REQUIRE(tx_response.stage_reason == 0);
    CHECK(tx_response.is_antenna);
    REQUIRE(tx_response.gain_dB.size() == 1);
    for (double gain : tx_response.gain_dB[0].values)
        CHECK(gain == Approx(10.0).margin(kMargin));
    const auto tx_cascade =
        cascadeRfBudgetPath({{&tx_response, 0, 0, frequencies, 0}}, -20.0, "TX mode", reasons);
    REQUIRE(tx_cascade.size() == 1);
    REQUIRE(tx_cascade[0].is_antenna);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(tx_cascade[0].level_dBm.values[i] == Approx(-10.0).margin(kMargin));
        CHECK(tx_cascade[0].eirp_dBm.values[i] == Approx(-10.0).margin(kMargin));
    }
}

TEST_CASE("antenna RX budget applies free-space loss per frequency", "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const std::vector<double> frequencies{1.0e9, 2.0e9};
    const double distance_m = 10.0;
    const RfBudgetStage rx = idealStage("RX ANT", "antenna",
                                        {{"role", "RX"},
                                         {"gain_dBi", 12.0},
                                         {"feed_loss_dB", 2.0},
                                         {"path_loss_mode", "Free-space (distance)"},
                                         {"distance_m", distance_m}});
    const RfBudgetStageResponse response = evaluator.evaluate(rx, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    REQUIRE_FALSE(response.is_antenna);
    REQUIRE(response.gain_dB.size() == 1);
    const auto cascade =
        cascadeRfBudgetPath({{&response, 0, 0, frequencies, 0}}, -20.0, "RX mode", reasons);
    REQUIRE(cascade.size() == 1);
    REQUIRE_FALSE(cascade[0].is_antenna);
    constexpr double c_m_per_s = 299792458.0;
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        const double loss_dB =
            20.0 * std::log10(4.0 * std::numbers::pi * distance_m * frequencies[i] / c_m_per_s);
        const double expected_gain_dB = 12.0 - 2.0 - loss_dB;
        CHECK(response.gain_dB[0].values[i] == Approx(expected_gain_dB).margin(kMargin));
        CHECK(cascade[0].level_dBm.values[i] == Approx(-20.0 + expected_gain_dB).margin(kMargin));
        CHECK(std::isnan(cascade[0].eirp_dBm.values[i]));
    }
}

TEST_CASE("idealized ADC maps Nyquist zones, spectral inversion, and decimated output",
          "[rf_budget][adc]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    // D = 1 and no NCO keep the ±Fs/2 output band, so zones 1, 2, and 3 all reach it.
    const RfBudgetStage adc = idealStage("ADC", "adc",
                                         {{"sample_rate_Hz", 1.0e9},
                                          {"decimation", 1.0},
                                          {"nco_fs_fraction", 0.0},
                                          {"nsd_dBm_per_Hz", -200.0}});
    const std::vector<double> frequencies{0.1e9, 0.6e9, 1.1e9};
    const RfBudgetStageResponse response = evaluator.evaluate(adc, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    REQUIRE(response.nyquist_zone.values.size() == 3);
    CHECK(response.is_adc);
    CHECK(response.nyquist_zone.values[0] == Approx(1.0));
    CHECK(response.nyquist_zone.values[1] == Approx(2.0));
    CHECK(response.nyquist_zone.values[2] == Approx(3.0));
    CHECK(response.spectral_inversion.values[0] == 0.0);
    CHECK(response.spectral_inversion.values[1] == 1.0);
    CHECK(response.spectral_inversion.values[2] == 0.0);
    // Both real images survive at D = 1: 0 dB power gain and the zone-2 mirror at -0.4 GHz.
    CHECK(response.gain_dB[0].values[0] == Approx(0.0).margin(kMargin));
    CHECK(response.gain_dB[0].values[1] == Approx(0.0).margin(kMargin));
    CHECK(response.gain_dB[0].values[2] == Approx(0.0).margin(kMargin));
    CHECK(response.adc_output_frequency_Hz.values[0] == Approx(0.1e9).margin(1.0));
    CHECK(response.adc_output_frequency_Hz.values[1] == Approx(-0.4e9).margin(1.0));
    CHECK(response.adc_output_frequency_Hz.values[2] == Approx(0.1e9).margin(1.0));
    // 0.1 GHz and 1.1 GHz alias to the same output pair; 0.6 GHz is distinct.
    CHECK(response.alias_collision.values[0] == 1.0);
    CHECK(response.alias_collision.values[1] == 0.0);
    CHECK(response.alias_collision.values[2] == 1.0);

    // Internal noise: two surviving images each carry half the tone, so F = 1 + N_add/kT.
    const double nsd_lin = 0.001 * std::pow(10.0, -200.0 / 10.0);
    const double expected_nf = 10.0 * std::log10(1.0 + nsd_lin / (k * T));
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.nf_dB[0].values[i] == Approx(expected_nf).margin(1e-6));
        CHECK(response.nf_dB[0].reasons[i] == 0);
    }
    // Linear: OIP3 and OIP2 are +inf with a stated reason.
    CHECK(std::isinf(response.oip3_dBm.values[0]));
    CHECK(response.oip3_dBm.values[0] > 0.0);
    CHECK(std::isinf(response.oip2_dBm.values[0]));
    CHECK(response.oip2_dBm.values[0] > 0.0);
}

TEST_CASE("ADC decimation filter rejects out-of-band zones and attenuates its transition",
          "[rf_budget][adc]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const std::vector<double> frequencies{0.1e9, 0.3e9};

    // D = 2, no NCO, ideal filter: output band ±0.25 GHz. 0.1 GHz keeps both images; 0.3 GHz
    // has both images outside the ideal passband and is rejected.
    const RfBudgetStage ideal = idealStage("IDEAL", "adc",
                                           {{"sample_rate_Hz", 1.0e9},
                                            {"decimation", 2.0},
                                            {"nco_fs_fraction", 0.0},
                                            {"nsd_dBm_per_Hz", -200.0}});
    const RfBudgetStageResponse rejected = evaluator.evaluate(ideal, nullptr, frequencies, 0);
    REQUIRE(rejected.stage_reason == 0);
    CHECK(rejected.gain_dB[0].values[0] == Approx(0.0).margin(kMargin));
    CHECK(rejected.adc_output_frequency_Hz.values[0] == Approx(0.1e9).margin(1.0));
    CHECK(rejected.gain_dB[0].values[1] == -kInf);
    CHECK(rejected.nf_dB[0].values[1] == kInf);
    CHECK(std::isnan(rejected.adc_output_frequency_Hz.values[1]));
    CHECK(rejected.gain_dB[0].reasons[1] != 0);

    // Default NCO = Fs/4 at D = 2: one image of 0.1 GHz survives, so gain is half power.
    const RfBudgetStage default_adc = idealStage("DEFAULT", "adc", {{"nsd_dBm_per_Hz", -200.0}});
    const RfBudgetStageResponse single = evaluator.evaluate(default_adc, nullptr, {0.1e9}, 0);
    REQUIRE(single.stage_reason == 0);
    CHECK(single.gain_dB[0].values[0] == Approx(10.0 * std::log10(0.5)).margin(1e-6));
    CHECK(single.adc_output_frequency_Hz.values[0] == Approx(-0.15e9).margin(1.0));
    const double nsd_lin = 0.001 * std::pow(10.0, -200.0 / 10.0);
    CHECK(single.nf_dB[0].values[0] ==
          Approx(10.0 * std::log10(1.0 + nsd_lin / (k * T))).margin(1e-6));

    // Finite filter: 0.3 GHz sits at fp + transition = 0.3 GHz, the stopband floor 60 dB down;
    // its sampled tone folds through k = 1 to -0.2 GHz at that attenuated level.
    const RfBudgetStage finite = idealStage("FINITE", "adc",
                                            {{"sample_rate_Hz", 1.0e9},
                                             {"decimation", 2.0},
                                             {"nco_fs_fraction", 0.0},
                                             {"decimation_filter", true},
                                             {"decimation_stopband_dB", 60.0},
                                             {"decimation_transition_Hz", 50e6},
                                             {"nsd_dBm_per_Hz", -200.0}});
    const RfBudgetStageResponse folded = evaluator.evaluate(finite, nullptr, {0.3e9}, 0);
    REQUIRE(folded.stage_reason == 0);
    CHECK(folded.gain_dB[0].values[0] == Approx(-60.0).margin(1e-6));
    CHECK(folded.adc_output_frequency_Hz.values[0] == Approx(-0.2e9).margin(1.0));
}

TEST_CASE("ADC quantization noise follows the full-scale and ENOB convention", "[rf_budget][adc]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(0.1e9, 0.2e9, 2);

    // +10 dBm full scale, 14-bit ENOB, no NSD noise. Total quantization noise over Fs/2 is
    // P_FS * 10^(-(6.02*ENOB+1.76)/10); the one-sided density is that over Fs/2.
    const RfBudgetStage adc = idealStage(
        "ADC", "adc", {{"nsd_dBm_per_Hz", -200.0}, {"full_scale_dBm", 10.0}, {"enob", 14.0}});
    const RfBudgetStageResponse response = evaluator.evaluate(adc, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    const double fs_power_W = 0.01; // +10 dBm
    const double nsd_lin = 0.001 * std::pow(10.0, -200.0 / 10.0);
    const double quant_total_W = fs_power_W * std::pow(10.0, -(6.02 * 14.0 + 1.76) / 10.0);
    const double quant_nsd = quant_total_W / (1.0e9 / 2.0);
    const double expected_nf = 10.0 * std::log10(1.0 + (nsd_lin + quant_nsd) / (k * T));
    for (std::size_t i = 0; i < frequencies.size(); ++i)
        CHECK(response.nf_dB[0].values[i] == Approx(expected_nf).margin(1e-6));
}

TEST_CASE("ADC aperture jitter noise rises with frequency, referred to full scale",
          "[rf_budget][adc]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(0.1e9, 0.2e9, 3);

    // 100 fs jitter at +10 dBm full scale: the stage density at f is P_FS*(2*pi*f*tj)^2/(Fs/2).
    const RfBudgetStage adc = idealStage(
        "ADC", "adc",
        {{"nsd_dBm_per_Hz", -200.0}, {"full_scale_dBm", 10.0}, {"aperture_jitter_fs", 100.0}});
    const RfBudgetStageResponse response = evaluator.evaluate(adc, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    const double jitter_s = 100e-15;
    const double nsd_lin = 0.001 * std::pow(10.0, -200.0 / 10.0);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        const double f_Hz = frequencies[i];
        const double jitter_nsd =
            0.01 * std::pow(2.0 * std::numbers::pi * f_Hz * jitter_s, 2.0) / (1.0e9 / 2.0);
        const double expected_nf = 10.0 * std::log10(1.0 + (nsd_lin + jitter_nsd) / (k * T));
        CHECK(response.nf_dB[0].values[i] == Approx(expected_nf).margin(1e-6));
    }
    CHECK(response.nf_dB[0].values.back() > response.nf_dB[0].values.front());
}

TEST_CASE("combiner stages report passive loss and termination noise",
          "[rf_budget][stage][combiner]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 1.1e9, 2);

    for (int port : {0, 1}) {
        const RfBudgetStage comb = idealStage("COMB", "combiner", {});
        const RfBudgetStageResponse response = evaluator.evaluate(comb, nullptr, frequencies, port);
        REQUIRE(response.stage_reason == 0);
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            CHECK(response.gain_dB[0].values[i] == Approx(-3.0102999566).margin(1e-6));
            // One input terminated at 290 K: output noise kT across half-power gain.
            CHECK(response.nf_dB[0].values[i] == Approx(3.0102999566).margin(1e-6));
        }
    }

    for (int port : {0, 3}) {
        const RfBudgetStage comb = idealStage("COMB4", "combiner_4to1", {});
        const RfBudgetStageResponse response = evaluator.evaluate(comb, nullptr, frequencies, port);
        REQUIRE(response.stage_reason == 0);
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            CHECK(response.gain_dB[0].values[i] == Approx(-6.020599913).margin(1e-6));
            CHECK(response.nf_dB[0].values[i] == Approx(6.020599913).margin(1e-6));
        }
    }
}

TEST_CASE("s21_profile budget stage interpolates its gain table in linear magnitude",
          "[rf_budget][stage][s21]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 3);
    const nlohmann::ordered_json points = nlohmann::ordered_json::array(
        {{{"freq_Hz", 1.0e9}, {"gain_dB", 0.0}}, {{"freq_Hz", 2.0e9}, {"gain_dB", -6.0}}});
    const RfBudgetStage profile = idealStage("S21", "s21_profile", {{"points", points}});
    const RfBudgetStageResponse response = evaluator.evaluate(profile, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    const double mid_amplitude = 0.5 * (1.0 + std::pow(10.0, -6.0 / 20.0));
    const double mid_gain_dB = 20.0 * std::log10(mid_amplitude);
    CHECK(response.gain_dB[0].values[0] == Approx(0.0).margin(1e-6));
    CHECK(response.gain_dB[0].values[1] == Approx(mid_gain_dB).margin(1e-6));
    CHECK(response.gain_dB[0].values[2] == Approx(-6.0).margin(1e-6));
    // A passive profile's noise figure equals its loss at the attenuated end.
    CHECK(response.nf_dB[0].values[0] == Approx(0.0).margin(1e-6));
    CHECK(response.nf_dB[0].values[1] == Approx(-mid_gain_dB).margin(1e-5));
    CHECK(response.nf_dB[0].values[2] == Approx(6.0).margin(1e-5));
}

TEST_CASE("a mode override sets the ADC parameters", "[rf_budget][adc]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(0.1e9, 0.2e9, 2);

    const RfBudgetStage adc = idealStage("ADC", "adc", {{"nsd_dBm_per_Hz", -155.0}});
    const std::map<std::string, double> overrides{{"nsd_dBm_per_Hz", -174.0}};
    const RfBudgetStageResponse response = evaluator.evaluate(adc, &overrides, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    const double nsd_lin = 0.001 * std::pow(10.0, -174.0 / 10.0);
    const double expected_nf = 10.0 * std::log10(1.0 + nsd_lin / (k * T));
    for (std::size_t i = 0; i < frequencies.size(); ++i)
        CHECK(response.nf_dB[0].values[i] == Approx(expected_nf).margin(1e-6));

    // A refused override names the key.
    const std::map<std::string, double> bad{{"enob", 40.0}};
    const RfBudgetStageResponse refused = evaluator.evaluate(adc, &bad, frequencies, 0);
    REQUIRE(refused.stage_reason != 0);
    CHECK(reasons.at(refused.stage_reason).find("'enob'") != std::string::npos);
}

TEST_CASE("antenna stage applies gain and feed loss with no added noise", "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 5);

    const RfBudgetStage ant =
        idealStage("ANT", "antenna", {{"gain_dBi", 13.0}, {"feed_loss_dB", 1.5}});
    const RfBudgetStageResponse response = evaluator.evaluate(ant, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    REQUIRE(response.gain_dB.size() == 1);
    REQUIRE(response.nf_dB.size() == 1);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(11.5).margin(kMargin));
        // A passive-lossless transducer adds no noise of its own.
        CHECK(response.nf_dB[0].values[i] == Approx(0.0).margin(kMargin));
        CHECK(response.oip3_dBm.values[i] == kInf);
        CHECK(reasons.at(response.oip3_dBm.reasons[i]) == "Stage 'ANT' is linear.");
    }

    // A mode override reaches the engine's own state fields.
    const std::map<std::string, double> overrides{{"gain_dBi", 5.0}, {"feed_loss_dB", 0.5}};
    const RfBudgetStageResponse overridden = evaluator.evaluate(ant, &overrides, frequencies, 0);
    REQUIRE(overridden.stage_reason == 0);
    CHECK(overridden.gain_dB[0].values.front() == Approx(4.5).margin(kMargin));

    // A library part matching the antenna type builds and applies its definition.
    // (Covered indirectly by the shared library path; an idealized antenna is the default.)
}

TEST_CASE("antenna feed loss alone is lossy with 0 dB NF still", "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 1.1e9, 2);

    const RfBudgetStage ant =
        idealStage("ANT", "antenna", {{"gain_dBi", 6.0}, {"feed_loss_dB", 6.0}});
    const RfBudgetStageResponse response = evaluator.evaluate(ant, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    // Effective gain 0 dB: the feed loss cancels the antenna gain exactly.
    CHECK(response.gain_dB[0].values.front() == Approx(0.0).margin(kMargin));
    // Feed loss is not the antenna's own noise: the figure stays 0 dB.
    CHECK(response.nf_dB[0].values.front() == Approx(0.0).margin(kMargin));
}

TEST_CASE("RX antenna budget applies received path loss without EIRP output",
          "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 2);
    const RfBudgetStage ant = idealStage("RX ANT", "antenna",
                                         {{"role", 1},
                                          {"gain_dBi", 13.0},
                                          {"feed_loss_dB", 1.5},
                                          {"path_loss_mode", 1},
                                          {"path_loss_dB", 5.0}});
    const RfBudgetStageResponse response = evaluator.evaluate(ant, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    CHECK_FALSE(response.is_antenna);
    for (double gain : response.gain_dB[0].values)
        CHECK(gain == Approx(6.5).margin(kMargin));
}

TEST_CASE("RX antenna budget includes noise temperature and polarization mismatch",
          "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 2);
    const RfBudgetStage ant = idealStage("RX ANT", "antenna",
                                         {{"role", "RX"},
                                          {"gain_dBi", 12.0},
                                          {"feed_loss_dB", 2.0},
                                          {"path_loss_mode", "Explicit dB loss"},
                                          {"path_loss_dB", 3.0},
                                          {"polarization_mismatch_dB", 4.0},
                                          {"noise_temperature_K", 290.0}});
    const RfBudgetStageResponse response = evaluator.evaluate(ant, nullptr, frequencies, 0);
    REQUIRE(response.stage_reason == 0);
    CHECK_FALSE(response.is_antenna);
    const double gain_dB = 12.0 - 2.0 - 3.0 - 4.0;
    const double transfer = std::pow(10.0, gain_dB / 10.0);
    // Stage stimulus is 290 K, so its output carries G*k*290 plus k*T_ant.
    const double expected_nf_dB = 10.0 * std::log10(1.0 + 1.0 / transfer);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(response.gain_dB[0].values[i] == Approx(gain_dB).margin(kMargin));
        CHECK(response.nf_dB[0].values[i] == Approx(expected_nf_dB).margin(kMargin));
    }

    const std::map<std::string, double> no_noise{{"noise_temperature_K", 0.0}};
    const RfBudgetStageResponse cold = evaluator.evaluate(ant, &no_noise, frequencies, 0);
    REQUIRE(cold.stage_reason == 0);
    for (double nf : cold.nf_dB[0].values)
        CHECK(nf == Approx(0.0).margin(1e-6));

    const auto cascade =
        cascadeRfBudgetPath({{&response, 0, 0, frequencies, 0}}, -20.0, "RX mode", reasons);
    REQUIRE(cascade.size() == 1);
    REQUIRE_FALSE(cascade[0].is_antenna);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        CHECK(cascade[0].level_dBm.values[i] == Approx(-20.0 + gain_dB).margin(kMargin));
        CHECK(std::isnan(cascade[0].eirp_dBm.values[i]));
    }
}

TEST_CASE("TX antenna budget stage feeds an RX antenna stage with path loss",
          "[rf_budget][antenna]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);
    const auto frequencies = grid(1.0e9, 2.0e9, 2);
    const RfBudgetStage tx =
        idealStage("TX ANT", "antenna", {{"gain_dBi", 12.0}, {"feed_loss_dB", 2.0}});
    const RfBudgetStage rx = idealStage("RX ANT", "antenna",
                                        {{"role", "RX"},
                                         {"gain_dBi", 30.0},
                                         {"feed_loss_dB", 0.0},
                                         {"path_loss_mode", "Explicit dB loss"},
                                         {"path_loss_dB", 20.0},
                                         {"polarization_mismatch_dB", 2.0}});
    const RfBudgetStageResponse tx_response = evaluator.evaluate(tx, nullptr, frequencies, 0);
    const RfBudgetStageResponse rx_response = evaluator.evaluate(rx, nullptr, frequencies, 0);
    REQUIRE(tx_response.stage_reason == 0);
    REQUIRE(rx_response.stage_reason == 0);
    CHECK(tx_response.is_antenna);
    CHECK_FALSE(rx_response.is_antenna);
    for (double gain : rx_response.gain_dB[0].values)
        CHECK(gain == Approx(8.0).margin(kMargin));

    const auto stages = cascadeRfBudgetPath(
        {{&tx_response, 0, 0, frequencies, 0}, {&rx_response, 0, 0, frequencies, 0}}, -20.0, "link",
        reasons);
    REQUIRE(stages.size() == 2);
    CHECK(stages[0].is_antenna);
    CHECK_FALSE(stages[1].is_antenna);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        // -20 dBm + 10 dB TX EIRP gain = -10 dBm EIRP; RX adds 30 - 20 - 2 = +8 dB.
        CHECK(stages[0].eirp_dBm.values[i] == Approx(-10.0).margin(kMargin));
        CHECK(stages[1].level_dBm.values[i] == Approx(-2.0).margin(kMargin));
        CHECK(std::isnan(stages[1].eirp_dBm.values[i]));
    }
}

TEST_CASE("mixer spur, leakage, and LO-side settings reach the engine",
          "[rf_budget][stage][mixer]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"spur_mode", true},
                                          {"spur_order_limit", 5},
                                          {"image_rejection_dB", 15.0},
                                          {"sideband", 1},
                                          {"lo_if_isolation_dB", 30.0},
                                          {"rf_if_isolation_dB", 40.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    CHECK(response.stage_reason == 0);
    CHECK(response.is_mixer);
    CHECK(response.spur_mode);
    CHECK(response.spur_order_limit == 5);
    CHECK(response.image_rejection_dB == Approx(15.0).margin(kMargin));
    CHECK(response.sideband == 1);
    CHECK(response.lo_if_isolation_dB == Approx(30.0).margin(kMargin));
    CHECK(response.rf_if_isolation_dB == Approx(40.0).margin(kMargin));
}

TEST_CASE("mixer LO phase-noise profile reaches the budget stage response",
          "[rf_budget][stage][mixer][phase_noise]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"phase_noise_mask",
                                           {{{"offset_Hz", 1e3}, {"level_dBcPerHz", -100.0}},
                                            {{"offset_Hz", 1e6}, {"level_dBcPerHz", -140.0}}}},
                                          {"phase_noise_low_Hz", 1e3},
                                          {"phase_noise_high_Hz", 1e6}});
    const auto frequencies = grid(1.0e9, 2.0e9, 5);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    CHECK(response.stage_reason == 0);
    CHECK(response.has_phase_noise_profile);
    REQUIRE(response.phase_noise_mask.points.size() == 2);
    CHECK(response.phase_noise_mask.points[1].offset_Hz == 1e6);
    CHECK(response.phase_noise_mask.points[1].level_dBcPerHz == -140.0);
    CHECK(response.phase_noise_low_Hz == 1e3);
    CHECK(response.phase_noise_high_Hz == 1e6);

    // A duplicate offset refuses the stage parameters.
    const RfBudgetStage duplicate =
        idealStage("MIX_BAD", "mixer",
                   {{"lo_freq_Hz", 2.5e9},
                    {"phase_noise_mask",
                     {{{"offset_Hz", 1e3}, {"level_dBcPerHz", -100.0}},
                      {{"offset_Hz", 1e3}, {"level_dBcPerHz", -120.0}}}}});
    const RfBudgetStageResponse refused = evaluator.evaluate(duplicate, nullptr, frequencies, 0);
    REQUIRE(refused.stage_reason != 0);
    CHECK(reasons.at(refused.stage_reason).find("Two L(f) points share an offset.") !=
          std::string::npos);
}

TEST_CASE("a bad mixer spur order becomes a stage reason", "[rf_budget][stage][mixer]") {
    ComponentLibrary library;
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    const RfBudgetStage mix = idealStage("MIX", "mixer",
                                         {{"lo_freq_Hz", 2.5e9},
                                          {"conv_gain_dB", -6.0},
                                          {"nf_dB", 10.0},
                                          {"spur_order_limit", 1.0}});
    const auto frequencies = grid(1.0e9, 2.0e9, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason != 0);
    CHECK(reasons.at(response.stage_reason) ==
          "Stage 'MIX' setting 'spur_order_limit' must be an integer from 2 to 15.");
}

TEST_CASE("a library mixer accepts spur settings and keeps its part defaults",
          "[rf_budget][stage][mixer]") {
    ComponentLibrary library;
    library.scan(std::string(PROJECT_SOURCE_DIR) + "/component_data/library");
    RfBudgetReasonTable reasons;
    RfBudgetStageEvaluator evaluator(library, reasons);

    RfBudgetStage mix = libraryStage("MIX", "mixer", "ZAD-1-1+");
    mix.params = {{"spur_mode", true}, {"spur_order_limit", 4}, {"lo_if_isolation_dB", 35.0}};
    const auto frequencies = grid(1.0e8, 2.0e8, 3);
    const RfBudgetStageResponse response = evaluator.evaluate(mix, nullptr, frequencies, 0);

    REQUIRE(response.stage_reason == 0);
    CHECK(response.is_mixer);
    CHECK(response.spur_mode);
    CHECK(response.spur_order_limit == 4);
    CHECK(response.lo_if_isolation_dB == Approx(35.0).margin(kMargin));
    CHECK(response.rf_if_isolation_dB == Approx(200.0).margin(kMargin));
    CHECK(response.image_rejection_dB == Approx(0.0).margin(kMargin));
    CHECK(response.sideband == 0);
    CHECK(response.lo_freq_Hz == Approx(1.0e8).margin(1.0));
    CHECK(response.gain_dB[0].values[0] == Approx(-4.83).margin(kMargin));
}

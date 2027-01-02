#if __has_include("imgui.h") || __has_include("imnodes.h")
#error "agent_api tests must remain independent of the UI"
#endif

#include "agent_api.h"
#include "agent_catalog.h"
#include "agent_errors.h"
#include "agent_links.h"
#include "agent_tools.h"
#include "amplifier_engine.h"
#include "component_engine_base.h"
#include "component_library.h"
#include "component_type_registry.h"
#include "editor_commands.h"
#include "graph_editor_actions.h"
#include "ideal_filter_engine.h"
#include "logging_core.h"
#include "mixer_engine.h"
#include "network_analyzer_engine.h"
#include "pfb_channelizer_engine.h"
#include "rf_switch_engine.h"
#include "signal_generator_engine.h"
#include "spectrum_analyzer_engine.h"
#include "splitter_engine.h"

#include "adc_engine.h"
#include "component_params.h"
#include "flow_boundary.h"
#include "flow_metrics.h"
#include "output_snr.h"
#include "power_meter_engine.h"
#include "receiver_performance_measurement.h"
#include "test_temp_paths.h"
#include "touchstone_parser.h"
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>

#include <algorithm>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "agent_api_test_support.h"

TEST_CASE("circuit_get reports the graph list and active graph", "[agent_api][graphs]") {
    ApiFixture fixture;
    fixture.host.graph_names = {"Main", "Mixer"};
    fixture.host.active_graph = 1;

    const AgentToolResult result = fixture.call("circuit_get");
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("graphs") == nlohmann::json{"Main", "Mixer"});
    CHECK(result.structured.at("active_graph") == 1);

    // A host without graph state reports no graphs.
    ApiFixture bare;
    const AgentToolResult none = bare.call("circuit_get");
    REQUIRE_FALSE(none.is_error);
    CHECK(none.structured.at("graphs").is_null());
    CHECK(none.structured.at("active_graph").is_null());
}

TEST_CASE("circuit_switch_graph requires a fresh epoch and a valid graph index",
          "[agent_api][graphs]") {
    ApiFixture fixture;
    fixture.host.graph_names = {"Main", "Mixer"};

    // Stale epoch is judged before the graph index.
    auto stale =
        fixture.call("circuit_switch_graph", {{"epoch", fixture.api.epoch() + 1}, {"graph", 1}});
    CHECK(errorFor(stale).at("code") == "STALE_EPOCH");
    CHECK(stale.structured.at("epoch") == fixture.api.epoch());

    auto missing = fixture.call("circuit_switch_graph", {{"epoch", fixture.api.epoch()}});
    CHECK(errorFor(missing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(missing).at("details").at("path") == "/graph");

    auto negative =
        fixture.call("circuit_switch_graph", {{"epoch", fixture.api.epoch()}, {"graph", -1}});
    CHECK(errorFor(negative).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(negative).at("details").at("path") == "/graph");

    auto out_of_range =
        fixture.call("circuit_switch_graph", {{"epoch", fixture.api.epoch()}, {"graph", 2}});
    CHECK(errorFor(out_of_range).at("code") == "NOT_FOUND");
    CHECK(errorFor(out_of_range).at("details").at("path") == "/graph");
    CHECK(fixture.host.switch_calls.empty());

    auto success =
        fixture.call("circuit_switch_graph", {{"epoch", fixture.api.epoch()}, {"graph", 1}});
    REQUIRE_FALSE(success.is_error);
    CHECK(success.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(fixture.host.switch_calls.size() == 1);
    CHECK(fixture.host.switch_calls.front() == 1);
}

TEST_CASE("circuit_switch_graph reports a refused switch and a host without graph state",
          "[agent_api][graphs]") {
    ApiFixture refused;
    refused.host.graph_names = {"Main", "Mixer"};
    refused.host.switch_succeeds = false;
    auto refused_result =
        refused.call("circuit_switch_graph", {{"epoch", refused.api.epoch()}, {"graph", 1}});
    CHECK(errorFor(refused_result).at("code") == "INTERNAL");
    CHECK(errorFor(refused_result).at("details").at("path") == "/graph");

    ApiFixture none;
    auto none_result =
        none.call("circuit_switch_graph", {{"epoch", none.api.epoch()}, {"graph", 0}});
    CHECK(errorFor(none_result).at("code") == "INTERNAL");
    CHECK(errorFor(none_result).at("details").at("path") == "/graph");
}

TEST_CASE("circuit_get reports components, ports, links, probes and analyzer points",
          "[agent_api]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *splitter = fixture.add<SplitterEngine>("splitter");
    auto *sw = fixture.add<RFSwitchEngine>("rf_switch_spdt");
    REQUIRE(generator != nullptr);
    REQUIRE(splitter != nullptr);
    REQUIRE(sw != nullptr);

    REQUIRE(fixture.commands.connect(generator->outputPinId(), splitter->inputPinId()).has_value());
    REQUIRE(fixture.commands.connect(splitter->outputPinId(1), sw->inputPinId()).has_value());
    REQUIRE(fixture.commands.addProbePin(generator->outputPinId()));
    REQUIRE(fixture.commands.addProbePin(splitter->outputPinId(1)));
    fixture.network_analyzer.setPointA(generator->outputPinId());
    fixture.network_analyzer.setPointB(sw->outputPinId(1));
    fixture.network_analyzer.setStartFrequency(100e6);
    fixture.network_analyzer.setStopFrequency(200e6);
    fixture.network_analyzer.setPoints(11);
    fixture.network_analyzer.setStimulusPower(-18.0);

    const AgentToolResult result = fixture.call("circuit_get", {{"include_params", true}});
    REQUIRE_FALSE(result.is_error);
    const auto &data = result.structured;
    CHECK(data.at("epoch") == fixture.runtime.epoch());
    CHECK(data.at("revision") == fixture.commands.revision());
    CHECK(data.at("dirty") == fixture.commands.isDirty());
    CHECK(data.at("project_name").is_null());
    REQUIRE(data.at("components").size() == 3);
    CHECK(data.at("components")[0].at("label") == "Generator 100");
    CHECK(data.at("components")[0].contains("params"));

    const auto &splitter_json = data.at("components")[1];
    REQUIRE(splitter_json.at("outputs").size() == 2);
    CHECK(splitter_json.at("outputs")[0].at("label") == "OUT");
    CHECK(splitter_json.at("outputs")[1].at("label") == "OUT2");
    REQUIRE(splitter_json.at("inputs").size() == 1);
    CHECK(splitter_json.at("inputs")[0].at("label") == "IN");
    CHECK(splitter_json.at("inputs")[0].at("source") ==
          nlohmann::json{{"component", generator->id()}, {"port", 0}});
    CHECK(splitter_json.at("outputs")[1].at("destinations")[0] ==
          nlohmann::json{{"component", sw->id()}, {"port", 0}});
    const auto &switch_json = data.at("components")[2];
    REQUIRE(switch_json.at("outputs").size() == 2);
    CHECK(switch_json.at("inputs")[0].at("label") == "COM");
    CHECK(switch_json.at("outputs")[0].at("label") == "T1");
    CHECK(switch_json.at("outputs")[1].at("label") == "T2");
    REQUIRE(data.at("probes").size() == 2);
    CHECK(data.at("probes")[0].at("component") == generator->id());
    CHECK(data.at("probes")[0].at("port") == 0);
    CHECK(data.at("probes")[1].at("component") == splitter->id());
    CHECK(data.at("probes")[1].at("port") == 1);
    CHECK(data.at("probes")[0].at("direction") == "output");
    CHECK(data.at("probes")[1].at("direction") == "output");
    CHECK(data.at("network_analyzer").at("point_a") ==
          nlohmann::json{{"component", generator->id()}, {"port", 0}});
    CHECK(data.at("network_analyzer").at("point_b") ==
          nlohmann::json{{"component", sw->id()}, {"port", 1}});
    CHECK(data.at("network_analyzer").at("start_Hz") == 100e6);
    CHECK(data.at("network_analyzer").at("stop_Hz") == 200e6);
    CHECK(data.at("network_analyzer").at("points") == 11);
    CHECK(data.at("network_analyzer").at("stimulus_dBm") == -18.0);
    const AgentToolResult component = fixture.call(
        "component_get", {{"epoch", fixture.api.epoch()}, {"component", generator->id()}});
    REQUIRE_FALSE(component.is_error);
    CHECK(component.structured.at("epoch") == fixture.runtime.epoch());
    CHECK(component.structured.at("id") == generator->id());
    CHECK(component.structured.at("type") == "generator");
    CHECK(component.structured.at("params") == generator->serialize());
    const auto &param_info = component.structured.at("param_info");
    const auto frequency_info =
        std::find_if(param_info.begin(), param_info.end(),
                     [](const auto &info) { return info.at("path") == "tones[].freq_Hz"; });
    REQUIRE(frequency_info != param_info.end());
    CHECK(frequency_info->at("unit") == "Hz");
    CHECK(component.structured.at("summary") ==
          fixture.runtime.components().hoverSummary(generator->graphNodeId()));

    const AgentToolResult no_params = fixture.call("circuit_get");
    REQUIRE_FALSE(no_params.is_error);
    CHECK_FALSE(no_params.structured.at("components")[0].contains("params"));
}

TEST_CASE("Calls that take ids require the current epoch", "[agent_api]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    auto stale = fixture.call("component_get", {{"epoch", 99}, {"component", generator->id()}});
    const auto &stale_error = errorFor(stale);
    CHECK(stale_error.at("code") == "STALE_EPOCH");
    CHECK(stale_error.at("details").at("epoch") == fixture.runtime.epoch());
    CHECK(stale_error.at("message") == "epoch 99 is stale; call circuit_get");

    fixture.runtime.clearComponentsAndResetIds();
    fixture.api.noteProjectReplaced(AgentReplacementCause::OpenedProject);
    auto opened = fixture.call("component_get", {{"epoch", 0}, {"component", 100}});
    CHECK(errorFor(opened).at("details").at("cause") == "opened_project");
    CHECK(errorFor(opened).at("message") == "epoch 0 is stale; opened_project; call circuit_get");

    fixture.runtime.clearComponentsAndResetIds();
    fixture.api.noteProjectReplaced(AgentReplacementCause::Reverted, {"add generator", "wire"});
    auto reverted = fixture.call("component_get", {{"epoch", 1}, {"component", 100}});
    CHECK(errorFor(reverted).at("details").at("cause") == "reverted");
    CHECK(errorFor(reverted).at("details").at("undone") ==
          nlohmann::json::array({"add generator", "wire"}));
}

TEST_CASE("measure_port includes replacement details in stale-epoch errors",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    const auto stale_epoch = fixture.api.epoch();

    fixture.runtime.clearComponentsAndResetIds();
    fixture.api.noteProjectReplaced(AgentReplacementCause::Reverted, {"add generator"});
    const auto current_epoch = fixture.api.epoch();
    const auto result = fixture.call("measure_port", {{"epoch", stale_epoch}});

    REQUIRE(result.is_error);
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "STALE_EPOCH");
    CHECK(error.at("details").at("epoch") == current_epoch);
    CHECK(error.at("details").at("cause") == "reverted");
    CHECK(error.at("details").at("undone") == nlohmann::json::array({"add generator"}));
}

TEST_CASE("network_analyzer_sweep includes replacement details in stale-epoch errors",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture fixture;
    const auto stale_epoch = fixture.api.epoch();

    fixture.runtime.clearComponentsAndResetIds();
    fixture.api.noteProjectReplaced(AgentReplacementCause::Reverted, {"add generator"});
    const auto current_epoch = fixture.api.epoch();
    const auto result = fixture.call("network_analyzer_sweep", {{"epoch", stale_epoch}});

    REQUIRE(result.is_error);
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "STALE_EPOCH");
    CHECK(error.at("details").at("epoch") == current_epoch);
    CHECK(error.at("details").at("cause") == "reverted");
    CHECK(error.at("details").at("undone") == nlohmann::json::array({"add generator"}));
}

TEST_CASE("AMBIGUOUS_PART candidates are capped at the first five sorted definitions",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto library_definitions = fixture.library.all();
    const std::array<std::string_view, 6> types{"filter",     "equalizer", "combiner",
                                                "attenuator", "amplifier", "adc"};
    std::vector<ComponentDefinition> ambiguous_definitions;
    for (const std::string_view type : types) {
        const std::string type_name{type};
        const auto source = std::find_if(library_definitions.begin(), library_definitions.end(),
                                         [&type_name](const ComponentDefinition *definition) {
                                             return definition->type == type_name;
                                         });
        REQUIRE(source != library_definitions.end());
        ComponentDefinition candidate = **source;
        candidate.part_number = "AMBIGUOUS-CAP";
        candidate.manufacturer = "Vendor " + type_name;
        candidate.source_path = "test:ambiguous-cap:" + type_name;
        ambiguous_definitions.push_back(std::move(candidate));
    }
    for (const auto &definition : ambiguous_definitions)
        fixture.library.upsert(definition);

    const auto inserted_definitions = fixture.library.all();
    const auto matching_definition_count =
        std::count_if(inserted_definitions.begin(), inserted_definitions.end(),
                      [](const ComponentDefinition *definition) {
                          return definition->part_number == "AMBIGUOUS-CAP";
                      });
    REQUIRE(matching_definition_count == 6);

    const auto result = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "add"}, {"library_part", {{"part_number", "AMBIGUOUS-CAP"}}}}}));
    REQUIRE(result.is_error);
    const auto &error = errorFor(result);
    REQUIRE(error.at("code") == "AMBIGUOUS_PART");
    REQUIRE(error.contains("details"));
    REQUIRE(error.at("details").contains("candidates"));
    const auto &candidates = error.at("details").at("candidates");
    REQUIRE(candidates.size() == 5);
    const nlohmann::ordered_json expected_candidates = nlohmann::ordered_json::array(
        {{{"part_number", "AMBIGUOUS-CAP"}, {"type", "adc"}, {"manufacturer", "Vendor adc"}},
         {{"part_number", "AMBIGUOUS-CAP"},
          {"type", "amplifier"},
          {"manufacturer", "Vendor amplifier"}},
         {{"part_number", "AMBIGUOUS-CAP"},
          {"type", "attenuator"},
          {"manufacturer", "Vendor attenuator"}},
         {{"part_number", "AMBIGUOUS-CAP"},
          {"type", "combiner"},
          {"manufacturer", "Vendor combiner"}},
         {{"part_number", "AMBIGUOUS-CAP"},
          {"type", "equalizer"},
          {"manufacturer", "Vendor equalizer"}}});
    CHECK(candidates == expected_candidates);
}

TEST_CASE("A removed component is NOT_FOUND, never another part", "[agent_api]") {
    ApiFixture fixture;
    auto *first = fixture.add<SignalGeneratorEngine>("generator");
    auto *second = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    const int removed_id = first->id();
    const auto epoch = fixture.api.epoch();
    REQUIRE(fixture.commands.removeComponent(first->graphNodeId()));

    const auto result =
        fixture.call("component_get", {{"epoch", epoch}, {"component", removed_id}});
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "NOT_FOUND");
    CHECK(error.at("message") == "component " + std::to_string(removed_id) + " is not in epoch " +
                                     std::to_string(epoch) + "; call circuit_get");
    CHECK(fixture.runtime.components().find(second->graphNodeId()) == second);
}

TEST_CASE("Arguments are validated at the boundary", "[agent_api]") {
    ApiFixture fixture;
    const auto wrong_type = fixture.call("component_get", {{"epoch", 0}, {"component", "1"}});
    CHECK(errorFor(wrong_type).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(wrong_type).at("details").at("path") == "/component");

    const auto unknown =
        fixture.call("component_get", {{"epoch", 0}, {"component", 1}, {"bogus", true}});
    CHECK(errorFor(unknown).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(unknown).at("details").at("path") == "/bogus");

    const auto missing = fixture.call("component_get", {{"component", 1}});
    CHECK(errorFor(missing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(missing).at("details").at("path") == "/epoch");
}

TEST_CASE("Unexpected exceptions become INTERNAL and are logged", "[agent_api]") {
    ApiFixture fixture;
    LoggerCore::instance().clear();
    auto *throwing = fixture.addThrower();
    REQUIRE(throwing != nullptr);
    const auto failed = fixture.call(
        "component_get", {{"epoch", fixture.api.epoch()}, {"component", throwing->id()}});
    CHECK(errorFor(failed).at("code") == "INTERNAL");
    CHECK(errorFor(failed).at("message") ==
          "internal error in component_get; see the RF Simulator log");
    CHECK(fixture.errorWasLogged("component_get"));

    const auto next = fixture.call("circuit_get");
    CHECK_FALSE(next.is_error);
}

TEST_CASE("activity sink failures do not hide committed circuit edits", "[agent_api]") {
    ApiFixture fixture;
    LoggerCore::instance().clear();
    fixture.host.throw_on_activity = true;

    const auto result = editCall(
        fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "gen"}, {"type", "generator"}}}));

    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(result.structured.contains("applied"));
    REQUIRE(result.structured.at("applied").size() == 1);
    REQUIRE(result.structured.contains("refs"));
    CHECK(result.structured.at("refs").at("gen") ==
          result.structured.at("applied")[0].at("component"));
    CHECK(result.structured.at("revision") == 1);
    CHECK(fixture.commands.revision() == 1);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    CHECK(fixture.host.checkpoint_discards == 0);
    CHECK(fixture.host.activity_attempts == 1);
    CHECK(fixture.host.activities.empty());
    CHECK(fixture.errorWasLogged("circuit_edit"));
}

TEST_CASE("Every result carries the epoch and records activity", "[agent_api]") {
    ApiFixture fixture;
    const auto epoch = fixture.api.epoch();
    const auto result = fixture.call("circuit_get");
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == epoch);
    REQUIRE(fixture.host.activities.size() == 1);
    CHECK(fixture.host.activities[0].tool == "circuit_get");
    CHECK(fixture.host.activities[0].client == "test-client");
    CHECK(fixture.host.activities[0].ok);
    CHECK(fixture.host.activities[0].error_code.empty());
    CHECK(fixture.host.activities[0].duration_ms >= 0.0);

    const auto bad = fixture.call("component_get", {{"epoch", epoch}, {"component", 999}});
    CHECK(errorFor(bad).at("code") == "NOT_FOUND");
    CHECK(bad.structured.at("epoch") == epoch);
    REQUIRE(fixture.host.activities.size() == 2);
    CHECK_FALSE(fixture.host.activities[1].ok);
    CHECK(fixture.host.activities[1].error_code == "NOT_FOUND");
}

TEST_CASE("Unknown tools are rejected", "[agent_api]") {
    ApiFixture fixture;
    const auto result = fixture.call("future_tool");
    const auto &error = errorFor(result);
    CHECK(error.at("code") == "INVALID_ARGUMENT");
    CHECK(error.at("message") == "unknown tool future_tool");
    REQUIRE(fixture.host.activities.size() == 1);
    CHECK_FALSE(fixture.host.activities[0].ok);
    CHECK(fixture.host.activities[0].error_code == "INVALID_ARGUMENT");
}
TEST_CASE("component_types lists every registered type with its ports", "[agent_api]") {
    ApiFixture fixture;

    const auto result = fixture.call("component_types");
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    const auto &types = result.structured.at("types");
    REQUIRE(types.size() == 26);
    const std::vector<std::string> expected{"amplifier",
                                            "attenuator",
                                            "digital_step_attenuator",
                                            "splitter",
                                            "splitter_1to4",
                                            "filter",
                                            "mixer",
                                            "equalizer",
                                            "s21_profile",
                                            "combiner",
                                            "combiner_4to1",
                                            "circulator",
                                            "isolator",
                                            "directional_coupler",
                                            "phase_shifter",
                                            "rf_switch_spdt",
                                            "rf_switch_spdt_2to1",
                                            "rf_switch_sp3t_1to3",
                                            "rf_switch_sp3t_3to1",
                                            "rf_switch_sp4t_1to4",
                                            "rf_switch_sp4t_4to1",
                                            "adc",
                                            "generator",
                                            "coax",
                                            "antenna",
                                            "pfb"};
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK(types[i].at("type") == expected[i]);

    const auto pfb = std::find_if(types.begin(), types.end(),
                                  [](const auto &type) { return type.at("type") == "pfb"; });
    REQUIRE(pfb != types.end());
    REQUIRE(pfb->at("outputs").size() == 2);
    CHECK(pfb->at("outputs")[0].at("label") == "OUT");
    CHECK(pfb->at("outputs")[1].at("label") == "OUT2");

    const auto sw = std::find_if(types.begin(), types.end(), [](const auto &type) {
        return type.at("type") == "rf_switch_spdt";
    });
    REQUIRE(sw != types.end());
    REQUIRE(sw->at("inputs").size() == 1);
    REQUIRE(sw->at("outputs").size() == 2);
    CHECK(sw->at("inputs")[0].at("label") == "COM");
    CHECK(sw->at("outputs")[0].at("label") == "T1");
    CHECK(sw->at("outputs")[1].at("label") == "T2");

    const auto circ = std::find_if(types.begin(), types.end(), [](const auto &type) {
        return type.at("type") == "circulator";
    });
    REQUIRE(circ != types.end());
    REQUIRE(circ->at("inputs").size() == 3);
    REQUIRE(circ->at("outputs").size() == 3);
    CHECK(circ->at("inputs")[2].at("label") == "3");
    CHECK(circ->at("outputs")[2].at("label") == "3");

    const auto coupler = std::find_if(types.begin(), types.end(), [](const auto &type) {
        return type.at("type") == "directional_coupler";
    });
    REQUIRE(coupler != types.end());
    REQUIRE(coupler->at("inputs").size() == 4);
    REQUIRE(coupler->at("outputs").size() == 4);
    CHECK(coupler->at("inputs")[3].at("label") == "4");
}

TEST_CASE("component_types ports match the ports circuit_get reports for every built-in kind",
          "[agent_api][parity]") {
    const auto &descriptors = ComponentTypeRegistry::instance().all();
    REQUIRE_FALSE(descriptors.empty());
    for (const auto *descriptor : descriptors) {
        CAPTURE(descriptor->type);
        ApiFixture fixture;
        REQUIRE(fixture.commands.createComponent(descriptor->create) != nullptr);

        const auto types = fixture.call("component_types", {{"type", descriptor->type}});
        REQUIRE_FALSE(types.is_error);
        const auto &type = types.structured.at("types").at(0);

        const auto circuit = fixture.call("circuit_get");
        REQUIRE_FALSE(circuit.is_error);
        REQUIRE(circuit.structured.at("components").size() == 1);
        const auto &placed = circuit.structured.at("components").at(0);

        for (const char *direction : {"inputs", "outputs"}) {
            CAPTURE(direction);
            const auto &declared = type.at(direction);
            const auto &reported = placed.at(direction);
            CHECK(declared.size() == reported.size());
            if (descriptor->type == "generator" && std::string(direction) == "inputs")
                CHECK(declared.empty());
            const std::size_t shared = std::min(declared.size(), reported.size());
            for (std::size_t port = 0; port < shared; ++port) {
                CHECK(declared[port].at("port") == reported[port].at("port"));
                CHECK(declared[port].at("label") == reported[port].at("label"));
            }
        }
    }
}

TEST_CASE("component_types with a type returns defaults and parameter info", "[agent_api]") {
    ApiFixture fixture;

    const auto amp = fixture.call("component_types", {{"type", "amplifier"}});
    REQUIRE_FALSE(amp.is_error);
    CHECK(amp.structured.at("epoch") == fixture.api.epoch());
    const auto &amplifier = amp.structured.at("types")[0];
    CHECK(amplifier.at("type") == "amplifier");
    CHECK(amplifier.at("default_params").at("gain_dB") == 0.0);
    const auto &amplifier_info = amplifier.at("param_info");
    const auto sparam =
        std::find_if(amplifier_info.begin(), amplifier_info.end(),
                     [](const auto &info) { return info.at("path") == "sparam_filepath"; });
    REQUIRE(sparam != amplifier_info.end());
    CHECK(sparam->at("kind") == "file_path");
    CHECK(sparam->at("read_only") == true);

    const auto filter = fixture.call("component_types", {{"type", "filter"}});
    REQUIRE_FALSE(filter.is_error);
    CHECK(filter.structured.at("epoch") == fixture.api.epoch());
    const auto &filter_info = filter.structured.at("types")[0].at("param_info");
    const auto filter_type =
        std::find_if(filter_info.begin(), filter_info.end(),
                     [](const auto &info) { return info.at("path") == "filter_type"; });
    REQUIRE(filter_type != filter_info.end());
    CHECK(filter_type->at("kind") == "enum");
    CHECK(filter_type->at("enum_labels") == nlohmann::json::array({"LPF", "HPF", "BPF", "BSF"}));

    const auto bool_type = fixture.call("component_types", {{"type", "amplifier"}});
    REQUIRE_FALSE(bool_type.is_error);
    CHECK(bool_type.structured.at("epoch") == fixture.api.epoch());
    const auto &bool_info = bool_type.structured.at("types")[0].at("param_info");
    const auto nonlinear = std::find_if(bool_info.begin(), bool_info.end(), [](const auto &info) {
        return info.at("path") == "enable_nonlinear";
    });
    REQUIRE(nonlinear != bool_info.end());
    CHECK(nonlinear->at("kind") == "boolean");
}

TEST_CASE("component_types rejects an unknown type", "[agent_api]") {
    ApiFixture fixture;

    const auto result = fixture.call("component_types", {{"type", "missing_type"}});
    CHECK(errorFor(result).at("code") == "UNKNOWN_TYPE");
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    const auto empty_type = fixture.call("component_types", {{"type", ""}});
    CHECK(empty_type.is_error);
    if (empty_type.is_error)
        CHECK(errorFor(empty_type).at("code") == "UNKNOWN_TYPE");
    CHECK(empty_type.structured.at("epoch") == fixture.api.epoch());
}

TEST_CASE("library_search matches case-insensitively and limits results", "[agent_api]") {
    ApiFixture fixture;

    const auto empty_query = fixture.call("library_search");
    REQUIRE_FALSE(empty_query.is_error);
    CHECK(empty_query.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(empty_query.structured.at("parts").size() > 0);
    CHECK(empty_query.structured.at("total") >= empty_query.structured.at("parts").size());
    const auto part_number = fixture.call("library_search", {{"query", "zx60"}});
    REQUIRE_FALSE(part_number.is_error);
    CHECK(part_number.structured.at("epoch") == fixture.api.epoch());
    // The catalogue has two ZX60 parts, so the case-insensitive query must find both.
    REQUIRE(part_number.structured.at("parts").size() >= 2);
    bool found_zx60_33 = false;
    bool found_zx60_83 = false;
    for (const auto &part : part_number.structured.at("parts")) {
        const auto part_name = part.at("part_number").get<std::string>();
        found_zx60_33 = found_zx60_33 || part_name == "ZX60-33LN+";
        found_zx60_83 = found_zx60_83 || part_name == "ZX60-83LN+";
    }
    CHECK(found_zx60_33);
    CHECK(found_zx60_83);

    const auto manufacturer = fixture.call("library_search", {{"query", "mini-circuits"}});
    REQUIRE_FALSE(manufacturer.is_error);
    CHECK(manufacturer.structured.at("epoch") == fixture.api.epoch());
    const auto mini_circuits = std::find_if(
        manufacturer.structured.at("parts").begin(), manufacturer.structured.at("parts").end(),
        [](const auto &part) { return part.at("manufacturer") == "Mini-Circuits"; });
    CHECK(mini_circuits != manufacturer.structured.at("parts").end());

    const auto description = fixture.call("library_search", {{"query", "low noise"}});
    REQUIRE_FALSE(description.is_error);
    CHECK(description.structured.at("epoch") == fixture.api.epoch());
    const auto low_noise = std::find_if(
        description.structured.at("parts").begin(), description.structured.at("parts").end(),
        [](const auto &part) { return part.at("part_number") == "ZX60-33LN+"; });
    CHECK(low_noise != description.structured.at("parts").end());

    const auto limited = fixture.call("library_search", {{"query", "mini-circuits"}, {"limit", 1}});
    REQUIRE_FALSE(limited.is_error);
    CHECK(limited.structured.at("epoch") == fixture.api.epoch());
    CHECK(limited.structured.at("parts").size() == 1);
    CHECK(limited.structured.at("total") >= 2);
    const auto amplifier_filter =
        fixture.call("library_search", {{"query", "mini-circuits"}, {"type", "amplifier"}});
    REQUIRE_FALSE(amplifier_filter.is_error);
    CHECK(amplifier_filter.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(amplifier_filter.structured.at("parts").size() >= 2);
    bool filtered_zx60_33 = false;
    for (const auto &part : amplifier_filter.structured.at("parts")) {
        CHECK(part.at("type") == "amplifier");
        filtered_zx60_33 = filtered_zx60_33 || part.at("part_number") == "ZX60-33LN+";
    }
    CHECK(filtered_zx60_33);

    const auto ordered = fixture.call("library_search", {{"query", "mini-circuits"}});
    CHECK(ordered.structured.at("epoch") == fixture.api.epoch());
    const auto &ordered_parts = ordered.structured.at("parts");
    REQUIRE(ordered_parts.size() >= 2);
    for (std::size_t i = 1; i < ordered_parts.size(); ++i) {
        const auto previous = std::pair{ordered_parts[i - 1].at("type").get<std::string>(),
                                        ordered_parts[i - 1].at("part_number").get<std::string>()};
        const auto current = std::pair{ordered_parts[i].at("type").get<std::string>(),
                                       ordered_parts[i].at("part_number").get<std::string>()};
        CHECK(previous <= current);
    }

    const auto invalid_limit = fixture.call("library_search", {{"query", "zx60"}, {"limit", 0}});
    CHECK(errorFor(invalid_limit).at("code") == "INVALID_ARGUMENT");
    CHECK(invalid_limit.structured.at("epoch") == fixture.api.epoch());
    CHECK(errorFor(invalid_limit).at("details").at("path") == "/limit");

    const auto data_files = fixture.call("library_search", {{"query", "AM1143"}});
    REQUIRE_FALSE(data_files.is_error);
    CHECK(data_files.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(data_files.structured.at("parts").size() == 1);
    CHECK(data_files.structured.at("parts")[0].at("has_data_files") == true);
}

TEST_CASE("circuit_edit applies a generator-library-filter chain as one checkpoint",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto epoch = fixture.api.epoch();
    const auto result = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "add"}, {"ref", "source"}, {"type", "generator"}},
                      {{"op", "add"},
                       {"ref", "gain"},
                       {"library_part", {{"part_number", "ZX60-33LN+"}}},
                       {"position", {{"x", 400.0}, {"y", 25.0}}}},
                      {{"op", "add"},
                       {"ref", "channelizer"},
                       {"type", "filter"},
                       {"params", {{"filter_type", "BPF"}}}},
                      {{"op", "connect"},
                       {"from", {{"ref", "source"}, {"port", 0}}},
                       {"to", {{"ref", "gain"}, {"port", 0}}}},
                      {{"op", "connect"},
                       {"from", {{"ref", "gain"}, {"port", 0}}},
                       {"to", {{"ref", "channelizer"}, {"port", 0}}}},
                      {{"op", "probe_add"}, {"at", {{"ref", "channelizer"}, {"port", 0}}}}}));

    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == epoch);
    CHECK(result.structured.at("revision") == fixture.commands.revision());
    REQUIRE(result.structured.at("applied").size() == 6);
    CHECK(result.structured.at("refs").size() == 3);
    CHECK(result.structured.at("refs").contains("source"));
    CHECK(result.structured.at("refs").contains("gain"));
    CHECK(result.structured.at("refs").contains("channelizer"));
    CHECK(result.structured.at("applied")[2].at("params").at("filter_type") == 2);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    CHECK(fixture.host.checkpoint_discards == 0);
    CHECK(fixture.host.last_checkpoint_summary == "+3 components, +2 links, +1 probe");
    REQUIRE(fixture.host.last_placements.size() == 3);
    CHECK(fixture.host.last_placements[0].column == 0);
    CHECK(fixture.host.last_placements[1].column == 1);
    CHECK(fixture.host.last_placements[2].column == 2);
    REQUIRE(fixture.host.last_placements[1].position.has_value());
    CHECK((*fixture.host.last_placements[1].position)[0] == 400.0F);
    CHECK((*fixture.host.last_placements[1].position)[1] == 25.0F);
    REQUIRE(fixture.host.activities.size() == 1);
    CHECK(fixture.host.activities[0].tool == "circuit_edit");
    CHECK(fixture.host.activities[0].ok);
}

TEST_CASE("circuit_edit stops at the first missing component and keeps its prefix",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto result = editCall(
        fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "source"}, {"type", "generator"}},
                                       {{"op", "remove"}, {"component", 987654}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
    REQUIRE(errorFor(result).contains("op_index"));
    REQUIRE(result.structured.contains("applied"));
    CHECK(errorFor(result).at("op_index") == 1);
    REQUIRE(result.structured.at("applied").size() == 1);
    CHECK(result.structured.at("applied")[0].at("op") == "add");
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    CHECK(fixture.host.checkpoint_discards == 0);
}

TEST_CASE("circuit_edit rejects malformed operations at their ordered index",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto result =
        editCall(fixture, nlohmann::ordered_json::array(
                              {{{"op", "add"}, {"type", "generator"}},
                               {{"op", "connect"}, {"from", {{"component", 1}, {"port", 0}}}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(result).contains("op_index"));
    REQUIRE(result.structured.contains("applied"));
    CHECK(result.structured.at("applied").size() == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
}

TEST_CASE("circuit_edit discards a checkpoint when its first operation fails",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto revision = fixture.commands.revision();
    const auto result = editCall(
        fixture, nlohmann::ordered_json::array({{{"op", "remove"}, {"component", 987654}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
    REQUIRE(errorFor(result).contains("op_index"));
    REQUIRE(result.structured.contains("applied"));
    CHECK(errorFor(result).at("op_index") == 0);
    CHECK(result.structured.at("applied").empty());
    CHECK(fixture.commands.revision() == revision);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 0);
    CHECK(fixture.host.checkpoint_discards == 1);
}

TEST_CASE("circuit_edit classifies occupied inputs, cycles, and ADC-to-PFB policy errors",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto occupied = editCall(
        fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "g1"}, {"type", "generator"}},
                                       {{"op", "add"}, {"ref", "g2"}, {"type", "generator"}},
                                       {{"op", "add"}, {"ref", "amp"}, {"type", "amplifier"}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "g1"}, {"port", 0}}},
                                        {"to", {{"ref", "amp"}, {"port", 0}}}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "g2"}, {"port", 0}}},
                                        {"to", {{"ref", "amp"}, {"port", 0}}}}}));
    REQUIRE(occupied.is_error);
    CHECK(occupied.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(occupied).at("code") == "LINK_REJECTED");
    REQUIRE(errorFor(occupied).contains("details"));
    REQUIRE(errorFor(occupied).contains("op_index"));
    REQUIRE(occupied.structured.contains("applied"));
    CHECK(errorFor(occupied).at("details").at("reason") == "INPUT_OCCUPIED");
    CHECK(errorFor(occupied).at("op_index") == 4);
    CHECK(errorFor(occupied).at("details").at("existing_source") ==
          nlohmann::json{{"component", occupied.structured.at("applied")[0].at("component")},
                         {"port", 0}});
    CHECK(occupied.structured.at("applied").size() == 4);

    ApiFixture cycle_fixture;
    const auto cycle = editCall(
        cycle_fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "left"}, {"type", "amplifier"}},
                                       {{"op", "add"}, {"ref", "right"}, {"type", "amplifier"}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "left"}, {"port", 0}}},
                                        {"to", {{"ref", "right"}, {"port", 0}}}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "right"}, {"port", 0}}},
                                        {"to", {{"ref", "left"}, {"port", 0}}}}}));
    REQUIRE(cycle.is_error);
    CHECK(cycle.structured.at("epoch") == cycle_fixture.api.epoch());
    REQUIRE(errorFor(cycle).at("code") == "LINK_REJECTED");
    REQUIRE(errorFor(cycle).contains("details"));
    REQUIRE(errorFor(cycle).contains("op_index"));
    CHECK(errorFor(cycle).at("details").at("reason") == "CYCLE");
    CHECK(errorFor(cycle).at("op_index") == 3);

    ApiFixture policy_fixture;
    const auto policy = editCall(
        policy_fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "rf"}, {"type", "generator"}},
                                       {{"op", "add"}, {"ref", "channelizer"}, {"type", "pfb"}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "rf"}, {"port", 0}}},
                                        {"to", {{"ref", "channelizer"}, {"port", 0}}}}}));
    REQUIRE(policy.is_error);
    CHECK(policy.structured.at("epoch") == policy_fixture.api.epoch());
    REQUIRE(errorFor(policy).at("code") == "LINK_REJECTED");
    REQUIRE(errorFor(policy).contains("details"));
    REQUIRE(errorFor(policy).contains("op_index"));
    CHECK(errorFor(policy).at("details").at("reason") == "ADC_TO_PFB_ONLY");
    CHECK(errorFor(policy).at("op_index") == 2);
}

TEST_CASE("circuit_edit probes enforce capacity and preserve probe revision semantics",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto add = nlohmann::ordered_json::array();
    for (char ref = 'a'; ref <= 'i'; ++ref)
        add.push_back({{"op", "add"}, {"ref", std::string(1, ref)}, {"type", "generator"}});
    const auto added = editCall(fixture, add);
    REQUIRE_FALSE(added.is_error);
    CHECK(added.structured.at("epoch") == fixture.api.epoch());
    const auto epoch = fixture.api.epoch();
    const auto ids = added.structured.at("refs");
    const auto revision = fixture.commands.revision();
    auto probes = nlohmann::ordered_json::array();
    for (char ref = 'a'; ref <= 'h'; ++ref)
        probes.push_back({{"op", "probe_add"},
                          {"at", {{"component", ids.at(std::string(1, ref))}, {"port", 0}}}});
    const auto fill = editCall(fixture, probes);
    REQUIRE_FALSE(fill.is_error);
    CHECK(fill.structured.at("epoch") == epoch);
    CHECK(fixture.commands.revision() == revision + 8);
    const auto revision_after_fill = fixture.commands.revision();
    CHECK(fixture.host.checkpoint_commits == 2);
    const auto commits_before_duplicate = fixture.host.checkpoint_commits;
    const auto discards_before_duplicate = fixture.host.checkpoint_discards;
    const auto duplicate = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "probe_add"}, {"at", {{"component", ids.at("a")}, {"port", 0}}}}}));
    REQUIRE_FALSE(duplicate.is_error);
    CHECK(duplicate.structured.at("epoch") == epoch);
    CHECK(duplicate.structured.at("applied")[0].at("unchanged") == true);
    CHECK(fixture.commands.revision() == revision_after_fill);
    CHECK(fixture.host.checkpoint_commits == commits_before_duplicate);
    CHECK(fixture.host.checkpoint_discards == discards_before_duplicate + 1);
    const auto ninth = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "probe_add"}, {"at", {{"component", ids.at("i")}, {"port", 0}}}}}));
    REQUIRE(ninth.is_error);
    CHECK(ninth.structured.at("epoch") == epoch);
    REQUIRE(errorFor(ninth).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(ninth).contains("details"));
    CHECK(errorFor(ninth).at("details").at("limit") == 8);
    const auto missing = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "probe_remove"}, {"at", {{"component", ids.at("i")}, {"port", 0}}}}}));
    REQUIRE(missing.is_error);
    CHECK(missing.structured.at("epoch") == epoch);
    REQUIRE(errorFor(missing).at("code") == "NOT_FOUND");
    // A refused remove of an absent probe is not a project edit.
    CHECK(fixture.commands.revision() == revision_after_fill);
}

TEST_CASE("circuit_edit reports component port counts for a missing port",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto result =
        editCall(fixture, nlohmann::ordered_json::array(
                              {{{"op", "add"}, {"ref", "source"}, {"type", "generator"}},
                               {{"op", "probe_add"}, {"at", {{"ref", "source"}, {"port", 1}}}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
    REQUIRE(errorFor(result).contains("op_index"));
    REQUIRE(errorFor(result).contains("message"));
    REQUIRE(result.structured.contains("applied"));
    CHECK(errorFor(result).at("op_index") == 1);
    CHECK(errorFor(result).at("message").get<std::string>().find("0 inputs and 1 output") !=
          std::string::npos);
    CHECK(result.structured.at("applied").size() == 1);
}

TEST_CASE("circuit_edit maps parameter failures", "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto added = editCall(
        fixture, nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "pfb"}, {"type", "pfb"}}}));
    REQUIRE_FALSE(added.is_error);
    CHECK(added.structured.at("epoch") == fixture.api.epoch());
    const int pfb = added.structured.at("refs").at("pfb");
    const auto unknown = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "set_params"}, {"component", pfb}, {"params", {{"channel_cout", 12}}}}}));
    REQUIRE(unknown.is_error);
    CHECK(unknown.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(unknown).at("code") == "PARAM_REJECTED");
    REQUIRE(errorFor(unknown).contains("details"));
    CHECK(errorFor(unknown).at("details").at("reason") == "UNKNOWN_KEY");
    CHECK(errorFor(unknown).at("details").at("suggestions").size() > 0);
    const auto adjusted = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "set_params"}, {"component", pfb}, {"params", {{"channel_count", 4096}}}}}));
    REQUIRE(adjusted.is_error);
    CHECK(adjusted.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(adjusted).at("code") == "PARAM_REJECTED");
    REQUIRE(errorFor(adjusted).contains("details"));
    CHECK(errorFor(adjusted).at("details").at("reason") == "ENGINE_ADJUSTED");
    CHECK(errorFor(adjusted).at("details").at("requested") == 4096);
    CHECK(errorFor(adjusted).at("details").at("stored") == 2048);
    const auto path = editCall(fixture, nlohmann::ordered_json::array(
                                            {{{"op", "set_params"},
                                              {"component", pfb},
                                              {"params", {{"sparam_filepath", "blocked.s2p"}}}}}));
    REQUIRE(path.is_error);
    CHECK(path.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(path).at("code") == "PATH_PARAMS_UNSUPPORTED");
}

TEST_CASE("circuit_edit reports the first invalid parameter in insertion order",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier);
    const nlohmann::ordered_json params{{"z_unknown_first", 1}, {"a_unknown_second", 2}};
    const auto result = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "set_params"}, {"component", amplifier->id()}, {"params", params}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).at("code") == "PARAM_REJECTED");
    REQUIRE(errorFor(result).contains("details"));
    REQUIRE(errorFor(result).contains("op_index"));
    CHECK(errorFor(result).at("details").at("path") == "z_unknown_first");
    CHECK(errorFor(result).at("op_index") == 0);
}

TEST_CASE("circuit_edit revisions advance only for accepted component changes",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto before = fixture.commands.revision();
    const auto add =
        editCall(fixture, nlohmann::ordered_json::array({{{"op", "add"}, {"type", "amplifier"}}}));
    REQUIRE_FALSE(add.is_error);
    CHECK(add.structured.at("epoch") == fixture.api.epoch());
    CHECK(add.structured.at("revision") == before + 1);
    const int id = add.structured.at("applied")[0].at("component");
    const auto accepted_revision = fixture.commands.revision();
    const auto rejected = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "set_params"}, {"component", id}, {"params", {{"missing", 1}}}}}));
    REQUIRE(rejected.is_error);
    CHECK(rejected.structured.at("epoch") == fixture.api.epoch());
    CHECK(fixture.commands.revision() == accepted_revision);
    const auto change = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "set_params"}, {"component", id}, {"params", {{"gain_dB", 2.5}}}}}));
    REQUIRE_FALSE(change.is_error);
    CHECK(change.structured.at("epoch") == fixture.api.epoch());
    CHECK(change.structured.at("revision") == accepted_revision + 1);
    CHECK(change.structured.at("applied")[0].at("params").at("gain_dB") == 2.5);
}

TEST_CASE("circuit_edit resolves library parts case-insensitively and reports ambiguity",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto all = fixture.library.all();
    const auto original = std::find_if(
        all.begin(), all.end(), [](const auto *part) { return part->part_number == "ZX60-33LN+"; });
    REQUIRE(original != all.end());
    const auto attenuator = std::find_if(
        all.begin(), all.end(), [](const auto *part) { return part->type == "attenuator"; });
    REQUIRE(attenuator != all.end());
    ComponentDefinition duplicate = **attenuator;
    duplicate.part_number = "ZX60-33LN+";
    duplicate.source_path += ".duplicate";
    duplicate.manufacturer = "Duplicate vendor";
    fixture.library.upsert(duplicate);
    const auto lower = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "add"},
                       {"library_part", {{"part_number", "zx60-33ln+"}, {"type", "amplifier"}}}}}));
    REQUIRE_FALSE(lower.is_error);
    CHECK(lower.structured.at("epoch") == fixture.api.epoch());
    CHECK(lower.structured.at("applied")[0].at("component") > 0);
    const auto empty_type = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "add"}, {"library_part", {{"part_number", "ZX60-33LN+"}, {"type", ""}}}}}));
    REQUIRE(empty_type.is_error);
    CHECK(empty_type.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(empty_type).at("code") == "UNKNOWN_PART");
    const auto ambiguous = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "add"}, {"library_part", {{"part_number", "ZX60-33LN+"}}}}}));
    REQUIRE(ambiguous.is_error);
    CHECK(ambiguous.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(ambiguous).at("code") == "AMBIGUOUS_PART");
    REQUIRE(errorFor(ambiguous).contains("details"));
    REQUIRE(errorFor(ambiguous).at("details").contains("candidates"));
    REQUIRE(errorFor(ambiguous).at("details").at("candidates").size() == 2);
    CHECK(errorFor(ambiguous).at("details").at("candidates")[0].contains("part_number"));
    CHECK(errorFor(ambiguous).at("details").at("candidates")[0].contains("type"));
    CHECK(errorFor(ambiguous).at("details").at("candidates")[0].contains("manufacturer"));
    const auto longer_query = editCall(
        fixture, nlohmann::ordered_json::array(
                     {{{"op", "add"}, {"library_part", {{"part_number", "ZX60-33LN+EXTRA"}}}}}));
    REQUIRE(longer_query.is_error);
    CHECK(longer_query.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(longer_query).at("code") == "UNKNOWN_PART");
    REQUIRE(errorFor(longer_query).contains("details"));
    REQUIRE(errorFor(longer_query).at("details").contains("candidates"));
    const auto &longer_candidates = errorFor(longer_query).at("details").at("candidates");
    CHECK(
        std::none_of(longer_candidates.begin(), longer_candidates.end(), [](const auto &candidate) {
            return candidate.at("part_number") == "ZX60-33LN+";
        }));
    const auto unknown =
        editCall(fixture, nlohmann::ordered_json::array(
                              {{{"op", "add"}, {"library_part", {{"part_number", "ZX60-33L"}}}}}));
    REQUIRE(unknown.is_error);
    CHECK(unknown.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(unknown).at("code") == "UNKNOWN_PART");
    REQUIRE(errorFor(unknown).contains("details"));
    CHECK(errorFor(unknown).at("details").contains("candidates"));
}

TEST_CASE("circuit_edit reports consequential PFB changes with path and stored values",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto *pfb = fixture.add<PFBChannelizerEngine>("pfb");
    REQUIRE(pfb);
    const auto defaults = pfb->serialize();
    REQUIRE(
        fixture.commands
            .setComponentParams(pfb->graphNodeId(),
                                {{"active_channel", defaults.at("channel_count").get<int>() - 1}})
            .ok());
    const auto before = pfb->serialize();
    REQUIRE(before.at("active_channel") == before.at("channel_count").get<int>() - 1);
    const auto result =
        editCall(fixture, nlohmann::ordered_json::array({{{"op", "set_params"},
                                                          {"component", pfb->id()},
                                                          {"params", {{"channel_count", 4}}}}}));
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    const auto &applied = result.structured.at("applied")[0];
    CHECK(applied.at("params").at("channel_count") == 4);
    CHECK(applied.at("params").at("active_channel") == 3);
    REQUIRE(applied.at("also_changed").size() == 1);
    CHECK(applied.at("also_changed")[0].at("path") == "active_channel");
    CHECK(applied.at("also_changed")[0].at("old_value") == before.at("active_channel"));
    CHECK(applied.at("also_changed")[0].at("new_value") == 3);
}

TEST_CASE("placement follows added-node topology and preserves explicit coordinates",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    const auto result = editCall(
        fixture,
        nlohmann::ordered_json::array({{{"op", "add"},
                                        {"ref", "root"},
                                        {"type", "splitter"},
                                        {"position", {{"x", 11.0}, {"y", 12.0}}}},
                                       {{"op", "add"}, {"ref", "branch_a"}, {"type", "amplifier"}},
                                       {{"op", "add"}, {"ref", "branch_b"}, {"type", "amplifier"}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "root"}, {"port", 0}}},
                                        {"to", {{"ref", "branch_a"}, {"port", 0}}}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "root"}, {"port", 1}}},
                                        {"to", {{"ref", "branch_b"}, {"port", 0}}}}}));
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(fixture.host.last_placements.size() == 3);
    CHECK(fixture.host.last_placements[0].column == 0);
    CHECK(fixture.host.last_placements[0].position.has_value());
    CHECK((*fixture.host.last_placements[0].position)[0] == 11.0F);
    CHECK((*fixture.host.last_placements[0].position)[1] == 12.0F);
    CHECK(fixture.host.last_placements[1].column == 1);
    CHECK(fixture.host.last_placements[1].row == 0);
    CHECK(fixture.host.last_placements[2].column == 1);
    CHECK(fixture.host.last_placements[2].row == 1);
}

TEST_CASE("circuit_edit validates duplicate and undefined refs in operation order",
          "[agent_api][circuit_edit]") {
    ApiFixture duplicate_fixture;
    const auto duplicate = editCall(
        duplicate_fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "source"}, {"type", "generator"}},
                                       {{"op", "add"}, {"ref", "source"}, {"type", "amplifier"}}}));
    REQUIRE(duplicate.is_error);
    CHECK(duplicate.structured.at("epoch") == duplicate_fixture.api.epoch());
    REQUIRE(errorFor(duplicate).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(duplicate).contains("details"));
    REQUIRE(errorFor(duplicate).contains("op_index"));
    REQUIRE(duplicate.structured.contains("applied"));
    CHECK(errorFor(duplicate).at("op_index") == 1);
    REQUIRE(duplicate.structured.at("applied").size() == 1);
    CHECK(duplicate_fixture.host.checkpoint_commits == 1);

    ApiFixture undefined_fixture;
    const auto undefined =
        editCall(undefined_fixture,
                 nlohmann::ordered_json::array(
                     {{{"op", "add"}, {"ref", "source"}, {"type", "generator"}},
                      {{"op", "set_params"}, {"ref", "later"}, {"params", {{"gain_dB", 1.0}}}}}));
    REQUIRE(undefined.is_error);
    CHECK(undefined.structured.at("epoch") == undefined_fixture.api.epoch());
    REQUIRE(errorFor(undefined).at("code") == "NOT_FOUND");
    REQUIRE(errorFor(undefined).contains("op_index"));
    REQUIRE(undefined.structured.contains("applied"));
    CHECK(errorFor(undefined).at("op_index") == 1);
    REQUIRE(undefined.structured.at("applied").size() == 1);
    CHECK(undefined_fixture.host.checkpoint_commits == 1);
    ApiFixture malformed_fixture;
    const auto malformed =
        editCall(malformed_fixture,
                 nlohmann::ordered_json::array(
                     {{{"op", "set_params"}, {"ref", "bad-ref"}, {"params", {{"gain_dB", 1.0}}}}}));
    REQUIRE(malformed.is_error);
    CHECK(malformed.structured.at("epoch") == malformed_fixture.api.epoch());
    REQUIRE(errorFor(malformed).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(malformed).contains("details"));
    CHECK(errorFor(malformed).at("details").at("path") == "/ops/0/ref");
    REQUIRE(errorFor(malformed).contains("op_index"));
    CHECK(errorFor(malformed).at("op_index") == 0);
}

TEST_CASE("circuit_edit rejects empty and oversized operation lists before checkpointing",
          "[agent_api][circuit_edit]") {
    ApiFixture empty_fixture;
    const auto empty = editCall(empty_fixture, nlohmann::ordered_json::array());
    REQUIRE(empty.is_error);
    CHECK(empty.structured.at("epoch") == empty_fixture.api.epoch());
    REQUIRE(errorFor(empty).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(empty).contains("details"));
    CHECK(errorFor(empty).at("details").at("path") == "/ops");
    CHECK(empty_fixture.host.checkpoint_begins == 0);
    CHECK(empty_fixture.host.checkpoint_commits == 0);
    CHECK(empty_fixture.host.checkpoint_discards == 0);

    ApiFixture oversized_fixture;
    nlohmann::ordered_json ops = nlohmann::ordered_json::array();
    for (int i = 0; i < 65; ++i)
        ops.push_back({{"op", "add"}, {"type", "generator"}});
    const auto oversized = editCall(oversized_fixture, std::move(ops));
    REQUIRE(oversized.is_error);
    CHECK(oversized.structured.at("epoch") == oversized_fixture.api.epoch());
    REQUIRE(errorFor(oversized).at("code") == "INVALID_ARGUMENT");
    REQUIRE(errorFor(oversized).contains("details"));
    CHECK(errorFor(oversized).at("details").at("path") == "/ops");
    CHECK(oversized_fixture.host.checkpoint_begins == 0);
    CHECK(oversized_fixture.host.checkpoint_commits == 0);
    CHECK(oversized_fixture.host.checkpoint_discards == 0);
}

TEST_CASE("link rejection classifier maps otherwise-allowed links to POLICY",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator);
    REQUIRE(amplifier);
    CHECK(classifyLinkRejection(fixture.runtime.graph(), *generator, *amplifier,
                                generator->outputPinId(), amplifier->inputPinId()) == "POLICY");
}

TEST_CASE("agent parameter errors map deserialize and restore failures",
          "[agent_api][circuit_edit]") {
    ParamWriteResult deserialize_failed;
    deserialize_failed.status = ParamWriteStatus::DeserializeFailed;
    const auto deserialize_error = agentParamError(deserialize_failed, 7);
    CHECK(agentErrorCodeName(deserialize_error.code) == "PARAM_REJECTED");
    CHECK(deserialize_error.op_index == 7);
    CHECK(deserialize_error.details.at("reason") == "DESERIALIZE_FAILED");

    ParamWriteResult restore_failed;
    restore_failed.status = ParamWriteStatus::RestoreFailed;
    const std::string diagnostic = "private rollback diagnostic sentinel";
    restore_failed.error = diagnostic;
    LoggerCore::instance().clear();
    const auto restore_error = agentParamError(restore_failed, 8);
    CHECK(agentErrorCodeName(restore_error.code) == "INTERNAL");
    CHECK(restore_error.op_index == 8);
    CHECK(restore_error.message.find(diagnostic) == std::string::npos);
    CHECK(restore_error.details.dump().find(diagnostic) == std::string::npos);
    const auto entries = LoggerCore::instance().entries();
    CHECK(std::any_of(entries.begin(), entries.end(), [&](const LogEntry &entry) {
        return entry.level == Level::Error && entry.message.find(diagnostic) != std::string::npos;
    }));
}

TEST_CASE("placement depth ignores an existing component between added nodes",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto *existing = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(existing);
    const auto result = editCall(
        fixture,
        nlohmann::ordered_json::array({{{"op", "add"}, {"ref", "left"}, {"type", "amplifier"}},
                                       {{"op", "add"}, {"ref", "right"}, {"type", "amplifier"}},
                                       {{"op", "connect"},
                                        {"from", {{"ref", "left"}, {"port", 0}}},
                                        {"to", {{"component", existing->id()}, {"port", 0}}}},
                                       {{"op", "connect"},
                                        {"from", {{"component", existing->id()}, {"port", 0}}},
                                        {"to", {{"ref", "right"}, {"port", 0}}}}}));
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(fixture.host.last_placements.size() == 2);
    CHECK(fixture.host.last_placements[0].column == 0);
    CHECK(fixture.host.last_placements[0].row == 0);
    CHECK(fixture.host.last_placements[1].column == 0);
    CHECK(fixture.host.last_placements[1].row == 1);
}
TEST_CASE("measure_port matches registry and Power Meter totals and sorts stored tones",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator);
    generator->addTone(1.1e9, -14.0);
    generator->addTone(0.9e9, -4.0);
    generator->addTone(1.2e9, -9.0);
    const auto result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", generator->id()}, {"port", 0}}},
                                      {"max_tones", 2}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    const auto &spectrum = generator->node().outputs[0];
    const auto *power_metric = MetricRegistry::instance().find("power_dBm");
    const auto *peak_power_metric = MetricRegistry::instance().find("peak_power_dBm");
    const auto *peak_frequency_metric = MetricRegistry::instance().find("peak_freq_Hz");
    const auto *noise_metric = MetricRegistry::instance().find("noise_floor_dBm_per_Hz");
    REQUIRE(power_metric);
    REQUIRE(peak_power_metric);
    REQUIRE(peak_frequency_metric);
    REQUIRE(noise_metric);
    const double metric_total = power_metric->compute(spectrum);
    const PowerMeasurement meter = PowerMeterEngine{}.measure(&spectrum);
    REQUIRE(meter.valid);
    CHECK(result.structured.at("total_power_dBm").get<double>() ==
          Catch::Approx(metric_total).margin(1e-9));
    CHECK(result.structured.at("total_power_dBm").get<double>() ==
          Catch::Approx(meter.power_dBm).margin(1e-9));
    const auto strongest = std::max_element(
        spectrum.tones.begin(), spectrum.tones.end(),
        [](const auto &left, const auto &right) { return left.power_dBm < right.power_dBm; });
    REQUIRE(strongest != spectrum.tones.end());
    CHECK(result.structured.at("peak").at("freq_Hz") == peak_frequency_metric->compute(spectrum));
    CHECK(result.structured.at("peak").at("power_dBm") == peak_power_metric->compute(spectrum));
    REQUIRE(result.structured.at("tones").size() == 2);
    CHECK(result.structured.at("tone_count") == spectrum.tones.size());
    CHECK(result.structured.at("tones")[0].at("power_dBm") >=
          result.structured.at("tones")[1].at("power_dBm"));
    CHECK(result.structured.at("tones")[0].at("freq_Hz") == 0.9e9);
    CHECK(result.structured.at("tones")[0].at("power_dBm") == -4.0);
    CHECK(result.structured.at("tones")[0].at("phase_deg") == 0.0);
    CHECK(result.structured.at("tones")[1].at("freq_Hz") == 1.2e9);
    CHECK(result.structured.at("tones")[1].at("power_dBm") == -9.0);
    CHECK(result.structured.at("tones")[1].at("phase_deg") == 0.0);
    CHECK(result.structured.at("noise_floor_dBm_per_Hz") == noise_metric->compute(spectrum));
    CHECK_FALSE(result.structured.at("is_complex_baseband").get<bool>());
}

TEST_CASE("measure_port and power meter integrate translated mixer noise",
          "[agent_api][measure_port][mixer]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *mixer = fixture.add<MixerEngine>("mixer");
    mixer->setConversionGain_dB(0.0);
    mixer->setNF_dB(0.0);
    mixer->setLoFreq_Hz(1e9);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), mixer->inputPinId()));
    const auto result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", mixer->id()}, {"port", 0}}}});
    REQUIRE_FALSE(result.is_error);
    // 3900 bins survive each of the two translations on the 4000-bin, 10 MHz grid.
    const double expected_dBm = 10.0 * std::log10(7800.0 * 10e6 * k * T * 1000.0);
    CHECK(result.structured.at("total_power_dBm").get<double>() ==
          Catch::Approx(expected_dBm).margin(1e-8));
    const auto measurement = PowerMeterEngine{}.measure(&mixer->node().outputs[0]);
    REQUIRE(measurement.valid);
    CHECK(measurement.power_dBm == Catch::Approx(expected_dBm).margin(1e-8));
}

TEST_CASE("measure_port uses shared output SNR basis for amplifier and PFB channel",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator);
    REQUIRE(amplifier);
    generator->addTone(250e6, -20.0);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    fixture.runtime.update(0.0);
    const auto amplifier_snr = computeOutputSnr(*amplifier, 0, fixture.spectrum_analyzer);
    REQUIRE(amplifier_snr.snr_dB.has_value());
    const auto amplifier_result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", amplifier->id()}, {"port", 0}}}});
    REQUIRE_FALSE(amplifier_result.is_error);
    CHECK(amplifier_result.structured.at("snr_basis").at("kind") == "rbw");
    CHECK(amplifier_result.structured.at("snr_basis").at("rbw_Hz") == amplifier_snr.rbw_Hz);
    CHECK(amplifier_result.structured.at("snr_dB").get<double>() ==
          Catch::Approx(*amplifier_snr.snr_dB).margin(1e-9));

    auto *adc = fixture.add<AdcEngine>("adc");
    auto *pfb = fixture.add<PFBChannelizerEngine>("pfb");
    REQUIRE(adc);
    REQUIRE(pfb);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), adc->inputPinId()));
    REQUIRE(fixture.commands.connect(adc->outputPinId(), pfb->inputPinId()));
    pfb->setActiveChannel(16);
    fixture.runtime.update(0.0);
    const auto pfb_snr = computeOutputSnr(*pfb, 0, fixture.spectrum_analyzer);
    REQUIRE(pfb_snr.snr_dB.has_value());
    REQUIRE(pfb_snr.channel_noise_dBm.has_value());
    const auto pfb_result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", pfb->id()}, {"port", 0}}}});
    REQUIRE_FALSE(pfb_result.is_error);
    CHECK(pfb_result.structured.at("snr_basis").at("kind") == "pfb_channel");
    CHECK(pfb_result.structured.at("snr_basis").at("enbw_Hz") == pfb_snr.enbw_Hz);
    CHECK(pfb_result.structured.at("snr_dB").get<double>() ==
          Catch::Approx(*pfb_snr.snr_dB).margin(1e-9));
    CHECK(pfb_result.structured.at("snr_basis").at("channel_noise_dBm").get<double>() ==
          Catch::Approx(*pfb_snr.channel_noise_dBm).margin(1e-9));
    ApiFixture no_noise_fixture;
    auto *no_noise_pfb = no_noise_fixture.add<PFBChannelizerEngine>("pfb");
    REQUIRE(no_noise_pfb);
    no_noise_fixture.runtime.update(0.0);
    const auto no_noise = no_noise_fixture.call(
        "measure_port", {{"epoch", no_noise_fixture.api.epoch()},
                         {"at", {{"component", no_noise_pfb->id()}, {"port", 0}}}});
    REQUIRE_FALSE(no_noise.is_error);
    CHECK(no_noise.structured.at("snr_basis").at("kind") == "pfb_channel");
    CHECK(no_noise.structured.at("snr_basis").at("channel_noise_dBm").is_null());
}

TEST_CASE("measure_port traces use interval centers and linear noise means",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier);
    fixture.runtime.update(0.0);
    auto &spectrum = amplifier->node().outputs[0];
    spectrum.frequencies = {0.0, 5.0, 12.0, 40.0};
    spectrum.noise_total_W = {1.0, 3.0, 5.0, 7.0};
    const auto result = fixture.call(
        "measure_port", {{"epoch", fixture.api.epoch()},
                         {"at", {{"component", amplifier->id()}, {"port", 0}}},
                         {"trace", {{"start_Hz", 0.0}, {"stop_Hz", 40.0}, {"points", 4}}}});
    REQUIRE_FALSE(result.is_error);
    const auto &trace = result.structured.at("trace");
    REQUIRE(trace.is_object());
    const auto &frequencies = trace.at("frequencies_Hz");
    const auto &noise = trace.at("noise_dBm_per_Hz");
    REQUIRE(frequencies.size() == 4);
    REQUIRE(noise.size() == 4);
    CHECK(frequencies[0] == 5.0);
    CHECK(frequencies[1] == 15.0);
    CHECK(frequencies[2] == 25.0);
    CHECK(frequencies[3] == 35.0);
    CHECK(noise[0] == Catch::Approx(10.0 * std::log10(2.0) + 30.0));
    CHECK(noise[1] == Catch::Approx(10.0 * std::log10(5.0) + 30.0));
    CHECK(noise[2] == Catch::Approx(10.0 * std::log10(5.0) + 30.0));
    CHECK(noise[3] == Catch::Approx(10.0 * std::log10(7.0) + 30.0));
    const double largest = std::numeric_limits<double>::max();
    const auto wide = fixture.call(
        "measure_port", {{"epoch", fixture.api.epoch()},
                         {"at", {{"component", amplifier->id()}, {"port", 0}}},
                         {"trace", {{"start_Hz", -largest}, {"stop_Hz", largest}, {"points", 2}}}});
    REQUIRE_FALSE(wide.is_error);
    const auto &wide_frequencies = wide.structured.at("trace").at("frequencies_Hz");
    REQUIRE(wide_frequencies.size() == 2);
    REQUIRE(wide_frequencies[0].is_number());
    REQUIRE(wide_frequencies[1].is_number());
    CHECK(wide_frequencies[0].get<double>() == Catch::Approx(-largest / 2.0));
    CHECK(wide_frequencies[1].get<double>() == Catch::Approx(largest / 2.0));
    const auto invalid =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", amplifier->id()}, {"port", 0}}},
                                      {"trace", {{"start_Hz", 40.0}, {"stop_Hz", 0.0}}}});
    CHECK(errorFor(invalid).at("code") == "INVALID_ARGUMENT");
    CHECK(invalid.structured.at("epoch") == fixture.api.epoch());
}

TEST_CASE("measure_port sees component edits before a DSP frame", "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator);
    const int id = generator->id();
    const auto before = fixture.call(
        "measure_port", {{"epoch", fixture.api.epoch()}, {"at", {{"component", id}, {"port", 0}}}});
    REQUIRE_FALSE(before.is_error);
    generator->addTone(1.25e9, -6.0);
    const auto after = fixture.call(
        "measure_port", {{"epoch", fixture.api.epoch()}, {"at", {{"component", id}, {"port", 0}}}});
    REQUIRE_FALSE(after.is_error);
    CHECK(after.structured.at("tones").size() == before.structured.at("tones").size() + 1);
    CHECK(std::any_of(after.structured.at("tones").begin(), after.structured.at("tones").end(),
                      [](const auto &tone) { return tone.at("freq_Hz") == 1.25e9; }));
}

TEST_CASE("measure_port encodes unavailable numeric values and peak fields as null",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier);
    const auto result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", amplifier->id()}, {"port", 0}}}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("total_power_dBm").is_null());
    CHECK(result.structured.at("noise_floor_dBm_per_Hz").is_null());
    CHECK(result.structured.at("snr_dB").is_null());
    CHECK(result.structured.at("peak").at("freq_Hz").is_null());
    CHECK(result.structured.at("peak").at("power_dBm").is_null());
}
TEST_CASE("measure_port sorts non-finite tone powers safely and stably",
          "[agent_api][measure_port]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    generator->addTone(100e6, nan);
    generator->addTone(200e6, -infinity);
    generator->addTone(300e6, infinity);
    generator->addTone(400e6, -20.0);
    const auto result =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", generator->id()}, {"port", 0}}}});
    REQUIRE_FALSE(result.is_error);
    const auto &tones = result.structured.at("tones");
    REQUIRE(tones.size() == 4);
    CHECK(tones[0].at("freq_Hz") == 400e6);
    CHECK(tones[1].at("freq_Hz") == 100e6);
    CHECK(tones[2].at("freq_Hz") == 200e6);
    CHECK(tones[3].at("freq_Hz") == 300e6);
    for (std::size_t index = 1; index < tones.size(); ++index)
        CHECK(tones[index].at("power_dBm").is_null());
}

TEST_CASE("network_analyzer_sweep matches direct engine summary and sampled arrays",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator);
    REQUIRE(amplifier);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    fixture.network_analyzer.setMeasurementMode(Mode::SingleConversion);
    const auto result = fixture.call("network_analyzer_sweep",
                                     {{"epoch", fixture.api.epoch()},
                                      {"point_a", {{"component", generator->id()}, {"port", 0}}},
                                      {"point_b", {{"component", amplifier->id()}, {"port", 0}}},
                                      {"start_Hz", 900e6},
                                      {"stop_Hz", 1.1e9},
                                      {"points", 9},
                                      {"stimulus_dBm", -25.0},
                                      {"arrays", {{"max_points", 3}}}});
    REQUIRE_FALSE(result.is_error);
    CHECK(fixture.network_analyzer.measurementMode() == Mode::SingleConversion);
    NetworkAnalyzerEngine direct(fixture.runtime.graph(), fixture.chain_host);
    direct.setPointA(generator->outputPinId());
    direct.setPointB(amplifier->outputPinId());
    direct.setStartFrequency(900e6);
    direct.setStopFrequency(1.1e9);
    direct.setPoints(9);
    direct.setStimulusPower(-25.0);
    direct.update();
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("settings").at("points") == direct.points());
    const auto &arrays = result.structured.at("arrays");
    REQUIRE(arrays.at("frequencies_Hz").size() == 3);
    REQUIRE(arrays.at("gain_dB").size() == 3);
    REQUIRE(arrays.at("nf_dB").size() == 3);
    for (std::size_t sample = 0; sample < 3; ++sample) {
        const std::size_t index = sample * 4;
        CHECK(arrays.at("frequencies_Hz")[sample] == direct.sweepFrequencies()[index]);
        CHECK(arrays.at("gain_dB")[sample] == direct.gainDb()[index]);
        CHECK(arrays.at("nf_dB")[sample] == direct.noiseFigureDb()[index]);
    }
    CHECK(result.structured.at("summary").at("valid_points") == 9);
    CHECK(result.structured.at("summary").at("gain_dB").at("at_center") ==
          Catch::Approx(direct.gainDb()[4]).margin(1e-9));
    CHECK(result.structured.at("summary").at("nf_dB").at("at_center") ==
          Catch::Approx(direct.noiseFigureDb()[4]).margin(1e-9));
}
TEST_CASE("network analyzer sweep safely handles finite frequencies beyond bucket cells",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator);
    REQUIRE(amplifier);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    const auto result = fixture.call("network_analyzer_sweep",
                                     {{"epoch", fixture.api.epoch()},
                                      {"point_a", {{"component", generator->id()}, {"port", 0}}},
                                      {"point_b", {{"component", amplifier->id()}, {"port", 0}}},
                                      {"start_Hz", 1e20},
                                      {"stop_Hz", 1.1e20},
                                      {"points", 5}});
    REQUIRE(errorFor(result).at("code") == "NO_MEASUREMENT");
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).contains("details"));
    CHECK(errorFor(result).at("details").at("reason") == "NO_VALID_POINTS");
    const auto &frequencies = fixture.network_analyzer.sweepFrequencies();
    REQUIRE(frequencies.size() == 5);
    CHECK(std::all_of(frequencies.begin(), frequencies.end(),
                      [](double frequency) { return std::isfinite(frequency); }));
}

TEST_CASE("network analyzer settings checkpoint only changes and return engine-clamped points",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator);
    REQUIRE(amplifier);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    const auto arguments = [&](int points) {
        return nlohmann::ordered_json{{"epoch", fixture.api.epoch()},
                                      {"point_a", {{"component", generator->id()}, {"port", 0}}},
                                      {"point_b", {{"component", amplifier->id()}, {"port", 0}}},
                                      {"points", points}};
    };
    const auto before_revision = fixture.commands.revision();
    const auto changed = fixture.call("network_analyzer_sweep", arguments(13));
    REQUIRE_FALSE(changed.is_error);
    CHECK(changed.structured.at("settings").at("points") == 13);
    CHECK(fixture.commands.revision() == before_revision + 1);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    const auto unchanged = fixture.call("network_analyzer_sweep", arguments(13));
    REQUIRE_FALSE(unchanged.is_error);
    CHECK(fixture.commands.revision() == before_revision + 1);
    CHECK(fixture.host.checkpoint_begins == 1);
    CHECK(fixture.host.checkpoint_commits == 1);
    for (const auto &[requested, stored] :
         std::array<std::pair<int, int>, 3>{{{-3, 2}, {1, 2}, {5000, 2001}}}) {
        const auto clamped = fixture.call("network_analyzer_sweep", arguments(requested));
        REQUIRE_FALSE(clamped.is_error);
        CHECK(clamped.structured.at("settings").at("points") == stored);
        CHECK(fixture.network_analyzer.points() == stored);
    }
}

TEST_CASE("network_analyzer_sweep distinguishes missing path from invalid sweep points",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture fixture;
    auto *first = fixture.add<SignalGeneratorEngine>("generator");
    auto *second = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(first);
    REQUIRE(second);
    const auto args = [&](int a, int b) {
        return nlohmann::ordered_json{{"epoch", fixture.api.epoch()},
                                      {"point_a", {{"component", a}, {"port", 0}}},
                                      {"point_b", {{"component", b}, {"port", 0}}}};
    };
    const auto no_path = fixture.call("network_analyzer_sweep", args(first->id(), second->id()));
    REQUIRE(errorFor(no_path).at("code") == "NO_MEASUREMENT");
    CHECK(no_path.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(no_path).contains("details"));
    CHECK(errorFor(no_path).at("details").at("reason") == "NO_PATH");
}
TEST_CASE("network_analyzer_sweep reports a connected path with no valid points",
          "[agent_api][network_analyzer_sweep]") {
    ApiFixture no_valid_fixture;
    auto *source = no_valid_fixture.add<SignalGeneratorEngine>("generator");
    auto *filter = no_valid_fixture.add<IdealFilterEngine>("filter");
    REQUIRE(source);
    REQUIRE(filter);
    filter->setFilterType(FilterType::HPF);
    filter->setCutoff_Hz(100e6);
    REQUIRE(no_valid_fixture.commands.connect(source->outputPinId(), filter->inputPinId()));
    nlohmann::ordered_json no_valid_args{{"epoch", no_valid_fixture.api.epoch()},
                                         {"point_a", {{"component", source->id()}, {"port", 0}}},
                                         {"point_b", {{"component", filter->id()}, {"port", 0}}},
                                         {"start_Hz", 1e6},
                                         {"stop_Hz", 10e6},
                                         {"points", 5}};
    const auto no_valid = no_valid_fixture.call("network_analyzer_sweep", std::move(no_valid_args));
    REQUIRE(errorFor(no_valid).at("code") == "NO_MEASUREMENT");
    CHECK(no_valid.structured.at("epoch") == no_valid_fixture.api.epoch());
    REQUIRE(errorFor(no_valid).contains("details"));
    CHECK(errorFor(no_valid).at("details").at("reason") == "NO_VALID_POINTS");
}

TEST_CASE("Every catalog tool input example passes API argument validation", "[agent_api]") {
    ApiFixture fixture;
    for (const auto &tool : agentToolCatalog()) {
        CAPTURE(tool.name);
        REQUIRE_FALSE(tool.input_schema.at("examples").empty());
        auto arguments = tool.input_schema.at("examples").front();
        // The project and export examples name C:/ paths, which are not absolute on other
        // platforms, and they name folders that may not exist here. They use unique temp paths
        // instead; test_agent_api_project and the planning/synthesis tests cover the real rules.
        const auto examplePath = [&](const char *stem, const char *extension) {
            return (std::filesystem::temp_directory_path() /
                    (std::string("agent_example_") + stem + "_" + test_temp_paths::processTag() +
                     extension))
                .string();
        };
        if (tool.name == "project_save" || tool.name == "project_load")
            arguments["path"] = examplePath("project", ".rfsim");
        else if (tool.name == "frequency_plan_export")
            arguments["path"] = examplePath("plan", ".csv");
        else if (tool.name == "pfb_export_coefficients")
            arguments["path"] = examplePath("pfb", ".txt");
        else if (tool.name == "design_report_export")
            arguments["path"] = examplePath("report", ".html");
        const auto result = fixture.call(tool.name, arguments);
        if (result.is_error) {
            INFO("tool " << tool.name << " rejected its example: "
                         << errorFor(result).at("message").get<std::string>());
            CHECK(errorFor(result).at("code") != "INVALID_ARGUMENT");
        }
        CHECK(result.structured.contains("epoch"));
        CHECK(result.structured.at("epoch") == fixture.api.epoch());
    }
}

TEST_CASE("Measurement results carry epochs and missing endpoints return NOT_FOUND",
          "[agent_api][measure]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator);
    const auto success =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", generator->id()}, {"port", 0}}}});
    CHECK_FALSE(success.is_error);
    CHECK(success.structured.at("epoch") == fixture.api.epoch());
    const auto missing_component =
        fixture.call("measure_port",
                     {{"epoch", fixture.api.epoch()}, {"at", {{"component", 99999}, {"port", 0}}}});
    CHECK(missing_component.is_error);
    CHECK(errorFor(missing_component).at("code") == "NOT_FOUND");
    CHECK(missing_component.structured.at("epoch") == fixture.api.epoch());
    const auto missing_port =
        fixture.call("measure_port", {{"epoch", fixture.api.epoch()},
                                      {"at", {{"component", generator->id()}, {"port", 1}}}});
    CHECK(missing_port.is_error);
    CHECK(errorFor(missing_port).at("code") == "NOT_FOUND");
    CHECK(missing_port.structured.at("epoch") == fixture.api.epoch());
}

TEST_CASE("set_params rejects a partial tone element and leaves the generator unchanged",
          "[agent_api][circuit_edit]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    generator->addTone(1.1e9, -14.0);
    const auto before = generator->serialize();
    const auto revision = fixture.commands.revision();

    const auto result = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "set_params"},
              {"component", generator->id()},
              {"params", {{"tones", nlohmann::ordered_json::array({{{"freq_Hz", 3e9}}})}}}}}));
    REQUIRE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(errorFor(result).at("code") == "PARAM_REJECTED");
    CHECK(errorFor(result).at("details").at("reason") == "TYPE_MISMATCH");
    CHECK(errorFor(result).at("details").at("path") == "tones[0]");
    CHECK(fixture.commands.revision() == revision);
    CHECK(generator->serialize() == before);
}

namespace {

std::filesystem::path dataFileScratch(const std::string &name) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("data_file_read_" + name + "_" + test_temp_paths::processTag());
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeDataFileText(const std::filesystem::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string admS2pPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/marki/ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p";
}

std::string am1143S2pPath() {
    return std::string(PROJECT_SOURCE_DIR) +
           "/component_data/library/amplifiers/mercury-systems/AM1143.s2p";
}

} // namespace

TEST_CASE("data_file_read summarizes a component's S-parameter file",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admS2pPath()}});
    const auto parsed = TouchstoneParser::parse(admS2pPath());
    REQUIRE(parsed.has_value());

    const auto result = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    REQUIRE_FALSE(result.is_error);
    const auto &data = result.structured;
    CHECK(data.at("epoch") == fixture.api.epoch());
    CHECK(data.at("source") == "component");
    CHECK(data.at("file") == "ADM-8344PSM_SM_A_25C_De_5V_5V_102mA.s2p");
    CHECK(data.at("ports") == parsed->num_ports);
    CHECK(data.at("points") == parsed->frequencies.size());
    CHECK(data.at("reference_impedance_ohm") == parsed->reference_impedance);
    CHECK(data.at("frequency_range_Hz").at("min") == parsed->frequencies.front());
    CHECK(data.at("frequency_range_Hz").at("max") == parsed->frequencies.back());
    CHECK(data.at("s_parameter").at("row") == 1);
    CHECK(data.at("s_parameter").at("col") == 0);
    const auto &samples = data.at("samples");
    REQUIRE(samples.size() == std::min<std::size_t>(201, parsed->frequencies.size()));
    CHECK(samples[0].at("freq_Hz") == parsed->frequencies.front());
    const double s21_dB = 20.0 * std::log10(std::abs(parsed->parameters.front()[2]));
    CHECK(samples[0].at("magnitude_dB").get<double>() == Catch::Approx(s21_dB));
}

TEST_CASE("data_file_read reports the non-reciprocal S31 sample", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto path = dataFileScratch("nonreciprocal") / "nonreciprocal.s3p";
    {
        std::ofstream file(path);
        file << "# GHz S RI R 50\n1";
        for (int pair = 0; pair < 9; ++pair) {
            const double magnitude = pair == 2 ? 0.1 : (pair == 6 ? 0.5 : 1.0);
            file << ' ' << magnitude << " 0";
        }
        file << '\n';
    }
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", path.string()}});

    const auto result = fixture.call("data_file_read", {{"epoch", fixture.api.epoch()},
                                                        {"component", amplifier->id()},
                                                        {"s_row", 2},
                                                        {"s_col", 0}});
    REQUIRE_FALSE(result.is_error);
    REQUIRE(result.structured.at("samples").size() == 1);
    CHECK(result.structured.at("samples")[0].at("magnitude_dB").get<double>() ==
          Catch::Approx(-6.0206).margin(0.001));
}

TEST_CASE("data_file_read library route matches the component route on the same file",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto library = fixture.call("data_file_read", {{"part_number", "AM1143"}});
    REQUIRE_FALSE(library.is_error);
    CHECK(library.structured.at("epoch") == fixture.api.epoch());
    CHECK(library.structured.at("source") == "library");
    CHECK(library.structured.at("part_number") == "AM1143");
    CHECK(library.structured.at("file") == "AM1143.s2p");

    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", am1143S2pPath()}});
    const auto component = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    REQUIRE_FALSE(component.is_error);
    CHECK(component.structured.at("samples") == library.structured.at("samples"));
}

TEST_CASE("data_file_read requires exactly one source, and an epoch with a component",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto neither = fixture.call("data_file_read", {{"epoch", fixture.api.epoch()}});
    REQUIRE(errorFor(neither).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(neither).at("details").at("path") == "/");

    const auto both =
        fixture.call("data_file_read",
                     {{"epoch", fixture.api.epoch()}, {"component", 1}, {"part_number", "AM1143"}});
    REQUIRE(errorFor(both).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(both).at("details").at("path") == "/");

    const auto no_epoch = fixture.call("data_file_read", {{"component", 1}});
    REQUIRE(errorFor(no_epoch).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(no_epoch).at("details").at("path") == "/epoch");
}

TEST_CASE("data_file_read rejects s_row and s_col outside the file's port count",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admS2pPath()}});
    const auto row = fixture.call(
        "data_file_read",
        {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}, {"s_row", 2}});
    REQUIRE(errorFor(row).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(row).at("details").at("path") == "/s_row");
    CHECK(errorFor(row).at("hint") == "file has 2 ports");
    const auto column = fixture.call(
        "data_file_read",
        {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}, {"s_col", 2}});
    REQUIRE(errorFor(column).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(column).at("details").at("path") == "/s_col");
}

TEST_CASE("data_file_read refuses a component without a usable S-parameter file",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    const auto read_component = [&]() {
        return fixture.call("data_file_read",
                            {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    };
    REQUIRE(errorFor(read_component()).at("code") == "NOT_FOUND");

    amplifier->deserialize({{"sparam_filepath", "relative.s2p"}});
    REQUIRE(errorFor(read_component()).at("code") == "NOT_FOUND");

    const auto dir = dataFileScratch("missing");
    amplifier->deserialize(
        {{"sparam_mode", true}, {"sparam_filepath", (dir / "missing.s2p").string()}});
    REQUIRE(errorFor(read_component()).at("code") == "NOT_FOUND");
}

TEST_CASE("data_file_read refuses non-S-parameter and unparseable component files",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    const auto read_component = [&]() {
        return fixture.call("data_file_read",
                            {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    };
    const auto dir = dataFileScratch("refusals");

    const auto admittance = dir / "admittance.s2p";
    writeDataFileText(admittance, "# HZ Y RI R 50\n1000000000 0.5 0 0 0 0.5 0 0.5 0\n");
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admittance.string()}});
    REQUIRE(errorFor(read_component()).at("code") == "NOT_FOUND");

    const auto garbage = dir / "garbage.s2p";
    writeDataFileText(garbage, "# HZ S RI R 50\n1000000000 abc def\n");
    REQUIRE_FALSE(TouchstoneParser::parse(garbage.string()).has_value());
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", garbage.string()}});
    REQUIRE(errorFor(read_component()).at("code") == "INTERNAL");
}

TEST_CASE("data_file_read encodes a zero-magnitude sample as null", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto path = dataFileScratch("zero") / "zero_s21.s2p";
    // Touchstone 2-port order is S11, S21, S12, S22, so the second pair is S21 and is zero.
    writeDataFileText(path, "# HZ S RI R 50\n1000000000 0.5 0 0 0 0.5 0 0.5 0\n");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", path.string()}});

    const auto result = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    REQUIRE_FALSE(result.is_error);
    const auto &samples = result.structured.at("samples");
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].at("magnitude_dB").is_null());
    CHECK(samples[0].at("phase_deg") == 0.0);
}

TEST_CASE("data_file_read is read-only", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admS2pPath()}});
    const auto before = amplifier->serialize();
    const auto revision = fixture.commands.revision();
    const auto dirty = fixture.commands.isDirty();

    const auto result = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}});
    REQUIRE_FALSE(result.is_error);
    CHECK(amplifier->serialize() == before);
    CHECK(fixture.commands.revision() == revision);
    CHECK(fixture.commands.isDirty() == dirty);
}

TEST_CASE("data_file_read reports stale epochs with replacement details",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admS2pPath()}});

    const auto stale = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch() + 1}, {"component", amplifier->id()}});
    REQUIRE(errorFor(stale).at("code") == "STALE_EPOCH");
    CHECK(errorFor(stale).at("details").at("epoch") == fixture.api.epoch());
}

TEST_CASE("data_file_read refuses a library path loaded from disk that escapes its directory",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto root = dataFileScratch("escape_file");
    const auto lib_dir = root / "library";
    std::filesystem::create_directories(lib_dir);
    writeDataFileText(root / "decoy.s2p", "# HZ S RI R 50\n1000000000 0.5 0 0 0 0.5 0 0.5 0\n");
    nlohmann::json library_json;
    library_json["schema_version"] = 2;
    library_json["type"] = "amplifier";
    library_json["part_number"] = "DFR-ESCAPE";
    library_json["parameters"]["gain_dB"] = 20.0;
    library_json["parameters"]["nf_dB"] = 1.0;
    library_json["data_files"] = nlohmann::json::array();
    library_json["data_files"].push_back({{"type", "s_parameters"}, {"path", "../decoy.s2p"}});
    writeDataFileText(lib_dir / "escape.json", library_json.dump(2));
    fixture.library.loadFile((lib_dir / "escape.json").string());

    const auto result = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"part_number", "DFR-ESCAPE"}});
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
}

TEST_CASE("data_file_read refuses an escaping library path resolved in memory",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto root = dataFileScratch("escape_memory");
    const auto lib_dir = root / "library";
    std::filesystem::create_directories(lib_dir);
    writeDataFileText(root / "decoy.s2p", "# HZ S RI R 50\n1000000000 0.5 0 0 0 0.5 0 0.5 0\n");
    auto all = fixture.library.all();
    const auto am1143 = std::find_if(
        all.begin(), all.end(), [](const auto *part) { return part->part_number == "AM1143"; });
    REQUIRE(am1143 != all.end());
    ComponentDefinition escaping = **am1143;
    escaping.part_number = "DFR-ESCAPE-MEMORY";
    escaping.source_path = (lib_dir / "escape-memory.json").string();
    escaping.data_files = {{"s_parameters", "../decoy.s2p"}};
    fixture.library.upsert(escaping);

    const auto result = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"part_number", "DFR-ESCAPE-MEMORY"}});
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
}

TEST_CASE("data_file_read reports unknown library parts", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto unknown = fixture.call(
        "data_file_read", {{"epoch", fixture.api.epoch()}, {"part_number", "NO-SUCH-PART"}});
    REQUIRE(errorFor(unknown).at("code") == "UNKNOWN_PART");
}

TEST_CASE("data_file_read reports ambiguous library parts", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto all = fixture.library.all();
    const auto am1143 = std::find_if(
        all.begin(), all.end(), [](const auto *part) { return part->part_number == "AM1143"; });
    REQUIRE(am1143 != all.end());
    ComponentDefinition duplicate = **am1143;
    duplicate.source_path += ".duplicate";
    duplicate.manufacturer = "Duplicate vendor";
    fixture.library.upsert(duplicate);

    const auto ambiguous =
        fixture.call("data_file_read", {{"epoch", fixture.api.epoch()}, {"part_number", "AM1143"}});
    REQUIRE(errorFor(ambiguous).at("code") == "AMBIGUOUS_PART");
}

TEST_CASE("data_file_read caps samples at max_points and keeps the first and last",
          "[agent_api][data_file_read]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    amplifier->deserialize({{"sparam_mode", true}, {"sparam_filepath", admS2pPath()}});
    const auto parsed = TouchstoneParser::parse(admS2pPath());
    REQUIRE(parsed.has_value());

    const auto result = fixture.call(
        "data_file_read",
        {{"epoch", fixture.api.epoch()}, {"component", amplifier->id()}, {"max_points", 2}});
    REQUIRE_FALSE(result.is_error);
    const auto &samples = result.structured.at("samples");
    REQUIRE(samples.size() == 2);
    CHECK(samples[0].at("freq_Hz") == parsed->frequencies.front());
    CHECK(samples[1].at("freq_Hz") == parsed->frequencies.back());
}

TEST_CASE("data_file_read rejects a negative component id", "[agent_api][data_file_read]") {
    ApiFixture fixture;
    const auto result =
        fixture.call("data_file_read", {{"epoch", fixture.api.epoch()}, {"component", -1}});
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/component");
}

namespace {

// Sets a generator's tones through circuit_edit set_params, as an agent client does.
AgentToolResult setGeneratorTones(ApiFixture &fixture, const SignalGeneratorEngine &generator,
                                  nlohmann::ordered_json tones) {
    return editCall(fixture,
                    nlohmann::ordered_json::array({{{"op", "set_params"},
                                                    {"component", generator.id()},
                                                    {"params", {{"tones", std::move(tones)}}}}}));
}

// A test_flow_run condition that sweeps `path` on `component` through `values`.
nlohmann::ordered_json sweepCondition(int component, const std::string &path,
                                      nlohmann::ordered_json values) {
    return {{"component", component}, {"path", path}, {"values", std::move(values)}};
}

// A test_flow_run measurement of `metric` on output `port` of `component`.
nlohmann::ordered_json measureMetric(int component, int port, const std::string &metric) {
    return {{"component", component}, {"port", port}, {"metric", metric}};
}

// `count` values starting at `start`, `step` apart.
nlohmann::ordered_json sweepValues(int count, double start, double step) {
    nlohmann::ordered_json values = nlohmann::ordered_json::array();
    for (int index = 0; index < count; ++index)
        values.push_back(start + step * index);
    return values;
}

// A flow-run seam that counts its calls and otherwise runs the real run boundary.
FlowRunBoundary countingBoundary(int &calls) {
    return [&calls](const FlowSpec &spec, std::span<IComponentEngine *const> components,
                    const NodeGraphEngine &graph) {
        ++calls;
        return RunFlowWithinBoundary(spec, components, graph);
    };
}

} // namespace

TEST_CASE("test_flow_run sweeps a condition and leaves the project unchanged",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    fixture.commands.markClean();
    const auto generator_before = generator->serialize();
    const auto amplifier_before = amplifier->serialize();
    const auto revision = fixture.commands.revision();

    const auto result = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions", nlohmann::ordered_json::array({sweepCondition(
                            generator->id(), "tones[0].power_dBm",
                            nlohmann::ordered_json::array({-30.0, -20.0, -10.0}))})},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(amplifier->id(), 0, "power_dBm")})}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(result.structured.at("row_count") == 3);
    const auto &rows = result.structured.at("rows");
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].at("conditions")[0].at("value") == -30.0);
    CHECK(rows[2].at("conditions")[0].at("value") == -10.0);
    CHECK(rows[0].at("metrics")[0].at("valid") == true);
    CHECK(rows[2].at("metrics")[0].at("value").get<double>() >
          rows[0].at("metrics")[0].at("value").get<double>());
    CHECK(generator->serialize() == generator_before);
    CHECK(amplifier->serialize() == amplifier_before);
    CHECK(fixture.commands.revision() == revision);
    CHECK_FALSE(fixture.commands.isDirty());
}

TEST_CASE("test_flow_run reports configured SNR bandwidth and basis",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -30.0}, {"phase_deg", 0.0}}}))
            .is_error);
    auto measurement = measureMetric(generator->id(), 0, "snr_dB");
    measurement["snr_bandwidth_Hz"] = 40.0e6;
    const auto result =
        fixture.call("test_flow_run", {{"epoch", fixture.api.epoch()},
                                       {"measure", nlohmann::ordered_json::array({measurement})}});
    REQUIRE_FALSE(result.is_error);
    const auto &metric = result.structured["rows"][0]["metrics"][0];
    CHECK(metric["snr_bandwidth_Hz"] == 40.0e6);
    CHECK(metric["snr_basis"] == "peak_tone_centered_band");
}

TEST_CASE("test_flow_run rejects a duplicate condition target", "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    const auto result = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions",
          nlohmann::ordered_json::array({sweepCondition(generator->id(), "tones[0].power_dBm",
                                                        nlohmann::ordered_json::array({-30.0})),
                                         sweepCondition(generator->id(), "tones[0].power_dBm",
                                                        nlohmann::ordered_json::array({-20.0}))})},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/conditions/1");
}

TEST_CASE("test_flow_run rejects a duplicate measurement", "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    const auto result = fixture.call(
        "test_flow_run", {{"epoch", fixture.api.epoch()},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 0, "power_dBm"),
                                           measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/measure/1");
}

TEST_CASE("test_flow_run refuses a sweep above 1000 rows before running it",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    int seam_calls = 0;
    fixture.api.setFlowRunBoundary(countingBoundary(seam_calls));
    const auto result = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions",
          nlohmann::ordered_json::array(
              {sweepCondition(generator->id(), "tones[0].power_dBm", sweepValues(11, -30.0, 1.0)),
               sweepCondition(generator->id(), "tones[0].freq_Hz", sweepValues(11, 1.0e9, 1.0e6)),
               sweepCondition(generator->id(), "tones[1].power_dBm",
                              sweepValues(11, -30.0, 1.0))})},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("requested") == 1331);
    CHECK(errorFor(result).at("details").at("limit") == 1000);
    CHECK(seam_calls == 0);
}

TEST_CASE("test_flow_run returns STALE_EPOCH without running", "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    int seam_calls = 0;
    fixture.api.setFlowRunBoundary(countingBoundary(seam_calls));
    const auto result = fixture.call(
        "test_flow_run", {{"epoch", fixture.api.epoch() + 1},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE(errorFor(result).at("code") == "STALE_EPOCH");
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    CHECK(seam_calls == 0);
}

TEST_CASE("test_flow_run maps unknown components, ports, and metrics to their codes",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    const auto epoch = fixture.api.epoch();
    const auto unknown_component = fixture.call(
        "test_flow_run",
        {{"epoch", epoch},
         {"measure", nlohmann::ordered_json::array({measureMetric(999, 0, "power_dBm")})}});
    REQUIRE(errorFor(unknown_component).at("code") == "NOT_FOUND");
    const auto unknown_port = fixture.call(
        "test_flow_run", {{"epoch", epoch},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 5, "power_dBm")})}});
    REQUIRE(errorFor(unknown_port).at("code") == "NOT_FOUND");
    const auto unknown_metric = fixture.call(
        "test_flow_run", {{"epoch", epoch},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 0, "no_such_metric")})}});
    REQUIRE(errorFor(unknown_metric).at("code") == "INVALID_ARGUMENT");
}

TEST_CASE("test_flow_run maps serialize failures to INTERNAL",
          "[agent_api][test_flow_run][issue183]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    fixture.api.setFlowRunBoundary(
        [](const FlowSpec &, std::span<IComponentEngine *const>, const NodeGraphEngine &) {
            BoundaryOutcome outcome;
            outcome.status = BoundaryStatus::Completed;
            outcome.result.ok = false;
            outcome.result.error = {FlowErrorCode::SerializeFailed, "serialization failed"};
            return outcome;
        });

    const auto result = fixture.call(
        "test_flow_run", {{"epoch", fixture.api.epoch()},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE(errorFor(result).at("code") == "INTERNAL");
    CHECK(errorFor(result).at("message") == "serialization failed");
}

TEST_CASE("test_flow_run latches after a restore failure until the project is replaced",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    fixture.commands.markClean();
    int seam_calls = 0;
    fixture.api.setFlowRunBoundary([&seam_calls](const FlowSpec &,
                                                 std::span<IComponentEngine *const>,
                                                 const NodeGraphEngine &) {
        ++seam_calls;
        BoundaryOutcome outcome;
        outcome.status = BoundaryStatus::RestoreFailed;
        outcome.message = "component 3: intentional";
        return outcome;
    });
    const nlohmann::ordered_json request{
        {"epoch", fixture.api.epoch()},
        {"measure",
         nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "power_dBm")})}};

    const auto first = fixture.call("test_flow_run", request);
    REQUIRE(errorFor(first).at("code") == "INTERNAL");
    CHECK(errorFor(first).at("message") ==
          "circuit could not be fully restored after a flow run: component 3: intentional");
    CHECK(errorFor(first).at("hint") == "reload the project before running flows again");
    CHECK(fixture.commands.isDirty());
    CHECK(seam_calls == 1);

    const auto second = fixture.call("test_flow_run", request);
    REQUIRE(errorFor(second).at("code") == "INTERNAL");
    CHECK(errorFor(second).at("hint") == "reload the project before running flows again");
    CHECK(seam_calls == 1);

    fixture.api.noteProjectReplaced(AgentReplacementCause::NewProject);
    static_cast<void>(fixture.call("test_flow_run", request));
    CHECK(seam_calls == 2);
}

TEST_CASE("test_flow_run returns 1000 rows within the 1 MiB reply cap",
          "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const std::vector<std::string> names = {"power_dBm", "peak_power_dBm", "peak_freq_Hz",
                                            "noise_floor_dBm_per_Hz"};
    nlohmann::ordered_json measure = nlohmann::ordered_json::array();
    for (const std::string &name : names) {
        measure.push_back(measureMetric(generator->id(), 0, name));
        measure.push_back(measureMetric(amplifier->id(), 0, name));
    }
    const auto result = fixture.call(
        "test_flow_run", {{"epoch", fixture.api.epoch()},
                          {"conditions", nlohmann::ordered_json::array(
                                             {sweepCondition(generator->id(), "tones[0].power_dBm",
                                                             sweepValues(1000, -60.0, 0.01))})},
                          {"measure", measure}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("row_count") == 1000);
    CHECK(result.structured.at("rows").size() == 1000);
    CHECK(result.structured.dump().size() < 1024 * 1024);
}

TEST_CASE("test_flow_run with no conditions returns one row", "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);
    const auto result = fixture.call(
        "test_flow_run", {{"epoch", fixture.api.epoch()},
                          {"measure", nlohmann::ordered_json::array(
                                          {measureMetric(generator->id(), 0, "power_dBm")})}});
    REQUIRE_FALSE(result.is_error);
    CHECK(result.structured.at("row_count") == 1);
    REQUIRE(result.structured.at("rows").size() == 1);
    CHECK(result.structured.at("rows")[0].at("conditions").empty());
}

TEST_CASE("test_flow_run requires at least one measurement", "[agent_api][test_flow_run]") {
    ApiFixture fixture;
    const auto result =
        fixture.call("test_flow_run", {{"epoch", fixture.api.epoch()},
                                       {"measure", nlohmann::ordered_json::array()}});
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/measure");
}

namespace {

// Arguments for a three-point output-only sweep from port 0 of Point A to port 0 of Point B.
nlohmann::ordered_json receiverArgs(const ApiFixture &fixture, int point_a, int point_b) {
    return nlohmann::ordered_json{{"epoch", fixture.api.epoch()},
                                  {"point_a", {{"component", point_a}, {"port", 0}}},
                                  {"point_b", {{"component", point_b}, {"port", 0}}},
                                  {"start_Hz", 1e9},
                                  {"stop_Hz", 2e9},
                                  {"points", 3}};
}

// A generator with one 1.1 GHz tone at -14 dBm, feeding an amplifier.
std::pair<SignalGeneratorEngine *, AmplifierEngine *> buildReceiverChain(ApiFixture &fixture) {
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE(fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()));
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.1e9}, {"power_dBm", -14.0}, {"phase_deg", 0.0}}}))
            .is_error);
    return {generator, amplifier};
}

// Repeats receiver_measure until in_progress is false, as an agent client does.
AgentToolResult runReceiverToCompletion(ApiFixture &fixture, const nlohmann::ordered_json &args) {
    for (int call = 0; call < 1000; ++call) {
        const auto result = fixture.call("receiver_measure", args);
        REQUIRE_FALSE(result.is_error);
        if (!result.structured.at("in_progress").get<bool>())
            return result;
    }
    FAIL("receiver_measure did not finish within 1000 calls");
    return {};
}

} // namespace

TEST_CASE("receiver_measure matches the direct engine for identical requests",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    const auto result =
        runReceiverToCompletion(fixture, receiverArgs(fixture, generator->id(), amplifier->id()));

    ReceiverPerformanceMeasurementEngine direct(fixture.runtime.graph(), fixture.chain_host);
    ReceiverMeasurementRequest request;
    request.output_power = true;
    const std::vector<double> grid{1e9, 1.5e9, 2e9};
    for (int call = 0; call < 1000; ++call) {
        direct.update(request, generator->outputPinId(), amplifier->outputPinId(), grid);
        if (!direct.isInProgress())
            break;
    }
    REQUIRE_FALSE(direct.isInProgress());

    const auto &expected = direct.measurements().output_power_dBm;
    const auto &actual = result.structured.at("output_power_dBm");
    REQUIRE(actual.size() == expected.size());
    bool any_available = false;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (std::isnan(expected[index])) {
            CHECK(actual[index].is_null());
            continue;
        }
        any_available = true;
        CHECK(actual[index].get<double>() == Catch::Approx(expected[index]));
    }
    CHECK(any_available);
}

TEST_CASE("receiver_measure keeps every output array at the sweep length",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    const auto result =
        runReceiverToCompletion(fixture, receiverArgs(fixture, generator->id(), amplifier->id()));
    CHECK_FALSE(result.structured.at("in_progress").get<bool>());
    CHECK(result.structured.at("frequencies_Hz").size() == 3);
    CHECK(result.structured.at("output_power_dBm").size() == 3);
    CHECK(result.structured.at("iip3_dBm").size() == 3);
}

TEST_CASE("receiver_measure restarts the sweep when points change",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    const auto three = fixture.call("receiver_measure", args);
    REQUIRE_FALSE(three.is_error);
    CHECK(three.structured.at("output_power_dBm").size() == 3);
    args["points"] = 5;
    const auto five = fixture.call("receiver_measure", args);
    REQUIRE_FALSE(five.is_error);
    CHECK(five.structured.at("frequencies_Hz").size() == 5);
    CHECK(five.structured.at("output_power_dBm").size() == 5);
    CHECK(five.structured.at("iip3_dBm").size() == 5);
}

TEST_CASE("receiver_measure reports unavailable output power as null when output is off",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["output_power"] = false;
    const auto result = runReceiverToCompletion(fixture, args);
    const auto &power = result.structured.at("output_power_dBm");
    REQUIRE(power.size() == 3);
    CHECK(
        std::all_of(power.begin(), power.end(), [](const auto &value) { return value.is_null(); }));
}

TEST_CASE("receiver_measure keeps every frequency finite across extreme finite bounds",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    const double start = 1e308;
    const double stop = 1.1e308;
    args["start_Hz"] = start;
    args["stop_Hz"] = stop;
    args["points"] = 401;
    const auto result = runReceiverToCompletion(fixture, args);
    const auto &frequencies = result.structured.at("frequencies_Hz");
    REQUIRE(frequencies.size() == 401);
    for (std::size_t index = 0; index < frequencies.size(); ++index) {
        // The reference stays finite: the width is finite and scaled by a fraction in [0, 1].
        const double expected = start + (stop - start) * (static_cast<double>(index) / 400.0);
        CHECK(frequencies[index].is_number());
        CHECK(frequencies[index].get<double>() == Catch::Approx(expected).epsilon(1e-12));
    }
}

TEST_CASE("receiver_measure rejects an IIP3 sweep with a zero input step",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["iip3"] = nlohmann::ordered_json{{"tone_spacing_Hz", 1e6},
                                          {"input_start_dBm", -30.0},
                                          {"input_stop_dBm", -10.0},
                                          {"input_step_dB", 0.0}};
    const auto result = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/iip3");
}

TEST_CASE("receiver_measure rejects an invalid P1dB sweep", "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["p1db"] = nlohmann::ordered_json{
        {"input_start_dBm", -30.0}, {"input_stop_dBm", -10.0}, {"input_step_dB", 0.0}};
    const auto result = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(result).at("details").at("path") == "/p1db");
    args["p1db"] = nlohmann::ordered_json{{"input_start_dBm", -30.0}, {"input_stop_dBm", -10.0}};
    const auto missing = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(missing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(missing).at("details").at("path") == "/p1db/input_step_dB");
}

TEST_CASE("receiver_measure returns input and output P1dB arrays shaped like the sweep",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    amplifier->setGain_dB(20.0);
    amplifier->setEnableNonlinear(true);
    amplifier->setOIP3_dBm(30.0);
    amplifier->setP1dB_dBm(90.0);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["points"] = 2;
    args["p1db"] = nlohmann::ordered_json{
        {"input_start_dBm", -20.0}, {"input_stop_dBm", 15.0}, {"input_step_dB", 1.0}};
    const auto result = runReceiverToCompletion(fixture, args);
    REQUIRE_FALSE(result.is_error);
    const auto &input = result.structured.at("input_p1db_dBm");
    const auto &output = result.structured.at("output_p1db_dBm");
    REQUIRE(input.size() == 2);
    REQUIRE(output.size() == 2);
    REQUIRE(input[0].is_number());
    REQUIRE(output[0].is_number());
    CHECK(output[0].get<double>() - input[0].get<double>() == Catch::Approx(20.0).margin(0.05));
    CHECK(input[1].is_number());
    CHECK(output[1].is_number());
}

TEST_CASE("receiver_measure reports unconnected endpoints as NO_PATH",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    auto *first = fixture.add<SignalGeneratorEngine>("generator");
    auto *second = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    const auto result =
        fixture.call("receiver_measure", receiverArgs(fixture, first->id(), second->id()));
    REQUIRE(errorFor(result).at("code") == "NO_MEASUREMENT");
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
    REQUIRE(errorFor(result).contains("details"));
    CHECK(errorFor(result).at("details").at("reason") == "NO_PATH");
}

TEST_CASE("receiver_measure refuses a stale epoch", "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["epoch"] = fixture.api.epoch() + 99;
    const auto result = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(result).at("code") == "STALE_EPOCH");
    CHECK(errorFor(result).at("details").at("epoch") == fixture.api.epoch());
}

TEST_CASE("receiver_measure leaves the circuit, revision, and dirty flag unchanged",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    const auto generator_before = generator->serialize();
    const auto amplifier_before = amplifier->serialize();
    const auto revision = fixture.commands.revision();
    const auto dirty = fixture.commands.isDirty();
    const auto begins = fixture.host.checkpoint_begins;
    const auto commits = fixture.host.checkpoint_commits;
    const auto result =
        runReceiverToCompletion(fixture, receiverArgs(fixture, generator->id(), amplifier->id()));
    REQUIRE_FALSE(result.is_error);
    CHECK(generator->serialize() == generator_before);
    CHECK(amplifier->serialize() == amplifier_before);
    CHECK(fixture.commands.revision() == revision);
    CHECK(fixture.commands.isDirty() == dirty);
    CHECK(fixture.host.checkpoint_begins == begins);
    CHECK(fixture.host.checkpoint_commits == commits);
}

TEST_CASE("receiver_measure requires start_Hz below stop_Hz", "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["start_Hz"] = 2e9;
    const auto equal = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(equal).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(equal).at("details").at("path") == "/start_Hz");
    args["start_Hz"] = 3e9;
    const auto reversed = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(reversed).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(reversed).at("details").at("path") == "/start_Hz");
}

TEST_CASE("receiver_measure reports an unknown endpoint as NOT_FOUND",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    const auto result =
        fixture.call("receiver_measure", receiverArgs(fixture, generator->id(), 987654));
    REQUIRE(errorFor(result).at("code") == "NOT_FOUND");
    CHECK(result.structured.at("epoch") == fixture.api.epoch());
}

TEST_CASE("receiver_measure passes an engaged reference tone through to the engine",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["reference_tone_Hz"] = -1.0;
    const auto result = runReceiverToCompletion(fixture, args);
    const auto &power = result.structured.at("output_power_dBm");
    REQUIRE(power.size() == 3);
    CHECK(
        std::all_of(power.begin(), power.end(), [](const auto &value) { return value.is_null(); }));
}

TEST_CASE("receiver_measure returns IIP3 arrays shaped like the sweep",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args["points"] = 2;
    args["iip3"] = nlohmann::ordered_json{{"tone_spacing_Hz", 1e6},
                                          {"input_start_dBm", -30.0},
                                          {"input_stop_dBm", -20.0},
                                          {"input_step_dB", 5.0}};
    const auto result = runReceiverToCompletion(fixture, args);
    const auto &iip3 = result.structured.at("iip3_dBm");
    REQUIRE(iip3.size() == 2);
    REQUIRE(result.structured.at("output_power_dBm").size() == 2);
    for (const auto &value : iip3)
        CHECK((value.is_null() || (value.is_number() && std::isfinite(value.get<double>()))));
}

TEST_CASE("receiver_measure validates sweep points and finite start frequency",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    for (const int points : {1, 402}) {
        args["points"] = points;
        const auto result = fixture.call("receiver_measure", args);
        REQUIRE(errorFor(result).at("code") == "INVALID_ARGUMENT");
        CHECK(errorFor(result).at("details").at("path") == "/points");
    }
    args["points"] = 3;
    args["start_Hz"] = std::numeric_limits<double>::quiet_NaN();
    const auto nan_start = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(nan_start).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(nan_start).at("details").at("path") == "/start_Hz");
}

TEST_CASE("receiver_measure reports a stale epoch before checking other arguments",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    const nlohmann::ordered_json stale{{"epoch", fixture.api.epoch() + 99},
                                       {"bogus", true},
                                       {"point_a", {{"component", generator->id()}, {"port", 0}}},
                                       {"point_b", {{"component", amplifier->id()}, {"port", 0}}}};
    const auto result = fixture.call("receiver_measure", stale);
    REQUIRE(errorFor(result).at("code") == "STALE_EPOCH");
    CHECK(errorFor(result).at("details").at("epoch") == fixture.api.epoch());
}

TEST_CASE("receiver_measure requires a non-negative integer epoch",
          "[agent_api][receiver_measure]") {
    ApiFixture fixture;
    const auto [generator, amplifier] = buildReceiverChain(fixture);
    auto args = receiverArgs(fixture, generator->id(), amplifier->id());
    args.erase("epoch");
    const auto missing = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(missing).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(missing).at("details").at("path") == "/epoch");
    args["epoch"] = "0";
    const auto text = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(text).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(text).at("details").at("path") == "/epoch");
    args["epoch"] = -1;
    const auto negative = fixture.call("receiver_measure", args);
    REQUIRE(errorFor(negative).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(negative).at("details").at("path") == "/epoch");
}

TEST_CASE("circuit_get reports an input-side probe at its own pin and direction",
          "[agent_api][probes]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(fixture.commands.addProbePin(amplifier->inputPinId()));

    const auto result = fixture.call("circuit_get");
    REQUIRE_FALSE(result.is_error);
    const auto &probes = result.structured.at("probes");
    REQUIRE(probes.size() == 1);
    CHECK(probes[0] ==
          nlohmann::json{{"component", amplifier->id()}, {"port", 0}, {"direction", "input"}});
}

TEST_CASE("probe_remove accepts the endpoint circuit_get reports for an input probe",
          "[agent_api][probes]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    REQUIRE(fixture.commands.addProbePin(amplifier->inputPinId()));

    // Without a direction the probe is looked up on the output side, where it does not sit.
    const auto output_side = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "probe_remove"}, {"at", {{"component", amplifier->id()}, {"port", 0}}}}}));
    REQUIRE(output_side.is_error);
    CHECK(errorFor(output_side).at("code") == "NOT_FOUND");

    const auto read = fixture.call("circuit_get");
    REQUIRE_FALSE(read.is_error);
    const nlohmann::ordered_json reported = read.structured.at("probes").at(0);
    const auto removed = editCall(
        fixture, nlohmann::ordered_json::array({{{"op", "probe_remove"}, {"at", reported}}}));
    REQUIRE_FALSE(removed.is_error);
    CHECK(fixture.runtime.graph().probePins().empty());

    const auto added = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "probe_add"},
              {"at", {{"component", amplifier->id()}, {"port", 0}, {"direction", "input"}}}}}));
    REQUIRE_FALSE(added.is_error);
    CHECK(fixture.runtime.graph().probePins().size() == 1);

    const auto refused = editCall(
        fixture,
        nlohmann::ordered_json::array(
            {{{"op", "probe_add"},
              {"at", {{"component", generator->id()}, {"port", 0}, {"direction", "sideways"}}}}}));
    REQUIRE(refused.is_error);
    CHECK(errorFor(refused).at("code") == "INVALID_ARGUMENT");
}

TEST_CASE("test_flow_run reports per-row check verdicts and a check summary",
          "[agent_api][test_flow_run][checks]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());
    const std::string ref = std::to_string(amplifier->id()) + ":0:power_dBm";

    const auto request = [&](const nlohmann::ordered_json &checks) {
        return nlohmann::ordered_json{
            {"epoch", fixture.api.epoch()},
            {"conditions",
             nlohmann::ordered_json::array({sweepCondition(generator->id(), "tones[0].power_dBm",
                                                           sweepValues(3, -30.0, 10.0))})},
            {"measure",
             nlohmann::ordered_json::array({measureMetric(amplifier->id(), 0, "power_dBm")})},
            {"checks", checks}};
    };

    const auto passing = fixture.call(
        "test_flow_run",
        request(nlohmann::ordered_json::array({{{"metric_ref", ref}, {"max", 1000.0}}})));
    REQUIRE_FALSE(passing.is_error);
    CHECK(passing.structured.at("check_summary").at("passed") == 3);
    CHECK(passing.structured.at("check_summary").at("failed") == 0);
    const auto &passing_rows = passing.structured.at("rows");
    REQUIRE(passing_rows.size() == 3);
    CHECK(passing_rows[0].at("passed") == true);
    CHECK(passing_rows[0].at("first_failure").is_null());
    CHECK(passing_rows[0].at("checks").size() == 1);
    CHECK(passing_rows[0].at("checks")[0].at("metric_ref") == ref);
    CHECK(passing_rows[0].at("checks")[0].at("max") == 1000.0);
    CHECK(passing_rows[0].at("checks")[0].at("passed") == true);

    const auto failing = fixture.call(
        "test_flow_run",
        request(nlohmann::ordered_json::array({{{"metric_ref", ref}, {"min", 1000.0}}})));
    REQUIRE_FALSE(failing.is_error);
    CHECK(failing.structured.at("check_summary").at("passed") == 0);
    CHECK(failing.structured.at("check_summary").at("failed") == 3);
    const auto &failing_rows = failing.structured.at("rows");
    CHECK(failing_rows[0].at("passed") == false);
    CHECK(failing_rows[0].at("first_failure") == ref);
    CHECK(failing_rows[0].at("checks")[0].at("passed") == false);
}

TEST_CASE("test_flow_run accepts a measurement band and refuses one on a plain metric",
          "[agent_api][test_flow_run][checks]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(generator != nullptr);
    REQUIRE(amplifier != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);
    REQUIRE(
        fixture.commands.connect(generator->outputPinId(), amplifier->inputPinId()).has_value());

    nlohmann::ordered_json banded = measureMetric(amplifier->id(), 0, "in_band_noise_dBm");
    banded["band_start_Hz"] = 0.9e9;
    banded["band_stop_Hz"] = 1.1e9;
    const auto accepted = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"measure", nlohmann::ordered_json::array({banded})},
         {"checks", nlohmann::ordered_json::array(
                        {{{"metric_ref", std::to_string(amplifier->id()) + ":0:in_band_noise_dBm"},
                          {"max", 0.0}}})}});
    REQUIRE_FALSE(accepted.is_error);
    CHECK(accepted.structured.at("row_count") == 1);
    CHECK(accepted.structured.at("check_summary").at("failed") == 0);

    nlohmann::ordered_json plain = measureMetric(amplifier->id(), 0, "power_dBm");
    plain["band_start_Hz"] = 0.9e9;
    plain["band_stop_Hz"] = 1.1e9;
    const auto refused =
        fixture.call("test_flow_run", {{"epoch", fixture.api.epoch()},
                                       {"measure", nlohmann::ordered_json::array({plain})}});
    REQUIRE(refused.is_error);
    CHECK(errorFor(refused).at("code") == "INVALID_ARGUMENT");
}

TEST_CASE("test_flow_run refuses a check that names no measurement",
          "[agent_api][test_flow_run][checks]") {
    ApiFixture fixture;
    auto *amplifier = fixture.add<AmplifierEngine>("amplifier");
    REQUIRE(amplifier != nullptr);
    const auto refused = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(amplifier->id(), 0, "power_dBm")})},
         {"checks",
          nlohmann::ordered_json::array({{{"metric_ref", "999:0:power_dBm"}, {"min", 0.0}}})}});
    REQUIRE(refused.is_error);
    CHECK(errorFor(refused).at("code") == "INVALID_ARGUMENT");
    CHECK(errorFor(refused).at("details").at("path") == "/checks/0/metric_ref");
}

TEST_CASE("test_flow_run samples a distribution reproducibly and reports statistics",
          "[agent_api][test_flow_run][monte_carlo]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);
    REQUIRE_FALSE(
        setGeneratorTones(fixture, *generator,
                          nlohmann::ordered_json::array(
                              {{{"freq_Hz", 1.0e9}, {"power_dBm", -20.0}, {"phase_deg", 0.0}}}))
            .is_error);

    const auto request = [&](std::uint64_t seed) {
        return nlohmann::ordered_json{
            {"epoch", fixture.api.epoch()},
            {"conditions", nlohmann::ordered_json::array({{{"component", generator->id()},
                                                           {"path", "tones[0].power_dBm"},
                                                           {"distribution", "gaussian"},
                                                           {"mean", -20.0},
                                                           {"sigma", 1.0}}})},
            {"monte_carlo", {{"samples", 60}, {"seed", seed}, {"sampling", "random"}}},
            {"measure",
             nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "peak_power_dBm")})},
            {"checks", nlohmann::ordered_json::array(
                           {{{"metric_ref", std::to_string(generator->id()) + ":0:peak_power_dBm"},
                             {"min", -100.0}}})}};
    };

    const auto first = fixture.call("test_flow_run", request(123));
    REQUIRE_FALSE(first.is_error);
    CHECK(first.structured.at("row_count") == 60);
    CHECK(first.structured.at("monte_carlo").at("samples") == 60);
    CHECK(first.structured.at("monte_carlo").at("seed") == 123);
    const auto &rows = first.structured.at("rows");
    REQUIRE(rows.size() == 60);
    for (std::size_t i = 0; i < rows.size(); ++i)
        CHECK(rows[i].at("sample") == i);
    CHECK(first.structured.at("statistics").at("rows") == 60);
    REQUIRE(first.structured.at("statistics").at("metrics").size() == 1);
    const auto &metric = first.structured.at("statistics").at("metrics")[0];
    CHECK(metric.at("mean").get<double>() == Catch::Approx(-20.0).margin(0.5));
    CHECK(metric.at("sd").get<double>() == Catch::Approx(1.0).margin(0.4));
    CHECK(metric.at("has_yield") == true);
    CHECK(metric.at("yield") == 1.0);

    const auto second = fixture.call("test_flow_run", request(123));
    REQUIRE_FALSE(second.is_error);
    CHECK(first.structured.at("rows") == second.structured.at("rows"));
    CHECK(first.structured.at("statistics") == second.structured.at("statistics"));

    const auto changed = fixture.call("test_flow_run", request(124));
    REQUIRE_FALSE(changed.is_error);
    CHECK(changed.structured.at("rows") != second.structured.at("rows"));
}

TEST_CASE("test_flow_run refuses invalid Monte Carlo shapes",
          "[agent_api][test_flow_run][monte_carlo]") {
    ApiFixture fixture;
    auto *generator = fixture.add<SignalGeneratorEngine>("generator");
    REQUIRE(generator != nullptr);

    const auto both = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions",
          nlohmann::ordered_json::array({{{"component", generator->id()},
                                          {"path", "tones[0].power_dBm"},
                                          {"values", nlohmann::ordered_json::array({-20.0})},
                                          {"distribution", "gaussian"},
                                          {"mean", -20.0},
                                          {"sigma", 1.0}}})},
         {"monte_carlo", {{"samples", 10}, {"seed", 0}}},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "peak_power_dBm")})}});
    REQUIRE(both.is_error);
    CHECK(errorFor(both).at("code") == "INVALID_ARGUMENT");

    const auto no_mc = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions", nlohmann::ordered_json::array({{{"component", generator->id()},
                                                        {"path", "tones[0].power_dBm"},
                                                        {"distribution", "uniform"},
                                                        {"min", -21.0},
                                                        {"max", -19.0}}})},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "peak_power_dBm")})}});
    REQUIRE(no_mc.is_error);
    CHECK(errorFor(no_mc).at("code") == "INVALID_ARGUMENT");

    const auto too_many = fixture.call(
        "test_flow_run",
        {{"epoch", fixture.api.epoch()},
         {"conditions", nlohmann::ordered_json::array({{{"component", generator->id()},
                                                        {"path", "tones[0].power_dBm"},
                                                        {"distribution", "gaussian"},
                                                        {"mean", -20.0},
                                                        {"sigma", 1.0}}})},
         {"monte_carlo", {{"samples", 1001}, {"seed", 0}}},
         {"measure",
          nlohmann::ordered_json::array({measureMetric(generator->id(), 0, "peak_power_dBm")})}});
    REQUIRE(too_many.is_error);
    CHECK(errorFor(too_many).at("code") == "INVALID_ARGUMENT");
}

#include "component_library.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "node_graph_engine.h"
#include "view_manager.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace {
using Json = nlohmann::json;

struct FieldSerializationCase {
    std::string type;
    std::string library_key;
    std::string serialized_key;
    Json library_value;
    Json serialized_value;
};

const std::vector<FieldSerializationCase> &fieldSerializationCases() {
    static const std::vector<FieldSerializationCase> cases = {
        {"amplifier", "gain_dB", "gain_dB", 17.5, 17.5},
        {"amplifier", "nf_dB", "nf_dB", 4.25, 4.25},
        {"amplifier", "oip2_dBm", "oip2_dBm", 68.5, 68.5},
        {"amplifier", "oip3_dBm", "oip3_dBm", 51.25, 51.25},
        {"amplifier", "p1db_dBm", "p1db_dBm", 31.75, 31.75},
        {"amplifier", "am_pm_deg_per_dB", "am_pm_deg_per_dB", 2.5, 2.5},
        {"amplifier", "enable_temperature", "enable_temperature", true, true},
        {"amplifier", "temperature_C", "temperature_C", 85.0, 85.0},
        {"amplifier", "enable_supply", "enable_supply", true, true},
        {"amplifier", "supply_V", "supply_V", 5.0, 5.0},
        {"attenuator", "attenuation_dB", "atten_dB", 7.5, 7.5},
        {"filter", "filter_type", "filter_type", "BSF", 3},
        {"filter", "fc_low_Hz", "fc_low_Hz", 1.25e9, 1.25e9},
        {"filter", "fc_high_Hz", "fc_high_Hz", 2.75e9, 2.75e9},
        {"mixer", "lo_freq_Hz", "lo_freq_Hz", 2.5e9, 2.5e9},
        {"mixer", "conversion_gain_dB", "conv_gain_dB", -3.25, -3.25},
        {"mixer", "nf_dB", "nf_dB", 5.5, 5.5},
        {"mixer", "spur_mode", "spur_mode", true, true},
        {"mixer", "spur_order_limit", "spur_order_limit", 5, 5},
        {"mixer", "image_rejection_dB", "image_rejection_dB", 25.0, 25.0},
        {"mixer", "sideband", "sideband", "High side", 1},
        {"mixer", "lo_if_isolation_dB", "lo_if_isolation_dB", 40.0, 40.0},
        {"mixer", "rf_if_isolation_dB", "rf_if_isolation_dB", 35.0, 35.0},
        {"equalizer", "ref_gain_dB", "ref_gain_dB", 4.5, 4.5},
        {"equalizer", "ref_freq_Hz", "ref_freq_Hz", 2.3e9, 2.3e9},
        {"equalizer", "slope_dB_per_decade", "slope_dB_per_decade", -6.25, -6.25},
        {"combiner", "manual_mode", "manual_mode", false, false},
        {"combiner_4to1", "manual_mode", "manual_mode", false, false},
        {"rf_switch_spdt", "active_throw", "active_throw", "T2", 1},
        {"rf_switch_spdt", "insertion_loss_dB", "insertion_loss_dB", 1.25, 1.25},
        {"rf_switch_spdt", "isolation_dB", "isolation_dB", 57.0, 57.0},
        {"rf_switch_spdt_2to1", "active_throw", "active_throw", "T2", 1},
        {"rf_switch_spdt_2to1", "insertion_loss_dB", "insertion_loss_dB", 1.75, 1.75},
        {"rf_switch_spdt_2to1", "isolation_dB", "isolation_dB", 63.0, 63.0},
        {"rf_switch_sp3t_1to3", "active_throw", "active_throw", "T3", 2},
        {"rf_switch_sp3t_1to3", "insertion_loss_dB", "insertion_loss_dB", 1.25, 1.25},
        {"rf_switch_sp3t_1to3", "isolation_dB", "isolation_dB", 57.0, 57.0},
        {"rf_switch_sp3t_3to1", "active_throw", "active_throw", "T3", 2},
        {"rf_switch_sp3t_3to1", "insertion_loss_dB", "insertion_loss_dB", 1.75, 1.75},
        {"rf_switch_sp3t_3to1", "isolation_dB", "isolation_dB", 63.0, 63.0},
        {"rf_switch_sp4t_1to4", "active_throw", "active_throw", "T4", 3},
        {"rf_switch_sp4t_1to4", "insertion_loss_dB", "insertion_loss_dB", 1.25, 1.25},
        {"rf_switch_sp4t_1to4", "isolation_dB", "isolation_dB", 57.0, 57.0},
        {"rf_switch_sp4t_4to1", "active_throw", "active_throw", "T4", 3},
        {"rf_switch_sp4t_4to1", "insertion_loss_dB", "insertion_loss_dB", 1.75, 1.75},
        {"rf_switch_sp4t_4to1", "isolation_dB", "isolation_dB", 63.0, 63.0},
        {"rf_switch_spdt", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_spdt", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_spdt", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"rf_switch_spdt_2to1", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_spdt_2to1", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_spdt_2to1", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"rf_switch_sp3t_1to3", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_sp3t_1to3", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_sp3t_1to3", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"rf_switch_sp3t_3to1", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_sp3t_3to1", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_sp3t_3to1", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"rf_switch_sp4t_1to4", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_sp4t_1to4", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_sp4t_1to4", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"rf_switch_sp4t_4to1", "enable_nonlinear", "enable_nonlinear", true, true},
        {"rf_switch_sp4t_4to1", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"rf_switch_sp4t_4to1", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"adc", "fs_Hz", "sample_rate_Hz", 2.5e9, 2.5e9},
        {"adc", "nsd_dBm_per_Hz", "nsd_dBm_per_Hz", -132.5, -132.5},
        {"adc", "decimation", "decimation", 4, 4},
        {"adc", "decimation_filter", "decimation_filter", true, true},
        {"adc", "decimation_stopband_dB", "decimation_stopband_dB", 45.0, 45.0},
        {"adc", "decimation_transition_Hz", "decimation_transition_Hz", 20e6, 20e6},
        {"adc", "nco_fs_fraction", "nco_fs_fraction", 0.125, 0.125},
        {"adc", "full_scale_dBm", "full_scale_dBm", 7.5, 7.5},
        {"adc", "enable_clipping", "enable_clipping", true, true},
        {"adc", "bits", "bits", 14, 14},
        {"adc", "enob", "enob", 11.5, 11.5},
        {"adc", "aperture_jitter_fs", "aperture_jitter_fs", 250.0, 250.0},
        {"adc", "sfdr_dBc", "sfdr_dBc", 72.0, 72.0},
        {"adc", "spur_order", "spur_order", 3, 3},
        {"digital_step_attenuator", "bit_depth", "bit_depth", 4, 4},
        {"digital_step_attenuator", "step_dB", "step_dB", 1.25, 1.25},
        {"digital_step_attenuator", "ref_loss_dB", "ref_loss_dB", 0.8, 0.8},
        {"digital_step_attenuator", "enable_nonlinear", "enable_nonlinear", true, true},
        {"digital_step_attenuator", "oip3_dBm", "oip3_dBm", 24.0, 24.0},
        {"digital_step_attenuator", "p1db_dBm", "p1db_dBm", 12.0, 12.0},
        {"antenna", "gain_dBi", "gain_dBi", 12.5, 12.5},
        {"antenna", "feed_loss_dB", "feed_loss_dB", 0.75, 0.75},
        {"antenna", "role", "role", "RX", 1},
        {"antenna", "path_loss_mode", "path_loss_mode", "Free-space (distance)", 2},
        {"antenna", "path_loss_dB", "path_loss_dB", 4.5, 4.5},
        {"antenna", "distance_m", "distance_m", 25.0, 25.0},
        {"antenna", "polarization", "polarization", "RHCP", "RHCP"},
        {"antenna", "polarization_mismatch_dB", "polarization_mismatch_dB", 2.5, 2.5},
        {"antenna", "noise_temperature_K", "noise_temperature_K", 120.0, 120.0},
        {"circulator", "insertion_loss_dB", "insertion_loss_dB", 0.8, 0.8},
        {"circulator", "isolation_dB", "isolation_dB", 35.0, 35.0},
        {"isolator", "insertion_loss_dB", "insertion_loss_dB", 0.9, 0.9},
        {"isolator", "isolation_dB", "isolation_dB", 30.0, 30.0},
        {"directional_coupler", "insertion_loss_dB", "insertion_loss_dB", 0.6, 0.6},
        {"directional_coupler", "coupling_dB", "coupling_dB", 15.0, 15.0},
        {"directional_coupler", "directivity_dB", "directivity_dB", 28.0, 28.0},
        {"phase_shifter", "phase_deg", "phase_deg", 45.0, 45.0},
        {"phase_shifter", "delay_s", "delay_s", 2.5e-9, 2.5e-9},
        {"phase_shifter", "insertion_loss_dB", "insertion_loss_dB", 1.2, 1.2},
    };
    return cases;
}

Json validLibraryParameters(const std::string &type) {
    if (type == "amplifier")
        return {{"gain_dB", 12.0},
                {"nf_dB", 2.5},
                {"oip2_dBm", 60.0},
                {"oip3_dBm", 45.0},
                {"p1db_dBm", 25.0}};
    if (type == "attenuator")
        return {{"attenuation_dB", 10.0}};
    if (type == "filter")
        return {{"filter_type", "BSF"}, {"fc_low_Hz", 1.0e9}, {"fc_high_Hz", 2.0e9}};
    if (type == "mixer")
        return {{"lo_freq_Hz", 1.0e9}, {"conversion_gain_dB", -6.0}, {"nf_dB", 5.0}};
    if (type == "equalizer")
        return {{"ref_gain_dB", 1.0}, {"ref_freq_Hz", 1.0e9}, {"slope_dB_per_decade", 3.0}};
    if (type == "combiner" || type == "combiner_4to1")
        return {{"manual_mode", false}};
    if (type == "rf_switch_spdt" || type == "rf_switch_spdt_2to1" ||
        type == "rf_switch_sp3t_1to3" || type == "rf_switch_sp3t_3to1" ||
        type == "rf_switch_sp4t_1to4" || type == "rf_switch_sp4t_4to1")
        return {{"active_throw", type.find("sp4t") != std::string::npos
                                     ? "T4"
                                     : (type.find("sp3t") != std::string::npos ? "T3" : "T1")},
                {"insertion_loss_dB", 0.5},
                {"isolation_dB", 40.0}};
    if (type == "adc")
        return {{"fs_Hz", 1.0e9},
                {"nsd_dBm_per_Hz", -150.0},
                {"decimation", 2},
                {"decimation_filter", false},
                {"decimation_stopband_dB", 60.0},
                {"decimation_transition_Hz", 50e6},
                {"nco_fs_fraction", 0.25},
                {"full_scale_dBm", 10.0},
                {"enable_clipping", false},
                {"bits", 0},
                {"enob", 0.0},
                {"aperture_jitter_fs", 0.0},
                {"sfdr_dBc", 0.0},
                {"spur_order", 2}};
    if (type == "digital_step_attenuator")
        return {{"bit_depth", 6}, {"step_dB", 0.5}, {"ref_loss_dB", 1.4}};
    if (type == "antenna")
        return {{"gain_dBi", 6.0},
                {"feed_loss_dB", 0.5},
                {"role", "RX"},
                {"path_loss_mode", "Explicit dB loss"},
                {"path_loss_dB", 3.5},
                {"distance_m", 12.0},
                {"polarization", "V"},
                {"polarization_mismatch_dB", 1.0},
                {"noise_temperature_K", 100.0}};
    if (type == "circulator" || type == "isolator")
        return {{"insertion_loss_dB", 0.5}, {"isolation_dB", 40.0}};
    if (type == "directional_coupler")
        return {{"insertion_loss_dB", 0.5}, {"coupling_dB", 20.0}, {"directivity_dB", 25.0}};
    if (type == "phase_shifter")
        return {{"phase_deg", 0.0}, {"delay_s", 0.0}, {"insertion_loss_dB", 0.0}};
    return Json::object();
}
} // namespace

TEST_CASE("Authorable registry fields deserialize to their persisted engine keys", "[issue174]") {
    auto descriptors = ComponentTypeRegistry::instance().all();
    std::map<std::string, std::set<std::string>> expected_fields;
    for (const auto &mapping : fieldSerializationCases())
        expected_fields[mapping.type].insert(mapping.library_key);

    for (const auto *descriptor : descriptors) {
        if (!descriptor->authorable)
            continue;
        std::set<std::string> actual_fields;
        for (const auto &field : descriptor->fields)
            actual_fields.insert(field.key);
        CAPTURE(descriptor->type);
        CHECK(actual_fields == expected_fields[descriptor->type]);
    }

    ComponentLibrary library;
    for (const auto &mapping : fieldSerializationCases()) {
        CAPTURE(mapping.type, mapping.library_key, mapping.serialized_key);
        const auto *descriptor = ComponentTypeRegistry::instance().find(mapping.type);
        REQUIRE(descriptor != nullptr);
        REQUIRE(descriptor->authorable);
        REQUIRE(descriptor->create != nullptr);

        const auto field = std::find_if(
            descriptor->fields.begin(), descriptor->fields.end(),
            [&](const ParameterField &candidate) { return candidate.key == mapping.library_key; });
        REQUIRE(field != descriptor->fields.end());

        Json parameters = validLibraryParameters(mapping.type);
        parameters[mapping.library_key] = mapping.library_value;
        REQUIRE(library.validate(mapping.type, parameters).empty());

        NodeGraphEngine graph;
        ViewManager view;
        ComponentRegistry components(graph, view);
        auto *engine = descriptor->create(components, graph, 1);
        REQUIRE(engine != nullptr);
        engine->deserialize(parameters);

        const Json serialized = engine->serialize();
        REQUIRE(serialized.contains(mapping.serialized_key));
        CHECK(serialized.at(mapping.serialized_key) == mapping.serialized_value);
        engine->deserialize(serialized);
        CHECK(engine->serialize() == serialized);
    }
}

TEST_CASE("Every registered component engine has a serialize-deserialize fixed point",
          "[issue174]") {
    const auto descriptors = ComponentTypeRegistry::instance().all();
    REQUIRE_FALSE(descriptors.empty());

    int id = 1;
    for (const auto *descriptor : descriptors) {
        CAPTURE(descriptor->type);
        REQUIRE(descriptor->create != nullptr);

        NodeGraphEngine graph;
        ViewManager view;
        ComponentRegistry components(graph, view);
        auto *engine = descriptor->create(components, graph, id++);
        REQUIRE(engine != nullptr);

        const Json serialized = engine->serialize();
        engine->deserialize(serialized);
        CHECK(engine->serialize() == serialized);
    }
}

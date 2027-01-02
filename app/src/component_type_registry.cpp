// app/src/component_type_registry.cpp
#include "component_type_registry.h"

#include "adc_engine.h"
#include "amplifier_engine.h"
#include "antenna_engine.h"
#include "attenuator_engine.h"
#include "circulator_engine.h"
#include "coax_cable_engine.h"
#include "combiner4_engine.h"
#include "combiner_engine.h"
#include "component_registry.h"
#include "coupler_engine.h"
#include "digital_step_attenuator_engine.h"
#include "equalizer_engine.h"
#include "ideal_filter_engine.h"
#include "isolator_engine.h"
#include "mixer_engine.h"
#include "pfb_channelizer_engine.h"
#include "phase_shifter_engine.h"
#include "rf_switch_1to3_engine.h"
#include "rf_switch_1to4_engine.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_3to1_engine.h"
#include "rf_switch_4to1_engine.h"
#include "rf_switch_engine.h"
#include "s21_profile_engine.h"
#include "signal_generator_engine.h"
#include "splitter4_engine.h"
#include "splitter_engine.h"
#include <algorithm>
#include <utility>

namespace {

template <typename Engine>
bool loadSparamFile(IComponentEngine &component, const std::string &path) {
    auto *engine = dynamic_cast<Engine *>(&component);
    if (!engine)
        return false;
    engine->setSParamFilepath(path);
    return engine->sparamMode();
}

ParameterField stateField(std::string key, std::string label, std::string unit, FieldKind kind,
                          std::string help, std::vector<std::string> enum_values = {},
                          bool read_only = false) {
    ParameterField field;
    field.key = std::move(key);
    field.label = std::move(label);
    field.unit = std::move(unit);
    field.kind = kind;
    field.enum_values = std::move(enum_values);
    field.help = std::move(help);
    field.read_only = read_only;
    return field;
}

ParameterField bounded(ParameterField field, double min, double max) {
    field.min = min;
    field.max = max;
    return field;
}

ParameterField defaulted(ParameterField field, nlohmann::json value) {
    field.default_value = std::move(value);
    return field;
}

void addPassiveNonlinearityFields(ComponentTypeDescriptor &descriptor) {
    constexpr double min = PassiveNonlinearity::MIN_NONLINEAR_DBM;
    constexpr double max = PassiveNonlinearity::MAX_NONLINEAR_DBM;
    descriptor.fields.insert(descriptor.fields.end(),
                             {
                                 {"enable_nonlinear",
                                  "Enable Nonlinearity",
                                  "",
                                  FieldKind::Bool,
                                  false,
                                  0,
                                  0,
                                  {},
                                  false,
                                  ""},
                                 {"oip3_dBm",
                                  "OIP3",
                                  "dBm",
                                  FieldKind::Number,
                                  false,
                                  min,
                                  max,
                                  {},
                                  {},
                                  "Output-referred third-order intercept."},
                                 {"p1db_dBm",
                                  "P1dB",
                                  "dBm",
                                  FieldKind::Number,
                                  false,
                                  min,
                                  max,
                                  {},
                                  {},
                                  "Output-referred 1 dB compression point."},
                             });
    descriptor.state_fields.push_back(
        stateField("enable_nonlinear", "Enable Nonlinearity", "", FieldKind::Bool,
                   "Enables third-order distortion and compression on the selected path."));
    descriptor.state_fields.push_back(
        bounded(stateField("oip3_dBm", "OIP3", "dBm", FieldKind::Number,
                           "Sets the output-referred third-order intercept."),
                min, max));
    descriptor.state_fields.push_back(
        bounded(stateField("p1db_dBm", "P1dB", "dBm", FieldKind::Number,
                           "Sets the output-referred 1 dB compression point used to derive "
                           "OIP3 when OIP3 is at its default."),
                min, max));
}
} // namespace

ComponentTypeRegistry &ComponentTypeRegistry::instance() {
    static ComponentTypeRegistry reg;
    return reg;
}

const ComponentTypeDescriptor *ComponentTypeRegistry::find(std::string_view type) const {
    for (const auto &d : m_descriptors)
        if (d.type == type)
            return &d;
    return nullptr;
}

const ComponentTypeDescriptor *
ComponentTypeRegistry::findByProjectType(std::string_view name) const {
    for (const auto &d : m_descriptors)
        if (d.type == name || d.project_type == name)
            return &d;
    return nullptr;
}

std::vector<ComponentTypeDescriptor *> ComponentTypeRegistry::all() {
    std::vector<ComponentTypeDescriptor *> result;
    result.reserve(m_descriptors.size());
    for (auto &d : m_descriptors)
        result.push_back(&d);
    return result;
}

std::string normalizeStatePath(std::string_view path) {
    std::string normalized;
    normalized.reserve(path.size());
    for (size_t index = 0; index < path.size();) {
        if (path[index] == '[') {
            const size_t close = path.find(']', index + 1);
            const std::string_view array_index = close == std::string_view::npos
                                                     ? std::string_view{}
                                                     : path.substr(index + 1, close - index - 1);
            if (!array_index.empty() && std::all_of(array_index.begin(), array_index.end(),
                                                    [](char c) { return c >= '0' && c <= '9'; })) {
                normalized += "[]";
                index = close + 1;
                continue;
            }
        }
        normalized += path[index++];
    }
    return normalized;
}

const ParameterField *findStateField(const ComponentTypeDescriptor &descriptor,
                                     std::string_view path) {
    const std::string key = normalizeStatePath(path);
    for (const auto &field : descriptor.state_fields) {
        if (field.key == key)
            return &field;
    }
    return nullptr;
}

ComponentTypeRegistry::ComponentTypeRegistry() {
    ComponentTypeDescriptor amp;
    amp.type = "amplifier";
    amp.project_type = "Amplifier";
    amp.display_name = "Amplifier";
    amp.menu_label = "Add Amplifier";
    amp.label_prefix = "Amplifier";
    amp.abbrev = "AMP";
    amp.kind = NodeKind::Amplifier;
    amp.authorable = true;
    amp.supports_sparam_file = true;
    amp.load_sparam_file = &loadSparamFile<AmplifierEngine>;
    amp.fields = {
        {"gain_dB", "Gain", "dB", FieldKind::Number, true, -50.0, 100.0, {}, {}, ""},
        {"nf_dB", "Noise Figure", "dB", FieldKind::Number, false, 0.0, 30.0, {}, {}, ""},
        {"oip2_dBm", "OIP2", "dBm", FieldKind::Number, false, -20.0, 100.0, {}, {}, ""},
        {"oip3_dBm", "OIP3", "dBm", FieldKind::Number, false, -20.0, 100.0, {}, {}, ""},
        {"p1db_dBm", "P1dB", "dBm", FieldKind::Number, false, -20.0, 100.0, {}, {}, ""},
        {"am_pm_deg_per_dB",
         "AM-PM",
         "deg/dB",
         FieldKind::Number,
         false,
         -180.0,
         180.0,
         {},
         0.0,
         "Degrees of phase shift per dB of gain compression; 0 disables AM-PM."},
        {"enable_temperature",
         "Enable Temperature",
         "",
         FieldKind::Bool,
         false,
         0,
         0,
         {},
         false,
         "Matches an amp-f block's TEMP value using the temperature field."},
        {"temperature_C",
         "Temperature",
         "°C",
         FieldKind::Number,
         false,
         -273.15,
         1000.0,
         {},
         25.0,
         "Temperature used to select an amp-f block."},
        {"enable_supply",
         "Enable Supply",
         "",
         FieldKind::Bool,
         false,
         0,
         0,
         {},
         false,
         "Matches an amp-f block's VDD, VCC, VEE, or vdd_V value using the supply field."},
        {"supply_V",
         "Supply Voltage",
         "V",
         FieldKind::Number,
         false,
         -1000.0,
         1000.0,
         {},
         5.0,
         "Supply voltage used to select an amp-f block."},
    };
    amp.state_fields = {
        stateField("gain_dB", "Gain", "dB", FieldKind::Number,
                   "Sets the amplifier gain used in ideal mode."),
        stateField("nf_dB", "Noise Figure", "dB", FieldKind::Number,
                   "Sets the amplifier noise figure."),
        stateField("enable_nonlinear", "Enable Nonlinear", "", FieldKind::Bool,
                   "Enables the amplifier's nonlinear model."),
        stateField("oip2_dBm", "OIP2", "dBm", FieldKind::Number,
                   "Sets the amplifier's second-order intercept point."),
        stateField("oip3_dBm", "OIP3", "dBm", FieldKind::Number,
                   "Sets the amplifier's third-order intercept point."),
        stateField("p1db_dBm", "P1dB", "dBm", FieldKind::Number,
                   "Sets the amplifier's one-decibel compression point."),
        bounded(stateField("am_pm_deg_per_dB", "AM-PM", "deg/dB", FieldKind::Number,
                           "Sets the phase shift per dB of gain compression; 0 disables it."),
                -180.0, 180.0),
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of ideal gain."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
        stateField("sparam_fwd_idx", "Forward S-Parameter Index", "", FieldKind::Number,
                   "Selects the forward S-parameter used for signal transfer."),
        stateField("amp_filepath", "AMP File", "", FieldKind::FilePath,
                   "Identifies the AMP file that supplies the amplifier's IIP3 or OIP3 intercepts.",
                   {}, true),
        stateField("ampf_filepath", "AMP-F File", "", FieldKind::FilePath,
                   "Identifies the amp-f v1 file that supplies per-frequency intercepts.", {},
                   true),
        stateField("enable_temperature", "Enable Temperature", "", FieldKind::Bool,
                   "Matches an amp-f block by temperature when enabled."),
        bounded(stateField("temperature_C", "Temperature", "°C", FieldKind::Number,
                           "Matches an amp-f block's TEMP value when temperature matching is "
                           "enabled."),
                -273.15, 1000.0),
        stateField("enable_supply", "Enable Supply", "", FieldKind::Bool,
                   "Matches an amp-f block by supply voltage when enabled."),
        bounded(stateField("supply_V", "Supply Voltage", "V", FieldKind::Number,
                           "Matches an amp-f block's VDD, VCC, VEE, or vdd_V value when supply "
                           "matching is enabled."),
                -1000.0, 1000.0),
    };
    amp.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<AmplifierEngine>(id, graph));
    };
    m_descriptors.push_back(amp);

    ComponentTypeDescriptor att;
    att.type = "attenuator";
    att.project_type = "Attenuator";
    att.display_name = "Attenuator";
    att.menu_label = "Add Attenuator";
    att.label_prefix = "Attenuator";
    att.abbrev = "ATT";
    att.kind = NodeKind::Attenuator;
    att.authorable = true;
    att.supports_sparam_file = true;
    att.load_sparam_file = &loadSparamFile<AttenuatorEngine>;
    att.fields = {
        {"attenuation_dB", "Attenuation", "dB", FieldKind::Number, true, 0.0, 100.0, {}, {}, ""},
    };
    att.state_fields = {
        stateField("atten_dB", "Attenuation", "dB", FieldKind::Number,
                   "Sets the ideal attenuation."),
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of ideal attenuation."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
    };
    att.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<AttenuatorEngine>(id, graph));
    };
    m_descriptors.push_back(att);

    ComponentTypeDescriptor dsa;
    dsa.type = "digital_step_attenuator";
    dsa.project_type = "DigitalStepAttenuator";
    dsa.display_name = "Digital Step Attenuator";
    dsa.menu_label = "Add Digital Step Attenuator";
    dsa.label_prefix = "Digital Step Attenuator";
    dsa.abbrev = "DSA";
    dsa.kind = NodeKind::DigitalStepAttenuator;
    dsa.authorable = true;
    dsa.supports_sparam_file = false;
    // Authoring fields mirror the Mini-Circuits ZX76-31R5A-PN+ datasheet
    // defaults: 6 bits, 0.5 dB step, 1.4 dB typ insertion loss at zero code.
    dsa.fields = {
        {"bit_depth", "Bit Depth", "", FieldKind::Number, true, 1.0, 16.0, {}, 6, ""},
        {"step_dB", "Step Size", "dB", FieldKind::Number, true, 0.0, 20.0, {}, 0.5, ""},
        {"ref_loss_dB",
         "Ref Insertion Loss",
         "dB",
         FieldKind::Number,
         true,
         0.0,
         30.0,
         {},
         1.4,
         ""},
    };
    dsa.state_fields = {
        bounded(stateField("bit_depth", "Bit Depth", "", FieldKind::Number,
                           "Sets the number of control bits; the code range is 0 to "
                           "2^bit_depth - 1."),
                1.0, 16.0),
        bounded(stateField("step_dB", "Step Size", "dB", FieldKind::Number,
                           "Sets the attenuation added per code step."),
                0.0, 20.0),
        bounded(stateField("ref_loss_dB", "Ref Insertion Loss", "dB", FieldKind::Number,
                           "Sets the zero-code baseline insertion loss."),
                0.0, 30.0),
        bounded(stateField("code", "Digital Code", "", FieldKind::Number,
                           "Selects the applied code; the valid range is 0 to 2^bit_depth - "
                           "1."),
                0.0, 65535.0),
    };
    addPassiveNonlinearityFields(dsa);
    dsa.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(
            &registry.add<DigitalStepAttenuatorEngine>(id, graph));
    };
    m_descriptors.push_back(dsa);

    ComponentTypeDescriptor spl;
    spl.type = "splitter";
    spl.project_type = "Splitter";
    spl.display_name = "Splitter";
    spl.menu_label = "Add Splitter";
    spl.label_prefix = "Splitter";
    spl.abbrev = "SPL";
    spl.kind = NodeKind::Splitter;
    spl.authorable = true;
    spl.supports_sparam_file = true;
    spl.load_sparam_file = &loadSparamFile<SplitterEngine>;
    spl.state_fields = {
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of the ideal split."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
    };
    spl.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<SplitterEngine>(id, graph));
    };
    m_descriptors.push_back(spl);

    auto spl4 = spl;
    spl4.type = "splitter_1to4";
    spl4.project_type = "Splitter1to4";
    spl4.display_name = "Splitter 1:4";
    spl4.menu_label = "Add Splitter 1:4";
    spl4.label_prefix = "Splitter 1:4";
    spl4.abbrev = "SPL 1:4";
    spl4.kind = NodeKind::Splitter1to4;
    spl4.load_sparam_file = &loadSparamFile<Splitter4Engine>;
    spl4.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<Splitter4Engine>(id, graph));
    };
    m_descriptors.push_back(spl4);

    ComponentTypeDescriptor flt;
    flt.type = "filter";
    flt.project_type = "IdealFilter";
    flt.display_name = "IdealFilter";
    flt.menu_label = "Add Ideal Filter";
    flt.label_prefix = "IdealFilter";
    flt.abbrev = "FLT";
    flt.kind = NodeKind::IdealFilter;
    flt.authorable = true;
    flt.supports_sparam_file = true;
    flt.load_sparam_file = &loadSparamFile<IdealFilterEngine>;
    flt.fields = {
        {"filter_type",
         "Filter Type",
         "",
         FieldKind::Enum,
         true,
         0,
         0,
         {"LPF", "HPF", "BPF", "BSF"},
         {},
         ""},
        {"fc_low_Hz", "Low Cutoff", "Hz", FieldKind::Number, false, 0.0, 1e12, {}, {}, ""},
        {"fc_high_Hz", "High Cutoff", "Hz", FieldKind::Number, false, 0.0, 1e12, {}, {}, ""},
    };
    flt.state_fields = {
        stateField("filter_type", "Filter Type", "", FieldKind::Enum,
                   "Selects the ideal filter response.", {"LPF", "HPF", "BPF", "BSF"}),
        stateField("fc_low_Hz", "Low Cutoff", "Hz", FieldKind::Number,
                   "Sets the low cutoff frequency."),
        stateField("fc_high_Hz", "High Cutoff", "Hz", FieldKind::Number,
                   "Sets the high cutoff frequency."),
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of the ideal filter."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
        stateField("sparam_fwd_idx", "Forward S-Parameter Index", "", FieldKind::Number,
                   "Selects the forward S-parameter used for signal transfer."),
    };
    flt.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<IdealFilterEngine>(id, graph));
    };
    m_descriptors.push_back(flt);

    ComponentTypeDescriptor mix;
    mix.type = "mixer";
    mix.project_type = "Mixer";
    mix.display_name = "Mixer";
    mix.menu_label = "Add Mixer";
    mix.label_prefix = "Mixer";
    mix.abbrev = "MIX";
    mix.kind = NodeKind::Mixer;
    mix.authorable = true;
    mix.fields = {
        {"lo_freq_Hz", "LO Frequency", "Hz", FieldKind::Number, true, 0.0, 1e12, {}, {}, ""},
        {"conversion_gain_dB",
         "Conversion Gain",
         "dB",
         FieldKind::Number,
         false,
         -60.0,
         30.0,
         {},
         {},
         ""},
        {"nf_dB", "Noise Figure", "dB", FieldKind::Number, false, 0.0, 30.0, {}, {}, ""},
        {"spur_mode", "Spur Mode", "", FieldKind::Bool, false, 0, 0, {}, false, ""},
        {"spur_order_limit",
         "Spur Order Limit",
         "",
         FieldKind::Number,
         false,
         2.0,
         15.0,
         {},
         3,
         ""},
        {"image_rejection_dB",
         "Image Rejection",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         200.0,
         {},
         0.0,
         ""},
        {"sideband",
         "LO Side",
         "",
         FieldKind::Enum,
         false,
         0,
         0,
         {"Low side", "High side"},
         "Low side",
         ""},
        {"lo_if_isolation_dB",
         "LO-to-IF Isolation",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         200.0,
         {},
         200.0,
         ""},
        {"rf_if_isolation_dB",
         "RF-to-IF Isolation",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         200.0,
         {},
         200.0,
         ""},
    };
    mix.state_fields = {
        stateField("lo_freq_Hz", "LO Frequency", "Hz", FieldKind::Number,
                   "Sets the mixer's local-oscillator frequency."),
        stateField("conv_gain_dB", "Conversion Gain", "dB", FieldKind::Number,
                   "Sets the mixer's conversion gain."),
        stateField("nf_dB", "Noise Figure", "dB", FieldKind::Number,
                   "Sets the mixer's noise figure."),
        stateField("spur_mode", "Spur Mode", "", FieldKind::Bool,
                   "Enables m*LO +/- n*RF spurious products up to the order limit."),
        bounded(stateField("spur_order_limit", "Spur Order Limit", "", FieldKind::Number,
                           "Sets the highest mixing-product order m + n generated in spur mode."),
                2.0, 15.0),
        bounded(stateField("image_rejection_dB", "Image Rejection", "dB", FieldKind::Number,
                           "Sets the rejection applied to conversions from the image side of "
                           "the LO."),
                0.0, 200.0),
        stateField("sideband", "LO Side", "", FieldKind::Enum,
                   "Selects the wanted side of the LO: low side keeps the LO below the wanted "
                   "RF.",
                   {"Low side", "High side"}),
        bounded(stateField("lo_if_isolation_dB", "LO-to-IF Isolation", "dB", FieldKind::Number,
                           "Sets LO-to-IF leakage below the strongest converted input tone; "
                           "200 dB turns it off."),
                0.0, 200.0),
        bounded(stateField("rf_if_isolation_dB", "RF-to-IF Isolation", "dB", FieldKind::Number,
                           "Sets RF-to-IF feedthrough below the input tone; 200 dB turns it "
                           "off."),
                0.0, 200.0),
        defaulted(
            bounded(stateField("phase_noise_mask[].offset_Hz", "Offset", "Hz", FieldKind::Number,
                               "Sets one L(f) point's offset from the LO carrier."),
                    1e-6, 1e12),
            1e3),
        defaulted(bounded(stateField("phase_noise_mask[].level_dBcPerHz", "L(f)", "dBc/Hz",
                                     FieldKind::Number,
                                     "Sets one L(f) point's single-sideband phase noise."),
                          -300.0, 50.0),
                  -100.0),
        defaulted(bounded(stateField("phase_noise_low_Hz", "Phase-noise Integration Low", "Hz",
                                     FieldKind::Number,
                                     "Sets the lower offset bound integrated for phase-noise "
                                     "SNR."),
                          1e-6, 1e12),
                  1e3),
        defaulted(bounded(stateField("phase_noise_high_Hz", "Phase-noise Integration High", "Hz",
                                     FieldKind::Number,
                                     "Sets the upper offset bound integrated for phase-noise "
                                     "SNR."),
                          1e-6, 1e12),
                  1e6),
    };
    mix.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<MixerEngine>(id, graph));
    };
    m_descriptors.push_back(mix);

    ComponentTypeDescriptor eq;
    eq.type = "equalizer";
    eq.project_type = "Equalizer";
    eq.display_name = "Equalizer";
    eq.menu_label = "Add Equalizer";
    eq.label_prefix = "Equalizer";
    eq.abbrev = "EQ";
    eq.kind = NodeKind::Equalizer;
    eq.authorable = true;
    eq.supports_sparam_file = true;
    eq.load_sparam_file = &loadSparamFile<EqualizerEngine>;
    eq.fields = {
        {"ref_gain_dB", "Reference Gain", "dB", FieldKind::Number, false, -50.0, 50.0, {}, {}, ""},
        {"ref_freq_Hz",
         "Reference Frequency",
         "Hz",
         FieldKind::Number,
         false,
         0.0,
         1e12,
         {},
         {},
         ""},
        {"slope_dB_per_decade",
         "Slope",
         "dB/decade",
         FieldKind::Number,
         false,
         -100.0,
         100.0,
         {},
         {},
         ""},
    };
    eq.state_fields = {
        bounded(stateField("ref_gain_dB", "Reference Gain", "dB", FieldKind::Number,
                           "Sets the equalizer gain at its reference frequency."),
                -40.0, 40.0),
        bounded(stateField("ref_freq_Hz", "Reference Frequency", "Hz", FieldKind::Number,
                           "Sets the frequency where the equalizer's reference gain applies."),
                1.0, 100e9),
        bounded(stateField("slope_dB_per_decade", "Slope", "dB/decade", FieldKind::Number,
                           "Sets the equalizer gain change per frequency decade."),
                -100.0, 100.0),
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of the ideal equalizer."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
        stateField("sparam_fwd_idx", "Forward S-Parameter Index", "", FieldKind::Number,
                   "Selects the forward S-parameter used for signal transfer."),
    };
    eq.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<EqualizerEngine>(id, graph));
    };
    m_descriptors.push_back(eq);

    ComponentTypeDescriptor s21;
    s21.type = "s21_profile";
    s21.project_type = "S21Profile";
    s21.display_name = "S21 Profile";
    s21.menu_label = "Add S21 Profile";
    s21.label_prefix = "S21 Profile";
    s21.abbrev = "S21P";
    s21.kind = NodeKind::S21Profile;
    s21.authorable = true;
    s21.state_fields = {
        stateField("points[].freq_Hz", "Point Frequency", "Hz", FieldKind::Number,
                   "Sets a gain-table point frequency."),
        stateField("points[].gain_dB", "Point Gain", "dB", FieldKind::Number,
                   "Sets the S21 gain in dB at a table point."),
    };
    s21.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<S21ProfileEngine>(id, graph));
    };
    m_descriptors.push_back(s21);

    ComponentTypeDescriptor comb;
    comb.type = "combiner";
    comb.project_type = "Combiner";
    comb.display_name = "Combiner";
    comb.menu_label = "Add Combiner";
    comb.label_prefix = "Combiner";
    comb.abbrev = "COMB";
    comb.kind = NodeKind::Combiner;
    comb.authorable = true;
    comb.supports_sparam_file = true;
    comb.load_sparam_file = &loadSparamFile<CombinerEngine>;
    comb.fields = {
        {"manual_mode", "Manual Mode", "", FieldKind::Bool, false, 0, 0, {}, false, ""},
    };
    comb.state_fields = {
        stateField("manual_mode", "Manual Mode", "", FieldKind::Bool,
                   "Enables manual combiner settings."),
        stateField("sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
                   "Uses the loaded S-parameter model instead of ideal combining."),
        stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                   "Identifies the Touchstone file loaded by the component.", {}, true),
    };
    comb.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<CombinerEngine>(id, graph));
    };
    m_descriptors.push_back(comb);

    auto comb4 = comb;
    comb4.type = "combiner_4to1";
    comb4.project_type = "Combiner4to1";
    comb4.display_name = "Combiner 4:1";
    comb4.menu_label = "Add Combiner 4:1";
    comb4.label_prefix = "Combiner 4:1";
    comb4.abbrev = "COMB 4:1";
    comb4.kind = NodeKind::Combiner4to1;
    comb4.load_sparam_file = &loadSparamFile<Combiner4Engine>;
    comb4.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<Combiner4Engine>(id, graph));
    };
    m_descriptors.push_back(comb4);

    ComponentTypeDescriptor circ;
    circ.type = "circulator";
    circ.project_type = "Circulator";
    circ.display_name = "Circulator";
    circ.menu_label = "Add Circulator";
    circ.label_prefix = "Circulator";
    circ.abbrev = "CIRC";
    circ.kind = NodeKind::Circulator;
    circ.authorable = true;
    circ.fields = {
        {"insertion_loss_dB",
         "Insertion Loss",
         "dB",
         FieldKind::Number,
         true,
         0.0,
         CirculatorEngine::MAX_INSERTION_LOSS_DB,
         {},
         CirculatorEngine::DEFAULT_INSERTION_LOSS_DB,
         ""},
        {"isolation_dB",
         "Isolation",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         CirculatorEngine::MAX_ISOLATION_DB,
         {},
         CirculatorEngine::DEFAULT_ISOLATION_DB,
         ""},
    };
    circ.state_fields = {
        bounded(stateField("insertion_loss_dB", "Insertion Loss", "dB", FieldKind::Number,
                           "Sets the forward port-to-port insertion loss."),
                0.0, CirculatorEngine::MAX_INSERTION_LOSS_DB),
        bounded(stateField("isolation_dB", "Isolation", "dB", FieldKind::Number,
                           "Sets the reverse-direction isolation between ports."),
                0.0, CirculatorEngine::MAX_ISOLATION_DB),
    };
    circ.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<CirculatorEngine>(id, graph));
    };
    m_descriptors.push_back(circ);

    auto iso = circ;
    iso.type = "isolator";
    iso.project_type = "Isolator";
    iso.display_name = "Isolator";
    iso.menu_label = "Add Isolator";
    iso.label_prefix = "Isolator";
    iso.abbrev = "ISO";
    iso.kind = NodeKind::Isolator;
    iso.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<IsolatorEngine>(id, graph));
    };
    m_descriptors.push_back(iso);

    ComponentTypeDescriptor coupler;
    coupler.type = "directional_coupler";
    coupler.project_type = "DirectionalCoupler";
    coupler.display_name = "Directional Coupler";
    coupler.menu_label = "Add Directional Coupler";
    coupler.label_prefix = "Directional Coupler";
    coupler.abbrev = "CPL";
    coupler.kind = NodeKind::DirectionalCoupler;
    coupler.authorable = true;
    coupler.fields = {
        {"insertion_loss_dB",
         "Insertion Loss",
         "dB",
         FieldKind::Number,
         true,
         0.0,
         DirectionalCouplerEngine::MAX_INSERTION_LOSS_DB,
         {},
         DirectionalCouplerEngine::DEFAULT_INSERTION_LOSS_DB,
         ""},
        {"coupling_dB",
         "Coupling",
         "dB",
         FieldKind::Number,
         true,
         0.0,
         DirectionalCouplerEngine::MAX_COUPLING_DB,
         {},
         DirectionalCouplerEngine::DEFAULT_COUPLING_DB,
         ""},
        {"directivity_dB",
         "Directivity",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         DirectionalCouplerEngine::MAX_DIRECTIVITY_DB,
         {},
         DirectionalCouplerEngine::DEFAULT_DIRECTIVITY_DB,
         ""},
    };
    coupler.state_fields = {
        bounded(stateField("insertion_loss_dB", "Insertion Loss", "dB", FieldKind::Number,
                           "Sets the main-line insertion loss."),
                0.0, DirectionalCouplerEngine::MAX_INSERTION_LOSS_DB),
        bounded(stateField("coupling_dB", "Coupling", "dB", FieldKind::Number,
                           "Sets the coupled-port power below the input."),
                0.0, DirectionalCouplerEngine::MAX_COUPLING_DB),
        bounded(stateField("directivity_dB", "Directivity", "dB", FieldKind::Number,
                           "Sets how far the isolated port sits below the coupled port."),
                0.0, DirectionalCouplerEngine::MAX_DIRECTIVITY_DB),
    };
    coupler.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<DirectionalCouplerEngine>(id, graph));
    };
    m_descriptors.push_back(coupler);

    ComponentTypeDescriptor shifter;
    shifter.type = "phase_shifter";
    shifter.project_type = "PhaseShifter";
    shifter.display_name = "Phase Shifter";
    shifter.menu_label = "Add Phase Shifter";
    shifter.label_prefix = "Phase Shifter";
    shifter.abbrev = "PS";
    shifter.kind = NodeKind::PhaseShifter;
    shifter.authorable = true;
    shifter.fields = {
        {"phase_deg",
         "Phase",
         "deg",
         FieldKind::Number,
         false,
         -PhaseShifterEngine::MAX_ABS_PHASE_DEG,
         PhaseShifterEngine::MAX_ABS_PHASE_DEG,
         {},
         0.0,
         ""},
        {"delay_s",
         "Time Delay",
         "s",
         FieldKind::Number,
         false,
         0.0,
         PhaseShifterEngine::MAX_DELAY_S,
         {},
         0.0,
         ""},
        {"insertion_loss_dB",
         "Insertion Loss",
         "dB",
         FieldKind::Number,
         true,
         0.0,
         PhaseShifterEngine::MAX_INSERTION_LOSS_DB,
         {},
         0.0,
         ""},
    };
    shifter.state_fields = {
        bounded(stateField("phase_deg", "Phase", "deg", FieldKind::Number,
                           "Sets the phase shift added to every tone and bin."),
                -PhaseShifterEngine::MAX_ABS_PHASE_DEG, PhaseShifterEngine::MAX_ABS_PHASE_DEG),
        bounded(stateField("delay_s", "Time Delay", "s", FieldKind::Number,
                           "Sets the true time delay; its phase is linear in frequency."),
                0.0, PhaseShifterEngine::MAX_DELAY_S),
        bounded(stateField("insertion_loss_dB", "Insertion Loss", "dB", FieldKind::Number,
                           "Sets the insertion loss added to every tone and bin."),
                0.0, PhaseShifterEngine::MAX_INSERTION_LOSS_DB),
    };
    shifter.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<PhaseShifterEngine>(id, graph));
    };
    m_descriptors.push_back(shifter);

    auto addSwitch = [this]<typename Engine>(const char *type, const char *project_type,
                                             const char *name, const char *abbrev, NodeKind kind,
                                             const std::vector<std::string> &throws) {
        ComponentTypeDescriptor descriptor;
        descriptor.type = type;
        descriptor.project_type = project_type;
        descriptor.display_name = name;
        descriptor.menu_label = "Add " + descriptor.display_name;
        descriptor.label_prefix = name;
        descriptor.abbrev = abbrev;
        descriptor.kind = kind;
        descriptor.authorable = true;
        descriptor.supports_sparam_file = true;
        descriptor.load_sparam_file = &loadSparamFile<Engine>;
        descriptor.fields = {
            {"active_throw", "Active Throw", "", FieldKind::Enum, false, 0, 0, throws, "T1", ""},
            {"insertion_loss_dB",
             "Insertion Loss",
             "dB",
             FieldKind::Number,
             true,
             0.0,
             60.0,
             {},
             0.5,
             ""},
            {"isolation_dB", "Isolation", "dB", FieldKind::Number, false, 0.0, 120.0, {}, 40.0, ""},
        };
        descriptor.state_fields = {
            stateField("active_throw", "Active Throw", "", FieldKind::Enum,
                       "Selects the active switch throw.", throws),
            stateField("insertion_loss_dB", "Insertion Loss", "dB", FieldKind::Number,
                       "Sets the selected throw's insertion loss."),
            stateField("isolation_dB", "Isolation", "dB", FieldKind::Number,
                       "Sets the isolation between switch throws."),
        };
        addPassiveNonlinearityFields(descriptor);
        descriptor.state_fields.push_back(stateField(
            "sparam_mode", "S-Parameter Mode", "", FieldKind::Bool,
            "Uses Touchstone data instead of fixed insertion loss on the selected path."));
        descriptor.state_fields.push_back(
            stateField("sparam_filepath", "S-Parameter File", "", FieldKind::FilePath,
                       "Identifies the Touchstone file, with ports ordered COM, T1, T2, and so on.",
                       {}, true));
        descriptor.create = [](ComponentRegistry &registry, NodeGraphEngine &graph,
                               int id) -> IComponentEngine * {
            return &registry.add<Engine>(id, graph);
        };
        m_descriptors.push_back(std::move(descriptor));
    };
    addSwitch.operator()<RFSwitchEngine>("rf_switch_spdt", "RFSwitchSPDT", "SPDT Switch", "SW",
                                         NodeKind::RFSwitchSPDT, {"T1", "T2"});
    addSwitch.operator()<RFSwitch2to1Engine>("rf_switch_spdt_2to1", "RFSwitchSPDT2to1",
                                             "SPDT Switch (2:1)", "SW 2:1",
                                             NodeKind::RFSwitchSPDT2to1, {"T1", "T2"});
    addSwitch.operator()<RFSwitch1to3Engine>("rf_switch_sp3t_1to3", "RFSwitchSP3T1to3",
                                             "SP3T Switch (1:3)", "SW 1:3",
                                             NodeKind::RFSwitchSP3T1to3, {"T1", "T2", "T3"});
    addSwitch.operator()<RFSwitch3to1Engine>("rf_switch_sp3t_3to1", "RFSwitchSP3T3to1",
                                             "SP3T Switch (3:1)", "SW 3:1",
                                             NodeKind::RFSwitchSP3T3to1, {"T1", "T2", "T3"});
    addSwitch.operator()<RFSwitch1to4Engine>("rf_switch_sp4t_1to4", "RFSwitchSP4T1to4",
                                             "SP4T Switch (1:4)", "SW 1:4",
                                             NodeKind::RFSwitchSP4T1to4, {"T1", "T2", "T3", "T4"});
    addSwitch.operator()<RFSwitch4to1Engine>("rf_switch_sp4t_4to1", "RFSwitchSP4T4to1",
                                             "SP4T Switch (4:1)", "SW 4:1",
                                             NodeKind::RFSwitchSP4T4to1, {"T1", "T2", "T3", "T4"});

    ComponentTypeDescriptor adc;
    adc.type = "adc";
    adc.project_type = "ADC";
    adc.display_name = "ADC";
    adc.menu_label = "Add RF ADC";
    adc.label_prefix = "ADC";
    adc.abbrev = "ADC";
    adc.kind = NodeKind::Adc;
    adc.authorable = true;
    adc.fields = {
        {"fs_Hz", "Sample Rate", "Hz", FieldKind::Number, true, 0.0, 1e12, {}, {}, ""},
        {"nsd_dBm_per_Hz",
         "Noise Spectral Density",
         "dBm/Hz",
         FieldKind::Number,
         false,
         -200.0,
         0.0,
         {},
         {},
         ""},
        {"decimation", "DDC Decimation", "", FieldKind::Number, false, 1.0, 8.0, {}, {}, ""},
        {"decimation_filter",
         "Finite Decimation Filter",
         "",
         FieldKind::Bool,
         false,
         0,
         0,
         {},
         false,
         ""},
        {"decimation_stopband_dB",
         "Decimation Stopband",
         "dB",
         FieldKind::Number,
         false,
         1.0,
         200.0,
         {},
         60.0,
         ""},
        {"decimation_transition_Hz",
         "Decimation Transition",
         "Hz",
         FieldKind::Number,
         false,
         1.0,
         1e12,
         {},
         50e6,
         ""},
        {"nco_fs_fraction", "NCO (×Fs)", "", FieldKind::Number, false, -0.5, 0.5, {}, {}, ""},
        {"full_scale_dBm",
         "Full Scale",
         "dBm",
         FieldKind::Number,
         false,
         -30.0,
         60.0,
         {},
         10.0,
         ""},
        {"enable_clipping", "Clip at Full Scale", "", FieldKind::Bool, false, 0, 0, {}, false, ""},
        {"bits", "Resolution", "bits", FieldKind::Number, false, 0.0, 32.0, {}, 0, ""},
        {"enob", "ENOB", "bits", FieldKind::Number, false, 0.0, 32.0, {}, 0.0, ""},
        {"aperture_jitter_fs",
         "Aperture Jitter",
         "fs",
         FieldKind::Number,
         false,
         0.0,
         1e6,
         {},
         0.0,
         ""},
        {"sfdr_dBc", "SFDR", "dBc", FieldKind::Number, false, 0.0, 200.0, {}, 0.0, ""},
        {"spur_order", "Spur Order", "", FieldKind::Number, false, 2.0, 5.0, {}, 2, ""},
    };
    adc.state_fields = {
        stateField("sample_rate_Hz", "Sample Rate", "Hz", FieldKind::Number,
                   "Sets the ADC input sample rate."),
        stateField("nsd_dBm_per_Hz", "Noise Spectral Density", "dBm/Hz", FieldKind::Number,
                   "Sets the ADC input noise spectral density."),
        bounded(stateField("decimation", "DDC Decimation", "", FieldKind::Number,
                           "Sets the ADC digital down-converter decimation factor, 1 to 8, "
                           "fractional allowed."),
                1.0, 8.0),
        stateField("decimation_filter", "Finite Decimation Filter", "", FieldKind::Bool,
                   "Replaces the ideal decimation brick-wall with a finite transition and "
                   "stopband; off by default."),
        bounded(stateField("decimation_stopband_dB", "Decimation Stopband", "dB", FieldKind::Number,
                           "Sets the decimation filter stopband attenuation."),
                1.0, 200.0),
        bounded(stateField("decimation_transition_Hz", "Decimation Transition", "Hz",
                           FieldKind::Number,
                           "Sets the decimation filter transition band width above Fs/(2D)."),
                1.0, 1e12),
        stateField("nco_fs_fraction", "NCO (×Fs)", "×Fs", FieldKind::Number,
                   "Sets NCO tuning as a fraction of the ADC sample rate."),
        bounded(stateField("full_scale_dBm", "Full Scale", "dBm", FieldKind::Number,
                           "Sets the full-scale input sine power used for quantization and "
                           "clipping."),
                -30.0, 60.0),
        stateField("enable_clipping", "Clip at Full Scale", "", FieldKind::Bool,
                   "Enables clamping input tones above full scale; off by default."),
        bounded(stateField("bits", "Resolution", "bits", FieldKind::Number,
                           "Sets the resolution bits; 0 disables the derived quantization noise."),
                0.0, 32.0),
        bounded(stateField("enob", "ENOB", "bits", FieldKind::Number,
                           "Sets the effective number of bits; positive overrides the resolution "
                           "bits."),
                0.0, 32.0),
        bounded(stateField("aperture_jitter_fs", "Aperture Jitter", "fs", FieldKind::Number,
                           "Sets the RMS sampling-clock jitter; 0 disables the jitter noise."),
                0.0, 1e6),
        bounded(stateField("sfdr_dBc", "SFDR", "dBc", FieldKind::Number,
                           "Sets the worst harmonic spur level below the fundamental; 0 disables "
                           "it."),
                0.0, 200.0),
        bounded(stateField("spur_order", "Spur Order", "", FieldKind::Number,
                           "Sets the harmonic order of the SFDR spur, from 2 to 5."),
                2.0, 5.0),
    };
    adc.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<AdcEngine>(id, graph));
    };
    m_descriptors.push_back(adc);

    ComponentTypeDescriptor gen;
    gen.type = "generator";
    gen.project_type = "SignalGenerator";
    gen.display_name = "Generator";
    gen.menu_label = "Add Generator";
    gen.label_prefix = "Generator";
    gen.abbrev = "GEN";
    gen.kind = NodeKind::Generator;
    gen.state_fields = {
        stateField("tones[].freq_Hz", "Tone Frequency", "Hz", FieldKind::Number,
                   "Sets a generator tone frequency."),
        stateField("tones[].power_dBm", "Tone Power", "dBm", FieldKind::Number,
                   "Sets a generator tone power."),
        stateField("tones[].phase_deg", "Tone Phase", "deg", FieldKind::Number,
                   "Sets a generator tone phase."),
        stateField("fs_Hz", "Sample Rate", "Hz", FieldKind::Number,
                   "Sets the generator's output sample rate."),
        bounded(stateField("noise_temperature_K", "Noise Temperature", "K", FieldKind::Number,
                           "Sets the generator's emitted thermal noise temperature."),
                0.0, 1e6),
    };
    gen.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<SignalGeneratorEngine>(id, graph));
    };
    m_descriptors.push_back(gen);

    ComponentTypeDescriptor coax;
    coax.type = "coax";
    coax.project_type = "CoaxCable";
    coax.display_name = "Coax Cable";
    coax.menu_label = "Add Coax Cable";
    coax.label_prefix = "Coax Cable";
    coax.abbrev = "COAX";
    coax.kind = NodeKind::CoaxCable;
    std::vector<std::string> preset_labels;
    for (const auto &preset : kCoaxCablePresets)
        preset_labels.emplace_back(preset.name);
    auto preset_field = stateField("preset_index", "Cable Preset", "", FieldKind::Enum,
                                   "Selects the cable model used for attenuation and delay.",
                                   std::move(preset_labels));
    preset_field.accepts = [](const nlohmann::json &index) {
        const auto i = index.get<std::int64_t>();
        return i >= 0 && static_cast<std::size_t>(i) < kCoaxCablePresets.size() &&
               kCoaxCablePresets[static_cast<std::size_t>(i)].calibrated;
    };
    coax.state_fields = {
        std::move(preset_field),
        stateField("length_m", "Length", "m", FieldKind::Number, "Sets the physical cable length."),
        stateField("connectors_loss_dB", "Connector Loss", "dB", FieldKind::Number,
                   "Sets the total loss of the cable connectors."),
    };
    coax.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<CoaxCableEngine>(id, graph));
    };
    m_descriptors.push_back(coax);

    ComponentTypeDescriptor antenna;
    antenna.type = "antenna";
    antenna.project_type = "Antenna";
    antenna.display_name = "Antenna";
    antenna.menu_label = "Add Antenna";
    antenna.label_prefix = "Antenna";
    antenna.abbrev = "ANT";
    antenna.kind = NodeKind::Antenna;
    antenna.authorable = true;
    antenna.supports_sparam_file = false;
    antenna.fields = {
        {"gain_dBi", "Gain", "dBi", FieldKind::Number, true, -60.0, 80.0, {}, 0.0, ""},
        {"feed_loss_dB", "Feed Loss", "dB", FieldKind::Number, true, 0.0, 30.0, {}, 0.0, ""},
        {"role", "Role", "", FieldKind::Enum, true, 0, 0, {"TX", "RX"}, "TX", ""},
        {"path_loss_mode",
         "Path Loss",
         "",
         FieldKind::Enum,
         true,
         0,
         0,
         {"None", "Explicit dB loss", "Free-space (distance)"},
         "None",
         ""},
        {"path_loss_dB", "Path Loss", "dB", FieldKind::Number, true, 0.0, 600.0, {}, 0.0, ""},
        {"distance_m", "Path Distance", "m", FieldKind::Number, true, 1e-9, 1e12, {}, 1.0, ""},
        {"polarization", "Polarization", "", FieldKind::String, false, 0, 0, {}, {}, ""},
        {"polarization_mismatch_dB",
         "Polarization Mismatch",
         "dB",
         FieldKind::Number,
         false,
         0.0,
         60.0,
         {},
         0.0,
         ""},
        {"noise_temperature_K",
         "Noise Temperature",
         "K",
         FieldKind::Number,
         false,
         0.0,
         1e6,
         {},
         0.0,
         ""},
    };
    antenna.state_fields = {
        stateField("gain_dBi", "Gain", "dBi", FieldKind::Number,
                   "Sets the boresight realised gain."),
        stateField("feed_loss_dB", "Feed Loss", "dB", FieldKind::Number,
                   "Sets the feed loss subtracted from the gain."),
        stateField("role", "Role", "", FieldKind::Enum, "Selects TX radiation or RX reception.",
                   {"TX", "RX"}),
        stateField("path_loss_mode", "Path Loss", "", FieldKind::Enum,
                   "Selects no path loss, explicit loss, or free-space loss.",
                   {"None", "Explicit dB loss", "Free-space (distance)"}),
        bounded(stateField("path_loss_dB", "Path Loss", "dB", FieldKind::Number,
                           "Sets the explicit receive path loss."),
                0.0, 600.0),
        bounded(stateField("distance_m", "Path Distance", "m", FieldKind::Number,
                           "Sets the distance used for free-space path loss."),
                1e-9, 1e12),
        stateField("polarization", "Polarization", "", FieldKind::String,
                   "Labels the antenna polarisation."),
        bounded(stateField("polarization_mismatch_dB", "Polarization Mismatch", "dB",
                           FieldKind::Number,
                           "Sets the RX polarization mismatch loss subtracted from the receive "
                           "transfer."),
                0.0, 60.0),
        bounded(stateField("noise_temperature_K", "Noise Temperature", "K", FieldKind::Number,
                           "Sets the RX antenna noise temperature injected as k*T at every "
                           "available output bin."),
                0.0, 1e6),
        bounded(stateField("reference_distance_m", "Reference Distance", "m", FieldKind::Number,
                           "Sets the reference distance R of the TX power-density readout "
                           "(display only)."),
                0.1, 1e9),
    };
    antenna.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<AntennaEngine>(id, graph));
    };
    m_descriptors.push_back(antenna);

    ComponentTypeDescriptor pfb;
    pfb.type = "pfb";
    pfb.project_type = "PFBChannelizer";
    pfb.display_name = "PFB";
    pfb.menu_label = "Add PFB Channelizer";
    pfb.label_prefix = "PFB";
    pfb.abbrev = "PFB";
    pfb.kind = NodeKind::PFB;
    pfb.state_fields = {
        stateField("channel_count", "Channel Count", "", FieldKind::Number,
                   "Sets the number of PFB output channels."),
        stateField("taps_per_branch", "Taps per Branch", "", FieldKind::Number,
                   "Sets the FIR tap count in each PFB branch."),
        stateField("kaiser_beta", "Kaiser Beta", "", FieldKind::Number,
                   "Sets the Kaiser window beta parameter."),
        stateField("sampling_ratio", "Sampling Ratio", "", FieldKind::Number,
                   "Selects critical or two-times PFB sampling."),
        stateField("active_channel", "Active Channel", "", FieldKind::Number,
                   "Selects the PFB channel used by active-channel views."),
    };
    pfb.create = [](ComponentRegistry &registry, NodeGraphEngine &graph, int id) {
        return static_cast<IComponentEngine *>(&registry.add<PFBChannelizerEngine>(id, graph));
    };
    m_descriptors.push_back(pfb);
}

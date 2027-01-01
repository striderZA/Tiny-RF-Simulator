#include "rf_budget_stage.h"

#include "adc_engine.h"
#include "adc_zone_model.h"
#include "amplifier_engine.h"
#include "antenna_engine.h"
#include "common.h"
#include "component_library.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "digital_step_attenuator_engine.h"
#include "mixer_engine.h"
#include "node_graph_engine.h"
#include "rf_switch_engine_base.h"
#include "s_parameter_data.h"
#include "sweep_response.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace {

constexpr double kCombPower_dBm = -30.0;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// A private graph/registry pair for one stage engine, as the Network Analyzer's NaScratch is.
struct StageScratch {
    NodeGraphEngine graph;
    ViewManager view;
    ComponentRegistry registry{graph, view};

    IComponentEngine *build(std::string_view type) {
        const auto *descriptor = ComponentTypeRegistry::instance().find(type);
        if (!descriptor || !descriptor->create)
            return nullptr;
        return descriptor->create(registry, graph, 1);
    }
};

std::string join(const std::vector<std::string> &sentences) {
    std::string joined;
    for (const auto &sentence : sentences)
        joined += (joined.empty() ? "" : " ") + sentence;
    return joined;
}

int stageOutputCount(std::string_view type) {
    for (const auto &entry : rfBudgetStageTypes()) {
        if (entry.type == type)
            return entry.outputs;
    }
    return 1;
}

// Mixer settings merged from the stage's params and the mode's overrides: the budget-only IIP3
// plus the engine's image-rejection, LO-side, spur, and leakage settings. Defaults match
// MixerEngine's.
struct MixerSettings {
    bool iip3_set = false;
    double iip3_dBm = 0.0;
    double image_rejection_dB = 0.0;
    int sideband = 0; // 0: low side (RF above LO); 1: high side (RF below LO)
    bool spur_mode = false;
    int spur_order_limit = 3;
    double lo_if_isolation_dB = MixerEngine::kNoIsolation_dB;
    double rf_if_isolation_dB = MixerEngine::kNoIsolation_dB;
};

nlohmann::ordered_json engineParamsOnly(const nlohmann::ordered_json &params) {
    nlohmann::ordered_json filtered = nlohmann::ordered_json::object();
    for (auto it = params.begin(); it != params.end(); ++it) {
        if (!isRfBudgetMixerSettingKey(it.key()))
            filtered[it.key()] = it.value();
    }
    return filtered;
}

std::map<std::string, double> engineOverridesOnly(const std::map<std::string, double> &overrides) {
    std::map<std::string, double> filtered;
    for (const auto &[key, value] : overrides) {
        if (!isRfBudgetMixerSettingKey(key))
            filtered.emplace(key, value);
    }
    return filtered;
}

// Reads one mixer setting into `settings`. On a bad value, writes a refusal naming the key and
// returns false.
bool applyMixerSetting(const std::string &key, const nlohmann::json &value, MixerSettings &settings,
                       ParamWriteResult &failure) {
    const bool number = value.is_number() && std::isfinite(value.get<double>());
    const double number_value = number ? value.get<double>() : 0.0;
    if (key == "iip3_dBm") {
        if (!number) {
            failure =
                ParamWriteResult{ParamWriteStatus::TypeMismatch, key, "a finite number in dBm"};
            return false;
        }
        settings.iip3_set = true;
        settings.iip3_dBm = number_value;
        return true;
    }
    if (key == "image_rejection_dB") {
        if (!number || number_value < 0.0 || number_value > 200.0) {
            failure = ParamWriteResult{ParamWriteStatus::TypeMismatch, key,
                                       "a finite number from 0 to 200"};
            return false;
        }
        settings.image_rejection_dB = number_value;
        return true;
    }
    if (key == "sideband") {
        if (!number || (number_value != 0.0 && number_value != 1.0)) {
            failure = ParamWriteResult{ParamWriteStatus::TypeMismatch, key,
                                       "0 (low side) or 1 (high side)"};
            return false;
        }
        settings.sideband = number_value == 0.0 ? 0 : 1;
        return true;
    }
    if (key == "spur_mode") {
        if (value.is_boolean()) {
            settings.spur_mode = value.get<bool>();
            return true;
        }
        // Mode overrides are numeric-only (0 off, 1 on), like enum fields.
        if (number && (number_value == 0.0 || number_value == 1.0)) {
            settings.spur_mode = number_value == 1.0;
            return true;
        }
        failure = ParamWriteResult{ParamWriteStatus::TypeMismatch, key,
                                   "a boolean (params) or 0/1 (numeric mode override)"};
        return false;
    }
    if (key == "spur_order_limit") {
        if (!number || number_value != std::trunc(number_value) ||
            number_value < MixerEngine::kMinSpurOrderLimit ||
            number_value > MixerEngine::kMaxSpurOrderLimit) {
            failure =
                ParamWriteResult{ParamWriteStatus::TypeMismatch, key, "an integer from 2 to 15"};
            return false;
        }
        settings.spur_order_limit = static_cast<int>(std::lround(number_value));
        return true;
    }
    if (key == "lo_if_isolation_dB" || key == "rf_if_isolation_dB") {
        if (!number || number_value < 0.0 || number_value > 200.0) {
            failure = ParamWriteResult{ParamWriteStatus::TypeMismatch, key,
                                       "a finite number from 0 to 200"};
            return false;
        }
        if (key == "lo_if_isolation_dB")
            settings.lo_if_isolation_dB = number_value;
        else
            settings.rf_if_isolation_dB = number_value;
        return true;
    }
    return true;
}

// Seeds the settings from the built engine so a library mixer's own spur settings survive
// unless the stage params or a mode override change them.
void seedMixerSettings(const MixerEngine &engine, MixerSettings &settings) {
    settings.image_rejection_dB = engine.imageRejection_dB();
    settings.sideband = engine.sideband();
    settings.spur_mode = engine.spurMode();
    settings.spur_order_limit = engine.spurOrderLimit();
    settings.lo_if_isolation_dB = engine.loIfIsolation_dB();
    settings.rf_if_isolation_dB = engine.rfIfIsolation_dB();
}

void applyMixerSettings(MixerEngine &engine, const MixerSettings &settings) {
    engine.setImageRejection_dB(settings.image_rejection_dB);
    engine.setSideband(settings.sideband);
    engine.setSpurMode(settings.spur_mode);
    engine.setSpurOrderLimit(settings.spur_order_limit);
    engine.setLoIfIsolation_dB(settings.lo_if_isolation_dB);
    engine.setRfIfIsolation_dB(settings.rf_if_isolation_dB);
}

bool readMixerSettings(const RfBudgetStage &stage, const std::map<std::string, double> *overrides,
                       MixerSettings &settings, ParamWriteResult &failure) {
    for (auto it = stage.params.begin(); it != stage.params.end(); ++it) {
        if (!isRfBudgetMixerSettingKey(it.key()))
            continue;
        if (!applyMixerSetting(it.key(), it.value(), settings, failure))
            return false;
    }
    if (overrides) {
        for (const auto &[key, value] : *overrides) {
            if (!isRfBudgetMixerSettingKey(key))
                continue;
            if (!applyMixerSetting(key, nlohmann::json(value), settings, failure))
                return false;
        }
    }
    return true;
}

std::string escapePointerToken(const std::string &token) {
    std::string escaped;
    escaped.reserve(token.size());
    for (const char character : token) {
        if (character == '~')
            escaped += "~0";
        else if (character == '/')
            escaped += "~1";
        else
            escaped.push_back(character);
    }
    return escaped;
}

RfBudgetSeries makeSeries(std::size_t count, double value, std::uint16_t reason) {
    RfBudgetSeries series;
    series.values.assign(count, value);
    series.reasons.assign(count, reason);
    return series;
}

nlohmann::ordered_json overrideParams(const std::map<std::string, double> &overrides) {
    nlohmann::ordered_json params = nlohmann::ordered_json::object();
    for (const auto &[key, value] : overrides)
        params[key] = value;
    return params;
}

} // namespace

double RfBudgetAdcModel::internalNoiseDensity_W_per_Hz(double f_Hz) const {
    const double magnitude = std::abs(f_Hz);
    double jitter_W_per_Hz = 0.0;
    const double jitter_s = aperture_jitter_fs * 1e-15;
    if (jitter_s > 0.0 && magnitude > 0.0 && fs_Hz > 0.0) {
        const double omega_t = 2.0 * std::numbers::pi * magnitude * jitter_s;
        jitter_W_per_Hz = 0.001 * dbToLinear(full_scale_dBm) * omega_t * omega_t / (fs_Hz / 2.0);
    }
    return nsd_W_per_Hz + quantization_nsd_W_per_Hz + jitter_W_per_Hz;
}

const std::vector<ParameterField> &rfBudgetMixerSettingFields() {
    static const std::vector<ParameterField> fields = {
        ParameterField{
            "iip3_dBm", "Input IP3", "dBm", FieldKind::Number, false, -100.0, 100.0, {}, {}, ""},
        ParameterField{"image_rejection_dB",
                       "Image rejection",
                       "dB",
                       FieldKind::Number,
                       false,
                       0.0,
                       200.0,
                       {},
                       0.0,
                       ""},
        ParameterField{"sideband",
                       "LO side",
                       "",
                       FieldKind::Enum,
                       false,
                       0.0,
                       1.0,
                       {"Low side", "High side"},
                       0,
                       ""},
        ParameterField{
            "spur_mode", "Spur mode", "", FieldKind::Bool, false, 0.0, 0.0, {}, false, ""},
        ParameterField{"spur_order_limit",
                       "Spur order limit",
                       "",
                       FieldKind::Number,
                       false,
                       static_cast<double>(MixerEngine::kMinSpurOrderLimit),
                       static_cast<double>(MixerEngine::kMaxSpurOrderLimit),
                       {},
                       3,
                       ""},
        ParameterField{"lo_if_isolation_dB",
                       "LO-to-IF isolation",
                       "dB",
                       FieldKind::Number,
                       false,
                       0.0,
                       200.0,
                       {},
                       200.0,
                       ""},
        ParameterField{"rf_if_isolation_dB",
                       "RF-to-IF isolation",
                       "dB",
                       FieldKind::Number,
                       false,
                       0.0,
                       200.0,
                       {},
                       200.0,
                       ""},
    };
    return fields;
}

std::uint16_t RfBudgetReasonTable::add(const std::string &reason) {
    for (std::size_t index = 0; index < m_reasons.size(); ++index) {
        if (m_reasons[index] == reason)
            return static_cast<std::uint16_t>(index);
    }
    m_reasons.push_back(reason);
    return static_cast<std::uint16_t>(m_reasons.size() - 1);
}

const std::string &RfBudgetReasonTable::at(std::uint16_t i) const {
    static const std::string empty;
    return i < m_reasons.size() ? m_reasons[i] : empty;
}

struct RfBudgetStageEvaluator::CacheEntry {
    std::string stage;
    std::map<std::string, double> overrides;
    std::unique_ptr<StageScratch> scratch;
    IComponentEngine *engine = nullptr;
    AmplifierEngine *amplifier = nullptr;
    std::optional<double> passive_oip3_dBm;
    MixerEngine *mixer_engine = nullptr;
    AdcEngine *adc_engine = nullptr;
    AntennaEngine *antenna_engine = nullptr;
    MixerSettings mixer;
    bool is_mixer = false;
    std::uint16_t stage_reason = 0;
    int output_count = 1;
    int active_throw = -1;
    bool nonlinear = false;
    bool has_sparam_band = false;
    double sparam_min_Hz = 0.0;
    double sparam_max_Hz = 0.0;
};

std::unique_ptr<RfBudgetStageEvaluator::CacheEntry>
RfBudgetStageEvaluator::buildEntry(const RfBudgetStage &stage,
                                   const std::map<std::string, double> &overrides) {
    auto entry = std::make_unique<CacheEntry>();
    entry->stage = stage.name;
    entry->overrides = overrides;
    entry->output_count = stageOutputCount(stage.type);

    entry->scratch = std::make_unique<StageScratch>();
    const auto *descriptor = ComponentTypeRegistry::instance().find(stage.type);
    IComponentEngine *engine =
        descriptor ? entry->scratch->build(stage.type) : static_cast<IComponentEngine *>(nullptr);
    if (!engine) {
        entry->stage_reason =
            m_reasons.add("Stage type '" + stage.type + "' is not supported in a budget.");
        return entry;
    }
    entry->engine = engine;

    if (stage.source == RfBudgetStageSource::Library) {
        const auto matches = m_library.highestRankedMatches(stage.type, stage.part_number);
        if (matches.empty()) {
            entry->stage_reason = m_reasons.add("Library part '" + stage.part_number + "' (" +
                                                stage.type + ") is not in the component library.");
        } else if (matches.size() > 1) {
            std::string reason = "Library part '" + stage.part_number + "' (" + stage.type +
                                 ") is ambiguous in the " + sourceName(matches.front()->source) +
                                 " library:";
            for (const auto *match : matches)
                reason += " '" + match->source_path + "'";
            reason += ". Remove extra definitions or rename their part numbers, then refresh "
                      "the Component Library.";
            entry->stage_reason = m_reasons.add(reason);
        } else {
            if (stage.type == "digital_step_attenuator" &&
                matches.front()->parameters.contains("sparam_states")) {
                entry->stage_reason = m_reasons.add(
                    "Measured DSA budget stages require a pinned project asset binding.");
                return entry;
            }
            std::vector<std::string> issues;
            try {
                issues = m_library.applyDefinition(*matches.front(), *engine);
            } catch (const std::exception &e) {
                // A library JSON can carry a wrong-typed engine-state key; the library's own
                // instantiate() path rolls back on this throw, so it is kept there and turned
                // into a per-stage reason here.
                entry->stage_reason = m_reasons.add("Library part '" + stage.part_number +
                                                    "' did not load: " + e.what() + ".");
            }
            if (entry->stage_reason == 0 && !issues.empty())
                entry->stage_reason = m_reasons.add(join(issues));
        }
    } else {
        if (stage.type == "digital_step_attenuator" &&
            (stage.params.contains("measured_states") || stage.params.contains("sparam_states"))) {
            entry->stage_reason =
                m_reasons.add("Measured DSA budget stages require a pinned project asset binding.");
            return entry;
        }
        const nlohmann::ordered_json params =
            stage.type == "mixer" ? engineParamsOnly(stage.params) : stage.params;
        // A round-tripped budget can carry null params; that means "no parameters".
        const bool empty_params = params.is_null() || (params.is_object() && params.empty());
        const ParamWriteResult result =
            applyComponentParams(*engine, descriptor->state_fields,
                                 empty_params ? nlohmann::ordered_json::object() : params);
        if (!result.ok()) {
            entry->stage_reason = m_reasons.add("Stage '" + stage.name +
                                                "' params refused: " + paramWriteMessage(result));
        }
    }

    if (entry->stage_reason == 0 && !overrides.empty()) {
        const std::map<std::string, double> engine_overrides =
            stage.type == "mixer" ? engineOverridesOnly(overrides) : overrides;
        if (!engine_overrides.empty()) {
            const ParamWriteResult result = applyComponentParams(*engine, descriptor->state_fields,
                                                                 overrideParams(engine_overrides));
            if (!result.ok()) {
                entry->stage_reason =
                    m_reasons.add("Mode override '" + stage.name + "." + result.path +
                                  "' refused: " + paramWriteMessage(result));
            }
        }
    }

    if (entry->stage_reason == 0 && stage.type == "mixer") {
        entry->mixer_engine = dynamic_cast<MixerEngine *>(engine);
        if (!entry->mixer_engine) {
            entry->stage_reason =
                m_reasons.add("Stage '" + stage.name + "' is not a mixer engine.");
        } else {
            seedMixerSettings(*entry->mixer_engine, entry->mixer);
            ParamWriteResult failure;
            if (!readMixerSettings(stage, &overrides, entry->mixer, failure)) {
                entry->stage_reason = m_reasons.add("Stage '" + stage.name + "' setting " +
                                                    paramWriteMessage(failure) + ".");
            } else {
                applyMixerSettings(*entry->mixer_engine, entry->mixer);
                entry->is_mixer = true;
            }
        }
    }

    const auto linearizePassive = [&](auto &passive) {
        entry->passive_oip3_dBm = passive.enableNonlinear() ? passive.effectiveOip3_dBm() : kInf;
        passive.setEnableNonlinear(false);
    };
    if (auto *rf_switch = dynamic_cast<RFSwitchEngineBase *>(engine)) {
        entry->active_throw = rf_switch->activeThrow();
        linearizePassive(*rf_switch);
    } else if (auto *dsa = dynamic_cast<DigitalStepAttenuatorEngine *>(engine)) {
        linearizePassive(*dsa);
    }

    entry->amplifier = dynamic_cast<AmplifierEngine *>(engine);
    if (entry->amplifier) {
        // Record the configured flag, then run the comb linearly: the gain and NF series carry no
        // compression. oip3At_Hz() is independent of the flag, so the recorded value survives.
        entry->nonlinear = entry->amplifier->enableNonlinear();
        entry->amplifier->setEnableNonlinear(false);
    }
    entry->adc_engine = dynamic_cast<AdcEngine *>(engine);
    entry->antenna_engine = dynamic_cast<AntennaEngine *>(engine);
    if (entry->stage_reason == 0) {
        if (const auto *data = engine->sparamDataPtr();
            data && data->loaded() && engine->sparamMode() && !data->freqs().empty()) {
            entry->has_sparam_band = true;
            entry->sparam_min_Hz = data->freqs().front();
            entry->sparam_max_Hz = data->freqs().back();
        }
    }
    return entry;
}

RfBudgetStageEvaluator::RfBudgetStageEvaluator(const ComponentLibrary &library,
                                               RfBudgetReasonTable &reasons)
    : m_library(library), m_reasons(reasons) {}

RfBudgetStageEvaluator::~RfBudgetStageEvaluator() = default;

RfBudgetStageEvaluator::CacheEntry &
RfBudgetStageEvaluator::entryFor(const RfBudgetStage &stage,
                                 const std::map<std::string, double> *overrides) {
    static const std::map<std::string, double> kNoOverrides;
    const std::map<std::string, double> &wanted = overrides ? *overrides : kNoOverrides;

    for (auto &candidate : m_cache) {
        if (candidate->stage == stage.name && candidate->overrides == wanted)
            return *candidate;
    }
    m_cache.push_back(buildEntry(stage, wanted));
    return *m_cache.back();
}

const Spectrum &RfBudgetStageEvaluator::propagateImageNoise(
    const RfBudgetStage &stage, const std::map<std::string, double> *overrides,
    const Spectrum &input, int input_port, int output_port) {
    auto &engine = *entryFor(stage, overrides).engine;
    auto &slot = engine.node().inputs[static_cast<std::size_t>(input_port)];
    slot = &input;
    engine.update(0.0);
    slot = nullptr;
    return engine.node().outputs[static_cast<std::size_t>(output_port)];
}

RfBudgetStageResponse
RfBudgetStageEvaluator::evaluate(const RfBudgetStage &stage,
                                 const std::map<std::string, double> *overrides,
                                 const std::vector<double> &frequencies_Hz, int input_port) {
    auto *entry = &entryFor(stage, overrides);

    RfBudgetStageResponse response;
    response.stage = stage.name;
    response.stage_reason = entry->stage_reason;
    response.active_throw = entry->active_throw;
    response.has_sparam_band = entry->has_sparam_band;
    response.sparam_min_Hz = entry->sparam_min_Hz;
    response.sparam_max_Hz = entry->sparam_max_Hz;

    const std::size_t point_count = frequencies_Hz.size();
    const auto notBuilt = [&](std::uint16_t reason) {
        for (int port = 0; port < entry->output_count; ++port) {
            response.gain_dB.push_back(makeSeries(point_count, kNaN, reason));
            response.nf_dB.push_back(makeSeries(point_count, kNaN, reason));
        }
        response.oip3_dBm = makeSeries(point_count, kNaN, reason);
        response.oip2_dBm = makeSeries(point_count, kNaN, reason);
        return response;
    };
    if (entry->stage_reason != 0)
        return notBuilt(entry->stage_reason);

    auto &inputs = entry->engine->node().inputs;
    if (input_port < 0 || static_cast<std::size_t>(input_port) >= inputs.size()) {
        response.stage_reason = m_reasons.add("Stage '" + stage.name + "' has no input port " +
                                              std::to_string(input_port) + ".");
        return notBuilt(response.stage_reason);
    }

    // A mixer's budget response is its flat conversion gain and NF: the engine's sweep grid stays
    // on the input plane, so its converted tones are not read at the IF here. The cascade maps
    // the plane and folds the image term.
    if (entry->is_mixer) {
        const double gain_dB = entry->mixer_engine->conversionGain_dB();
        const double nf_dB = entry->mixer_engine->nf_dB();
        response.gain_dB.push_back(makeSeries(point_count, gain_dB, 0));
        response.nf_dB.push_back(makeSeries(point_count, nf_dB, 0));
        if (entry->mixer.iip3_set) {
            response.oip3_dBm = makeSeries(point_count, gain_dB + entry->mixer.iip3_dBm, 0);
        } else {
            response.oip3_dBm = makeSeries(
                point_count, kInf, m_reasons.add("Stage '" + stage.name + "' has no IIP3 set."));
        }
        response.oip2_dBm =
            makeSeries(point_count, kInf, m_reasons.add("Mixer OIP2 is not modelled."));
        response.is_mixer = true;
        response.lo_freq_Hz = entry->mixer_engine->loFreq_Hz();
        response.image_rejection_dB = entry->mixer_engine->imageRejection_dB();
        response.sideband = entry->mixer_engine->sideband();
        response.spur_mode = entry->mixer_engine->spurMode();
        response.spur_order_limit = entry->mixer_engine->spurOrderLimit();
        response.lo_if_isolation_dB = entry->mixer_engine->loIfIsolation_dB();
        response.rf_if_isolation_dB = entry->mixer_engine->rfIfIsolation_dB();
        response.has_phase_noise_profile = entry->mixer_engine->hasPhaseNoiseProfile();
        if (response.has_phase_noise_profile) {
            response.phase_noise_mask = entry->mixer_engine->phaseNoiseMask();
            response.phase_noise_low_Hz = entry->mixer_engine->phaseNoiseLow_Hz();
            response.phase_noise_high_Hz = entry->mixer_engine->phaseNoiseHigh_Hz();
        }
        return response;
    }

    // An ADC stage uses the shared Nyquist-zone mapping: a real tone at each input frequency
    // splits into its +|f| and -|f| images, aliases into the sampled band with NCO, passes the
    // decimation filter, and folds into the output band. Gain is the power-sum fraction of the
    // surviving images (live coincident images add coherently and are flagged as collisions);
    // its internal noise figure weights the NSD, quantization, and full-scale-referred jitter
    // densities by the same output-bin weights. Nyquist-zone preimage noise folding happens in
    // the cascade, where the upstream prefix is available.
    if (entry->adc_engine) {
        const AdcEngine *adc = entry->adc_engine;
        constexpr double kT_W_per_Hz = k * T;
        RfBudgetAdcModel model;
        model.fs_Hz = adc->fs_Hz();
        model.nco_fs_fraction = adc->ncoFsFraction();
        model.decimation = adc->decimation();
        model.decimation_filter = adc->decimationFilterEnabled();
        model.decimation_stopband_dB = adc->decimationStopband_dB();
        model.decimation_transition_Hz = adc->decimationTransition_Hz();
        model.nsd_W_per_Hz = 0.001 * dbToLinear(adc->nsd_dBm_per_Hz());
        model.quantization_nsd_W_per_Hz = adc->quantizationNoiseNsd_W_per_Hz();
        model.full_scale_dBm = adc->fullScale_dBm();
        model.aperture_jitter_fs = adc->apertureJitter_fs();
        response.is_adc = true;
        response.adc_model = model;

        const adc_zone::DecimatorResponse decimator = adc_zone::makeDecimatorResponse(
            model.fs_Hz, model.decimation, model.decimation_filter, model.decimation_stopband_dB,
            model.decimation_transition_Hz);
        const double merge_tol_Hz = std::max(model.fs_Hz * 1e-12, 1e-6);
        const std::uint16_t reject_reason = m_reasons.add(
            "Stage '" + stage.name + "': the decimation filter rejects this frequency.");

        RfBudgetSeries gain = makeSeries(point_count, kNaN, 0);
        RfBudgetSeries nf = makeSeries(point_count, kNaN, 0);
        RfBudgetSeries zone = makeSeries(point_count, kNaN, 0);
        RfBudgetSeries output_frequency = makeSeries(point_count, kNaN, 0);
        RfBudgetSeries inversion = makeSeries(point_count, kNaN, 0);
        RfBudgetSeries collision = makeSeries(point_count, 0.0, 0);
        std::vector<std::vector<double>> point_outputs(point_count);
        for (std::size_t i = 0; i < point_count; ++i) {
            const double f_Hz = frequencies_Hz[i];
            if (!std::isfinite(f_Hz) || !(model.fs_Hz > 0.0)) {
                nf.reasons[i] = reject_reason;
                continue;
            }
            zone.values[i] = static_cast<double>(adc_zone::nyquistZone(f_Hz, model.fs_Hz));
            inversion.values[i] = adc_zone::spectrallyInverted(f_Hz, model.fs_Hz) ? 1.0 : 0.0;
            const auto images = adc_zone::mapRealTone(f_Hz, model.fs_Hz, model.decimation,
                                                      model.nco_fs_fraction, decimator);
            double total_gain = 0.0;
            for (const auto &image : images)
                total_gain += image.powerFraction;
            if (!(total_gain > 0.0)) {
                gain.values[i] = -kInf;
                gain.reasons[i] = reject_reason;
                nf.values[i] = kInf;
                nf.reasons[i] = reject_reason;
                output_frequency.reasons[i] = reject_reason;
                continue;
            }
            // Principal output image: the input frequency's own image if it survives,
            // otherwise a surviving conjugate image, preferring the stronger image.
            const int preferred = f_Hz > 0.0 ? 1 : (f_Hz < 0.0 ? -1 : 0);
            const adc_zone::RealToneImage *best = nullptr;
            for (const auto &image : images) {
                if (!best) {
                    best = &image;
                    continue;
                }
                const bool image_preferred = image.sourceSign == preferred;
                const bool best_preferred = best->sourceSign == preferred;
                if (image_preferred != best_preferred) {
                    if (image_preferred)
                        best = &image;
                } else if (image.powerFraction > best->powerFraction) {
                    best = &image;
                } else if (image.powerFraction == best->powerFraction &&
                           std::abs(image.frequency_Hz) < std::abs(best->frequency_Hz)) {
                    best = &image;
                }
            }
            gain.values[i] = 10.0 * std::log10(total_gain);
            output_frequency.values[i] = best->frequency_Hz;

            for (const auto &image : images) {
                bool merged = false;
                for (const double existing : point_outputs[i]) {
                    if (std::abs(existing - image.frequency_Hz) <= merge_tol_Hz) {
                        merged = true;
                        break;
                    }
                }
                if (!merged)
                    point_outputs[i].push_back(image.frequency_Hz);
            }
            double weight_sum = 0.0;
            for (const double output_Hz : point_outputs[i])
                weight_sum += adc_zone::outputNoiseWeight(output_Hz, model.fs_Hz, model.decimation,
                                                          decimator);
            const double n_add = model.internalNoiseDensity_W_per_Hz(std::abs(f_Hz));
            const double n_add_out = 0.5 * n_add * weight_sum;
            nf.values[i] = 10.0 * std::log10(1.0 + n_add_out / (total_gain * kT_W_per_Hz));
            // Coincident real images add coherently in the live ADC; the budget sums power and
            // flags the collision.
            for (std::size_t a = 0; a < images.size() && !collision.values[i]; ++a)
                for (std::size_t b = a + 1; b < images.size(); ++b)
                    if (std::abs(images[a].frequency_Hz - images[b].frequency_Hz) <= merge_tol_Hz) {
                        collision.values[i] = 1.0;
                        break;
                    }
        }
        // Cross-point alias collisions: two evaluated input frequencies sharing an output image.
        for (std::size_t a = 0; a < point_count; ++a) {
            for (std::size_t b = a + 1; b < point_count; ++b) {
                if (point_outputs[a].empty() || point_outputs[b].empty())
                    continue;
                bool shared = false;
                for (const double fa : point_outputs[a]) {
                    for (const double fb : point_outputs[b]) {
                        if (std::abs(fa - fb) <= merge_tol_Hz) {
                            shared = true;
                            break;
                        }
                    }
                    if (shared)
                        break;
                }
                if (shared) {
                    collision.values[a] = 1.0;
                    collision.values[b] = 1.0;
                }
            }
        }
        response.nyquist_zone = std::move(zone);
        response.adc_output_frequency_Hz = std::move(output_frequency);
        response.spectral_inversion = std::move(inversion);
        response.alias_collision = std::move(collision);
        response.gain_dB.push_back(std::move(gain));
        response.nf_dB.push_back(std::move(nf));
        response.oip3_dBm = makeSeries(
            point_count, kInf,
            m_reasons.add("Stage '" + stage.name + "' is linear (an ADC has no OIP3 model)."));
        response.oip2_dBm = makeSeries(
            point_count, kInf,
            m_reasons.add("Stage '" + stage.name + "' is linear (an ADC has no OIP2 model)."));
        return response;
    }

    // Use the intercepts configured on the engine even though the budget comb runs linearly.
    if (entry->antenna_engine)
        response.is_antenna = entry->antenna_engine->role() == AntennaEngine::Role::Tx;
    if (entry->amplifier && entry->nonlinear) {
        response.oip3_dBm.values.resize(point_count);
        response.oip3_dBm.reasons.resize(point_count);
        response.oip2_dBm.values.resize(point_count);
        response.oip2_dBm.reasons.resize(point_count);
        for (std::size_t i = 0; i < point_count; ++i) {
            const AmplifierInterceptAt at = entry->amplifier->oip3At_Hz(frequencies_Hz[i]);
            if (at.covered) {
                response.oip3_dBm.values[i] = at.oip3_dBm;
                response.oip3_dBm.reasons[i] = 0;
            } else {
                response.oip3_dBm.values[i] = kNaN;
                response.oip3_dBm.reasons[i] =
                    m_reasons.add("Stage '" + stage.name + "': " + at.reason);
            }
            const AmplifierIntercept2At at2 = entry->amplifier->oip2At_Hz(frequencies_Hz[i]);
            if (at2.covered) {
                response.oip2_dBm.values[i] = at2.oip2_dBm;
                response.oip2_dBm.reasons[i] = 0;
            } else {
                response.oip2_dBm.values[i] = kNaN;
                response.oip2_dBm.reasons[i] =
                    m_reasons.add("Stage '" + stage.name + "': " + at2.reason);
            }
        }
    } else if (entry->passive_oip3_dBm && *entry->passive_oip3_dBm != kInf) {
        response.oip3_dBm = makeSeries(point_count, *entry->passive_oip3_dBm, 0);
        response.oip2_dBm =
            makeSeries(point_count, kInf,
                       m_reasons.add(entry->active_throw >= 0 ? "Switch OIP2 is not modelled."
                                                              : "DSA OIP2 is not modelled."));
    } else {
        const std::uint16_t reason =
            m_reasons.add(entry->amplifier || entry->passive_oip3_dBm
                              ? "Stage '" + stage.name + "' is linear (nonlinearity off)."
                              : "Stage '" + stage.name + "' is linear.");
        response.oip3_dBm = makeSeries(point_count, kInf, reason);
        response.oip2_dBm = makeSeries(point_count, kInf, reason);
    }

    Spectrum stimulus = sweepStimulus(frequencies_Hz, kCombPower_dBm);
    inputs[static_cast<std::size_t>(input_port)] = &stimulus;
    entry->engine->update(0.0);
    inputs[static_cast<std::size_t>(input_port)] = nullptr;

    const auto &outputs = entry->engine->node().outputs;
    for (std::size_t port = 0; port < outputs.size(); ++port) {
        const std::vector<SweepPointResponse> points =
            readSweepResponse(frequencies_Hz, outputs[port]);
        RfBudgetSeries gain, nf;
        gain.values.reserve(point_count);
        gain.reasons.reserve(point_count);
        nf.values.reserve(point_count);
        nf.reasons.reserve(point_count);
        for (std::size_t i = 0; i < point_count; ++i) {
            const SweepPointResponse &point = points[i];
            if (point.tone_out_of_band || point.noise_out_of_band) {
                const std::uint16_t reason = m_reasons.add(
                    "Stage '" + stage.name + "': S-parameter data does not cover this frequency.");
                gain.values.push_back(kNaN);
                gain.reasons.push_back(reason);
                nf.values.push_back(kNaN);
                nf.reasons.push_back(reason);
                continue;
            }
            if (!point.tone_dBm) {
                const std::uint16_t reason =
                    m_reasons.add("Stage '" + stage.name + "' passes no signal at this frequency.");
                gain.values.push_back(-kInf);
                gain.reasons.push_back(reason);
                nf.values.push_back(kInf);
                nf.reasons.push_back(reason);
                continue;
            }
            const double gain_dB = *point.tone_dBm - kCombPower_dBm;
            gain.values.push_back(gain_dB);
            gain.reasons.push_back(0);
            const double nf_dB =
                point.noise_total_W ? sweepNoiseFigure_dB(*point.noise_total_W, gain_dB) : kNaN;
            if (std::isnan(nf_dB)) {
                nf.values.push_back(kNaN);
                nf.reasons.push_back(m_reasons.add(
                    "Stage '" + stage.name + "' noise figure is undefined at this frequency."));
            } else {
                nf.values.push_back(nf_dB);
                nf.reasons.push_back(0);
            }
        }
        response.gain_dB.push_back(std::move(gain));
        response.nf_dB.push_back(std::move(nf));
    }
    return response;
}

std::optional<RfBudgetParamIssue> checkRfBudgetParams(const RfBudget &budget) {
    // One scratch engine per stage: idealized params first, then every mode record's overrides.
    // A library stage applies its data at evaluation time, so its overrides are checked against
    // the default engine of the same type.
    struct StageCheck {
        const RfBudgetStage *stage = nullptr;
        std::unique_ptr<StageScratch> scratch;
        const ComponentTypeDescriptor *descriptor = nullptr;
        IComponentEngine *engine = nullptr;
    };
    std::vector<StageCheck> checks;
    checks.reserve(budget.stages.size());
    for (std::size_t index = 0; index < budget.stages.size(); ++index) {
        const RfBudgetStage &stage = budget.stages[index];
        StageCheck check;
        check.stage = &stage;
        check.descriptor = ComponentTypeRegistry::instance().find(stage.type);
        check.scratch = std::make_unique<StageScratch>();
        check.engine = check.descriptor ? check.scratch->build(stage.type) : nullptr;
        if (check.engine && stage.source == RfBudgetStageSource::Idealized) {
            const nlohmann::ordered_json params =
                stage.type == "mixer" ? engineParamsOnly(stage.params) : stage.params;
            const ParamWriteResult result =
                applyComponentParams(*check.engine, check.descriptor->state_fields,
                                     params.is_null() ? nlohmann::ordered_json::object() : params);
            if (!result.ok()) {
                return RfBudgetParamIssue{"/budget/stages/" + std::to_string(index) + "/params",
                                          result};
            }
        }
        if (stage.type == "mixer") {
            MixerSettings settings;
            ParamWriteResult failure;
            if (!readMixerSettings(stage, nullptr, settings, failure)) {
                return RfBudgetParamIssue{"/budget/stages/" + std::to_string(index) + "/params",
                                          failure};
            }
        }
        checks.push_back(std::move(check));
    }

    for (std::size_t mode_index = 0; mode_index < budget.modes.size(); ++mode_index) {
        const auto &overrides = budget.modes[mode_index].overrides;
        for (const auto &[stage_name, values] : overrides) {
            const auto check =
                std::find_if(checks.begin(), checks.end(), [&](const StageCheck &candidate) {
                    return candidate.stage->name == stage_name;
                });
            if (check == checks.end() || !check->engine)
                continue;
            const std::string override_path = "/budget/modes/" + std::to_string(mode_index) +
                                              "/overrides/" + escapePointerToken(stage_name);
            if (check->stage->type == "mixer") {
                MixerSettings settings;
                ParamWriteResult failure;
                if (!readMixerSettings(*check->stage, &values, settings, failure))
                    return RfBudgetParamIssue{override_path, failure};
            }
            const std::map<std::string, double> engine_overrides =
                check->stage->type == "mixer" ? engineOverridesOnly(values) : values;
            if (engine_overrides.empty())
                continue;
            const ParamWriteResult result = applyComponentParams(
                *check->engine, check->descriptor->state_fields, overrideParams(engine_overrides));
            if (!result.ok()) {
                return RfBudgetParamIssue{override_path, result};
            }
        }
    }
    return std::nullopt;
}

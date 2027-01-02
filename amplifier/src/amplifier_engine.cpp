#include "amplifier_engine.h"
#include "logging_core.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <vector>

namespace {

using Json = nlohmann::json;

bool readJsonInt(const Json &value, int &out) {
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
            return false;
        out = static_cast<int>(number);
        return true;
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max())
            return false;
        out = static_cast<int>(number);
        return true;
    }
    return false;
}

bool readJsonNumber(const Json &value, double &out) {
    if (!value.is_number())
        return false;
    out = value.get<double>();
    return std::isfinite(out);
}

bool readJsonString(const Json &object, const char *key, std::string &out) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_string())
        return false;
    out = found->get<std::string>();
    return true;
}

Json serializeAmpCurve(const AmpIp3Curve &curve) {
    Json points = Json::array();
    for (const AmpIp3Curve::Point &point : curve.points)
        points.push_back(Json{{"freq_Hz", point.freq_Hz}, {"dBm", point.dBm}});
    return points;
}

Json serializeAmpFile(const AmpFile &file) {
    Json out = Json::object();
    if (file.oip3)
        out["oip3"] = serializeAmpCurve(*file.oip3);
    if (file.iip3)
        out["iip3"] = serializeAmpCurve(*file.iip3);
    out["file_sha256"] = file.file_sha256;
    return out;
}

bool parseAmpCurveJson(const Json &json, AmpIp3Curve &curve) {
    if (!json.is_array() || json.empty())
        return false;
    double previous_frequency = 0.0;
    bool first = true;
    curve.points.clear();
    curve.points.reserve(json.size());
    for (const Json &entry : json) {
        if (!entry.is_object())
            return false;
        const auto frequency_it = entry.find("freq_Hz");
        const auto dbm_it = entry.find("dBm");
        double frequency = 0.0;
        double dbm = 0.0;
        if (frequency_it == entry.end() || dbm_it == entry.end() ||
            !readJsonNumber(*frequency_it, frequency) || !(frequency > 0.0) ||
            !readJsonNumber(*dbm_it, dbm) || dbm < AmpFileParser::kMinInterceptDbm ||
            dbm > AmpFileParser::kMaxInterceptDbm)
            return false;
        if (!first && frequency <= previous_frequency)
            return false;
        first = false;
        previous_frequency = frequency;
        curve.points.push_back({frequency, dbm});
    }
    return true;
}

bool parseAmpFileJson(const Json &json, std::optional<AmpFile> &out) {
    if (json.is_null()) {
        out.reset();
        return true;
    }
    if (!json.is_object())
        return false;
    AmpFile file;
    if (const auto oip3 = json.find("oip3"); oip3 != json.end() && !oip3->is_null()) {
        AmpIp3Curve curve;
        if (!parseAmpCurveJson(*oip3, curve))
            return false;
        file.oip3 = std::move(curve);
    }
    if (const auto iip3 = json.find("iip3"); iip3 != json.end() && !iip3->is_null()) {
        AmpIp3Curve curve;
        if (!parseAmpCurveJson(*iip3, curve))
            return false;
        file.iip3 = std::move(curve);
    }
    if (!file.oip3 && !file.iip3)
        return false;
    if (!readJsonString(json, "file_sha256", file.file_sha256))
        return false;
    out = std::move(file);
    return true;
}

Json serializeAmpfValues(const AmpfValues &values) {
    Json out = Json::object();
    for (const auto &[key, value] : values)
        out[key] = value;
    return out;
}

bool parseAmpfValuesJson(const Json &json, AmpfValues &out) {
    if (!json.is_object())
        return false;
    AmpfValues parsed;
    for (auto it = json.begin(); it != json.end(); ++it) {
        double value = 0.0;
        if (!readJsonNumber(it.value(), value))
            return false;
        parsed.emplace(it.key(), value);
    }
    out = std::move(parsed);
    return true;
}

Json serializeAmpfFile(const AmpfFile &file) {
    Json columns = Json::array();
    for (const std::string &name : file.columns)
        columns.push_back(name);
    Json blocks = Json::array();
    for (const AmpfBlock &block : file.blocks) {
        Json freq = Json::array();
        for (double value : block.freq_Hz)
            freq.push_back(value);
        Json block_columns = Json::array();
        for (const std::vector<double> &column : block.columns) {
            Json values = Json::array();
            for (double value : column)
                values.push_back(std::isfinite(value) ? Json(value) : Json(nullptr));
            block_columns.push_back(std::move(values));
        }
        blocks.push_back(Json{{"identity", serializeAmpfValues(block.identity)},
                              {"begin_line", block.begin_line},
                              {"freq_Hz", std::move(freq)},
                              {"columns", std::move(block_columns)}});
    }
    return Json{{"part_number", file.part_number},
                {"device_defaults", serializeAmpfValues(file.device_defaults)},
                {"columns", std::move(columns)},
                {"blocks", std::move(blocks)},
                {"file_sha256", file.file_sha256}};
}

bool parseAmpfFileJson(const Json &json, std::optional<AmpfFile> &out) {
    if (json.is_null()) {
        out.reset();
        return true;
    }
    if (!json.is_object())
        return false;
    AmpfFile file;
    if (!readJsonString(json, "part_number", file.part_number))
        return false;
    const auto defaults_it = json.find("device_defaults");
    if (defaults_it == json.end() || !parseAmpfValuesJson(*defaults_it, file.device_defaults))
        return false;
    const auto columns_it = json.find("columns");
    if (columns_it == json.end() || !columns_it->is_array() || columns_it->empty())
        return false;
    for (const Json &name : *columns_it) {
        if (!name.is_string())
            return false;
        file.columns.push_back(name.get<std::string>());
    }
    const auto blocks_it = json.find("blocks");
    if (blocks_it == json.end() || !blocks_it->is_array())
        return false;
    for (const Json &block_json : *blocks_it) {
        if (!block_json.is_object())
            return false;
        AmpfBlock block;
        const auto identity_it = block_json.find("identity");
        if (identity_it == block_json.end() || !parseAmpfValuesJson(*identity_it, block.identity))
            return false;
        const auto line_it = block_json.find("begin_line");
        if (line_it == block_json.end() || !readJsonInt(*line_it, block.begin_line) ||
            block.begin_line < 0)
            return false;
        const auto freq_it = block_json.find("freq_Hz");
        if (freq_it == block_json.end() || !freq_it->is_array() || freq_it->empty())
            return false;
        block.freq_Hz.reserve(freq_it->size());
        for (const Json &value : *freq_it) {
            double frequency = 0.0;
            if (!readJsonNumber(value, frequency))
                return false;
            if (!block.freq_Hz.empty() && frequency < block.freq_Hz.back())
                return false;
            block.freq_Hz.push_back(frequency);
        }
        const auto block_columns_it = block_json.find("columns");
        if (block_columns_it == block_json.end() || !block_columns_it->is_array() ||
            block_columns_it->size() != file.columns.size())
            return false;
        block.columns.reserve(block_columns_it->size());
        for (const Json &column_json : *block_columns_it) {
            if (!column_json.is_array() || column_json.size() != block.freq_Hz.size())
                return false;
            std::vector<double> column;
            column.reserve(column_json.size());
            for (const Json &cell : column_json) {
                if (cell.is_null()) {
                    column.push_back(std::numeric_limits<double>::quiet_NaN());
                    continue;
                }
                double value = 0.0;
                if (!readJsonNumber(cell, value))
                    return false;
                column.push_back(value);
            }
            block.columns.push_back(std::move(column));
        }
        file.blocks.push_back(std::move(block));
    }
    if (!readJsonString(json, "file_sha256", file.file_sha256))
        return false;
    out = std::move(file);
    return true;
}

// Everything the amplifier holds from its files, pinned together so a restore never re-reads one.
struct AmplifierFileState final : SParamFileState {
    std::optional<AmpFile> amp;
    std::string amp_error;
    std::optional<AmpfFile> ampf;
    std::string ampf_error;

    Json toJson() const override {
        Json out = SParamFileState::toJson();
        out["kind"] = "amplifier";
        out["amp"] = amp ? serializeAmpFile(*amp) : Json();
        out["amp_error"] = amp_error;
        out["ampf"] = ampf ? serializeAmpfFile(*ampf) : Json();
        out["ampf_error"] = ampf_error;
        return out;
    }
};

std::shared_ptr<const AmplifierFileState> amplifierFileStateFromJson(const Json &json) {
    if (!json.is_object())
        return nullptr;
    const auto kind = json.find("kind");
    if (kind == json.end() || !kind->is_string() || kind->get<std::string>() != "amplifier")
        return nullptr;
    auto state = std::make_shared<AmplifierFileState>();
    if (!parseSParamFileFields(json, state->data, state->mode))
        return nullptr;
    const auto amp_it = json.find("amp");
    const auto ampf_it = json.find("ampf");
    if (amp_it == json.end() || ampf_it == json.end() || !parseAmpFileJson(*amp_it, state->amp) ||
        !parseAmpfFileJson(*ampf_it, state->ampf) ||
        !readJsonString(json, "amp_error", state->amp_error) ||
        !readJsonString(json, "ampf_error", state->ampf_error))
        return nullptr;
    return state;
}

} // namespace

AmplifierEngine::AmplifierEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Amplifier", 1, 1) {}

void AmplifierEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() >= 2;
    if (m_sparam_data.loaded())
        m_sparam_fwd_idx = 1 * m_sparam_data.numPorts() + 0; // S21
    m_dirty = true;
}

namespace {

// Keeps a derived intercept inside the range the AMP parser accepts. NaN maps to the
// floor, so a bad gain never reaches the nonlinear model as a NaN coefficient.
double clampIntercept(double dBm) {
    if (!(dBm >= AmpFileParser::kMinInterceptDbm))
        return AmpFileParser::kMinInterceptDbm;
    return std::min(dBm, AmpFileParser::kMaxInterceptDbm);
}

// Clamps a finite amp-f intercept to the range the scalar model accepts. Callers reject NaN
// first, so a missing value never reaches this function.
double clampFinite(double dBm) {
    return std::min(std::max(dBm, AmpFileParser::kMinInterceptDbm),
                    AmpFileParser::kMaxInterceptDbm);
}

// Gain in dB at freq_Hz from the amplitude gain function. A zero gain gives -inf, which the
// callers reject as missing.
double gainDb(const NonlinearModel::GainFn &gain, double freq_Hz) {
    return 20.0 * std::log10(gain(freq_Hz));
}

// Records the first reason a value is not covered by its file. Later reasons do not replace it.
void markUncovered(AmplifierInterceptAt &at, const char *reason) {
    if (!at.covered)
        return;
    at.covered = false;
    at.reason = reason;
}

void markUncovered(AmplifierIntercept2At &at, const char *reason) {
    if (!at.covered)
        return;
    at.covered = false;
    at.reason = reason;
}

// An amp-f selection as JSON: each VAR or COND key with its value.
nlohmann::json selectionToJson(const AmpfValues &values) {
    nlohmann::json json = nlohmann::json::object();
    for (const auto &[key, value] : values)
        json[key] = value;
    return json;
}

// The selection read from a project file. Entries that are not numbers are ignored.
AmpfValues selectionFromJson(const nlohmann::json &json) {
    AmpfValues values;
    if (!json.is_object())
        return values;
    for (const auto &item : json.items()) {
        if (item.value().is_number())
            values[item.key()] = item.value().get<double>();
    }
    return values;
}

// The amp-f identity key that carries a condition. The first candidate present in any block
// identity (which already includes inherited DEVICE defaults) wins.
const char *findConditionKey(const AmpfFile &file, std::initializer_list<const char *> candidates) {
    for (const char *candidate : candidates) {
        for (const AmpfBlock &block : file.blocks) {
            if (block.identity.find(candidate) != block.identity.end())
                return candidate;
        }
    }
    return nullptr;
}

std::string formatConditionValue(double value) {
    std::ostringstream out;
    out << value;
    return out.str();
}

// Condition fields carry numbers edited through a spinner or a decimal text field. Compare them
// with a relative tolerance so binary floating-point drift (4.8 from 5.0 stepped twice) still
// matches the decimal value parsed from the amp-f file.
bool conditionValuesMatch(double a, double b) {
    const double scale = std::max({1.0, std::abs(a), std::abs(b)});
    return std::abs(a - b) <= 1e-12 * scale;
}

// Selects blocks for a wanted map whose condition entries allow floating-point round-off.
// Explicit VAR/COND entries still compare exactly. Callers use this only after the exact
// selection found no block.
AmpfSelection selectConditionAmpfBlock(const AmpfFile &file, const AmpfValues &wanted,
                                       const std::vector<std::string> &condition_keys) {
    AmpfSelection selection;
    int matches = 0;
    for (const AmpfBlock &block : file.blocks) {
        const bool all = std::all_of(wanted.begin(), wanted.end(), [&](const auto &pair) {
            const auto found = block.identity.find(pair.first);
            if (found == block.identity.end())
                return false;
            const bool is_condition = std::find(condition_keys.begin(), condition_keys.end(),
                                                pair.first) != condition_keys.end();
            return is_condition ? conditionValuesMatch(found->second, pair.second)
                                : found->second == pair.second;
        });
        if (!all)
            continue;
        ++matches;
        selection.block = &block;
    }
    if (matches == 0) {
        selection.block = nullptr;
        return selection;
    }
    if (matches == 1) {
        selection.match = AmpfMatch::One;
        return selection;
    }
    selection.match = AmpfMatch::Many;
    selection.block = nullptr;
    return selection;
}

} // namespace

void AmplifierEngine::setAmpFilepath(const std::string &path) {
    loadAmpFile(path);
    m_dirty = true;
}

void AmplifierEngine::loadAmpFile(const std::string &path) {
    m_amp_filepath = path;
    m_amp.reset();
    m_amp_error.clear();
    if (path.empty())
        return;
    AmpParseResult parsed = AmpFileParser::parse(path);
    if (parsed.file) {
        m_amp = std::move(parsed.file);
        LOG_INFO("Loaded AMP intercepts from %s", path.c_str());
    } else {
        m_amp_error = std::move(parsed.error);
        LOG_WARN("AMP file rejected; scalar OIP3 applies: %s", m_amp_error.c_str());
    }
}

// Third-order intercept at one frequency, with its file coverage. An OIP3 section is used as
// given, and it wins when the file also has an IIP3 section. An IIP3 section alone gives OIP3 =
// IIP3 plus the small-signal gain at the same frequency. With no file intercept, the scalar OIP3
// applies and is covered.
AmplifierInterceptAt AmplifierEngine::interceptAt3(double freq_Hz,
                                                   const NonlinearModel::GainFn &gain) const {
    if (ampfBlockSelected())
        return ampfInterceptAt(freq_Hz, gain);
    AmplifierInterceptAt at;
    at.oip3_dBm = m_nonlinear.oip3_dBm();
    if (!m_amp)
        return at;
    if (m_amp->oip3) {
        const AmpIp3Curve &curve = *m_amp->oip3;
        at.oip3_dBm = clampIntercept(curve.dBmAt(freq_Hz));
        if (!curve.covers(freq_Hz))
            markUncovered(at, "AMP OIP3 data does not cover this frequency.");
        return at;
    }
    if (m_amp->iip3) {
        const AmpIp3Curve &curve = *m_amp->iip3;
        const double derived = curve.dBmAt(freq_Hz) + gainDb(gain, freq_Hz);
        at.oip3_dBm = clampIntercept(derived);
        if (!curve.covers(freq_Hz))
            markUncovered(at, "AMP IIP3 data does not cover this frequency.");
        else if (m_sparam_mode && m_sparam_data.loaded() && !m_sparam_data.inBand(freq_Hz))
            markUncovered(at, "S-parameter gain data does not cover this frequency.");
        else if (!std::isfinite(derived))
            markUncovered(at, "The derived OIP3 is not finite.");
    }
    return at;
}

// Third-order intercept function for process(). With no file intercept it is empty, so process()
// uses the scalar OIP3 and its result is unchanged.
NonlinearModel::Oip3Fn
AmplifierEngine::intercept3Function(const NonlinearModel::GainFn &gain) const {
    const bool file_intercept = ampfBlockSelected() || (m_amp && (m_amp->oip3 || m_amp->iip3));
    if (!file_intercept)
        return {};
    return [this, gain](double freq_Hz) { return interceptAt3(freq_Hz, gain).oip3_dBm; };
}

// OIP3 at freq_Hz for the stored file and scalar values, with the active mode's small-signal
// gain. Independent of enableNonlinear(). update() applies the same value through
// intercept3Function().
AmplifierInterceptAt AmplifierEngine::oip3At_Hz(double freq_Hz) const {
    return interceptAt3(freq_Hz, smallSignalGain());
}

// OIP2 at freq_Hz for the stored file and scalar values, with the active mode's small-signal
// gain. With no active amp-f block the scalar applies, covered. An active block's OIP2 wins; a
// missing OIP2 falls to IIP2 plus gain, then the scalar. Only the block's coverage and a
// gain-derived value outside the S-parameter band are reported uncovered.
AmplifierIntercept2At AmplifierEngine::oip2At_Hz(double freq_Hz) const {
    AmplifierIntercept2At at;
    at.oip2_dBm = m_nonlinear.oip2_dBm();
    if (!ampfBlockSelected())
        return at;
    const AmpfBlock *block = activeAmpfBlock();
    const NonlinearModel::GainFn gain = smallSignalGain();
    at.oip2_dBm = ampfOip2Function(gain)(freq_Hz);

    bool gain_derived = false;
    const int oip2 = m_ampf->columnIndex("OIP2_dBm");
    if (oip2 < 0 || !std::isfinite(block->valueAt(static_cast<std::size_t>(oip2), freq_Hz))) {
        const int iip2 = m_ampf->columnIndex("IIP2_dBm");
        gain_derived =
            iip2 >= 0 && std::isfinite(block->valueAt(static_cast<std::size_t>(iip2), freq_Hz));
    }
    if (!block->covers(freq_Hz))
        markUncovered(at, "amp-f data does not cover this frequency.");
    else if (gain_derived && m_sparam_mode && m_sparam_data.loaded() &&
             !m_sparam_data.inBand(freq_Hz))
        markUncovered(at, "S-parameter gain data does not cover this frequency.");
    return at;
}

// Linear amplitude gain at each frequency for the active mode: |S21| in S-parameter mode, and
// the flat ideal gain otherwise.
NonlinearModel::GainFn AmplifierEngine::smallSignalGain() const {
    if (m_sparam_mode && m_sparam_data.loaded())
        return [this](double freq_Hz) {
            return std::abs(m_sparam_data.interpolate(freq_Hz, m_sparam_fwd_idx));
        };
    const double amp = std::sqrt(dbToLinear(m_gain_dB));
    return [amp](double) { return amp; };
}

void AmplifierEngine::setAmpfFilepath(const std::string &path) {
    loadAmpfFile(path);
    m_dirty = true;
}

void AmplifierEngine::setAmpfSelection(const AmpfValues &wanted) {
    m_ampf_selection = wanted;
    if (!wanted.empty()) {
        m_temperature_enabled = false;
        m_supply_enabled = false;
    }
    resolveAmpfBlock();
    m_dirty = true;
}

void AmplifierEngine::setTemperature_C(std::optional<double> temperature) {
    const bool enabled = temperature.has_value();
    if (enabled && !std::isfinite(*temperature))
        return;
    const double value = temperature.value_or(m_temperature_C);
    if (enabled == m_temperature_enabled && (!enabled || value == m_temperature_C))
        return;
    m_temperature_C = value;
    m_temperature_enabled = enabled;
    resolveAmpfBlock();
    m_dirty = true;
}

void AmplifierEngine::setSupply_V(std::optional<double> supply) {
    const bool enabled = supply.has_value();
    if (enabled && !std::isfinite(*supply))
        return;
    const double value = supply.value_or(m_supply_V);
    if (enabled == m_supply_enabled && (!enabled || value == m_supply_V))
        return;
    m_supply_V = value;
    m_supply_enabled = enabled;
    resolveAmpfBlock();
    m_dirty = true;
}

void AmplifierEngine::setTemperatureEnabled(bool enabled) {
    if (enabled == m_temperature_enabled)
        return;
    m_temperature_enabled = enabled;
    resolveAmpfBlock();
    m_dirty = true;
}

void AmplifierEngine::setSupplyEnabled(bool enabled) {
    if (enabled == m_supply_enabled)
        return;
    m_supply_enabled = enabled;
    resolveAmpfBlock();
    m_dirty = true;
}

std::string AmplifierEngine::ampfConditionSummary() const {
    if (!m_temperature_enabled && !m_supply_enabled)
        return {};
    std::ostringstream out;
    bool first = true;
    const auto append = [&](const char *key, double value) {
        if (!first)
            out << ' ';
        out << key << '=' << formatConditionValue(value);
        first = false;
    };
    if (m_temperature_enabled) {
        const char *key = m_ampf ? findConditionKey(*m_ampf, {"TEMP", "temperature_C"}) : nullptr;
        append(key ? key : "TEMP", m_temperature_C);
    }
    if (m_supply_enabled) {
        const char *key =
            m_ampf ? findConditionKey(*m_ampf, {"VDD", "VCC", "VEE", "vdd_V"}) : nullptr;
        append(key ? key : "VDD", m_supply_V);
    }
    return out.str();
}

void AmplifierEngine::loadAmpfFile(const std::string &path) {
    m_ampf_filepath = path;
    m_ampf.reset();
    m_ampf_error.clear();
    m_ampf_block = -1;
    if (path.empty())
        return;
    AmpfParseResult parsed = AmpfParser::parse(path);
    if (!parsed.file) {
        m_ampf_error = std::move(parsed.error);
        LOG_WARN("amp-f file rejected; its intercepts are not used: %s", m_ampf_error.c_str());
        return;
    }
    m_ampf = std::move(parsed.file);
    LOG_INFO("Loaded amp-f file %s", path.c_str());
    resolveAmpfBlock();
}

// Picks the block that matches the selection, including any enabled temperature or supply
// condition. A selection that matches no block, or more than one, leaves no block active, so
// the amp-f intercepts are not used.
void AmplifierEngine::resolveAmpfBlock() {
    m_ampf_block = -1;
    if (!m_ampf)
        return;
    const bool has_conditions = m_temperature_enabled || m_supply_enabled;
    AmpfValues wanted = m_ampf_selection;
    std::vector<std::string> condition_keys;
    bool missing_temperature = false;
    bool missing_supply = false;
    bool conflict = false;
    const auto addCondition = [&](const char *key, double value, bool &missing_key) {
        if (!key) {
            missing_key = true;
            return;
        }
        const auto existing = wanted.find(key);
        if (existing != wanted.end() && existing->second != value) {
            conflict = true;
            return;
        }
        wanted[key] = value;
        condition_keys.emplace_back(key);
    };
    if (m_temperature_enabled) {
        const char *key = findConditionKey(*m_ampf, {"TEMP", "temperature_C"});
        addCondition(key, m_temperature_C, missing_temperature);
    }
    if (m_supply_enabled) {
        const char *key = findConditionKey(*m_ampf, {"VDD", "VCC", "VEE", "vdd_V"});
        addCondition(key, m_supply_V, missing_supply);
    }
    if (missing_temperature) {
        m_ampf_error = "no amp-f block declares a temperature condition (TEMP or temperature_C)";
    } else if (missing_supply) {
        m_ampf_error =
            "no amp-f block declares a supply voltage condition (VDD, VCC, VEE, or vdd_V)";
    } else if (conflict) {
        m_ampf_error = "the condition fields conflict with the selected VAR and COND values";
    } else {
        AmpfSelection selection = selectAmpfBlock(*m_ampf, wanted);
        if (selection.match == AmpfMatch::None && !condition_keys.empty())
            selection = selectConditionAmpfBlock(*m_ampf, wanted, condition_keys);
        if (selection.match == AmpfMatch::One) {
            m_ampf_block = static_cast<int>(selection.block - m_ampf->blocks.data());
            m_ampf_error.clear();
            return;
        }
        if (selection.match == AmpfMatch::None) {
            m_ampf_error = has_conditions
                               ? "no amp-f block matches the selected conditions (" +
                                     ampfConditionSummary() + ")" +
                                     (m_ampf_selection.empty() ? "" : " and VAR and COND values")
                               : "no amp-f block has the selected VAR and COND values";
        } else {
            m_ampf_error = has_conditions
                               ? "more than one amp-f block matches the selected conditions"
                               : "more than one amp-f block matches the selection";
        }
    }
    LOG_WARN("amp-f block not selected; its intercepts are not used: %s", m_ampf_error.c_str());
}

// amp-f intercept at freq_Hz from the selected block. The first finite source wins: OIP3; IIP3
// plus the gain; OP1dB plus the seeding offset of the P1dB rule; IP1dB plus the gain plus that
// offset. The scalar OIP3 applies, uncovered, when none is finite.
AmplifierInterceptAt AmplifierEngine::ampfInterceptAt(double freq_Hz,
                                                      const NonlinearModel::GainFn &gain) const {
    const AmpfBlock *block = activeAmpfBlock();
    const int oip3 = m_ampf->columnIndex("OIP3_dBm");
    const int iip3 = m_ampf->columnIndex("IIP3_dBm");
    const int op1db = m_ampf->columnIndex("OP1dB_dBm");
    const int ip1db = m_ampf->columnIndex("IP1dB_dBm");

    std::optional<double> value;
    bool gain_derived = false;
    if (oip3 >= 0) {
        const double v = block->valueAt(static_cast<size_t>(oip3), freq_Hz);
        if (std::isfinite(v))
            value = clampFinite(v);
    }
    if (!value && iip3 >= 0) {
        const double v = block->valueAt(static_cast<size_t>(iip3), freq_Hz) + gainDb(gain, freq_Hz);
        if (std::isfinite(v)) {
            value = clampFinite(v);
            gain_derived = true;
        }
    }
    if (!value && op1db >= 0) {
        const double v =
            block->valueAt(static_cast<size_t>(op1db), freq_Hz) + NonlinearModel::kOip3OverP1dB_dB;
        if (std::isfinite(v))
            value = clampFinite(v);
    }
    if (!value && ip1db >= 0) {
        const double v = block->valueAt(static_cast<size_t>(ip1db), freq_Hz) +
                         gainDb(gain, freq_Hz) + NonlinearModel::kOip3OverP1dB_dB;
        if (std::isfinite(v)) {
            value = clampFinite(v);
            gain_derived = true;
        }
    }

    AmplifierInterceptAt at;
    if (!value) {
        at.oip3_dBm = m_nonlinear.oip3_dBm();
        markUncovered(at,
                      "amp-f block has no OIP3, IIP3, OP1dB, or IP1dB value at this frequency.");
        return at;
    }
    at.oip3_dBm = *value;
    if (!block->covers(freq_Hz))
        markUncovered(at, "amp-f data does not cover this frequency.");
    else if (gain_derived && m_sparam_mode && m_sparam_data.loaded() &&
             !m_sparam_data.inBand(freq_Hz))
        markUncovered(at, "S-parameter gain data does not cover this frequency.");
    return at;
}

// Second-order intercept at each frequency from the selected block. The first finite source
// wins: OIP2; IIP2 plus the gain; the scalar OIP2.
NonlinearModel::Oip2Fn
AmplifierEngine::intercept2Function(const NonlinearModel::GainFn &gain) const {
    return ampfBlockSelected() ? ampfOip2Function(gain) : NonlinearModel::Oip2Fn{};
}

NonlinearModel::Oip2Fn AmplifierEngine::ampfOip2Function(const NonlinearModel::GainFn &gain) const {
    const AmpfBlock *block = activeAmpfBlock();
    const int oip2 = m_ampf->columnIndex("OIP2_dBm");
    const int iip2 = m_ampf->columnIndex("IIP2_dBm");
    const double scalar = m_nonlinear.oip2_dBm();
    return [block, gain, oip2, iip2, scalar](double freq_Hz) {
        if (oip2 >= 0) {
            const double value = block->valueAt(static_cast<size_t>(oip2), freq_Hz);
            if (std::isfinite(value))
                return clampFinite(value);
        }
        if (iip2 >= 0) {
            const double value =
                block->valueAt(static_cast<size_t>(iip2), freq_Hz) + gainDb(gain, freq_Hz);
            if (std::isfinite(value))
                return clampFinite(value);
        }
        return scalar;
    };
}

void AmplifierEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!m_dirty && in_ptr == m_cached_input_ptr &&
        (!in_ptr || in_ptr->generation == m_cached_input_generation))
        return;

    // --- S-parameter mode ---
    if (m_sparam_mode && m_sparam_data.loaded()) {
        if (!m_dirty && in_ptr == m_cached_sparam_input &&
            (!in_ptr || in_ptr->generation == m_cached_sparam_generation))
            return;
        m_dirty = false;
        m_cached_sparam_input = in_ptr;
        m_cached_input_ptr = in_ptr;
        if (in_ptr) {
            m_cached_sparam_generation = in_ptr->generation;
            m_cached_input_generation = in_ptr->generation;
        }

        auto &out = m_node.outputs[0];

        if (in_ptr && !in_ptr->frequencies.empty())
            out.frequencies = in_ptr->frequencies;
        else if (out.frequencies.size() < 2)
            buildDefaultFrequencyGrid(out.frequencies);

        out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
        out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
        const size_t N = out.frequencies.size();

        // Apply S21 complex gain to tones
        for (auto &t : out.tones)
            m_sparam_data.applyToTone(t, m_sparam_fwd_idx);
        m_sparam_data.markOutOfBand(in_ptr, out);

        // Nonlinear processing
        if (m_nonlinear.enabled() && in_ptr && !in_ptr->tones.empty()) {
            size_t n_fund = out.tones.size();
            const NonlinearModel::GainFn gain = smallSignalGain();
            auto result = m_nonlinear.process(in_ptr->tones, gain, intercept3Function(gain),
                                              intercept2Function(gain));
            for (const auto &t : result.extra_tones) {
                Spectrum::Tone product = t;
                m_sparam_data.applyPhaseToTone(product, m_sparam_fwd_idx);
                out.tones.push_back(product);
            }
            for (size_t i = 0; i < n_fund; ++i) {
                out.tones[i].power_dBm += result.tone_compression_dB[i];
                out.tones[i].phase_deg += result.tone_phase_shift_deg[i];
            }
        }

        m_sparam_data.applyToBinPhase(in_ptr, out, m_sparam_fwd_idx);

        if (N < 2) {
            out.noise_W.assign(N, 0.0);
            out.noise_added_W.assign(N, 0.0);
            out.noise_total_W.assign(N, 0.0);
            out.bumpGeneration();
            return;
        }

        // Refer the configured noise figure to a 290 K input, then apply each bin's gain.
        // Legacy saved values may bypass the setter's nonnegative NF bound.
        const double input_added_density = addedNoiseDensity_W_per_Hz(std::max(0.0, m_nf_dB), 1.0);
        out.noise_W.resize(N);
        out.noise_added_W.resize(N);
        out.noise_total_W.resize(N);
        for (size_t i = 0; i < N; ++i) {
            auto S = m_sparam_data.interpolate(out.frequencies[i], m_sparam_fwd_idx);
            const double gain = std::norm(S);
            const double nin =
                (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
            out.noise_W[i] = gain * nin;
            out.noise_added_W[i] = gain * input_added_density;
            out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
        }

        out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
        out.bumpGeneration();
        return;
    }

    m_dirty = false;
    m_cached_input_ptr = in_ptr;
    if (in_ptr)
        m_cached_input_generation = in_ptr->generation;

    auto &out = m_node.outputs[0];

    if (in_ptr && !in_ptr->frequencies.empty()) {
        out.frequencies = in_ptr->frequencies;
    } else if (out.frequencies.size() < 2) {
        buildDefaultFrequencyGrid(out.frequencies);
    }

    out.tones = in_ptr ? in_ptr->tones : std::vector<Spectrum::Tone>{};
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.out_of_band = in_ptr ? in_ptr->out_of_band : std::vector<bool>{};
    for (auto &t : out.tones) {
        t.power_dBm += m_gain_dB;
    }

    // Nonlinear processing
    if (m_nonlinear.enabled() && in_ptr && !in_ptr->tones.empty()) {
        size_t n_fund = out.tones.size();
        const NonlinearModel::GainFn gain = smallSignalGain();
        auto result = m_nonlinear.process(in_ptr->tones, gain, intercept3Function(gain),
                                          intercept2Function(gain));

        for (const auto &t : result.extra_tones)
            out.tones.push_back(t);

        for (size_t i = 0; i < n_fund; ++i) {
            out.tones[i].power_dBm += result.tone_compression_dB[i];
            out.tones[i].phase_deg += result.tone_phase_shift_deg[i];
        }
    }

    const size_t N = out.frequencies.size();

    if (in_ptr && !in_ptr->phase_deg.empty()) {
        out.phase_deg = in_ptr->phase_deg;
    } else {
        out.phase_deg.assign(N, 0.0);
    }
    if (N < 2) {
        out.noise_W.assign(N, 0.0);
        out.noise_added_W.assign(N, 0.0);
        out.noise_total_W.assign(N, 0.0);
        out.phase_deg.assign(N, 0.0);
        out.bumpGeneration();
        return;
    }

    double G = dbToLinear(m_gain_dB);
    double added_density = addedNoiseDensity_W_per_Hz(m_nf_dB, G);

    out.noise_W.assign(N, 0.0);
    for (size_t i = 0; i < N; ++i) {
        double nin = (in_ptr && i < in_ptr->noise_total_W.size() ? in_ptr->noise_total_W[i] : 0.0);
        out.noise_W[i] = G * nin;
    }

    out.noise_added_W.resize(N);
    if (added_density <= 0.0) {
        out.noise_added_W.assign(N, 0.0);
    } else {
        out.noise_added_W.assign(N, added_density);
    }
    out.noise_total_W.resize(N);
    for (size_t i = 0; i < N; ++i) {
        out.noise_total_W[i] = out.noise_W[i] + out.noise_added_W[i];
    }

    out.bumpGeneration();
}

std::shared_ptr<const FileBackedState> AmplifierEngine::captureFileBackedState() const {
    auto state = std::make_shared<AmplifierFileState>();
    state->data = m_sparam_data;
    state->mode = m_sparam_mode;
    state->amp = m_amp;
    state->amp_error = m_amp_error;
    state->ampf = m_ampf;
    state->ampf_error = m_ampf_error;
    return state;
}

void AmplifierEngine::restoreFileBackedState(const FileBackedState &state) {
    const auto &pinned = static_cast<const AmplifierFileState &>(state);
    restoreSParamFile(pinned, m_sparam_data, m_sparam_mode);
    m_amp = pinned.amp;
    m_amp_error = pinned.amp_error;
    m_ampf = pinned.ampf;
    m_ampf_error = pinned.ampf_error;
    if (m_ampf)
        resolveAmpfBlock();
    m_dirty = true;
}

bool AmplifierEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = amplifierFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json AmplifierEngine::serialize() const {
    return {{"gain_dB", m_gain_dB},
            {"nf_dB", m_nf_dB},
            {"enable_nonlinear", m_nonlinear.enabled()},
            {"oip2_dBm", m_nonlinear.oip2_dBm()},
            {"oip3_dBm", m_nonlinear.oip3_dBm()},
            {"p1db_dBm", m_nonlinear.p1db_dBm()},
            {"am_pm_deg_per_dB", m_nonlinear.am_pm_deg_per_dB()},
            {"sparam_mode", m_sparam_mode},
            {"sparam_filepath", m_sparam_filepath},
            {"sparam_fwd_idx", m_sparam_fwd_idx},
            {"amp_filepath", m_amp_filepath},
            {"ampf_filepath", m_ampf_filepath},
            {"ampf_block", selectionToJson(m_ampf_selection)},
            {"enable_temperature", m_temperature_enabled},
            {"temperature_C", m_temperature_C},
            {"enable_supply", m_supply_enabled},
            {"supply_V", m_supply_V}};
}

void AmplifierEngine::deserialize(const nlohmann::json &j) {
    m_gain_dB = j.value("gain_dB", 0.0);
    m_nf_dB = j.value("nf_dB", 0.0);
    m_nonlinear.setEnabled(j.value("enable_nonlinear", false));
    m_nonlinear.setOIP2_dBm(j.value("oip2_dBm", 100.0));
    m_nonlinear.setOIP3_dBm(j.value("oip3_dBm", 100.0));
    m_nonlinear.setP1dB_dBm(j.value("p1db_dBm", 100.0));
    m_nonlinear.setAmPm_deg_per_dB(std::clamp(j.value("am_pm_deg_per_dB", 0.0),
                                              -NonlinearModel::kMaxAbsAmPm_deg_per_dB,
                                              NonlinearModel::kMaxAbsAmPm_deg_per_dB));
    m_temperature_enabled = j.value("enable_temperature", false);
    m_temperature_C = j.value("temperature_C", 25.0);
    m_supply_enabled = j.value("enable_supply", false);
    m_supply_V = j.value("supply_V", 5.0);
    // Library definitions (schema v1/v2) omit `enable_nonlinear` but include
    // OIP/P1dB params. The old registry factory enabled nonlinearity whenever
    // any of those were present; project files always serialize the explicit
    // key, so only fall back when it is absent.
    if (!j.contains("enable_nonlinear") &&
        (j.contains("oip2_dBm") || j.contains("oip3_dBm") || j.contains("p1db_dBm")))
        m_nonlinear.setEnabled(true);
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() >= 2;
    // An absent index selects S21 for a loaded file, as setSParamFilepath() does.
    const int default_fwd_idx = m_sparam_data.loaded() ? m_sparam_data.numPorts() : 0;
    m_sparam_fwd_idx = j.value("sparam_fwd_idx", default_fwd_idx);
    m_ampf_selection = selectionFromJson(j.value("ampf_block", nlohmann::json::object()));
    loadAmpFile(j.value("amp_filepath", std::string{}));
    loadAmpfFile(j.value("ampf_filepath", std::string{}));
    m_dirty = true;
}

std::string AmplifierEngine::hoverSummary() const {
    if (m_sparam_mode && m_sparam_data.loaded()) {
        return "S-Param Amp | NF: " + std::to_string(m_nf_dB) + " dB" +
               (m_nonlinear.enabled() ? " | NL On" : "");
    }
    return "Gain: " + std::to_string(m_gain_dB) + " dB | NF: " + std::to_string(m_nf_dB) + " dB";
}

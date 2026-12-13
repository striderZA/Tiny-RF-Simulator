#include "digital_step_attenuator_engine.h"
#include "common.h"
#include "logging_core.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

// Snapshot of every configured entry, including the parsed data of each Active one.
// Restoring it reinstates all responses without reading any file again.
struct DigitalStepAttenuatorEngine::FileState : FileBackedState {
    std::vector<LoadedState> states;
};

namespace {

// A JSON number that is a whole value within [lo, hi]. Fractional, non-finite, and out-of-range
// numbers yield nullopt: a state code is never rounded onto a neighbouring code.
std::optional<int> wholeNumberIn(const nlohmann::json &v, int lo, int hi) {
    if (!v.is_number())
        return std::nullopt;
    const double d = v.get<double>();
    if (!std::isfinite(d) || std::floor(d) != d || d < lo || d > hi)
        return std::nullopt;
    return static_cast<int>(d);
}

} // namespace

DigitalStepAttenuatorEngine::LoadedState
DigitalStepAttenuatorEngine::loadState(const DsaSParamState &entry) {
    DigitalStepAttenuatorEngine::LoadedState out;
    out.entry = entry;
    if (entry.code < 0) {
        out.error = "malformed sparam_states entry";
        return out;
    }
    if (entry.sparam_filepath.empty()) {
        out.error = "no S-parameter file path";
        return out;
    }
    auto data = std::make_shared<SParameterData>();
    if (!data->load(entry.sparam_filepath)) {
        out.error = "cannot load S-parameter file";
        return out;
    }
    if (data->numPorts() != 2) {
        out.error = "expected a 2-port file, got " + std::to_string(data->numPorts()) + " ports";
        return out;
    }
    out.data = std::move(data);
    return out;
}

DigitalStepAttenuatorEngine::DigitalStepAttenuatorEngine(int id, NodeGraphEngine &graph)
    : AttenuatorEngine(id, graph, "Digital Step Attenuator") {
    // The default state (ZX76-31R5A-PN+: 1.4 dB at code 0) is already a
    // non-zero attenuation, so seed the base engine instead of leaving 0 dB
    // until the first setter call.
    applyAttenuation();
}

int DigitalStepAttenuatorEngine::maxCode() const { return (1 << m_bit_depth) - 1; }

double DigitalStepAttenuatorEngine::totalAttenuation_dB() const {
    return m_ref_loss_dB + m_code * m_step_dB;
}

void DigitalStepAttenuatorEngine::applyAttenuation() { setAttenuation(totalAttenuation_dB()); }

void DigitalStepAttenuatorEngine::setBitDepth(int bits) {
    m_bit_depth = std::clamp(bits, 1, MAX_BIT_DEPTH);
    m_code = std::clamp(m_code, 0, maxCode());
    applyAttenuation();
}

void DigitalStepAttenuatorEngine::setStepSize(double dB) {
    m_step_dB = std::clamp(dB, 0.0, MAX_STEP_DB);
    applyAttenuation();
}

void DigitalStepAttenuatorEngine::setRefInsertionLoss(double dB) {
    m_ref_loss_dB = std::clamp(dB, 0.0, MAX_REF_LOSS_DB);
    applyAttenuation();
}

void DigitalStepAttenuatorEngine::setCode(int code) {
    m_code = std::clamp(code, 0, maxCode());
    applyAttenuation();
}

void DigitalStepAttenuatorEngine::setSParamStates(const std::vector<DsaSParamState> &states) {
    m_states.clear();
    m_states.reserve(states.size());
    for (const auto &entry : states)
        m_states.push_back(loadState(entry));
    // An ambiguous code must not pick either file.
    for (size_t i = 0; i < m_states.size(); ++i) {
        for (size_t j = i + 1; j < m_states.size(); ++j) {
            if (m_states[i].entry.code != m_states[j].entry.code)
                continue;
            const std::string msg = "duplicate code " + std::to_string(m_states[i].entry.code);
            m_states[i].error = msg;
            m_states[j].error = msg;
            m_states[i].data.reset();
            m_states[j].data.reset();
        }
    }
    for (const auto &s : m_states) {
        if (!s.error.empty())
            LOG_WARN("Digital step attenuator code %d: %s: %s", s.entry.code, s.error.c_str(),
                     s.entry.sparam_filepath.c_str());
    }
    m_dirty = true;
}

const DigitalStepAttenuatorEngine::LoadedState *
DigitalStepAttenuatorEngine::findState(int code) const {
    for (const auto &s : m_states) {
        if (s.entry.code == code)
            return &s;
    }
    return nullptr;
}

std::vector<std::pair<int, std::string>> DigitalStepAttenuatorEngine::sparamStateFiles() const {
    std::vector<std::pair<int, std::string>> files;
    files.reserve(m_states.size());
    for (const auto &s : m_states)
        files.emplace_back(s.entry.code, s.entry.sparam_filepath);
    return files;
}

void DigitalStepAttenuatorEngine::retargetSParamStatePaths(
    const std::function<std::optional<std::string>(int, const std::string &)> &retarget) {
    for (auto &s : m_states) {
        if (const auto path = retarget(s.entry.code, s.entry.sparam_filepath))
            s.entry.sparam_filepath = *path;
    }
}

SparamStateStatus DigitalStepAttenuatorEngine::sparamStateStatus() const {
    if (m_states.empty())
        return SparamStateStatus::Ideal;
    const LoadedState *s = findState(m_code);
    if (!s)
        return SparamStateStatus::Unmapped;
    return s->data && s->error.empty() ? SparamStateStatus::Active : SparamStateStatus::Failed;
}

std::vector<std::string> DigitalStepAttenuatorEngine::sparamStateErrors() const {
    std::vector<std::string> errors;
    for (const auto &s : m_states) {
        if (!s.error.empty())
            errors.push_back("code " + std::to_string(s.entry.code) + " (" +
                             s.entry.sparam_filepath + "): " + s.error);
    }
    return errors;
}

const std::string &DigitalStepAttenuatorEngine::sparamFilepath() const {
    static const std::string empty;
    const LoadedState *s = findState(m_code);
    return (s && s->data && s->error.empty()) ? s->entry.sparam_filepath : empty;
}

const SParameterData *DigitalStepAttenuatorEngine::sparamStateData(int code) const {
    const LoadedState *s = findState(code);
    return (s && s->error.empty()) ? s->data.get() : nullptr;
}

const SParameterData *DigitalStepAttenuatorEngine::sparamDataPtr() const {
    return sparamStateData(m_code);
}

void DigitalStepAttenuatorEngine::update(double dt) {
    if (m_states.empty()) {
        AttenuatorEngine::update(dt);
        return;
    }
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (!beginUpdate(in_ptr))
        return;

    const LoadedState *state = findState(m_code);
    if (state && state->data && state->error.empty()) {
        // The file alone sets the response: the nominal attenuation and reference loss are not
        // applied on top of it.
        applySParamS21(*state->data, in_ptr);
        return;
    }

    // Fail closed: no response for this code, so nothing passes and no substitute is used.
    auto &out = m_node.outputs[0];
    if (in_ptr && !in_ptr->frequencies.empty())
        out.frequencies = in_ptr->frequencies;
    else if (out.frequencies.size() < 2)
        buildDefaultFrequencyGrid(out.frequencies);
    const size_t N = out.frequencies.size();
    out.fs_Hz = in_ptr ? in_ptr->fs_Hz : 0.0;
    out.is_complex_baseband = in_ptr ? in_ptr->is_complex_baseband : false;
    out.tones.clear();
    out.out_of_band.clear();
    out.phase_deg.assign(N, 0.0);
    out.noise_W.assign(N, 0.0);
    out.noise_added_W.assign(N, 0.0);
    out.noise_total_W.assign(N, 0.0);
    out.bumpGeneration();
}

std::shared_ptr<const FileBackedState> DigitalStepAttenuatorEngine::captureFileBackedState() const {
    auto snapshot = std::make_shared<FileState>();
    snapshot->states = m_states;
    return snapshot;
}

void DigitalStepAttenuatorEngine::restoreFileBackedState(const FileBackedState &state) {
    m_states = static_cast<const FileState &>(state).states;
    m_dirty = true;
}

nlohmann::json DigitalStepAttenuatorEngine::serialize() const {
    nlohmann::json j = {{"bit_depth", m_bit_depth},
                        {"step_dB", m_step_dB},
                        {"ref_loss_dB", m_ref_loss_dB},
                        {"code", m_code}};
    if (!m_states.empty()) {
        auto states = nlohmann::json::array();
        for (const auto &s : m_states)
            states.push_back(
                {{"code", s.entry.code}, {"sparam_filepath", s.entry.sparam_filepath}});
        j["sparam_states"] = std::move(states);
    }
    return j;
}

void DigitalStepAttenuatorEngine::deserialize(const nlohmann::json &j) {
    // Accept any JSON number for the integer fields: the library apply path
    // hands raw authoring JSON to deserialize(), so a whole-number float
    // (6.0) must not be silently dropped for being the wrong JSON type.
    if (j.contains("bit_depth") && j["bit_depth"].is_number())
        m_bit_depth = std::clamp(static_cast<int>(std::llround(j["bit_depth"].get<double>())), 1,
                                 MAX_BIT_DEPTH);
    if (j.contains("step_dB") && j["step_dB"].is_number())
        m_step_dB = std::clamp(j["step_dB"].get<double>(), 0.0, MAX_STEP_DB);
    if (j.contains("ref_loss_dB") && j["ref_loss_dB"].is_number())
        m_ref_loss_dB = std::clamp(j["ref_loss_dB"].get<double>(), 0.0, MAX_REF_LOSS_DB);
    // The code clamps against the (possibly just changed) bit depth last.
    if (j.contains("code") && j["code"].is_number())
        m_code = std::clamp(static_cast<int>(std::llround(j["code"].get<double>())), 0, maxCode());
    else
        m_code = std::clamp(m_code, 0, maxCode());

    // An absent key keeps the current mapping, so a partial document changes only what it names.
    // A present key replaces it. A non-array or malformed entry gets code -1: it never matches a
    // programmed code, so the mapping stays present and unlisted codes fail closed.
    if (j.contains("sparam_states")) {
        std::vector<DsaSParamState> states;
        const auto &list = j["sparam_states"];
        if (!list.is_array()) {
            LOG_WARN("Digital step attenuator: sparam_states is not an array; failing closed");
            states.push_back({-1, ""});
        } else {
            for (const auto &e : list) {
                DsaSParamState entry;
                const auto code = e.is_object() && e.contains("code")
                                      ? wholeNumberIn(e["code"], std::numeric_limits<int>::min(),
                                                      std::numeric_limits<int>::max())
                                      : std::nullopt;
                if (code) {
                    entry.code = *code;
                } else {
                    entry.code = -1;
                    LOG_WARN(
                        "Digital step attenuator: malformed sparam_states entry; failing closed");
                }
                if (e.is_object() && e.contains("sparam_filepath") &&
                    e["sparam_filepath"].is_string())
                    entry.sparam_filepath = e["sparam_filepath"].get<std::string>();
                states.push_back(std::move(entry));
            }
        }
        const bool unchanged =
            states.size() == m_states.size() &&
            std::equal(states.begin(), states.end(), m_states.begin(),
                       [](const auto &entry, const auto &loaded) {
                           return entry.code == loaded.entry.code &&
                                  entry.sparam_filepath == loaded.entry.sparam_filepath;
                       });
        if (!unchanged)
            setSParamStates(states);
    }
    applyAttenuation();
}

std::string DigitalStepAttenuatorEngine::hoverSummary() const {
    std::string summary = "Step Attn: " + std::to_string(totalAttenuation_dB()) + " dB (code " +
                          std::to_string(m_code) + "/" + std::to_string(maxCode()) + ")";
    switch (sparamStateStatus()) {
    case SparamStateStatus::Ideal:
    case SparamStateStatus::Active:
        break;
    case SparamStateStatus::Unmapped:
        summary += " [no S-parameter state]";
        break;
    case SparamStateStatus::Failed:
        summary += " [S-parameter state failed]";
        break;
    }
    return summary;
}

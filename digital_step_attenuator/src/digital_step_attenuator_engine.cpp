#include "digital_step_attenuator_engine.h"
#include "logging_core.h"
#include "sha256.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <stdexcept>

std::shared_ptr<const DsaTouchstoneAsset> DsaTouchstoneAsset::parse(std::string original_bytes,
                                                                    const std::string &label) {
    auto asset = std::make_shared<DsaTouchstoneAsset>();
    asset->bytes = std::move(original_bytes);
    if (!asset->data.loadBytes(asset->bytes, label) || !asset->data.loaded() ||
        asset->data.numPorts() != 2)
        return nullptr;
    for (const auto &point : asset->data.params()) {
        for (const auto &coefficient : point) {
            if (!std::isfinite(coefficient.real()) || !std::isfinite(coefficient.imag()))
                return nullptr;
        }
    }
    return asset;
}

std::string DigitalStepAttenuatorEngine::importMeasuredStates(const nlohmann::json &recipe,
                                                              bool merge) {
    if (!recipe.is_array())
        return "Measured DSA states must be a list";
    auto table = std::make_shared<StateTable>();
    std::map<std::string, std::shared_ptr<const Asset>> imported;
    std::map<std::string, std::shared_ptr<const Asset>> by_id;
    if (m_states) {
        for (const auto &[code, entry] : m_states->entries)
            by_id.try_emplace(entry.asset->data.fileSha256(), entry.asset);
    }
    for (const auto &row : recipe) {
        if (!row.is_object() || !row.contains("code") || !row["code"].is_number() ||
            !row.contains("file") || !row["file"].is_string())
            return "Each measured DSA state must contain a code and a file";
        const double code = row["code"].get<double>();
        const std::string label = "Measured DSA code " + row["code"].dump() + ": ";
        if (!std::isfinite(code) || code < 0 || code > maxCode() || code != std::trunc(code))
            return label + "code is not an integer in the selectable range";
        const int key = static_cast<int>(code);
        if (table->entries.contains(key))
            return label + "duplicate code";
        const auto &source = row["file"].get_ref<const std::string &>();
        auto extension = std::filesystem::path(source).extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension != ".s2p")
            return label + "expected a .s2p file, got " + source;
        auto &resolved = imported[source];
        if (!resolved) {
            LOG_INFO("Reading measured DSA code %d from %s", key, source.c_str());
            auto bytes = TouchstoneParser::readBytes(source);
            if (!bytes)
                return label + "cannot read " + source;
            const auto id = simulator::sha256::hex(*bytes);
            auto &asset = by_id[id];
            if (!asset)
                asset = Asset::parse(std::move(*bytes), source);
            if (!asset)
                return label + "invalid two-port Touchstone data in " + source;
            resolved = asset;
        }
        table->entries.emplace(key, StateTable::Entry{resolved, source});
    }
    if (merge && m_states) {
        auto previous = m_states->entries;
        table->entries.merge(previous);
    }
    m_states = table->entries.empty() ? nullptr : std::move(table);
    m_dirty = true;
    return {};
}

bool DigitalStepAttenuatorEngine::removeMeasuredState(int code) {
    if (!m_states || !m_states->entries.contains(code))
        return false;
    auto next = std::make_shared<StateTable>();
    next->entries = m_states->entries;
    next->entries.erase(code);
    setPinnedFileState(next->entries.empty() ? nullptr : std::move(next));
    return true;
}

const DigitalStepAttenuatorEngine::StateTable::Entry *
DigitalStepAttenuatorEngine::selectedState() const {
    if (!m_states)
        return nullptr;
    const auto it = m_states->entries.find(m_code);
    return it == m_states->entries.end() ? nullptr : &it->second;
}

const SParameterData *DigitalStepAttenuatorEngine::sparamDataPtr() const {
    const auto *entry = selectedState();
    return entry ? &entry->asset->data : nullptr;
}

const std::string &DigitalStepAttenuatorEngine::selectedSourcePath() const {
    const auto *entry = selectedState();
    return entry ? entry->source : IComponentEngine::sparamFilepath();
}

std::shared_ptr<const FileBackedState> DigitalStepAttenuatorEngine::captureFileBackedState() const {
    return m_states;
}

void DigitalStepAttenuatorEngine::restoreFileBackedState(const FileBackedState &state) {
    if (const auto *table = dynamic_cast<const StateTable *>(&state)) {
        m_states = table->shared_from_this();
        m_dirty = true;
    }
}

void DigitalStepAttenuatorEngine::setPinnedFileState(std::shared_ptr<const FileBackedState> state) {
    m_states = std::dynamic_pointer_cast<const StateTable>(std::move(state));
    m_dirty = true;
}

void DigitalStepAttenuatorEngine::update(double dt) {
    auto &out = m_node.outputs[0];
    const auto generation = out.generation;
    if (!sparamMode()) {
        AttenuatorEngine::update(dt);
    } else if (const auto *data = sparamDataPtr()) {
        updateWithS21(data);
    } else {
        if (beginUpdate(m_node.inputs[0])) {
            out = {};
            out.generation = generation;
            out.bumpGeneration();
        }
        return;
    }
    // The base engine skips clean updates. Only freshly transferred tones drive the cubic model.
    if (out.generation != generation)
        m_nonlinear.apply(out.tones, out.tones.size());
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
    bits = std::clamp(bits, 1, MAX_BIT_DEPTH);
    if (m_states && m_states->entries.rbegin()->first >= (1 << bits))
        return;
    m_bit_depth = bits;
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

void DigitalStepAttenuatorEngine::setEnableNonlinear(bool enabled) {
    m_nonlinear.setEnabled(enabled);
    m_dirty = true;
}

void DigitalStepAttenuatorEngine::setOIP3_dBm(double dBm) {
    m_nonlinear.setOIP3_dBm(dBm);
    m_dirty = true;
}

void DigitalStepAttenuatorEngine::setP1dB_dBm(double dBm) {
    m_nonlinear.setP1dB_dBm(dBm);
    m_dirty = true;
}

nlohmann::json DigitalStepAttenuatorEngine::serialize() const {
    nlohmann::json params = {{"bit_depth", m_bit_depth},
                             {"step_dB", m_step_dB},
                             {"ref_loss_dB", m_ref_loss_dB},
                             {"code", m_code},
                             {"enable_nonlinear", enableNonlinear()},
                             {"oip3_dBm", oip3_dBm()},
                             {"p1db_dBm", p1db_dBm()}};
    if (m_states) {
        auto &rows = params["measured_states"] = nlohmann::json::array();
        for (const auto &[code, state] : m_states->entries)
            rows.push_back({{"code", code},
                            {"asset", state.asset->data.fileSha256()},
                            {"source", state.source}});
    }
    return params;
}

void DigitalStepAttenuatorEngine::deserialize(const nlohmann::json &j) {
    if (m_states) {
        const auto bits = j.find("bit_depth");
        int new_bits = m_bit_depth;
        if (bits != j.end()) {
            const double n = bits->is_number() ? bits->get<double>() : 0.0;
            if (!std::isfinite(n) || n < 1 || n > MAX_BIT_DEPTH || n != std::trunc(n) ||
                m_states->entries.rbegin()->first >= (1 << static_cast<int>(n)))
                throw std::invalid_argument("Bit depth would leave invalid measured DSA mappings");
            new_bits = static_cast<int>(n);
        }
        const auto code = j.find("code");
        if (code != j.end()) {
            const double n = code->is_number() ? code->get<double>() : -1.0;
            if (!std::isfinite(n) || n < 0 || n >= (1 << new_bits) || n != std::trunc(n))
                throw std::invalid_argument("Measured DSA code must be an integer in range");
        }
    }
    // Accept any JSON number for the integer fields: the library apply path
    // hands raw authoring JSON to deserialize(), so a whole-number float
    // (6.0) must not be silently dropped for being the wrong JSON type.
    if (j.contains("bit_depth") && j["bit_depth"].is_number())
        setBitDepth(static_cast<int>(std::llround(j["bit_depth"].get<double>())));
    if (j.contains("step_dB") && j["step_dB"].is_number())
        m_step_dB = std::clamp(j["step_dB"].get<double>(), 0.0, MAX_STEP_DB);
    if (j.contains("ref_loss_dB") && j["ref_loss_dB"].is_number())
        m_ref_loss_dB = std::clamp(j["ref_loss_dB"].get<double>(), 0.0, MAX_REF_LOSS_DB);
    // The code clamps against the (possibly just changed) bit depth last.
    if (j.contains("code") && j["code"].is_number())
        m_code = std::clamp(static_cast<int>(std::llround(j["code"].get<double>())), 0, maxCode());
    else
        m_code = std::clamp(m_code, 0, maxCode());
    setOIP3_dBm(j.value("oip3_dBm", oip3_dBm()));
    setP1dB_dBm(j.value("p1db_dBm", p1db_dBm()));
    setEnableNonlinear(j.value("enable_nonlinear", enableNonlinear()));
    applyAttenuation();
}

std::string DigitalStepAttenuatorEngine::hoverSummary() const {
    if (sparamMode())
        return std::string(selectedState() ? "Measured DSA code " : "Unmapped DSA code ") +
               std::to_string(m_code);
    return "Step Attn: " + std::to_string(totalAttenuation_dB()) + " dB (code " +
           std::to_string(m_code) + "/" + std::to_string(maxCode()) + ")";
}

std::string DigitalStepAttenuatorEngine::unavailableTransferReason() const {
    if (!sparamMode() || selectedState())
        return {};
    return "Digital Step Attenuator " + std::to_string(id()) + ": code " + std::to_string(m_code) +
           " has no measured mapping.";
}

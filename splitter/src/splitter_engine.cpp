#include "splitter_engine.h"
#include "common.h"
#include "splitter_dsp.h"
#include <cmath>
#include <nlohmann/json.hpp>

SplitterEngine::SplitterEngine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Splitter", 1, 2) {}

int SplitterEngine::outputPinId(int index) const {
    if (!m_graph || m_graph_node_id < 0)
        return -1;
    for (const auto &node : m_graph->nodes()) {
        if (node.node_id == m_graph_node_id) {
            if (index < 0 || static_cast<size_t>(index) >= node.output_pin_ids.size())
                return -1;
            return node.output_pin_ids[index];
        }
    }
    return -1;
}

void SplitterEngine::setSParamMode(bool enabled) {
    // Allow enabling before a file is chosen so the inspector can reveal its
    // picker. A loaded file must be exactly 3-port; update() also enforces this.
    m_sparam_mode = enabled && (!m_sparam_data.loaded() || m_sparam_data.numPorts() == 3);
    m_dirty = true;
}

void SplitterEngine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() == 3;
    m_dirty = true;
}

std::string SplitterEngine::hoverSummary() const { return "Split: -3 dB | 1 in, 2 out"; }

std::shared_ptr<const FileBackedState> SplitterEngine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void SplitterEngine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

bool SplitterEngine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json SplitterEngine::serialize() const {
    return {{"sparam_mode", m_sparam_mode}, {"sparam_filepath", m_sparam_filepath}};
}

void SplitterEngine::deserialize(const nlohmann::json &j) {
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() == 3;
    m_dirty = true;
}

void SplitterEngine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (beginUpdate(in_ptr))
        splitter_detail::update(m_node, in_ptr, m_sparam_mode, m_sparam_data, 3, SPLIT_LOSS_DB);
}

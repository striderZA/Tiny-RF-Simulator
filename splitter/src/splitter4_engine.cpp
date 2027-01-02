#include "splitter4_engine.h"
#include "common.h"
#include "splitter_dsp.h"
#include <cmath>
#include <nlohmann/json.hpp>

Splitter4Engine::Splitter4Engine(int id, NodeGraphEngine &graph)
    : ComponentEngineBase(id, graph, "Splitter 1:4", 1, NUM_OUTPUTS) {}

int Splitter4Engine::outputPinId(int index) const {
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

void Splitter4Engine::setSParamMode(bool enabled) {
    // Allow enabling before a file is chosen so the inspector can reveal its
    // picker. A loaded file must be exactly 5-port; update() also enforces this.
    m_sparam_mode = enabled && (!m_sparam_data.loaded() || m_sparam_data.numPorts() == 5);
    m_dirty = true;
}

void Splitter4Engine::setSParamFilepath(const std::string &path) {
    m_sparam_filepath = path;
    m_sparam_mode = m_sparam_data.load(path) && m_sparam_data.numPorts() == 5;
    m_dirty = true;
}

std::string Splitter4Engine::hoverSummary() const { return "Split: -6 dB | 1 in, 4 out"; }

std::shared_ptr<const FileBackedState> Splitter4Engine::captureFileBackedState() const {
    return captureSParamFile(m_sparam_data, m_sparam_mode);
}

void Splitter4Engine::restoreFileBackedState(const FileBackedState &state) {
    restoreSParamFile(state, m_sparam_data, m_sparam_mode);
    m_dirty = true;
}

bool Splitter4Engine::restoreFileBackedStateJson(const nlohmann::json &json) {
    const auto state = sparamFileStateFromJson(json);
    if (!state)
        return false;
    restoreFileBackedState(*state);
    return true;
}

nlohmann::json Splitter4Engine::serialize() const {
    return {{"sparam_mode", m_sparam_mode}, {"sparam_filepath", m_sparam_filepath}};
}

void Splitter4Engine::deserialize(const nlohmann::json &j) {
    m_sparam_filepath = j.value("sparam_filepath", j.value("sparam_path", ""));
    if (!m_sparam_filepath.empty())
        m_sparam_data.load(m_sparam_filepath);
    m_sparam_mode =
        j.value("sparam_mode", false) && m_sparam_data.loaded() && m_sparam_data.numPorts() == 5;
    m_dirty = true;
}

void Splitter4Engine::update(double dt) {
    (void)dt;
    const Spectrum *in_ptr = m_node.inputs.empty() ? nullptr : m_node.inputs[0];
    if (beginUpdate(in_ptr))
        splitter_detail::update(m_node, in_ptr, m_sparam_mode, m_sparam_data, NUM_OUTPUTS + 1,
                                SPLIT_LOSS_DB);
}

#pragma once

#include "component_engine_base.h"
#include "multi_input_invalidation.h"
#include "node_graph_engine.h"
#include "s_parameter_file_state.h"
#include "signal_node.h"
#include "spectrum.h"
#include <string>

// Four-input passive combiner. Ports 0-3 are the inputs and port 4 is the output in a 5-port
// S-parameter file. Manual mode applies a 1/4 power split per branch (-6.02 dB).
class Combiner4Engine : public ComponentEngineBase {
  public:
    Combiner4Engine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "combiner_4to1"; }
    std::string hoverSummary() const override;

    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int port) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numInputPins() const override { return 4; }
    int numOutputPins() const override { return 1; }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;
    bool restoreFileBackedStateJson(const nlohmann::json &) override;

    void setManualMode(bool enabled);
    bool manualMode() const { return m_manual_mode; }

    void setSParamMode(bool enabled);
    bool sparamMode() const override { return m_sparam_mode; }
    void setSParamFilepath(const std::string &path);
    bool sparamLoaded() const { return m_sparam_data.loaded(); }
    const std::string &sparamFilepath() const override { return m_sparam_filepath; }
    const SParameterData &sparamData() const { return m_sparam_data; }
    const SParameterData *sparamDataPtr() const override {
        return m_sparam_data.loaded() ? &m_sparam_data : nullptr;
    }

  private:
    bool m_manual_mode = true;
    bool m_sparam_mode = false;
    std::string m_sparam_filepath;
    SParameterData m_sparam_data;
    std::string m_refusal_reason; // empty when the last combine was accepted

    MultiInputInvalidation<4> m_input_invalidation;

    static constexpr int NUM_INPUTS = 4;
    static constexpr int NUM_PORTS = 5;
    static constexpr double COMBINER_LOSS_DB = 6.020599913279624; // 10*log10(4)
};

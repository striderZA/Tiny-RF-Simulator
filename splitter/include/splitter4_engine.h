#pragma once

#include "s_parameter_file_state.h"
#include <string>

#include "component_engine_base.h"
#include "signal_node.h"

// 1-input, 4-output passive splitter. Each branch carries a quarter of the input
// power (-6.02 dB). In S-parameter mode the file must be 5-port: port 0 is the
// input and ports 1..4 are the outputs.
class Splitter4Engine : public ComponentEngineBase {
  public:
    Splitter4Engine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "splitter_1to4"; }
    std::string hoverSummary() const override;
    int outputPinId(int index) const override;
    int outputPinId() const override { return outputPinId(0); }
    int numOutputPins() const override { return 4; }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;
    bool restoreFileBackedStateJson(const nlohmann::json &) override;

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
    bool m_sparam_mode = false;
    std::string m_sparam_filepath;
    SParameterData m_sparam_data;

    static constexpr int NUM_OUTPUTS = 4;
    // 10*log10(4): quarter power per branch.
    static constexpr double SPLIT_LOSS_DB = 6.020599913279624;
};

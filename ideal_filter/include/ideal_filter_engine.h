#pragma once
#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "s_parameter_file_state.h"
#include "signal_node.h"
#include <stdexcept>

enum class FilterType { LPF, HPF, BPF, BSF };

class IdealFilterEngine : public ComponentEngineBase {
  public:
    IdealFilterEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "filter"; }
    std::string hoverSummary() const override;

    void setFilterType(FilterType type) {
        if (!isValidCutoffPair(type, m_fc_low_Hz, m_fc_high_Hz))
            throw std::invalid_argument(kInvertedBandError);
        m_type = type;
        m_dirty = true;
    }
    FilterType filterType() const { return m_type; }

    void setCutoff_Hz(double fc_Hz) {
        m_fc_low_Hz = fc_Hz;
        m_fc_high_Hz = fc_Hz;
        m_dirty = true;
    }
    // Refuses inverted cutoffs for band types: LPF/HPF read only fc_low, so their fc_high
    // is not checked. An equal pair is accepted, since LPF -> BPF leaves both at one value.
    static constexpr const char *kInvertedBandError =
        "ideal filter band: low cutoff exceeds high cutoff";
    static bool isValidCutoffPair(FilterType type, double low, double high) {
        return !((type == FilterType::BPF || type == FilterType::BSF) && low > high);
    }
    void setCutoffs_Hz(double low, double high) {
        if (!isValidCutoffPair(m_type, low, high))
            throw std::invalid_argument(kInvertedBandError);
        m_fc_low_Hz = low;
        m_fc_high_Hz = high;
        m_dirty = true;
    }
    double fcLow_Hz() const { return m_fc_low_Hz; }
    double fcHigh_Hz() const { return m_fc_high_Hz; }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;
    bool restoreFileBackedStateJson(const nlohmann::json &) override;

    // S-parameter mode
    void setSParamFilepath(const std::string &path);
    bool sparamMode() const override { return m_sparam_mode; }
    void setSParamMode(bool en) {
        m_sparam_mode = en && (!m_sparam_data.loaded() || m_sparam_data.numPorts() >= 2);
        m_dirty = true;
    }
    bool sparamLoaded() const { return m_sparam_data.loaded(); }
    const std::string &sparamFilepath() const override { return m_sparam_filepath; }
    const SParameterData &sparamData() const { return m_sparam_data; }
    const SParameterData *sparamDataPtr() const override {
        return m_sparam_data.loaded() ? &m_sparam_data : nullptr;
    }

  private:
    FilterType m_type = FilterType::LPF;
    double m_fc_low_Hz = 100e6;
    double m_fc_high_Hz = 200e6;

    bool isInPassband(double freq_Hz) const;

    // S-parameter state
    SParameterData m_sparam_data;
    std::string m_sparam_filepath;
    bool m_sparam_mode = false;
    int m_sparam_fwd_idx = 0;
    int m_deserialized_sparam_fwd_idx = 0;
    const Spectrum *m_cached_sparam_input = nullptr;
    uint64_t m_cached_sparam_generation = 0;
};

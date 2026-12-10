#pragma once

#include "component_engine_base.h"
#include <string>

class RFSwitch3to1Engine : public ComponentEngineBase {
  public:
    RFSwitch3to1Engine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "rf_switch_sp3t_3to1"; }
    std::string hoverSummary() const override;
    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int index) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numInputPins() const override { return 3; }
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &j) override;
    void setActiveThrow(int index);
    int activeThrow() const { return m_active_throw; }
    void setInsertionLoss_dB(double dB);
    double insertionLoss_dB() const { return m_insertion_loss_dB; }
    void setIsolation_dB(double dB);
    double isolation_dB() const { return m_isolation_dB; }
    static constexpr double DEFAULT_INSERTION_LOSS_DB = 0.5;
    static constexpr double DEFAULT_ISOLATION_DB = 40.0;
    static constexpr double MAX_INSERTION_LOSS_DB = 60.0;
    static constexpr double MAX_ISOLATION_DB = 120.0;

  private:
    bool beginUpdate3(const Spectrum *in0, const Spectrum *in1, const Spectrum *in2);
    int m_active_throw = 0;
    double m_insertion_loss_dB = DEFAULT_INSERTION_LOSS_DB;
    double m_isolation_dB = DEFAULT_ISOLATION_DB;
    const Spectrum *m_cached_inputs[3] = {};
    uint64_t m_cached_generations[3] = {};
};

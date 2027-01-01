#pragma once

#include "component_engine_base.h"
#include <string>

// Two-port phase shifter and true time delay line. The applied phase is
// phi(f) = phase_deg - 360 * f * delay_s, wrapped to (-180, 180] degrees per tone/bin,
// plus the insertion loss on tones, per-bin phase, and passive thermal noise.
class PhaseShifterEngine : public ComponentEngineBase {
  public:
    static constexpr double MAX_ABS_PHASE_DEG = 360.0;
    static constexpr double MAX_DELAY_S = 1e-3;
    static constexpr double MAX_INSERTION_LOSS_DB = 100.0;

    PhaseShifterEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "phase_shifter"; }
    std::string hoverSummary() const override;
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

    void setPhase_deg(double deg);
    double phase_deg() const { return m_phase_deg; }
    void setDelay_s(double seconds);
    double delay_s() const { return m_delay_s; }
    void setInsertionLoss_dB(double dB);
    double insertionLoss_dB() const { return m_insertion_loss_dB; }

  private:
    double phaseShiftDeg(double freq_Hz) const;

    double m_phase_deg = 0.0;
    double m_delay_s = 0.0;
    double m_insertion_loss_dB = 0.0;
};

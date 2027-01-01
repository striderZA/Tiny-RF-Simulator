#pragma once

#include "component_engine_base.h"
#include "multi_input_invalidation.h"
#include <string>

// Four-port directional coupler. Physical ports 1 and 2 are the main line; ports 3 and 4 are
// the coupled and isolated ports. A wave entering any port leaves the through, coupled, and
// isolated ports; coupling and directivity set the coupled/isolated gains and insertion loss
// sets the through target, with the row gains clamped to remain passive.
class DirectionalCouplerEngine : public ComponentEngineBase {
  public:
    static constexpr int PORTS = 4;
    static constexpr double MAX_INSERTION_LOSS_DB = 60.0;
    static constexpr double MAX_COUPLING_DB = 100.0;
    static constexpr double MAX_DIRECTIVITY_DB = 100.0;
    static constexpr double DEFAULT_INSERTION_LOSS_DB = 0.5;
    static constexpr double DEFAULT_COUPLING_DB = 20.0;
    static constexpr double DEFAULT_DIRECTIVITY_DB = 25.0;

    DirectionalCouplerEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "directional_coupler"; }
    std::string hoverSummary() const override;
    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int port) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int port) const override;
    int numInputPins() const override { return PORTS; }
    int numOutputPins() const override { return PORTS; }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

    void setInsertionLoss_dB(double dB);
    double insertionLoss_dB() const { return m_insertion_loss_dB; }
    void setCoupling_dB(double dB);
    double coupling_dB() const { return m_coupling_dB; }
    void setDirectivity_dB(double dB);
    double directivity_dB() const { return m_directivity_dB; }
    double isolation_dB() const { return m_coupling_dB + m_directivity_dB; }

  private:
    double m_insertion_loss_dB = DEFAULT_INSERTION_LOSS_DB;
    double m_coupling_dB = DEFAULT_COUPLING_DB;
    double m_directivity_dB = DEFAULT_DIRECTIVITY_DB;
    std::string m_refusal_reason;
    MultiInputInvalidation<PORTS> m_input_invalidation;
};

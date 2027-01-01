#pragma once

#include "component_engine_base.h"
#include "multi_input_invalidation.h"
#include <string>

// Three-port circulator: each physical port has an input (the wave entering that port) and an
// output (the wave leaving it). Port 1 feeds port 2, port 2 feeds port 3, and port 3 feeds port 1
// with insertion loss; the opposite direction leaks at the isolation floor.
class CirculatorEngine : public ComponentEngineBase {
  public:
    static constexpr int PORTS = 3;
    static constexpr double MAX_INSERTION_LOSS_DB = 60.0;
    static constexpr double MAX_ISOLATION_DB = 120.0;
    static constexpr double DEFAULT_INSERTION_LOSS_DB = 0.5;
    static constexpr double DEFAULT_ISOLATION_DB = 40.0;

    CirculatorEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "circulator"; }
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
    void setIsolation_dB(double dB);
    double isolation_dB() const { return m_isolation_dB; }

  private:
    double m_insertion_loss_dB = DEFAULT_INSERTION_LOSS_DB;
    double m_isolation_dB = DEFAULT_ISOLATION_DB;
    std::string m_refusal_reason;
    MultiInputInvalidation<PORTS> m_input_invalidation;
};

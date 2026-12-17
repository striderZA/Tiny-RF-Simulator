#pragma once

#include "multi_input_invalidation.h"
#include "rf_switch_engine_base.h"
#include <string>

class RFSwitch4to1Engine : public RFSwitchEngineBase {
  public:
    RFSwitch4to1Engine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "rf_switch_sp4t_4to1"; }
    std::string hoverSummary() const override;
    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int index) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numInputPins() const override { return 4; }
    void update(double dt) override;

  private:
    MultiInputInvalidation<4> m_input_invalidation;
};

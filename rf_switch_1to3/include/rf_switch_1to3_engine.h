#pragma once

#include "rf_switch_engine_base.h"
#include <string>

class RFSwitch1to3Engine : public RFSwitchEngineBase {
  public:
    RFSwitch1to3Engine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "rf_switch_sp3t_1to3"; }
    std::string hoverSummary() const override;
    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int index) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numOutputPins() const override { return 3; }
    void update(double dt) override;
};

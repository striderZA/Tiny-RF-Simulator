#pragma once

#include "multi_input_invalidation.h"
#include "node_graph_engine.h"
#include "rf_switch_engine_base.h"
#include "signal_node.h"
#include "spectrum.h"
#include <string>

// Reverse single-pole double-throw RF switch: two throw inputs (T1/T2) summed
// into one common output (COM). The selected throw reaches COM through the
// configurable insertion loss; the unselected throw leaks in at the isolation
// floor. Each throw is an independent passive two-port, the same model the
// Attenuator/Combiner engines use:
//   noise_W       = G_IL*noise_sel + G_ISO*noise_unsel
//   noise_added_W = k*T*max(0, 1 - G_IL - G_ISO)
class RFSwitch2to1Engine : public RFSwitchEngineBase {
  public:
    RFSwitch2to1Engine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "rf_switch_spdt_2to1"; }
    std::string hoverSummary() const override;

    // Declaring the indexed overload hides the inherited no-arg override, so
    // both must be re-declared (same pattern as RFSwitchEngine/CombinerEngine).
    int inputPinId() const override { return inputPinId(0); }
    int inputPinId(int index) const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numInputPins() const override { return 2; }

    void update(double dt) override;

  private:
    MultiInputInvalidation<2> m_input_invalidation;
};

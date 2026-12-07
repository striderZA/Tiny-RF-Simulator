#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "signal_node.h"
#include "spectrum.h"
#include <string>

// AntennaEngine — a one-port transducer at the end of an RF chain.
//
// Semantics (TRS-73): the antenna is a gain element. Its input pin takes the
// conducted feed from the chain; its output carries the same Spectrum with the
// effective gain `gain_dBi - feed_loss_dB` applied to every tone and noise
// bin. For a TX antenna that output power is the boresight EIRP per tone
// (isotropic-equivalent); for an RX antenna the same pin feeds a receiver
// chain — both are ordinary Spectrum links, and probes/meters read the output
// freely.
//
// The antenna adds no noise of its own: `noise_added_W` stays zero. This is a
// deliberate, documented simplification — kT(1-G) is unphysical for a gain
// element that does not receive a field, and sky/ground noise enters later
// with the RF-environment feature (TRS-71 §6).
class AntennaEngine : public ComponentEngineBase {
  public:
    AntennaEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "antenna"; }
    std::string hoverSummary() const override;
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

    void setGain_dBi(double gain_dBi);
    double gain_dBi() const { return m_gain_dBi; }
    void setFeedLoss_dB(double loss_dB);
    double feedLoss_dB() const { return m_feed_loss_dB; }
    void setPolarization(const std::string &polarization);
    const std::string &polarization() const { return m_polarization; }

    // The gain the engine actually applies: boresight gain minus feed loss.
    double effectiveGain_dB() const { return m_gain_dBi - m_feed_loss_dB; }

  private:
    double m_gain_dBi = 0.0;
    double m_feed_loss_dB = 0.0;
    std::string m_polarization;
};

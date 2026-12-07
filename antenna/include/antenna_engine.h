#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "signal_node.h"
#include "spectrum.h"
#include <string>
#include <string_view>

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
    // Display default for the reference-distance readout field (TRS-71 §3).
    static constexpr double kDefaultReferenceDistance_m = 100.0;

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

    // The output pin label: the Spectrum's tone powers are EIRPs (isotropic-equivalent),
    // not conducted watts — the wording travels with the pin so a reader never mistakes it.
    static constexpr std::string_view kOutputPinLabel = "radiated (isotropic-equiv.)";

    // Reference distance for the boresight power-density readout. Serialized with the
    // component so it round-trips (an edit dirties and records like any other param);
    // it never touches the Spectrum. Default 100 m.
    void setReferenceDistance_m(double r_m);
    double referenceDistance_m() const { return m_reference_distance_m; }

    // The engine's strongest conducted input tone (P_in, dBm) and its boresight EIRP
    // (dBm) — EIRP is P_in plus the effective gain. NaN when the engine has no input
    // tone. `boresightDensityAtReference()`: EIRP → W/m² on boresight at
    // referenceDistance_m, via S = EIRP_W / (4π·R²). Readout-only; see TRS-71 §3.
    double portPower_dBm() const;
    double eirp_dBm() const;
    double boresightDensityAtReference() const; // W/m²

  private:
    double m_gain_dBi = 0.0;
    double m_feed_loss_dB = 0.0;
    double m_reference_distance_m = kDefaultReferenceDistance_m;
    std::string m_polarization;

    // Strongest conducted tone at the port, or NaN with no input.
    double strongestTonePower_dBm() const;
};

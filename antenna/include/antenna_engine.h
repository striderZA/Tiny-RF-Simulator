#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "signal_node.h"
#include "spectrum.h"
#include <string>
#include <string_view>

// AntennaEngine models a one-way RF path through an antenna.
// TX converts conducted input power to isotropic-equivalent radiated power.
// RX treats its input tones as EIRP and applies receive gain, polarization
// mismatch, and path loss, and adds a white k*T_ant noise density.
class AntennaEngine : public ComponentEngineBase {
  public:
    enum class Role { Tx = 0, Rx = 1 };
    enum class PathLossMode { None = 0, ExplicitDb = 1, FreeSpace = 2 };

    static constexpr double kDefaultReferenceDistance_m = 100.0;
    static constexpr std::string_view kOutputPinLabel = "radiated (isotropic-equiv.)";
    static constexpr std::string_view kReceivedOutputPinLabel = "received (circuit-side)";

    AntennaEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "antenna"; }
    int antennaRole() const override { return static_cast<int>(m_role); }
    std::string hoverSummary() const override;
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

    bool setRole(Role role);
    Role role() const { return m_role; }
    bool setPathLossMode(PathLossMode mode);
    PathLossMode pathLossMode() const { return m_path_loss_mode; }
    bool setPathLoss_dB(double loss_dB);
    double pathLoss_dB() const { return m_path_loss_dB; }
    bool setDistance_m(double distance_m);
    double distance_m() const { return m_distance_m; }
    // Returns positive infinity when free-space loss cannot be evaluated.
    double pathLoss_dB(double frequency_Hz) const;
    double transferGain_dB(double frequency_Hz) const;

    void setGain_dBi(double gain_dBi);
    double gain_dBi() const { return m_gain_dBi; }
    void setFeedLoss_dB(double loss_dB);
    double feedLoss_dB() const { return m_feed_loss_dB; }
    void setPolarization(const std::string &polarization);
    const std::string &polarization() const { return m_polarization; }
    bool setPolarizationMismatch_dB(double loss_dB);
    double polarizationMismatch_dB() const { return m_polarization_mismatch_dB; }
    // RX antenna noise temperature; 0 K adds no noise and leaves G/T unavailable.
    bool setNoiseTemperatureK(double kelvin);
    double noiseTemperatureK() const { return m_noise_temperature_K; }
    // RX receive figure of merit: effective gain less polarization mismatch over
    // noise temperature, in dB/K. NaN outside RX or with no positive temperature.
    double gOverT_dB_per_K() const;
    double effectiveGain_dB() const { return m_gain_dBi - m_feed_loss_dB; }

    // Reference distance affects the TX density readout only; it never changes Spectrum.
    void setReferenceDistance_m(double r_m);
    double referenceDistance_m() const { return m_reference_distance_m; }

    double portPower_dBm() const;
    double strongestToneFrequency_Hz() const;
    double outputTonePower_dBm(double frequency_Hz) const;
    double eirp_dBm() const;
    double boresightDensityAtReference() const;

  private:
    Role m_role = Role::Tx;
    PathLossMode m_path_loss_mode = PathLossMode::None;
    double m_path_loss_dB = 0.0;
    double m_distance_m = 1.0;
    double m_gain_dBi = 0.0;
    double m_feed_loss_dB = 0.0;
    double m_polarization_mismatch_dB = 0.0;
    double m_noise_temperature_K = 0.0;
    double m_reference_distance_m = kDefaultReferenceDistance_m;
    std::string m_polarization;

    void updatePinLabels();
    double strongestTonePower_dBm() const;
};

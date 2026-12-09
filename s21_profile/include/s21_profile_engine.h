#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "s_parameter_data.h"
#include "signal_node.h"
#include <string>
#include <vector>

// S21ProfileEngine — a user-defined S21 gain profile: a table of (frequency,
// gain_dB) points. The engine installs the table into an SParameterData
// 2-port response (S21 = gain, S11/S12/S22 = 0) and applies it through the
// shared S-parameter path, so interpolation is linear between points in
// linear magnitude and the nearest edge value is held outside the band
// (marked out-of-band), exactly like a loaded Touchstone file. An empty
// table is a pure 0 dB pass-through for signal. Configured NF sets the noise
// above the 290 K passive-loss floor.
class S21ProfileEngine : public ComponentEngineBase {
  public:
    S21ProfileEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "s21_profile"; }
    std::string hoverSummary() const override;
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

    // Replaces the table. Points are sorted ascending by frequency; a
    // duplicate frequency keeps the last gain written for it. dB values are
    // converted to linear magnitudes at set time. More than kMaxPoints
    // points is refused (previous table kept). Marks dirty on change.
    void setPoints(const std::vector<double> &freqs_Hz, const std::vector<double> &gains_dB);
    const std::vector<double> &pointsFreqs_Hz() const { return m_freqs; }
    const std::vector<double> &pointsGain_dB() const { return m_gains_dB; }
    static constexpr size_t kMaxPoints = 1024;
    // Sets the configured minimum noise figure in dB. Finite stored values
    // are preserved; the Inspector and component metadata bound user edits.
    void setNF_dB(double nf_dB);
    double nf_dB() const { return m_nf_dB; }

    // The S21 gain in dB at one frequency, as the pipeline applies it
    // (edge-held outside the band). 0.0 means "no table": readouts show a
    // table-less component as pass-through 0 dB, which the value already is.
    bool hasTable() const { return m_sparam_data.loaded(); }
    double gainAt_Hz(double freq_Hz) const;

  private:
    void applyToOutput(const Spectrum *in_ptr, Spectrum &out);

    std::vector<double> m_freqs;
    std::vector<double> m_gains_dB;
    SParameterData m_sparam_data;
    double m_nf_dB = 0.0;
};

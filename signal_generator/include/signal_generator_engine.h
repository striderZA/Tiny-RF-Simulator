#pragma once
#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "signal_node.h"

class SignalGeneratorEngine : public ComponentEngineBase {
  public:
    SignalGeneratorEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "generator"; }
    std::string hoverSummary() const override;

    void addTone(double freq_Hz, double power_dBm, double phase_deg = 0.0) {
        m_tones.push_back({freq_Hz, power_dBm, phase_deg});
        m_dirty = true;
    }
    void removeTone(size_t index) {
        if (index < m_tones.size()) {
            m_tones.erase(m_tones.begin() + static_cast<std::ptrdiff_t>(index));
            m_dirty = true;
        }
    }
    void updateTone(size_t index, double freq_Hz, double power_dBm, double phase_deg = 0.0) {
        if (index < m_tones.size()) {
            m_tones[index].freq_Hz = freq_Hz;
            m_tones[index].power_dBm = power_dBm;
            m_tones[index].phase_deg = phase_deg;
            m_dirty = true;
        }
    }
    const std::vector<Spectrum::Tone> &tones() const { return m_tones; }
    size_t toneCount() const { return m_tones.size(); }

    double fs_Hz() const { return m_fs_Hz; }
    void setFs_Hz(double fs) {
        if (fs != m_fs_Hz) {
            m_fs_Hz = fs;
            m_dirty = true;
        }
    }

    // Flat thermal floor the generator emits at every bin: k * noise_temperature_K. The default
    // 290 K is the standard reference; 0 K means a noiseless source. ENR is derived over 290 K.
    double noiseTemperatureK() const { return m_noise_temperature_K; }
    void setNoiseTemperatureK(double kelvin) {
        const double clamped = kelvin > 0.0 ? kelvin : 0.0;
        if (clamped != m_noise_temperature_K) {
            m_noise_temperature_K = clamped;
            m_dirty = true;
        }
    }
    double noiseEnrDb() const;

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

  private:
    std::vector<Spectrum::Tone> m_tones;
    double m_fs_Hz = 0.0;
    double m_noise_temperature_K = T;

    void rebuildFrequencyGrid();
};

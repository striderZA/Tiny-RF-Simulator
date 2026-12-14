#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "s_parameter_file_state.h"
#include "signal_node.h"
#include "spectrum.h"
#include <memory>
#include <string>

class AttenuatorEngine : public ComponentEngineBase {
  public:
    // label defaults to "Attenuator"; a derived class passes its own
    // registry label_prefix so the canvas resolves the right NodeKind.
    AttenuatorEngine(int id, NodeGraphEngine &graph, std::string_view label = "Attenuator");

    std::string_view type_name() const override { return "attenuator"; }
    std::string hoverSummary() const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;

    void setAttenuation(double dB);
    double attenuation() const { return m_atten_dB; }

    void setSParamMode(bool enabled);
    bool sparamMode() const override { return m_sparam_mode; }

    void setSParamFilepath(const std::string &path);
    bool sparamLoaded() const { return m_sparam_data.loaded(); }
    const std::string &sparamFilepath() const override { return m_sparam_filepath; }
    const SParameterData &sparamData() const { return m_sparam_data; }
    const SParameterData *sparamDataPtr() const override {
        return m_sparam_data.loaded() ? &m_sparam_data : nullptr;
    }

  protected:
    // Two-port S21 pipeline shared by S-parameter mode and derived engines: writes
    // outputs[0] from the input with the S21 response of `data` (the file alone sets the
    // gain; no nominal attenuation is applied). Tones and phase follow S21, noise is
    // noise_in*|S21|^2 + kT(1-|S21|^2). Bumps the output generation. Callers own the
    // dirty/cache prologue (beginUpdate()).
    void applySParamS21(const SParameterData &data, const Spectrum *in_ptr);

  private:
    double m_atten_dB = 0.0;

    bool m_sparam_mode = false;
    std::string m_sparam_filepath;
    SParameterData m_sparam_data;
};

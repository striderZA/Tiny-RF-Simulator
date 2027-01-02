#pragma once

#include "component_engine_base.h"
#include "nonlinear_model.h"
#include "s_parameter_data.h"

// Shared switch configuration and selected-path DSP. Concrete engines own topology and routing.
class RFSwitchEngineBase : public ComponentEngineBase {
  public:
    void setActiveThrow(int index);
    int activeThrow() const { return m_active_throw; }
    void setInsertionLoss_dB(double dB);
    double insertionLoss_dB() const { return m_insertion_loss_dB; }
    void setIsolation_dB(double dB);
    double isolation_dB() const { return m_isolation_dB; }

    void setEnableNonlinear(bool enabled);
    bool enableNonlinear() const { return m_nonlinear.enabled(); }
    void setOIP3_dBm(double dBm);
    double oip3_dBm() const { return m_nonlinear.oip3_dBm(); }
    double effectiveOip3_dBm() const { return m_nonlinear.effectiveOip3_dBm(); }
    void setP1dB_dBm(double dBm);
    double p1db_dBm() const { return m_nonlinear.p1db_dBm(); }

    void setSParamMode(bool enabled);
    void setSParamFilepath(const std::string &path);
    bool sparamMode() const override { return m_sparam_mode; }
    bool sparamLoaded() const { return m_sparam_data.loaded(); }
    const std::string &sparamFilepath() const override { return m_sparam_filepath; }
    const SParameterData &sparamData() const { return m_sparam_data; }
    const SParameterData *sparamDataPtr() const override {
        return sparamLoaded() ? &m_sparam_data : nullptr;
    }
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &state) override;
    bool restoreFileBackedStateJson(const nlohmann::json &json) override;

    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &j) override;

    static constexpr double DEFAULT_INSERTION_LOSS_DB = 0.5;
    static constexpr double DEFAULT_ISOLATION_DB = 40.0;
    static constexpr double MAX_INSERTION_LOSS_DB = 60.0;
    static constexpr double MAX_ISOLATION_DB = 120.0;
    static constexpr double MIN_NONLINEAR_DBM = PassiveNonlinearity::MIN_NONLINEAR_DBM;
    static constexpr double MAX_NONLINEAR_DBM = PassiveNonlinearity::MAX_NONLINEAR_DBM;
    static constexpr double DEFAULT_NONLINEAR_DBM = PassiveNonlinearity::DEFAULT_NONLINEAR_DBM;

  protected:
    using ComponentEngineBase::ComponentEngineBase;

    void updateFanout(const Spectrum *input, bool zero_tiny_grid);
    // A negative index means the selected path uses ideal insertion loss.
    int selectedSparamIndex() const;
    double selectedPowerGain(int param, double freq_Hz, double ideal_gain) const;
    void transferSelectedTone(Spectrum::Tone &tone, int param) const;
    void transferSelectedPhase(const Spectrum *input, Spectrum &out, int param) const;
    void applyNonlinearity(Spectrum &out, size_t selected_count) const;

    int m_active_throw = 0;
    double m_insertion_loss_dB = DEFAULT_INSERTION_LOSS_DB;
    double m_isolation_dB = DEFAULT_ISOLATION_DB;

  private:
    int throwCount() const;

    PassiveNonlinearity m_nonlinear;
    std::string m_sparam_filepath;
    SParameterData m_sparam_data;
    bool m_sparam_mode = false;
};

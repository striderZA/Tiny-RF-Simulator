#pragma once

#include "amp_file.h"
#include "ampf_file.h"
#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "s_parameter_data.h"
#include "s_parameter_file_state.h"
#include "signal_node.h"
#include <algorithm>
#include <optional>
#include <string>

// Third-order intercept at one frequency and whether the file data covers it. oip3_dBm is the
// value the simulation applies. When covered is false, reason says why the data does not.
struct AmplifierInterceptAt {
    double oip3_dBm = 0.0;
    bool covered = true;
    std::string reason;
};

// Second-order output intercept at one frequency, with the same coverage rule as OIP3. The scalar
// OIP2 is the fallback, so a value always exists; `covered` says whether the selected amp-f block
// supplied it at this frequency.
struct AmplifierIntercept2At {
    double oip2_dBm = 0.0;
    bool covered = true;
    std::string reason;
};

class AmplifierEngine : public ComponentEngineBase {
  public:
    AmplifierEngine(int id, NodeGraphEngine &graph);
    std::string_view type_name() const override { return "amplifier"; }
    std::string hoverSummary() const override;

    void setGain_dB(double g) {
        if (g != m_gain_dB) {
            m_gain_dB = g;
            m_dirty = true;
        }
    }
    void setNF_dB(double nf) {
        double clamped = std::max(0.0, nf);
        if (clamped != m_nf_dB) {
            m_nf_dB = clamped;
            m_dirty = true;
        }
    }
    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;
    bool restoreFileBackedStateJson(const nlohmann::json &) override;

    double gain_dB() const { return m_gain_dB; }
    double nf_dB() const { return m_nf_dB; }
    bool enableNonlinear() const { return m_nonlinear.enabled(); }
    double oip2_dBm() const { return m_nonlinear.oip2_dBm(); }
    double oip3_dBm() const { return m_nonlinear.oip3_dBm(); }
    double p1db_dBm() const { return m_nonlinear.p1db_dBm(); }
    double am_pm_deg_per_dB() const { return m_nonlinear.am_pm_deg_per_dB(); }

    void setEnableNonlinear(bool en) {
        if (en != m_nonlinear.enabled()) {
            m_nonlinear.setEnabled(en);
            m_dirty = true;
        }
    }
    void setOIP2_dBm(double oip2) {
        m_nonlinear.setOIP2_dBm(std::max(-30.0, oip2));
        if (m_nonlinear.enabled())
            m_dirty = true;
    }
    void setOIP3_dBm(double oip3) {
        m_nonlinear.setOIP3_dBm(std::max(-30.0, oip3));
        if (m_nonlinear.enabled())
            m_dirty = true;
    }
    void setP1dB_dBm(double p1db) {
        m_nonlinear.setP1dB_dBm(std::max(-30.0, p1db));
        if (m_nonlinear.enabled())
            m_dirty = true;
    }
    void setAmPm_deg_per_dB(double deg_per_dB) {
        const double clamped = std::clamp(deg_per_dB, -NonlinearModel::kMaxAbsAmPm_deg_per_dB,
                                          NonlinearModel::kMaxAbsAmPm_deg_per_dB);
        if (clamped != m_nonlinear.am_pm_deg_per_dB()) {
            m_nonlinear.setAmPm_deg_per_dB(clamped);
            if (m_nonlinear.enabled())
                m_dirty = true;
        }
    }

    // S-parameter mode
    void setSParamFilepath(const std::string &path);
    bool sparamMode() const override { return m_sparam_mode; }
    void setSParamMode(bool en) {
        m_sparam_mode = en && (!m_sparam_data.loaded() || m_sparam_data.numPorts() >= 2);
        m_dirty = true;
    }
    bool sparamLoaded() const { return m_sparam_data.loaded(); }
    const std::string &sparamFilepath() const override { return m_sparam_filepath; }
    const SParameterData &sparamData() const { return m_sparam_data; }
    const SParameterData *sparamDataPtr() const override {
        return m_sparam_data.loaded() ? &m_sparam_data : nullptr;
    }

    // AMP intercept file (MathWorks AMP, IIP3/OIP3 sections). While a file is loaded, its
    // curves replace the scalar OIP3, unless an amp-f block is active. A file that fails to load
    // keeps its path and error, and the scalar OIP3 applies.
    void setAmpFilepath(const std::string &path);
    const std::string &ampFilepath() const { return m_amp_filepath; }
    bool ampLoaded() const { return m_amp.has_value(); }
    const AmpFile *ampData() const { return m_amp ? &*m_amp : nullptr; }
    const std::string &ampError() const { return m_amp_error; }

    // amp-f v1 file: per-frequency OIP2, OIP3, and OP1dB for the block whose VAR and COND values
    // match the selection. While a block is active, its curves replace the legacy AMP file's
    // intercepts. A frequency with no finite value uses the scalar. A file that fails to load,
    // or a selection that does not resolve to one block, keeps its path and error, and no block
    // is active. Then OIP3 comes from the legacy AMP file if one is loaded, and otherwise from
    // the scalar. OIP2 comes from the scalar.
    void setAmpfFilepath(const std::string &path);
    const std::string &ampfFilepath() const { return m_ampf_filepath; }
    bool ampfLoaded() const { return m_ampf.has_value(); }
    const AmpfFile *ampfData() const { return m_ampf ? &*m_ampf : nullptr; }
    const std::string &ampfError() const { return m_ampf_error; }
    // Exact VAR and COND values that pick one block. An empty selection matches a file with
    // one block. Setting a non-empty selection replaces any active temperature or supply
    // condition fields, because the block identity is the full selection.
    void setAmpfSelection(const AmpfValues &wanted);
    const AmpfValues &ampfSelection() const { return m_ampf_selection; }
    bool ampfBlockSelected() const { return m_ampf_block >= 0; }
    // The active block selected by the condition fields and ampfSelection(), or nullptr.
    const AmpfBlock *activeAmpfBlock() const {
        return ampfBlockSelected() ? &m_ampf->blocks[static_cast<size_t>(m_ampf_block)] : nullptr;
    }

    // Optional operating conditions matched against amp-f block VAR/COND identities. A set
    // temperature matches the block's TEMP key (or temperature_C); a set supply matches VDD,
    // VCC, VEE, or vdd_V (the first of those keys present in the file). A condition adds one
    // entry to the exact VAR/COND selection; when no block matches, no block is active and
    // ampfError() says why. std::nullopt disables the field without discarding its stored
    // value; temperatureValue_C() and supplyValue_V() return that stored value.
    std::optional<double> temperature_C() const {
        return m_temperature_enabled ? std::optional<double>(m_temperature_C) : std::nullopt;
    }
    std::optional<double> supply_V() const {
        return m_supply_enabled ? std::optional<double>(m_supply_V) : std::nullopt;
    }
    double temperatureValue_C() const { return m_temperature_C; }
    double supplyValue_V() const { return m_supply_V; }
    void setTemperature_C(std::optional<double> temperature);
    void setSupply_V(std::optional<double> supply);
    // Enable or disable a condition without changing its stored value.
    void setTemperatureEnabled(bool enabled);
    void setSupplyEnabled(bool enabled);
    // Active condition fields as VAR/COND text ("TEMP=25 VDD=5"), empty when neither is set.
    std::string ampfConditionSummary() const;

    // OIP3 at freq_Hz through update()'s chain (amp-f block, AMP file, scalar), with the active
    // mode's small-signal gain. Independent of enableNonlinear().
    AmplifierInterceptAt oip3At_Hz(double freq_Hz) const;

    // OIP2 at freq_Hz through update()'s chain: the selected amp-f block's OIP2 or IIP2 plus gain,
    // else the scalar OIP2. Independent of enableNonlinear().
    AmplifierIntercept2At oip2At_Hz(double freq_Hz) const;

  private:
    double m_gain_dB = 0.0;
    double m_nf_dB = 0.0;
    NonlinearModel m_nonlinear;

    // S-parameter state
    SParameterData m_sparam_data;
    std::string m_sparam_filepath;
    bool m_sparam_mode = false;
    int m_sparam_fwd_idx = 0;
    const Spectrum *m_cached_sparam_input = nullptr;
    uint64_t m_cached_sparam_generation = 0;

    // AMP intercept state
    std::string m_amp_filepath;
    std::optional<AmpFile> m_amp;
    std::string m_amp_error;

    // amp-f intercept state
    std::string m_ampf_filepath;
    std::optional<AmpfFile> m_ampf;
    std::string m_ampf_error;
    AmpfValues m_ampf_selection;
    double m_temperature_C = 25.0;
    bool m_temperature_enabled = false;
    double m_supply_V = 5.0;
    bool m_supply_enabled = false;
    int m_ampf_block = -1; // index into m_ampf->blocks; -1 when no block is active

    void loadAmpFile(const std::string &path);
    void loadAmpfFile(const std::string &path);
    void resolveAmpfBlock();
    NonlinearModel::GainFn smallSignalGain() const;
    AmplifierInterceptAt interceptAt3(double freq_Hz, const NonlinearModel::GainFn &gain) const;
    AmplifierInterceptAt ampfInterceptAt(double freq_Hz, const NonlinearModel::GainFn &gain) const;
    NonlinearModel::Oip3Fn intercept3Function(const NonlinearModel::GainFn &gain) const;
    NonlinearModel::Oip2Fn intercept2Function(const NonlinearModel::GainFn &gain) const;
    NonlinearModel::Oip2Fn ampfOip2Function(const NonlinearModel::GainFn &gain) const;
};

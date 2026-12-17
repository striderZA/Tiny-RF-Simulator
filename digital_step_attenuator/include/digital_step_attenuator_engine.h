#pragma once

#include "attenuator_engine.h"
#include "nonlinear_model.h"
#include <map>

struct DsaTouchstoneAsset {
    std::string bytes;
    SParameterData data;
    static std::shared_ptr<const DsaTouchstoneAsset> parse(std::string original_bytes,
                                                           const std::string &label);
};

// Digital step attenuator, modeled on parts like the Mini-Circuits
// ZX76-31R5A-PN+: an integer control code selects attenuation in fixed
// steps on top of a zero-code reference insertion loss. The applied
// attenuation is
//   atten_dB = ref_loss_dB + code * step_dB,  code in [0, 2^bit_depth - 1].
// The attenuator's passive transfer is inherited:
// tones drop by atten_dB and each bin's noise is
//   noise_total = G*noise_in + k*T*(1 - G),  G = 10^(-atten_dB/10).
// A measured code replaces this nominal transfer with its own S21. Optional
// output-referred nonlinearity follows either transfer without changing noise.
//
// Defaults are the ZX76-31R5A-PN+ datasheet values: 6 bits, 0.5 dB step,
// 1.4 dB typ insertion loss at zero code (DC-1 GHz; 2.0 dB max, 1.9 dB typ
// at 1-2.4 GHz, 2.5 dB typ at 2.4-4 GHz).
class DigitalStepAttenuatorEngine : public AttenuatorEngine {
  public:
    DigitalStepAttenuatorEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "digital_step_attenuator"; }
    std::string hoverSummary() const override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &j) override;
    void update(double dt) override;
    std::shared_ptr<const FileBackedState> captureFileBackedState() const override;
    void restoreFileBackedState(const FileBackedState &) override;
    std::shared_ptr<const FileBackedState> pinnedFileState() const override { return m_states; }
    void setPinnedFileState(std::shared_ptr<const FileBackedState> state) override;
    bool sparamMode() const override { return m_states && !m_states->entries.empty(); }
    std::string unavailableTransferReason() const override;
    const SParameterData *sparamDataPtr() const override;
    const std::string &selectedSourcePath() const;

    // Explicit import/reload only. A failure leaves the previous revision active.
    std::string importMeasuredStates(const nlohmann::json &recipe, bool merge = false);
    bool removeMeasuredState(int code);

    using Asset = DsaTouchstoneAsset;
    struct StateTable final : FileBackedState, std::enable_shared_from_this<StateTable> {
        struct Entry {
            std::shared_ptr<const Asset> asset;
            std::string source;
        };
        std::map<int, Entry> entries;
    };

    void setBitDepth(int bits);
    int bitDepth() const { return m_bit_depth; }
    int maxCode() const;

    void setStepSize(double dB);
    double stepSize_dB() const { return m_step_dB; }

    void setRefInsertionLoss(double dB);
    double refInsertionLoss_dB() const { return m_ref_loss_dB; }

    void setCode(int code);
    int code() const { return m_code; }

    double totalAttenuation_dB() const;

    void setEnableNonlinear(bool enabled);
    bool enableNonlinear() const { return m_nonlinear.enabled(); }
    void setOIP3_dBm(double dBm);
    double oip3_dBm() const { return m_nonlinear.oip3_dBm(); }
    double effectiveOip3_dBm() const { return m_nonlinear.effectiveOip3_dBm(); }
    void setP1dB_dBm(double dBm);
    double p1db_dBm() const { return m_nonlinear.p1db_dBm(); }

    static constexpr int MAX_BIT_DEPTH = 16;
    static constexpr double MAX_STEP_DB = 20.0;
    static constexpr double MAX_REF_LOSS_DB = 30.0;

  private:
    const StateTable::Entry *selectedState() const;
    std::shared_ptr<const StateTable> m_states;
    // Pushes totalAttenuation_dB() into the attenuator base, which clamps
    // it into [0, 200] dB and marks the engine dirty.
    void applyAttenuation();

    int m_bit_depth = 6;
    double m_step_dB = 0.5;
    double m_ref_loss_dB = 1.4;
    int m_code = 0;
    PassiveNonlinearity m_nonlinear;
};

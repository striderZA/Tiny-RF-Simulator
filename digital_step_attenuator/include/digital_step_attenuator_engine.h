#pragma once

#include "attenuator_engine.h"
#include "s_parameter_data.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// One entry of the shared `sparam_states` contract: the measured 2-port
// Touchstone response for a control code. The file holds the full measured
// response, so neither the reference loss nor the nominal step attenuation is
// applied on top of it. Paths are resolved by the caller; the engine loads them as given.
struct DsaSParamState {
    int code = 0;
    std::string sparam_filepath;
};

// Response for the programmed code.
//   Ideal    - no mapping configured: the legacy passive model.
//   Active   - the code's file loaded as a 2-port response: its S21 drives the output.
//   Unmapped - a mapping exists but has no entry for this code.
//   Failed   - the code's entry has no path, failed to load, is not 2-port, or
//              shares its code with another entry.
// Unmapped and Failed fail closed: the output carries no tones and no noise.
enum class SparamStateStatus { Ideal, Active, Unmapped, Failed };

// Digital step attenuator, modeled on parts like the Mini-Circuits
// ZX76-31R5A-PN+: an integer control code selects attenuation in fixed
// steps on top of a zero-code reference insertion loss. The applied
// attenuation is
//   atten_dB = ref_loss_dB + code * step_dB,  code in [0, 2^bit_depth - 1].
// The DSP is the attenuator's own passive model, inherited unchanged:
// tones drop by atten_dB and each bin's noise is
//   noise_total = G*noise_in + k*T*(1 - G),  G = 10^(-atten_dB/10).
//
// With a per-state mapping (setSParamStates), an Active code's measured S21
// replaces the ideal model: tones and noise use |S21| exactly as the inherited
// two-port S-parameter pipeline does.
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
    void restoreFileBackedState(const FileBackedState &state) override;

    // Replaces the per-state mapping and loads every file now. An empty list
    // restores the ideal model. Duplicate codes make both entries Failed.
    void setSParamStates(const std::vector<DsaSParamState> &states);
    // code -> resolved path, in configured order (paths kept even when a file failed).
    std::vector<std::pair<int, std::string>> sparamStateFiles() const;
    // Status for the programmed code.
    SparamStateStatus sparamStateStatus() const;
    // One sentence per configured entry that failed, naming its code and path.
    std::vector<std::string> sparamStateErrors() const;
    // Loaded response for a configured code, or nullptr when the code is negative, unmapped, or
    // its entry failed. Independent of the programmed code; owned by the engine.
    const SParameterData *sparamStateData(int code) const;
    // Moves each configured entry's path through `retarget` (nullopt keeps it). Only the path
    // changes: loaded responses stay in memory and no file is read, so a source deleted or
    // changed since it loaded cannot alter what the engine computes.
    void retargetSParamStatePaths(
        const std::function<std::optional<std::string>(int, const std::string &)> &retarget);

    // The S21 file behind the programmed code, when that code is Active.
    const std::string &sparamFilepath() const override;
    const SParameterData *sparamDataPtr() const override;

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

    static constexpr int MAX_BIT_DEPTH = 16;
    static constexpr double MAX_STEP_DB = 20.0;
    static constexpr double MAX_REF_LOSS_DB = 30.0;

  private:
    // A configured entry after its file was read. `data` is set only when the
    // file loaded as a 2-port response; `error` is empty only when `data` is set.
    struct LoadedState {
        DsaSParamState entry;
        std::shared_ptr<const SParameterData> data;
        std::string error;
    };
    struct FileState;

    static LoadedState loadState(const DsaSParamState &entry);
    const LoadedState *findState(int code) const;

    // Pushes totalAttenuation_dB() into the attenuator base, which clamps
    // it into [0, 200] dB and marks the engine dirty.
    void applyAttenuation();

    int m_bit_depth = 6;
    double m_step_dB = 0.5;
    double m_ref_loss_dB = 1.4;
    int m_code = 0;
    std::vector<LoadedState> m_states;
};

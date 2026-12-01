#pragma once

#include "component_engine_base.h"
#include "node_graph_engine.h"
#include "pfb_filter_design.h"
#include "signal_node.h"
#include "spectrum.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
struct PFBChannel {
    int channel_index;
    double center_freq_Hz;
    // Channel support radius (Hz): Fs/M at every sampling ratio; bins and
    // tones within this radius are included.
    double bandwidth_Hz;
    // -3 dB width of the channel response (Hz): the channel bandwidth the readouts show.
    // Equals minus3dBWidth() x Fs/M; ENBW is compared with it.
    double bw3dB_Hz = 0.0;

    std::vector<int> bin_indices;
    std::vector<double> bin_weights;
    // Integrated channel noise power (W). NaN when the channel has fewer than two input bins.
    double noise_W = 0.0;
    // Continuous ENBW (Hz): channel width x int_{-1}^{1} |H|^2 dx. Independent of the input grid.
    double enbw_Hz = 0.0;
    std::vector<Spectrum::Tone> tones;
    // |H| of the channel response at each entry of tones, in the same order. OUT2
    // divides it back out so its tones read the level they had at the input.
    std::vector<double> tone_weights;
};

// Strongest passband tone of one channel relative to its integrated noise power (dB). Passband
// means |offset| <= Fs/(2M), edges included. Unavailable (nullopt) when the channel has no
// passband tone or no finite positive noise. The engine's active-channel SNR and the view model
// both use it.
std::optional<double> passbandSNRdB(const PFBChannel &channel);

struct PFBConfig {
    int M = 32;
    int K = 8;
    double Fs_Hz = 0.0;
    double beta = 8.0;
    int sampling_ratio = 1; // Output-rate multiplier only; never widens the channel.
};

class PFBChannelizerEngine : public ComponentEngineBase {
  public:
    PFBChannelizerEngine(int id, NodeGraphEngine &graph);

    std::string_view type_name() const override { return "pfb"; }
    std::string hoverSummary() const override;
    int outputPinId() const override { return outputPinId(0); }
    int outputPinId(int index) const override;
    int numOutputPins() const override { return 2; }

    void setChannelCount(int M);
    void setTapsPerBranch(int K);
    void setKaiserBeta(double beta);
    void setSamplingRatio(int ratio);
    void setActiveChannel(int ch);
    void setFs_Hz(double fs) {
        if (fs != m_cfg.Fs_Hz || m_fs_from_input) {
            m_cfg.Fs_Hz = fs;
            m_fs_from_input = false;
            m_dirty = true;
        }
    }

    int channelCount() const { return m_cfg.M; }
    int tapsPerBranch() const { return m_cfg.K; }
    double kaiserBeta() const { return m_cfg.beta; }
    int samplingRatio() const { return m_cfg.sampling_ratio; }
    int activeChannel() const { return m_active_channel; }
    const PfbFilterDesign &prototype() const { return m_design; }
    double fs_Hz() const { return m_cfg.Fs_Hz; }
    double outputFs_Hz() const {
        return m_cfg.Fs_Hz > 0.0 ? m_cfg.Fs_Hz * static_cast<double>(m_cfg.sampling_ratio) / m_cfg.M
                                 : 0.0;
    }
    const std::vector<PFBChannel> &channels() const { return m_channels; }

    // Strongest passband tone on the active channel relative to its integrated noise
    // power. Passband means |offset| <= Fs/(2M) (the nominal half channel, edges
    // included), so a neighbour's stopband leak never counts. Unavailable when the
    // channel has no passband tone or no finite noise.
    std::optional<double> computeActiveChannelSNRdB() const;

    double activeChannelCenter_Hz() const {
        return m_active_channel >= 0 && m_active_channel < static_cast<int>(m_channels.size())
                   ? m_channels[m_active_channel].center_freq_Hz
                   : 0.0;
    }
    double activeChannelBandwidth_Hz() const {
        return m_active_channel >= 0 && m_active_channel < static_cast<int>(m_channels.size())
                   ? m_channels[m_active_channel].bandwidth_Hz
                   : 0.0;
    }

    void update(double dt) override;
    nlohmann::json serialize() const override;
    void deserialize(const nlohmann::json &) override;

  private:
    struct ToneIndexSlot {
        double freq_Hz = 0.0;
        size_t output_index = 0;
        uint64_t generation = 0;
        bool occupied = false;
    };

    PFBConfig m_cfg;
    int m_active_channel = 0;
    std::vector<PFBChannel> m_channels;
    std::vector<double> m_cached_freqs;
    std::vector<int> m_overlap_counts;
    std::vector<char> m_covered_bins; // 1 where any channel's support includes the bin.
    std::vector<ToneIndexSlot> m_tone_index;
    size_t m_tone_index_mask = 0;
    uint64_t m_tone_index_generation = 0;
    double m_cached_Fs_Hz = 0;
    int m_cached_K = 0;
    double m_cached_beta = 0.0;
    bool m_fs_from_input = false;

    void recomputeChannels(const std::vector<double> &freqs);
    void prepareToneIndex(size_t expected_tones);
    ToneIndexSlot &toneIndexSlot(double freq_Hz);
    // Shared real prototype; rebuilt whenever M/K/beta change. The single
    // source of truth for channel weights (also used by the Filter Calculator).
    PfbFilterDesign m_design{32, 8, 8.0};
};

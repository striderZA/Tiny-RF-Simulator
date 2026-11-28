#include "pfb_channel_view.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace pfb_view {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Same passband rule as summarizeChannel() and passbandSNRdB(): |offset| <= half, edges included.
bool inPassband(double offset_Hz, double half_Hz) {
    return std::abs(offset_Hz) <= half_Hz * (1.0 + 1e-9);
}

} // namespace

SelectedChannel buildSelectedChannel(const PFBChannel &ch, int index, const Spectrum &input,
                                     const PfbFilterDesign &design, double occupancy_threshold_dB,
                                     YUnit unit) {
    SelectedChannel sel;
    if (input.frequencies.size() < 2)
        return sel;

    const double bin_Hz = std::abs(input.frequencies[1] - input.frequencies[0]);
    const double bw = ch.bandwidth_Hz;
    const double half_Hz = 0.5 * bw;

    sel.valid = true;
    sel.index = index;
    sel.summary = summarizeChannel(ch, occupancy_threshold_dB);
    sel.unit = unit;
    sel.bin_Hz = bin_Hz;
    sel.x = Axis{-bw, bw};
    sel.passband_half_Hz = half_Hz;

    // Trace: the input PSD through the channel's weights, so a bin reads psd * |H|^2.
    sel.trace.reserve(ch.bin_indices.size());
    for (std::size_t i = 0; i < ch.bin_indices.size(); ++i) {
        const int idx = ch.bin_indices[i];
        if (idx < 0 || idx >= static_cast<int>(input.frequencies.size()))
            continue;
        const double psd_in =
            idx < static_cast<int>(input.noise_total_W.size()) ? input.noise_total_W[idx] : 0.0;
        const double offset = input.frequencies[idx] - ch.center_freq_Hz;
        const double w = ch.bin_weights[i];
        sel.trace.push_back(
            {offset, psdToLevel(psd_in * w * w, bin_Hz, unit), inPassband(offset, half_Hz)});
    }

    // Tone stems: every channel tone, filtered power as stored by the engine.
    sel.stems.reserve(ch.tones.size());
    for (const auto &t : ch.tones) {
        if (!std::isfinite(t.power_dBm) || !std::isfinite(t.freq_Hz))
            continue;
        const double offset = t.freq_Hz - ch.center_freq_Hz;
        sel.stems.push_back({offset, toneToLevel(t.power_dBm, ch.enbw_Hz, unit), t.power_dBm,
                             inPassband(offset, half_Hz)});
    }

    // Reference: the channel's mean PSD (noise_W / ENBW, the |H|^2-weighted mean input PSD)
    // times |H|^2 across the support. Its integral over the channel is noise_W. With zero or no
    // usable noise there is no mean PSD to scale the shape, so the reference is unavailable (NaN)
    // rather than the floor.
    const double mean_psd = (std::isfinite(ch.noise_W) && ch.noise_W > 0.0 && ch.enbw_Hz > 0.0)
                                ? ch.noise_W / ch.enbw_Hz
                                : kNaN;
    sel.reference.resize(kReferencePoints);
    for (int k = 0; k < kReferencePoints; ++k) {
        const double offset =
            -bw + 2.0 * bw * static_cast<double>(k) / static_cast<double>(kReferencePoints - 1);
        const double h = design.responseAt(offset / bw);
        sel.reference[k] = {
            offset, std::isfinite(mean_psd) ? psdToLevel(mean_psd * h * h, bin_Hz, unit) : kNaN,
            inPassband(offset, half_Hz)};
    }

    sel.y = selectYRange(sel.trace, sel.reference, sel.stems);
    return sel;
}

PfbChannelView::PfbChannelView(double occupancy_threshold_dB, YUnit unit)
    : m_threshold_dB(occupancy_threshold_dB), m_unit(unit) {}

ViewKey PfbChannelView::keyFor(const PFBChannelizerEngine &engine, const Spectrum *input) {
    ViewKey key;
    key.engine_id = engine.id();
    key.channel_count = engine.channelCount();
    key.taps_per_branch = engine.tapsPerBranch();
    key.kaiser_beta = engine.kaiserBeta();
    key.fs_Hz = engine.fs_Hz();
    key.sampling_ratio = engine.samplingRatio();
    key.active_channel = engine.activeChannel();
    key.output_generation = engine.node().outputs[0].generation;
    if (input) {
        key.input_identity = input->identity.value;
        key.input_generation = input->generation;
    }
    return key;
}

bool PfbChannelView::refresh(const PFBChannelizerEngine &engine, const Spectrum *input) {
    // The engine rebuilds its channels in update(). Until it holds channels for the current channel
    // count, the view is not rebuilt and its key is not recorded: the next refresh after update()
    // builds it.
    if (input && engine.channels().size() != static_cast<std::size_t>(engine.channelCount())) {
        m_built = false;
        return false;
    }
    const ViewKey key = keyFor(engine, input);
    if (m_built && key == m_key)
        return false;

    m_built = true;
    m_key = key;
    ++m_reset_count;

    m_output_fs_Hz = engine.outputFs_Hz();
    if (!input || input->frequencies.size() < 2) {
        m_overview.clear();
        m_overview_y = YRange{};
        m_selected = SelectedChannel{};
        return true;
    }

    const auto &channels = engine.channels();
    summarizeOverview(channels, m_threshold_dB, m_overview);
    m_overview_y = selectOverviewRange(m_overview);

    const int active = engine.activeChannel();
    if (active >= 0 && active < static_cast<int>(channels.size()))
        m_selected = buildSelectedChannel(channels[active], active, *input, engine.prototype(),
                                          m_threshold_dB, m_unit);
    else
        m_selected = SelectedChannel{};
    return true;
}

} // namespace pfb_view

#include "pfb_channel_view.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace pfb_view {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// Same passband rule as passbandSNRdB(): |offset| <= half, edges included.
bool inPassband(double offset_Hz, double half_Hz) {
    return std::abs(offset_Hz) <= half_Hz * (1.0 + 1e-9);
}

} // namespace

double wattsToDbm(double watts) {
    if (std::isnan(watts))
        return kNaN;
    if (!(watts > 0.0))
        return kFloorDbm;
    return 10.0 * std::log10(watts / 1e-3);
}

double psdToLevel(double psd_W_per_Hz, double bin_Hz, YUnit unit) {
    const double dbm_per_Hz = wattsToDbm(psd_W_per_Hz);
    if (unit == YUnit::DbmPerHz)
        return dbm_per_Hz;
    if (!(bin_Hz > 0.0) || std::isnan(dbm_per_Hz))
        return kNaN;
    return dbm_per_Hz + 10.0 * std::log10(bin_Hz);
}

double toneToLevel(double tone_dBm, double enbw_Hz, YUnit unit) {
    if (unit == YUnit::DbmPerBin)
        return tone_dBm;
    if (!(enbw_Hz > 0.0))
        return kNaN;
    return tone_dBm - 10.0 * std::log10(enbw_Hz);
}

double Axis::fraction(double v) const { return hi > lo ? (v - lo) / (hi - lo) : 0.0; }

double Axis::clampedFraction(double v) const { return std::clamp(fraction(v), 0.0, 1.0); }

YRange selectYRange(const std::vector<TracePoint> &trace, const std::vector<TracePoint> &reference,
                    const std::vector<ToneStem> &stems) {
    double top = -kInf;         // highest finite value, any series
    double passband_low = kInf; // lowest finite passband trace or reference value
    double stem_low = kInf;     // lowest finite stem
    auto scan = [&](const std::vector<TracePoint> &points) {
        for (const auto &p : points) {
            if (!std::isfinite(p.level))
                continue;
            top = std::max(top, p.level);
            if (p.passband)
                passband_low = std::min(passband_low, p.level);
        }
    };
    scan(trace);
    scan(reference);
    for (const auto &s : stems) {
        if (!std::isfinite(s.level))
            continue;
        top = std::max(top, s.level);
        stem_low = std::min(stem_low, s.level);
    }

    YRange range;
    if (!std::isfinite(top))
        return range; // no finite data: the empty range, has_data false

    // The bottom follows the passband, not the skirts, and never drops below kYMaxSpanDb under
    // the top. A stem below that bound still extends the range, so every stem stays visible.
    double floor_level = top - kYMaxSpanDb;
    if (std::isfinite(passband_low))
        floor_level = std::max(passband_low, floor_level);
    double lo = std::min(floor_level, stem_low) - kYHeadroomDb;
    const double hi = top + kYHeadroomDb;
    if (hi - lo < kYMinSpanDb)
        lo = hi - kYMinSpanDb; // lowering lo keeps every stem inside

    range.axis = Axis{lo, hi};
    range.has_data = true;
    return range;
}

ChannelSummary summarizeChannel(const PFBChannel &ch, double occupancy_threshold_dB) {
    ChannelSummary s;
    s.index = ch.channel_index;
    s.center_Hz = ch.center_freq_Hz;
    s.nominal_bw_Hz = ch.bandwidth_Hz;
    s.enbw_Hz = ch.enbw_Hz;
    s.noise_dBm = wattsToDbm(ch.noise_W);

    // Power counts every filtered tone in the channel, stopband leaks included. With no usable
    // noise estimate (fewer than two input bins) the power is the tones alone, so a strong tone
    // still gets an overview bar; with no tone either, it stays unavailable.
    double tones_W = 0.0;
    double strongest_dBm = -kInf;
    const double half_Hz = 0.5 * ch.bandwidth_Hz;
    for (const auto &t : ch.tones) {
        if (!std::isfinite(t.power_dBm))
            continue;
        tones_W += 1e-3 * std::pow(10.0, t.power_dBm / 10.0);
        if (inPassband(t.freq_Hz - ch.center_freq_Hz, half_Hz))
            strongest_dBm = std::max(strongest_dBm, t.power_dBm);
    }
    if (std::isfinite(ch.noise_W))
        s.power_dBm = wattsToDbm(ch.noise_W + tones_W);
    else if (tones_W > 0.0)
        s.power_dBm = wattsToDbm(tones_W);
    else
        s.power_dBm = kNaN;
    s.strongest_passband_tone_dBm = std::isfinite(strongest_dBm) ? strongest_dBm : kNaN;

    // SNR and occupancy use the passband only (the shared rule in the engine). With zero noise
    // every passband tone is above the noise: the SNR is unbounded (+inf) and the channel is
    // occupied. A channel with no usable noise estimate (NaN) stays unavailable.
    const auto snr = passbandSNRdB(ch);
    if (snr) {
        s.snr_dB = *snr;
    } else if (ch.noise_W == 0.0 && std::isfinite(s.strongest_passband_tone_dBm)) {
        s.snr_dB = kInf;
    } else {
        s.snr_dB = kNaN;
    }
    s.occupied = s.snr_dB >= occupancy_threshold_dB;
    return s;
}

void summarizeOverview(const std::vector<PFBChannel> &channels, double occupancy_threshold_dB,
                       std::vector<ChannelSummary> &out) {
    out.resize(channels.size());
    for (std::size_t k = 0; k < channels.size(); ++k)
        out[k] = summarizeChannel(channels[k], occupancy_threshold_dB);
}

double OverviewLayout::barLeft(int k) const { return slotLeft(k) + 0.5 * gap_px; }

double OverviewLayout::barRight(int k) const { return slotLeft(k) + pitch_px - 0.5 * gap_px; }

OverviewLayout layoutOverview(int channel_count, double width_px, double min_pitch_px) {
    OverviewLayout layout;
    if (channel_count <= 0)
        return layout;
    const double fit_pitch = width_px / static_cast<double>(channel_count);
    layout.channel_count = channel_count;
    layout.scrolls = !(fit_pitch >= min_pitch_px);
    layout.pitch_px = layout.scrolls ? min_pitch_px : fit_pitch;
    layout.total_px = static_cast<double>(channel_count) * layout.pitch_px;
    layout.gap_px = std::min(kOverviewGapPx, 0.25 * layout.pitch_px);
    return layout;
}

int channelAtPixel(double x_px, const OverviewLayout &layout) {
    if (layout.channel_count <= 0 || !(layout.pitch_px > 0.0) || !(x_px >= 0.0) ||
        !(x_px < layout.total_px))
        return -1;
    const int k = static_cast<int>(std::floor(x_px / layout.pitch_px));
    return std::clamp(k, 0, layout.channel_count - 1);
}

double revealScrollPx(int channel, const OverviewLayout &layout, double view_px, double scroll_px) {
    const double max_scroll = std::max(0.0, layout.total_px - view_px);
    double scroll = scroll_px;
    if (channel >= 0 && channel < layout.channel_count) {
        const double left = layout.barLeft(channel);
        const double right = layout.barRight(channel);
        if (left < scroll)
            scroll = left;
        else if (right > scroll + view_px)
            scroll = right - view_px;
    }
    return std::clamp(scroll, 0.0, max_scroll);
}

YRange selectOverviewRange(const std::vector<ChannelSummary> &overview) {
    double top = -kInf;
    double low = kInf;
    for (const auto &s : overview) {
        if (!std::isfinite(s.power_dBm))
            continue;
        top = std::max(top, s.power_dBm);
        low = std::min(low, s.power_dBm);
    }

    YRange range;
    if (!std::isfinite(top))
        return range;

    // The baseline follows the lowest bar, but never sits more than kYMaxSpanDb below the top.
    const double floor_level = std::max(low, top - kYMaxSpanDb);
    double lo = floor_level - kYHeadroomDb;
    const double hi = top + kYHeadroomDb;
    if (hi - lo < kYMinSpanDb)
        lo = hi - kYMinSpanDb;

    range.axis = Axis{lo, hi};
    range.has_data = true;
    return range;
}

std::vector<double> evenTicks(const Axis &axis, int count) {
    std::vector<double> ticks;
    if (count <= 0)
        return ticks;
    if (count == 1) {
        ticks.push_back(axis.lo);
        return ticks;
    }
    ticks.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
        ticks.push_back(axis.lo + (axis.hi - axis.lo) * i / (count - 1));
    return ticks;
}

} // namespace pfb_view

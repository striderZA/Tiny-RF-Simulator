#pragma once

#include "pfb_channelizer_engine.h"
#include "pfb_filter_design.h"
#include "spectrum.h"
#include <cstddef>
#include <cstdint>
#include <vector>

// UI-free view model for the PFB channel views: unit conversion, the all-channel overview,
// the selected-channel spectrum with its y-range policy, and the reset key. Plain data in,
// plain data out; no ImGui, so the mapping, clipping, units, and reset rules are unit-tested.
namespace pfb_view {

// Level reported for a non-positive power (dBm). Finite, so ranges and plots stay well formed.
inline constexpr double kFloorDbm = -300.0;
// Default occupancy threshold: a channel is occupied when its passband SNR reaches this (dB).
inline constexpr double kDefaultOccupancyThresholdDb = 6.0;
// Samples of the |H| reference curve across the channel support, both edges included.
inline constexpr int kReferencePoints = 129;
// Y-range policy: headroom above and below the data, the widest span spent on passband data
// and skirts, and the narrowest span shown.
inline constexpr double kYHeadroomDb = 3.0;
inline constexpr double kYMaxSpanDb = 80.0;
inline constexpr double kYMinSpanDb = 10.0;
// Range of an empty view (no finite data).
inline constexpr double kYEmptyLowDb = -120.0;
inline constexpr double kYEmptyHighDb = 0.0;

// Unit of the selected-channel spectrum. DbmPerHz (default) is grid independent: the trace is the
// PSD, and a tone stem is its power spread over the channel's ENBW (P / ENBW), the density that
// integrates back to P over the ENBW. ENBW does not depend on the input grid, so neither does the
// stem. DbmPerBin: a stem is the tone power, and the trace is the PSD times the input bin width,
// which moves with the grid.
enum class YUnit { DbmPerHz, DbmPerBin };

// 10 log10(watts / 1 mW). kFloorDbm for watts <= 0; NaN stays NaN (unavailable).
double wattsToDbm(double watts);
// Level of a PSD (W/Hz) in the chosen unit. bin_Hz is the input bin width.
double psdToLevel(double psd_W_per_Hz, double bin_Hz, YUnit unit);
// Level of a tone of tone_dBm in the chosen unit: P/ENBW for DbmPerHz, P for DbmPerBin.
double toneToLevel(double tone_dBm, double enbw_Hz, YUnit unit);

// Linear axis. fraction() is unclamped; clampedFraction() clips to [0, 1] for drawing.
struct Axis {
    double lo = 0.0;
    double hi = 0.0;

    double fraction(double v) const;
    double clampedFraction(double v) const;
    bool contains(double v) const { return v >= lo && v <= hi; }
};

struct YRange {
    Axis axis{kYEmptyLowDb, kYEmptyHighDb};
    bool has_data = false;
};

// One trace sample or reference sample. offset_Hz is from the channel centre. NaN level is
// unavailable. passband is |offset| <= Fs/(2M), edges included.
struct TracePoint {
    double offset_Hz = 0.0;
    double level = 0.0;
    bool passband = false;
};

// One channel tone. level is in the view unit; tone_dBm is the channel's filtered tone power.
struct ToneStem {
    double offset_Hz = 0.0;
    double level = 0.0;
    double tone_dBm = 0.0;
    bool passband = false;
};

// Y-range policy. The range covers every finite trace, reference, and stem value, so every
// stem is inside it. The top is the highest finite value plus headroom. The bottom is the
// lowest passband value (trace or reference), but no lower than kYMaxSpanDb below the top,
// and never above the lowest stem. The span is at least kYMinSpanDb.
YRange selectYRange(const std::vector<TracePoint> &trace, const std::vector<TracePoint> &reference,
                    const std::vector<ToneStem> &stems);

// Per-channel readouts. Power is the integrated noise plus every filtered tone in the channel,
// including stopband leaks. SNR and occupancy use the passband only. Unavailable values are NaN.
struct ChannelSummary {
    int index = 0;
    double center_Hz = 0.0;
    double nominal_bw_Hz = 0.0; // Fs/M: the nominal passband width
    double enbw_Hz = 0.0;       // continuous ENBW of the channel (Hz), grid independent
    double noise_dBm = 0.0;     // ch.noise_W in dBm (NaN: no usable estimate)
    double power_dBm = 0.0; // noise + tones in dBm; tones alone when the noise is unavailable (NaN:
                            // no tone either)
    double strongest_passband_tone_dBm = 0.0; // NaN when no passband tone
    double snr_dB = 0.0;                      // passband SNR (NaN when unavailable)
    bool occupied = false;                    // snr_dB >= occupancy threshold
};

ChannelSummary summarizeChannel(const PFBChannel &ch,
                                double occupancy_threshold_dB = kDefaultOccupancyThresholdDb);

// Summarises every channel into out. out is resized to channels.size(); its capacity is reused,
// so a repeat call with the same channel count allocates nothing.
void summarizeOverview(const std::vector<PFBChannel> &channels, double occupancy_threshold_dB,
                       std::vector<ChannelSummary> &out);

// Overview layout: one bar slot per channel across the width. The slots fit the width when each can
// be at least the minimum pitch wide. Otherwise they keep the minimum pitch and the overview
// scrolls horizontally.
inline constexpr double kOverviewMinPitchPx = 6.0;
// Gap between neighbouring bars: at most kOverviewGapPx, and a quarter of the slot.
inline constexpr double kOverviewGapPx = 2.0;

struct OverviewLayout {
    int channel_count = 0;
    double pitch_px = 0.0; // slot width
    double total_px = 0.0; // content width: channel_count slots
    double gap_px = 0.0;   // space left between neighbouring bars
    bool scrolls = false;  // the slots do not fit the width at the minimum pitch

    double slotLeft(int k) const { return static_cast<double>(k) * pitch_px; }
    double barLeft(int k) const;
    double barRight(int k) const;
};

OverviewLayout layoutOverview(int channel_count, double width_px,
                              double min_pitch_px = kOverviewMinPitchPx);
// Channel whose slot holds x_px (content coordinates), or -1 outside the content.
int channelAtPixel(double x_px, const OverviewLayout &layout);
// Scroll position that keeps channel k's bar inside the viewport [scroll, scroll + view_px]: the
// given scroll when the bar is already visible, otherwise the nearer edge. Clamped to [0, total -
// view].
double revealScrollPx(int channel, const OverviewLayout &layout, double view_px, double scroll_px);
// Y range of the overview bars, covering every finite channel power.
YRange selectOverviewRange(const std::vector<ChannelSummary> &overview);
// count evenly spaced values across the axis, both ends included (1 gives lo, 0 gives none).
std::vector<double> evenTicks(const Axis &axis, int count);

// One channel's spectrum: x as offset from the channel centre over the support [-Fs/M, +Fs/M].
struct SelectedChannel {
    bool valid = false;
    int index = -1;
    ChannelSummary summary;
    YUnit unit = YUnit::DbmPerHz;
    double bin_Hz = 0.0;
    Axis x{0.0, 0.0};
    double passband_half_Hz = 0.0;
    std::vector<TracePoint> trace;     // filtered input PSD, one per channel input bin
    std::vector<TracePoint> reference; // P_mean * |H(offset)|^2 at kReferencePoints offsets
    std::vector<ToneStem> stems;       // every channel tone
    YRange y;
};

// Builds the selected channel from its data. design is the prototype the channel was built with.
// Requires input.frequencies to have at least two bins.
SelectedChannel buildSelectedChannel(const PFBChannel &ch, int index, const Spectrum &input,
                                     const PfbFilterDesign &design,
                                     double occupancy_threshold_dB = kDefaultOccupancyThresholdDb,
                                     YUnit unit = YUnit::DbmPerHz);

// Everything the view depends on. The model resets when any field changes.
struct ViewKey {
    int engine_id = -1;
    int channel_count = 0;
    int taps_per_branch = 0;
    double kaiser_beta = 0.0;
    double fs_Hz = 0.0;
    int sampling_ratio = 0;
    int active_channel = -1;
    uint64_t input_identity = 0; // 0 when there is no input
    uint64_t input_generation = 0;
    // The engine's output generation, bumped by every update() that recomputes the channel table
    // and outputs. A refresh after update() therefore always sees a changed key, even when the
    // configuration recorded by an earlier refresh already matched.
    uint64_t output_generation = 0;

    bool operator==(const ViewKey &) const = default;
};

// Cached view over one PFB engine. Call refresh() after the engine's update() each frame. While the
// engine still holds channels for a different channel count (refresh before update), refresh()
// returns false and leaves the view unchanged; the first refresh after update() rebuilds it.
class PfbChannelView {
  public:
    explicit PfbChannelView(double occupancy_threshold_dB = kDefaultOccupancyThresholdDb,
                            YUnit unit = YUnit::DbmPerHz);

    // Rebuilds only when the key changed (or on first use). Returns true when it reset.
    bool refresh(const PFBChannelizerEngine &engine, const Spectrum *input);

    static ViewKey keyFor(const PFBChannelizerEngine &engine, const Spectrum *input);

    const ViewKey &key() const { return m_key; }
    std::size_t resetCount() const { return m_reset_count; }
    const std::vector<ChannelSummary> &overview() const { return m_overview; }
    const SelectedChannel &selected() const { return m_selected; }
    // Y range of the overview bars (every finite channel power). Empty when there is no input.
    const YRange &overviewRange() const { return m_overview_y; }
    // Output rate of the channel grid, ratio * Fs / M (Hz).
    double outputFs_Hz() const { return m_output_fs_Hz; }

  private:
    double m_threshold_dB;
    YUnit m_unit;
    bool m_built = false;
    ViewKey m_key;
    std::size_t m_reset_count = 0;
    std::vector<ChannelSummary> m_overview;
    SelectedChannel m_selected;
    YRange m_overview_y;
    double m_output_fs_Hz = 0.0;
};

} // namespace pfb_view

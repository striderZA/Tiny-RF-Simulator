#pragma once

#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"
#include "spectrum.h"
#include <cmath>
#include <limits>

// Shared fixtures for the PFB channel view tests (test_pfb_channel_view*.cpp).
namespace pfb_view_test {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Flat PSD grid over [-Fs/2, +Fs/2], bins evenly spaced, so the bin width is Fs/(bins-1).
inline Spectrum makeInput(double fs_Hz, int bins, double psd_W_per_Hz) {
    Spectrum in;
    in.frequencies.resize(bins);
    for (int i = 0; i < bins; ++i)
        in.frequencies[i] = -fs_Hz / 2.0 + static_cast<double>(i) * fs_Hz / (bins - 1);
    in.noise_total_W.assign(in.frequencies.size(), psd_W_per_Hz);
    in.fs_Hz = fs_Hz;
    return in;
}

// Flat 1e-20 W/Hz PSD is -170 dBm/Hz; over one 1 MHz bin it is -110 dBm (the report's baseline).
inline constexpr double kFlatPsd = 1e-20;
inline constexpr double kFlatDbmPerHz = -170.0;

// Channel 16 centre for M=32 at 400 MHz: -Fs/2 + 16.5 * Fs/M.
inline constexpr double kCh16Centre_Hz = 6.25e6;

inline void runEngine(PFBChannelizerEngine &pfb, Spectrum &input) {
    pfb.node().inputs[0] = &input;
    pfb.update(0.0);
}

} // namespace pfb_view_test

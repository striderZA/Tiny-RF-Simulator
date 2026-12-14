#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "common.h"
#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"
#include "spectrum_analyzer_engine.h"
#include "spectrum_analyzer_widget.h"
#include "view_manager.h"

using Catch::Approx;

TEST_CASE("PFB channelizer tone routing", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.tones.push_back({6.25e6, -30.0, 0.0});
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &chs = pfb.channels();
    REQUIRE(chs.size() == 32);

    // M=32, Fs=400 MHz, channel_bw=12.5 MHz.
    // Channel 16 centre = -200 + 6.25 + 16*12.5 = 6.25 MHz
    REQUIRE(chs[16].center_freq_Hz == Approx(6.25e6).margin(1.0));
    REQUIRE(chs[16].tones.size() == 1);
    REQUIRE(chs[16].tones[0].power_dBm == Approx(-30.0).margin(1.0));

    // Tone at ch 16 centre should NOT appear in distant channels
    REQUIRE(chs[0].tones.size() == 0);

    // Switching active channel forwards the right tone
    pfb.setActiveChannel(16);
    pfb.update(0.0);
    const auto &out = pfb.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
}

TEST_CASE("PFB DC tone level follows the half-bin channel grid", "[pfb]") {
    // Centres sit at -Fs/2 + (k + 1/2)·Fs/M (docs/resources/pfb_channelizer_info.md,
    // "RF Simulator Contract"). Odd M puts DC on a centre (-30 dBm). Even M puts DC on
    // an edge shared by two channels, each at H(1/2) = -6.02 dB at the default K=8, beta=8
    // (-36.02 dBm).
    auto significantLevels = [](int M) {
        NodeGraphEngine graph;
        PFBChannelizerEngine pfb(0, graph);
        Spectrum in;
        in.frequencies.resize(401);
        for (int i = 0; i < 401; ++i)
            in.frequencies[i] = -200e6 + i * 1e6;
        in.tones.push_back({0.0, -30.0, 0.0});
        in.noise_total_W.assign(401, 1e-20);

        pfb.setFs_Hz(400e6);
        pfb.setChannelCount(M);
        pfb.node().inputs[0] = &in;
        pfb.update(0.0);

        // Neighbours at the edge of the channel window carry the tone at about -113 dBm.
        std::vector<std::pair<double, double>> levels;
        for (const auto &ch : pfb.channels())
            for (const auto &t : ch.tones)
                if (t.power_dBm > -60.0)
                    levels.emplace_back(ch.center_freq_Hz, t.power_dBm);
        return levels;
    };

    const auto odd = significantLevels(31);
    REQUIRE(odd.size() == 1);
    REQUIRE(std::abs(odd[0].first) < 0.5e6);
    REQUIRE(odd[0].second == Approx(-30.0).margin(0.05));

    const auto even = significantLevels(32);
    REQUIRE(even.size() == 2);
    for (const auto &[centre, power] : even) {
        REQUIRE(std::abs(std::abs(centre) - 6.25e6) < 1.0);
        REQUIRE(power == Approx(-36.02).margin(0.05));
    }
}

TEST_CASE("PFB channelizer noise distribution", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    for (const auto &ch : pfb.channels())
        REQUIRE(ch.noise_W > 0.0);
}

TEST_CASE("PFB channelizer no input produces empty output", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies = {};
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    REQUIRE(pfb.node().outputs[0].frequencies.empty());
    REQUIRE(pfb.node().outputs[0].tones.empty());
}

TEST_CASE("PFB channelizer critical sampling: boundary tone appears in both adjacent channels",
          "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(16);
    pfb.setFs_Hz(200e6);

    Spectrum in;
    in.frequencies.resize(201);
    for (int i = 0; i < 201; ++i)
        in.frequencies[i] = -100e6 + i * 1e6;
    // Critical sampling (ratio 1x, the default): the tone at 0 Hz sits exactly
    // on the boundary between ch 7 (-6.25 MHz) and ch 8 (6.25 MHz) — one
    // channel width from each centre — so both adjacent channels report it.
    in.tones.push_back({0.0, -30.0, 0.0});
    in.noise_total_W.assign(201, 1e-20);

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &ch7 = pfb.channels()[7];
    const auto &ch8 = pfb.channels()[8];

    // Both adjacent channels should see the tone (critical-sampling boundary overlap)
    REQUIRE(ch7.tones.size() == 1);
    REQUIRE(ch8.tones.size() == 1);

    // Both should be attenuated relative to centre frequency
    REQUIRE(ch7.tones[0].power_dBm < -30.0);
    REQUIRE(ch8.tones[0].power_dBm < -30.0);
}

TEST_CASE("PFB has two outputs with correct sizes", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    REQUIRE(pfb.node().outputs.size() == 2);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.tones.push_back({6.25e6, -30.0, 0.0});
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6);
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out_active = pfb.node().outputs[0];
    REQUIRE(!out_active.frequencies.empty());
    REQUIRE(out_active.frequencies.size() < in.frequencies.size());
    REQUIRE(out_active.tones.size() == 1);

    const auto &out_full = pfb.node().outputs[1];
    REQUIRE(out_full.frequencies.size() == in.frequencies.size());
    REQUIRE(out_full.tones.size() >= 1);
}

TEST_CASE("PFB active channel query methods", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setFs_Hz(400e6);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    double bw = pfb.activeChannelBandwidth_Hz();
    REQUIRE(bw == Approx(12.5e6).margin(0.001));

    double center = pfb.activeChannelCenter_Hz();
    REQUIRE(center == Approx(-193.75e6).margin(1.0));

    pfb.setActiveChannel(16);
    pfb.update(0.0);
    double center16 = pfb.activeChannelCenter_Hz();
    REQUIRE(center16 == Approx(6.25e6).margin(1.0));
}

TEST_CASE("PFB outputs[1] noise floor flatness at overlap boundaries", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(8);
    pfb.setFs_Hz(200e6);

    Spectrum in;
    const size_t n_bins = 401;
    in.frequencies.resize(n_bins);
    for (size_t i = 0; i < n_bins; ++i)
        in.frequencies[i] = -100e6 + static_cast<double>(i) * 0.5e6;
    in.noise_total_W.assign(n_bins, 1e-20);
    in.fs_Hz = 200e6;

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[1];
    REQUIRE(out.noise_W.size() == n_bins);

    double sum = 0.0;
    double min_val = out.noise_W[0];
    double max_val = out.noise_W[0];
    for (size_t i = 0; i < n_bins; ++i) {
        double v = out.noise_W[i];
        REQUIRE(v > 0.0);
        sum += v;
        if (v < min_val)
            min_val = v;
        if (v > max_val)
            max_val = v;
    }
    double mean = sum / static_cast<double>(n_bins);
    double ripple_pct = 100.0 * (max_val - min_val) / mean;

    // Corrected real prototype: edge-channel windows are truncated at the
    // band ends, leaving ~1.27% ripple (was < 1% under the old narrow model).
    REQUIRE(ripple_pct < 2.0);
}

TEST_CASE("PFB channelizer recomputes channels when M increases", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);

    // Start with M=32
    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);
    REQUIRE(pfb.channels().size() == 32);

    // Increase to M=128
    pfb.setChannelCount(128);
    pfb.setActiveChannel(100);
    pfb.update(0.0);

    // After fix: channels should be resized to 128
    REQUIRE(pfb.channels().size() == 128);
    // Channel 100 should have valid geometry
    REQUIRE(pfb.channels()[100].center_freq_Hz != 0.0);
    REQUIRE(pfb.channels()[100].bandwidth_Hz > 0.0);
    // Output should also be valid
    const auto &out = pfb.node().outputs[0];
    REQUIRE(out.tones.size() <= 1);
    REQUIRE(out.frequencies.size() > 0);
}

TEST_CASE("PFB channelizer recomputes bin weights when K changes", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    // Copy: a reference into channels() would alias the live vector and see
    // the recomputed weights regardless.
    const auto before = pfb.channels()[0].bin_weights;
    REQUIRE(!before.empty());

    // K enters the shared prototype (PfbFilterDesign::responseAt) through the
    // sinc argument and the Kaiser window support, so a K change must
    // re-derive the cached bin_weights that the noise path applies. Without
    // the fix the guard only watches the frequency
    // grid/Fs/M and the noise path keeps the old weights.
    pfb.setTapsPerBranch(16);
    pfb.update(0.0);

    const auto after = pfb.channels()[0].bin_weights;
    REQUIRE(after.size() == before.size());
    bool any_changed = false;
    for (size_t i = 0; i < before.size(); ++i) {
        if (after[i] != before[i]) {
            any_changed = true;
            break;
        }
    }
    REQUIRE(any_changed);
}

TEST_CASE("PFB channelizer recomputes bin weights when beta changes", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    // Copy: a reference into channels() would alias the live vector and see
    // the recomputed weights regardless.
    const auto before = pfb.channels()[0].bin_weights;
    REQUIRE(!before.empty());

    // beta shapes the Kaiser window in the shared prototype; a beta change must
    // also re-derive the cached bin_weights used by the noise path.
    pfb.setKaiserBeta(2.0);
    pfb.update(0.0);

    const auto after = pfb.channels()[0].bin_weights;
    REQUIRE(after.size() == before.size());
    bool any_changed = false;
    for (size_t i = 0; i < before.size(); ++i) {
        if (after[i] != before[i]) {
            any_changed = true;
            break;
        }
    }
    REQUIRE(any_changed);
}

TEST_CASE("PFB channelizer severed input clears both outputs and bumps generation", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);
    in.fs_Hz = 400e6;

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    auto &out0 = pfb.node().outputs[0];
    auto &out1 = pfb.node().outputs[1];
    REQUIRE(!out0.frequencies.empty());
    REQUIRE(!out1.frequencies.empty());
    const uint64_t gen0 = out0.generation;
    const uint64_t gen1 = out1.generation;

    // Sever the input (empty spectrum): both outputs must empty out and their
    // generations must advance so downstream (pointer, generation) caches
    // observe the change instead of serving stale full-band data.
    Spectrum empty;
    pfb.node().inputs[0] = &empty;
    pfb.update(0.0);

    REQUIRE(out0.frequencies.empty());
    REQUIRE(out0.tones.empty());
    REQUIRE(out0.noise_W.empty());
    REQUIRE(out0.noise_total_W.empty());
    REQUIRE(out1.frequencies.empty());
    REQUIRE(out1.tones.empty());
    REQUIRE(out1.noise_W.empty());
    REQUIRE(out1.noise_total_W.empty());
    REQUIRE(out0.generation > gen0);
    REQUIRE(out1.generation > gen1);
}

namespace {
Spectrum makeRelativeInput(double fs_Hz) {
    Spectrum input;
    input.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        input.frequencies[i] = -fs_Hz / 2.0 + static_cast<double>(i) * fs_Hz / 400.0;
    input.noise_total_W.assign(input.frequencies.size(), 1e-20);
    input.fs_Hz = fs_Hz;
    input.is_complex_baseband = true;
    return input;
}

double foldToChannel(double offset_Hz, double output_fs_Hz) {
    double folded = std::fmod(offset_Hz + output_fs_Hz / 2.0, output_fs_Hz);
    if (folded < 0.0)
        folded += output_fs_Hz;
    return folded - output_fs_Hz / 2.0;
}
} // namespace

TEST_CASE("PFB channel output grid is channel-relative and consistent with fs_Hz", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in = makeRelativeInput(400e6);
    in.tones.push_back({6.25e6, -30.0, 0.0}); // channel 16 centre
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[0];
    REQUIRE(out.fs_Hz == Approx(12.5e6));
    REQUIRE(out.frequencies.size() >= 2);

    // Ascending, uniformly spaced, centred on 0, and spanning exactly fs_Hz.
    const double df = out.frequencies[1] - out.frequencies[0];
    REQUIRE(df > 0.0);
    for (size_t i = 0; i < out.frequencies.size(); ++i) {
        if (i > 0)
            REQUIRE(out.frequencies[i] > out.frequencies[i - 1]);
        REQUIRE(std::abs(out.frequencies[i]) <= out.fs_Hz / 2.0 + 1e-6);
    }
    REQUIRE(static_cast<double>(out.frequencies.size()) * df == Approx(out.fs_Hz).epsilon(1e-9));
    double nearest_dc = std::abs(out.frequencies.front());
    for (double f : out.frequencies)
        nearest_dc = std::min(nearest_dc, std::abs(f));
    REQUIRE(nearest_dc <= df / 2.0 + 1e-6);

    // A tone at the channel centre is at 0 Hz offset.
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.0).margin(1e-6));
    REQUIRE(out.tones[0].power_dBm == Approx(-30.0).margin(1e-6));
    REQUIRE(out.is_complex_baseband);
}

TEST_CASE("PFB channel output folds an out-of-band channel tone to its alias", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in = makeRelativeInput(400e6);
    const double spacing = 12.5e6;
    const double centre = 6.25e6;
    in.tones.push_back({centre + 0.75 * spacing, -30.0, 0.0});
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    // +0.75 spacing is above the critical output Nyquist, so it folds to -0.25 spacing.
    REQUIRE(out.tones[0].freq_Hz == Approx(foldToChannel(0.75 * spacing, out.fs_Hz)).margin(1e-6));
    REQUIRE(out.tones[0].freq_Hz == Approx(-0.25 * spacing).margin(1e-6));

    // An in-band offset is unchanged.
    in.tones[0] = {centre + 0.25 * spacing, -30.0, 0.0};
    in.bumpGeneration();
    pfb.update(0.0);
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.25 * spacing).margin(1e-6));
}

TEST_CASE("PFB channel output bins conserve the channel's weighted noise power", "[pfb]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in = makeRelativeInput(400e6);
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &ch = pfb.channels().at(16);
    const auto &out = pfb.node().outputs[0];
    const double df_in = in.frequencies[1] - in.frequencies[0];
    const double df_out = out.frequencies[1] - out.frequencies[0];

    double channel_bin_power = 0.0;
    for (size_t i = 0; i < ch.bin_indices.size(); ++i) {
        const double psd = in.noise_total_W[static_cast<size_t>(ch.bin_indices[i])];
        channel_bin_power += psd * ch.bin_weights[i] * ch.bin_weights[i] * df_in;
    }
    double output_power = 0.0;
    for (double density : out.noise_total_W)
        output_power += density * df_out;

    REQUIRE(output_power == Approx(channel_bin_power).epsilon(1e-12));
    REQUIRE(output_power == Approx(ch.noise_W).epsilon(1e-6));
    REQUIRE(out.noise_total_W.size() == out.frequencies.size());
}

TEST_CASE("PFB 2x channel output doubles the bin count at the same spacing",
          "[pfb][sampling_ratio]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in = makeRelativeInput(400e6);
    in.tones.push_back({6.25e6, -30.0, 0.0});
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const size_t critical_bins = pfb.node().outputs[0].frequencies.size();
    const double critical_df =
        pfb.node().outputs[0].frequencies[1] - pfb.node().outputs[0].frequencies[0];
    REQUIRE(pfb.node().outputs[0].frequencies.size() == critical_bins);

    pfb.setSamplingRatio(2);
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[0];
    REQUIRE(out.fs_Hz == Approx(25e6));
    REQUIRE(out.frequencies.size() == 2 * critical_bins);
    REQUIRE(out.frequencies[1] - out.frequencies[0] == Approx(critical_df).epsilon(1e-9));
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.0).margin(1e-6));
    for (double f : out.frequencies)
        REQUIRE(std::abs(f) <= out.fs_Hz / 2.0 + 1e-6);
}

TEST_CASE("Spectrum analyzer displays a PFB channel output at its channel centre",
          "[pfb][spectrum_analyzer]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in = makeRelativeInput(400e6);
    in.tones.push_back({6.25e6, -30.0, 0.0}); // channel 16 centre
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    SpectrumAnalyzerEngine engine;
    ViewManager view;
    SpectrumAnalyzerWidget widget(engine, view);
    widget.setPFBs({&pfb});

    const Spectrum &raw = pfb.node().outputs[0];
    const double centre = pfb.activeChannelCenter_Hz();
    const Spectrum &display = widget.displaySpectrumForTest(raw);

    REQUIRE(&display != &raw);
    REQUIRE(display.frequencies.size() == raw.frequencies.size());
    for (size_t i = 0; i < raw.frequencies.size(); ++i)
        REQUIRE(display.frequencies[i] == Approx(raw.frequencies[i] + centre).margin(1e-9));

    REQUIRE(display.tones.size() == raw.tones.size());
    REQUIRE(display.tones[0].freq_Hz == Approx(centre).margin(1e-6));
    REQUIRE(display.tones[0].power_dBm == Approx(raw.tones[0].power_dBm).margin(1e-12));

    // An unchanged source and centre reuse the cached copy, generation included.
    const uint64_t cached_generation = display.generation;
    const Spectrum &again = widget.displaySpectrumForTest(raw);
    REQUIRE(again.generation == cached_generation);

    // The PFB full-band output and unrelated spectra keep their own axis.
    const Spectrum &raw_full = pfb.node().outputs[1];
    REQUIRE(&widget.displaySpectrumForTest(raw_full) == &raw_full);
    Spectrum unrelated;
    unrelated.frequencies = {-1e6, 0.0, 1e6};
    REQUIRE(&widget.displaySpectrumForTest(unrelated) == &unrelated);

    // A channel change moves the copy to the new centre and invalidates its token.
    pfb.setActiveChannel(17);
    pfb.update(0.0);
    const Spectrum &moved = widget.displaySpectrumForTest(raw);
    const double moved_centre = pfb.activeChannelCenter_Hz();
    REQUIRE(moved.generation != cached_generation);
    REQUIRE(moved.frequencies.front() ==
            Approx(raw.frequencies.front() + moved_centre).margin(1e-9));
    REQUIRE(moved.tones[0].freq_Hz == Approx(raw.tones[0].freq_Hz + moved_centre).margin(1e-6));

    pfb.node().inputs[0] = nullptr;
    pfb.update(0.0);
    widget.setPFBs({});
    REQUIRE(&widget.displaySpectrumForTest(raw) == &raw);

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);
    widget.setPFBs({&pfb});
    const auto &reconnected = widget.displaySpectrumForTest(raw);
    REQUIRE(&reconnected != &raw);
    REQUIRE_FALSE(reconnected.frequencies.empty());
    CHECK(reconnected.frequencies.front() ==
          Approx(raw.frequencies.front() + moved_centre).margin(1e-9));
    CHECK(&widget.displaySpectrumForTest(raw_full) == &raw_full);
}

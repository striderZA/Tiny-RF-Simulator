#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "node_graph_engine.h"
#include "pfb_channelizer_engine.h"
#include "pfb_coefficient_export.h"
#include "pfb_filter_design.h"
#include "power_meter_engine.h"

using Catch::Approx;

TEST_CASE("PfbFilterDesign taps length and symmetry", "[pfb_filter_design]") {
    PfbFilterDesign d(32, 8, 8.0);
    REQUIRE(d.tapCount() == 256);
    REQUIRE(d.channelCount() == 32);
    REQUIRE(d.tapsPerBranch() == 8);

    const auto &taps = d.taps();
    // Kaiser windowed-sinc is symmetric about (N-1)/2 -> linear phase.
    for (int i = 0; i < 256; ++i)
        REQUIRE(taps[i] == Approx(taps[255 - i]).margin(1e-12));

    // DC normalization: h[n] sums to exactly 1 (H(0) = 1).
    double sum = 0.0;
    for (double v : taps) {
        sum += v;
        REQUIRE(std::isfinite(v));
    }
    REQUIRE(sum == Approx(1.0).margin(1e-9));
}

TEST_CASE("PfbFilterDesign constructor clamps parameters", "[pfb_filter_design]") {
    PfbFilterDesign d(1, 0, -5.0);   // below engine minima
    REQUIRE(d.channelCount() == 2);  // M clamp floor
    REQUIRE(d.tapsPerBranch() == 1); // K clamp floor
    REQUIRE(d.beta() == 0.0);
    PfbFilterDesign e(9999, 99, 99.0);
    REQUIRE(e.channelCount() == 2048);
    REQUIRE(e.tapsPerBranch() == 64);
    REQUIRE(e.beta() == 20.0);
}

TEST_CASE("PfbFilterDesign response: normalization and symmetry", "[pfb_filter_design]") {
    PfbFilterDesign d(32, 8, 8.0);
    REQUIRE(d.responseAt(0.0) == Approx(1.0).margin(1e-9));
    REQUIRE(d.responseAt(0.3) == Approx(d.responseAt(-0.3)).margin(1e-9));
    REQUIRE(d.responseAt(1.2) == Approx(d.responseAt(-1.2)).margin(1e-9));
}

TEST_CASE("PfbFilterDesign response: band edge and adjacent center", "[pfb_filter_design]") {
    auto db = [](double v) { return 20.0 * std::log10(v); };

    PfbFilterDesign a(32, 8, 8.0);
    REQUIRE(db(a.responseAt(0.5)) == Approx(-6.02).margin(0.2)); // band edge
    REQUIRE(db(a.responseAt(1.0)) < -40.0);                      // adjacent center

    PfbFilterDesign b(32, 16, 12.0);
    REQUIRE(db(b.responseAt(1.0)) < -100.0); // deeper stopband
}

TEST_CASE("PfbFilterMetrics reference configs", "[pfb_filter_design]") {
    auto m = computePfbMetrics(PfbFilterDesign(32, 8, 8.0));
    REQUIRE(m.passband_halfwidth_ch > 0.30);
    REQUIRE(m.passband_halfwidth_ch < 0.49);
    REQUIRE(m.edge_loss_db == Approx(-6.0).margin(1.0));
    REQUIRE(m.adjacent_rejection_db < -40.0);
    REQUIRE(m.far_floor_db < -40.0);
    REQUIRE(m.total_taps == 256);
    REQUIRE(m.flat_noise_tilt_db > -1.5);
    REQUIRE(m.flat_noise_tilt_db < -0.1);

    // Deeper stopband with more taps/branch and a stronger window.
    auto m2 = computePfbMetrics(PfbFilterDesign(32, 16, 12.0));
    REQUIRE(m2.adjacent_rejection_db < -100.0);
}

TEST_CASE("PfbFilterMetrics verdict covers the far alias band", "[pfb_filter_design]") {
    // Regression (issue #290): the verdict must not rest on H(1.0) alone.
    // K=16, beta=8 gives H(1.0) = -109.9 dB but a far floor of -93.3 dB over
    // [1.0, 1.5]; a 100 dB target must not read as Meets.
    auto m = computePfbMetrics(PfbFilterDesign(32, 16, 8.0));
    REQUIRE(m.adjacent_rejection_db == Approx(-109.9).margin(0.2));
    REQUIRE(m.far_floor_db == Approx(-93.3).margin(0.2));
    REQUIRE(compareRejection(m.far_floor_db, 100.0) != RejectionStatus::Meets);
    REQUIRE(!pfbGuidanceText(PfbFilterDesign(32, 16, 8.0), m, 100.0, PfbRecommendation{}).empty());
}

TEST_CASE("PfbFilterMetrics far floor is the alias-band peak, not a grid sample",
          "[pfb_filter_design]") {
    // Regression (issue #290 review): a 0.01-step scan understated the far-band peak by up to
    // 1.8 dB, so K=32, beta=8 at 100 dB read Meets while the true peak is -99.98 dB.
    // Reference: a 0.0002-step brute-force maximum over [1.0, 1.5].
    const std::pair<int, double> configs[] = {{32, 8.0}, {48, 10.0}, {16, 8.0}, {4, 4.0}};
    for (const auto &[K, beta] : configs) {
        const PfbFilterDesign d(32, K, beta);
        double fine_db = -1e300;
        for (int i = 0; i <= 2500; ++i)
            fine_db = std::max(fine_db, 20.0 * std::log10(d.responseAt(1.0 + 0.0002 * i)));
        const double far_db = computePfbMetrics(d).far_floor_db;
        REQUIRE(far_db == Approx(fine_db).margin(0.01));
    }
    auto m = computePfbMetrics(PfbFilterDesign(32, 32, 8.0));
    REQUIRE(m.far_floor_db == Approx(-99.98).margin(0.02));
    REQUIRE(compareRejection(m.far_floor_db, 100.0) == RejectionStatus::Within10Db);
}

TEST_CASE("PfbFilterMetrics rejection comparison and guidance", "[pfb_filter_design]") {
    PfbFilterDesign d(32, 8, 8.0);
    auto m = computePfbMetrics(d);
    const double achieved = -m.far_floor_db; // positive magnitude

    REQUIRE(compareRejection(m.far_floor_db, achieved) == RejectionStatus::Meets);
    REQUIRE(pfbGuidanceText(d, m, achieved, PfbRecommendation{}).empty());

    // A much harder target must produce a non-empty hint.
    REQUIRE(compareRejection(m.far_floor_db, 140.0) == RejectionStatus::Misses);
    const PfbRecommendation rec = pfbRecommend(d, m);
    REQUIRE(!pfbGuidanceText(d, m, 140.0, rec).empty());

    // Issue #289: at K=8, beta=8 the hint must not send the user to a beta that
    // lowers the far-floor rejection (beta=20 puts H(1) at -55.9 dB against -83.2 dB).
    // The single suggested change must lower the far floor, and its beta must be the
    // best of the checked values 0, 4, ..., 20 at K=8.
    auto far_db = [](const PfbFilterDesign &x) { return computePfbMetrics(x).far_floor_db; };
    REQUIRE(rec.searched);
    REQUIRE(rec.beta.has_value());
    REQUIRE(!rec.taps_per_branch.has_value());
    const double suggested_db = far_db(PfbFilterDesign(32, 8, *rec.beta));
    REQUIRE(suggested_db < m.far_floor_db);
    for (int b = 0; b <= 20; b += 4)
        REQUIRE(far_db(PfbFilterDesign(32, 8, b)) >= suggested_db - 1e-9);
    REQUIRE(pfbGuidanceText(d, m, 140.0, rec).find("beta (8.0 -> 12.0)") != std::string::npos);

    // A target 6 dB above achieved is Within10Db.
    REQUIRE(compareRejection(m.far_floor_db, achieved + 6.0) == RejectionStatus::Within10Db);

    // Exact lower boundary: achieved == target_db - 10 is still Within10Db.
    REQUIRE(compareRejection(m.far_floor_db, achieved + 10.0) == RejectionStatus::Within10Db);
}

TEST_CASE("PFB guidance never suggests a change that worsens far-floor rejection",
          "[pfb_filter_design]") {
    // Sweep: any single change shown must lower the far-floor rejection when applied alone,
    // and the text must say "None of the checked" exactly when nothing is shown. The text
    // never claims that larger K values fail, since only the checked candidates were evaluated.
    auto far_db = [](const PfbFilterDesign &x) { return computePfbMetrics(x).far_floor_db; };
    for (int M : {4, 8, 32})
        for (int K = 1; K <= 16; ++K)
            for (double beta : {0.0, 8.0, 9.0, 20.0}) {
                const PfbFilterDesign d(M, K, beta);
                const auto m = computePfbMetrics(d);
                const auto rec = pfbRecommend(d, m);
                const std::string text = pfbGuidanceText(d, m, 140.0, rec);
                if (compareRejection(m.far_floor_db, 140.0) == RejectionStatus::Meets) {
                    REQUIRE(text.empty()); // target met: no hint at all
                    continue;
                }
                REQUIRE(rec.searched);
                REQUIRE(!(rec.taps_per_branch.has_value() && rec.beta.has_value()));
                if (rec.taps_per_branch.has_value()) {
                    REQUIRE(far_db(PfbFilterDesign(M, *rec.taps_per_branch, beta)) <
                            m.far_floor_db);
                } else if (rec.beta.has_value()) {
                    REQUIRE(far_db(PfbFilterDesign(M, K, *rec.beta)) < m.far_floor_db);
                } else {
                    REQUIRE(text.find("None of the checked") != std::string::npos);
                }
                REQUIRE(text.find("No larger") == std::string::npos);
            }
}

TEST_CASE("PFB guidance clamps K suggestion to the slider maximum", "[pfb_filter_design]") {
    // K=64 is the slider maximum: no "more K" suggestion, and the text never says "more".
    PfbFilterDesign top(32, 64, 0.0);
    auto m = computePfbMetrics(top);
    REQUIRE(compareRejection(m.far_floor_db, 140.0) == RejectionStatus::Misses);
    const PfbRecommendation rec = pfbRecommend(top, m);
    REQUIRE(!rec.taps_per_branch.has_value());
    const std::string hint = pfbGuidanceText(top, m, 140.0, rec);
    REQUIRE(!hint.empty());
    REQUIRE(hint.find("more") == std::string::npos);
}
TEST_CASE("PFB engine tiles flat noise (regression vs narrow model)", "[pfb_filter_design]") {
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

    const auto &out = pfb.node().outputs[1];
    REQUIRE(out.noise_W.size() == in.frequencies.size());
    double sum = 0.0;
    for (double v : out.noise_W)
        sum += v;
    const double mean = sum / out.noise_W.size();
    // Corrected prototype tiles to within ~1 dB of the input PSD.
    // The old narrow model produced ~0.12 * 1e-20 and fails this bound.
    REQUIRE(mean > 0.5e-20);
    REQUIRE(mean < 1.5e-20);
}
namespace {
constexpr double kBoltzmannT_W_per_Hz = 1.380649e-23 * 290.0;

// Continuous ENBW in Hz: D * int_{-1}^{1} |H(x)|^2 dx, with D the channel width.
double continuousEnbwHz(const PfbFilterDesign &design, double channel_bw_Hz) {
    constexpr int steps = 8000;
    double acc = 0.0;
    for (int i = 0; i < steps; ++i) {
        const double h = design.responseAt(-1.0 + (i + 0.5) * 2.0 / steps);
        acc += h * h;
    }
    return channel_bw_Hz * acc * 2.0 / steps;
}

// 10 MHz input grid spanning -500..+500 MHz (101 bins), flat kT noise.
void loadTenMhzKtGrid(Spectrum &in) {
    for (int i = 0; i <= 100; ++i)
        in.frequencies.push_back(-500e6 + i * 10e6);
    in.noise_total_W.assign(in.frequencies.size(), kBoltzmannT_W_per_Hz);
}
} // namespace

TEST_CASE("PFB channel ENBW matches continuous noise integration at every ratio",
          "[pfb_filter_design][enbw]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    constexpr double input_psd_W_per_Hz = 1e-20;
    in.noise_total_W.assign(in.frequencies.size(), input_psd_W_per_Hz);

    pfb.setFs_Hz(400e6);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &critical = pfb.channels().at(16);
    const double expected_enbw_Hz = continuousEnbwHz(PfbFilterDesign(32, 8, 8.0), 400e6 / 32.0);
    REQUIRE(critical.enbw_Hz == Approx(expected_enbw_Hz).epsilon(1e-3));
    REQUIRE(critical.noise_W == Approx(input_psd_W_per_Hz * critical.enbw_Hz).epsilon(1e-12));
    const double critical_enbw_Hz = critical.enbw_Hz;

    pfb.setSamplingRatio(2);
    pfb.update(0.0);
    const auto &oversampled = pfb.channels().at(16);
    REQUIRE(oversampled.enbw_Hz == Approx(critical_enbw_Hz).epsilon(1e-12));
    REQUIRE(oversampled.noise_W == Approx(input_psd_W_per_Hz * critical_enbw_Hz).epsilon(1e-12));
}

TEST_CASE("PFB channel ENBW is grid-independent at M=64 on a 10 MHz grid",
          "[pfb_filter_design][enbw][grid]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    loadTenMhzKtGrid(in);
    pfb.setFs_Hz(1e9);
    pfb.setChannelCount(64);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const double expected_enbw_Hz = continuousEnbwHz(PfbFilterDesign(64, 8, 8.0), 1e9 / 64.0);
    REQUIRE(pfb.channels().size() == 64);
    for (const auto &ch : pfb.channels())
        REQUIRE(ch.enbw_Hz == Approx(expected_enbw_Hz).epsilon(0.01));
}

TEST_CASE("PFB centre-channel noise at M=128 on a 10 MHz grid tracks kT*Fs/M",
          "[pfb_filter_design][enbw][grid]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    loadTenMhzKtGrid(in);
    pfb.setFs_Hz(1e9);
    pfb.setChannelCount(128);
    pfb.setActiveChannel(64);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &active = pfb.channels().at(64);
    const double ideal_dBm = 10.0 * std::log10(kBoltzmannT_W_per_Hz * 1e9 / 128.0) + 30.0;
    REQUIRE(active.noise_W > 0.0);
    REQUIRE(10.0 * std::log10(active.noise_W) + 30.0 == Approx(ideal_dBm).margin(1.0));
}

TEST_CASE("PFB M=256 channel readout is finite only when PowerMeter accepts it",
          "[pfb_filter_design][enbw][grid]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    Spectrum in;
    loadTenMhzKtGrid(in);
    pfb.setFs_Hz(1e9);
    pfb.setChannelCount(256);
    pfb.setActiveChannel(128);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const double noise_W = pfb.channels().at(128).noise_W;
    const bool readout_finite = std::isfinite(noise_W) && noise_W > 0.0;
    const PowerMeasurement pm = PowerMeterEngine{}.measure(&pfb.node().outputs[0]);
    REQUIRE(readout_finite == pm.valid);

    // Full-band output must not silently read zero: where no channel has a usable
    // estimate, every bin is unavailable (NaN) and PowerMeter rejects the spectrum.
    const auto &full_band = pfb.node().outputs[1];
    REQUIRE(full_band.noise_total_W.size() == in.frequencies.size());
    for (double density : full_band.noise_total_W)
        REQUIRE(std::isnan(density));
    REQUIRE_FALSE(PowerMeterEngine{}.measure(&full_band).valid);
}

TEST_CASE("PFB engine tone weights match the shared prototype", "[pfb_filter_design]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph); // defaults M=32, K=8, beta=8

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);

    pfb.setFs_Hz(400e6); // channel_bw = 12.5 MHz; ch16 center = 6.25 MHz
    in.tones.push_back({6.25e6, -30.0, 0.0});
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &chs = pfb.channels();
    // Center tone passes at unity gain...
    REQUIRE(chs[16].tones.size() == 1);
    REQUIRE(chs[16].tones[0].power_dBm == Approx(-30.0).margin(0.5));
    // ...and leaks into the adjacent channels at the prototype's |H(1.0)|
    // (~ -83 dB relative to the tone, i.e. ~ -113 dBm here), not at the old
    // model's exact -300 dB null.
    REQUIRE(chs[15].tones.size() == 1);
    REQUIRE(chs[15].tones[0].power_dBm > -118.0);
    REQUIRE(chs[15].tones[0].power_dBm < -108.0);
    // The leak stays in the channel's filtered tone list, but it is not passband
    // signal: an empty channel beside a strong tone has no finite SNR.
    pfb.setActiveChannel(15);
    pfb.update(0.0);
    REQUIRE_FALSE(pfb.computeActiveChannelSNRdB().has_value());
}

TEST_CASE("PFB deserialize clamps filter parameters", "[pfb_filter_design]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);

    pfb.deserialize({{"taps_per_branch", 0}, {"kaiser_beta", 99.0}});

    REQUIRE(pfb.tapsPerBranch() == 1);
    REQUIRE(pfb.kaiserBeta() == Approx(20.0));
}
TEST_CASE("PFB full-band output deduplicates tones across overlapping channels",
          "[pfb_filter_design]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph); // defaults K=8, beta=8
    pfb.setChannelCount(16);
    pfb.setFs_Hz(200e6); // channel_bw = 12.5 MHz; ch8 center = 6.25 MHz

    Spectrum in;
    in.frequencies.resize(201);
    for (int i = 0; i < 201; ++i)
        in.frequencies[i] = -100e6 + i * 1e6;
    in.noise_total_W.assign(201, 1e-20);

    // T1 sits between ch7 (-6.25 MHz) and ch8 (6.25 MHz); ch8's filter weight
    // (offset 0.25 ch) is stronger than ch7's (0.75 ch).
    in.tones.push_back({3.125e6, -30.0, 0.0});
    // T2 sits at ch8's centre (offset 0 ch) and leaks into ch7/ch9 at 1.0 ch.
    in.tones.push_back({6.25e6, -30.0, 0.0});
    // T3a/T3b share one frequency (ch8/ch9 boundary at offset 0.5 ch) but
    // differ in power; the duplicate-frequency input tones must collapse into
    // a single output tone carrying the stronger one's filtered power.
    in.tones.push_back({12.5e6, -30.0, 0.0});
    in.tones.push_back({12.5e6, -20.0, 0.0});

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[1];
    // Every frequency appears exactly once, ordered by first-appearance
    // channel (ch7's tones precede ch8's). OUT2 is input-referred: each
    // covering channel's copy has its own response divided out, so a tone
    // reads the level it had at the input, not its channel-filtered level.
    REQUIRE(out.tones.size() == 3);
    REQUIRE(out.tones[0].freq_Hz == Approx(3.125e6).margin(1e-6));
    REQUIRE(out.tones[1].freq_Hz == Approx(6.25e6).margin(1e-6));
    REQUIRE(out.tones[2].freq_Hz == Approx(12.5e6).margin(1e-6));

    // T1 (between ch7 and ch8) reads its input level, not either channel's weight.
    REQUIRE(out.tones[0].power_dBm == Approx(-30.0).margin(1e-6));
    // T2 at ch8's centre reads its input level; its 1.0-ch edge leaks do not change it.
    REQUIRE(out.tones[1].power_dBm == Approx(-30.0).margin(1e-6));
    // T3a/T3b collapse to the stronger input tone, -20 dBm.
    REQUIRE(out.tones[2].power_dBm == Approx(-20.0).margin(1e-6));
}

TEST_CASE("PFB full-band tone on an even-M DFT bin reads its input level",
          "[pfb_filter_design][fullband]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph); // defaults M=32 (even), K=8, beta=8
    pfb.setFs_Hz(400e6);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(401, 1e-20);
    in.tones.push_back({0.0, -30.0, 0.0}); // DFT bin 0: the edge between ch15 and ch16
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    // Each neighbouring channel reads the edge at its own response (about -6 dB).
    REQUIRE(pfb.channels()[15].tones.size() == 1);
    REQUIRE(pfb.channels()[15].tones[0].power_dBm == Approx(-36.02).margin(0.05));
    REQUIRE(pfb.channels()[16].tones.size() == 1);
    REQUIRE(pfb.channels()[16].tones[0].power_dBm == Approx(-36.02).margin(0.05));

    // The full-band output reads the input level, once.
    const auto &out = pfb.node().outputs[1];
    REQUIRE(out.tones.size() == 1);
    REQUIRE(out.tones[0].freq_Hz == Approx(0.0).margin(1e-6));
    REQUIRE(out.tones[0].power_dBm == Approx(-30.0).margin(1e-6));

    // An edge tone is inside the nominal passband of both channels, so each SNR is finite.
    pfb.setActiveChannel(15);
    pfb.update(0.0);
    REQUIRE(pfb.computeActiveChannelSNRdB().has_value());
}

TEST_CASE("PFB full-band output deduplicates late in the channel sweep", "[pfb_filter_design]") {
    // Regression: dedupe must find an earlier occurrence of a frequency even
    // when many unrelated tones were appended in between (the duplicate's
    // first appearance is several channel runs back, not adjacent).
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph); // defaults K=8, beta=8
    pfb.setChannelCount(8);
    pfb.setFs_Hz(200e6); // channel_bw = 25 MHz; ch4 center = 6.25 MHz

    Spectrum in;
    in.frequencies.resize(201);
    for (int i = 0; i < 201; ++i)
        in.frequencies[i] = -100e6 + i * 1e6;
    in.noise_total_W.assign(201, 1e-20);
    in.tones.push_back({0.0, -30.0, 0.0}); // ch3/ch4 boundary (offset 0.5 ch)
    for (int i = 1; i <= 30; ++i)
        in.tones.push_back({static_cast<double>(i) * 1e6, -50.0, 0.0}); // spread tones

    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &out = pfb.node().outputs[1];
    REQUIRE(out.tones.size() == 31); // no duplicate frequencies survive
    std::vector<double> freqs;
    freqs.reserve(out.tones.size());
    for (const auto &t : out.tones)
        freqs.push_back(t.freq_Hz);
    std::sort(freqs.begin(), freqs.end());
    for (size_t i = 1; i < freqs.size(); ++i)
        REQUIRE(freqs[i] > freqs[i - 1]); // strictly increasing => globally unique
}

TEST_CASE("PFB tone index handles disjoint generations without saturation",
          "[pfb_filter_design][performance]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    pfb.setChannelCount(8);
    pfb.setFs_Hz(200e6);

    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -100e6 + i * 0.5e6;
    in.noise_total_W.assign(in.frequencies.size(), 1e-20);
    pfb.node().inputs[0] = &in;

    for (int generation = 0; generation < 3; ++generation) {
        in.tones.clear();
        for (int i = 0; i < 8; ++i)
            in.tones.push_back({-87e6 + i * 25e6 + generation * 0.25e6, -30.0, 0.0});
        in.bumpGeneration();
        pfb.update(0.0);

        REQUIRE(pfb.node().outputs[1].tones.size() == in.tones.size());
    }
}

TEST_CASE("PfbFilterDesign responseAt matches the DTFT definition", "[pfb_filter_design]") {
    constexpr double kPi = 3.14159265358979323846;
    // responseAt rotates four phasor chains per block, re-anchors every 256 taps,
    // and handles a sub-4 tail plus an odd-N centre tap separately. Each branch
    // needs a case that reaches it, so the cases cover N = M*K that are odd,
    // below 4, not multiples of 4 or 256, and above one anchor block. Compare
    // against the full complex DTFT sum over every tap, which is the definition.
    struct Case {
        int M;
        int K;
        double beta;
    };
    const Case cases[] = {{2, 1, 8.0},    // N=2: half=1, single tail tap
                          {3, 1, 8.0},    // N=3 odd: centre tap only
                          {4, 1, 8.0},    // N=4: half=2, tail only, no chain block
                          {4, 3, 8.0},    // N=12: half=6, one 4-chain step plus a 2-tap tail
                          {6, 5, 8.0},    // N=30 (even): half=15, tail of 3
                          {2, 3, 8.0},    // N=6: half=3, tail of 3
                          {33, 7, 8.0},   // N=231 odd, half=115
                          {2047, 1, 8.0}, // N=2047 odd, half=1023: several anchor blocks plus tail
                          {32, 8, 8.0},   // N=256: exactly one anchor block
                          {32, 16, 12.0}, // N=512
                          {256, 8, 8.0},  // N=2048
                          {2000, 5, 8.0}, // N=10000: many anchor blocks
                          {2048, 64, 8.0}};
    const double xs[] = {0.0, 0.25, 0.5, 1.0, 1.37, 2.0, -0.8, -1.5};
    for (const auto &c : cases) {
        PfbFilterDesign d(c.M, c.K, c.beta);
        const auto &taps = d.taps();
        const int N = static_cast<int>(taps.size());
        for (double x : xs) {
            const double w = 2.0 * kPi * x / c.M;
            double re = 0.0;
            double im = 0.0;
            for (int n = 0; n < N; ++n) {
                re += taps[n] * std::cos(w * n);
                im -= taps[n] * std::sin(w * n);
            }
            const double reference = std::sqrt(re * re + im * im);
            INFO("M=" << c.M << " K=" << c.K << " N=" << N << " x=" << x);
            REQUIRE(d.responseAt(x) == Approx(reference).margin(1e-10));
        }
    }
}

TEST_CASE("Power meter reads the PFB channel output as its own baseband grid",
          "[pfb][power_meter]") {
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in;
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + static_cast<double>(i) * 1e6;
    in.noise_total_W.assign(in.frequencies.size(), 1e-20);
    in.fs_Hz = 400e6;
    in.is_complex_baseband = true;
    pfb.setActiveChannel(16);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);

    const auto &ch = pfb.channels().at(16);
    const auto &out = pfb.node().outputs[0];
    const double df_in = in.frequencies[1] - in.frequencies[0];
    double channel_power = 0.0;
    for (size_t i = 0; i < ch.bin_indices.size(); ++i)
        channel_power += in.noise_total_W[static_cast<size_t>(ch.bin_indices[i])] *
                         ch.bin_weights[i] * ch.bin_weights[i] * df_in;

    const PowerMeasurement measured = PowerMeterEngine{}.measure(&out);
    REQUIRE(measured.valid);
    REQUIRE(measured.error == PowerMeterError::None);
    const double expected_dBm = 10.0 * std::log10(channel_power) + 30.0;
    REQUIRE(measured.power_dBm == Approx(expected_dBm).margin(1e-6));
    REQUIRE(measured.power_dBm == Approx(10.0 * std::log10(ch.noise_W) + 30.0).margin(1e-4));
}

namespace {
// Independent -3 dB full width (channel units). A 1/1024-step scan outward from DC finds the first
// sample at or below H(0)/sqrt(2); bisection refines it, and the result is checked against the
// level itself, so a wrong bracket fails here rather than passing silently.
double bw3ByBisection(const PfbFilterDesign &design) {
    const double level = design.responseAt(0.0) / std::sqrt(2.0);
    double prev = 0.0;
    for (int i = 1; i <= 8 * 1024; ++i) {
        const double x = i / 1024.0;
        if (design.responseAt(x) <= level) {
            double lo = prev;
            double hi = x;
            for (int k = 0; k < 60; ++k) {
                const double mid = 0.5 * (lo + hi);
                if (design.responseAt(mid) > level)
                    lo = mid;
                else
                    hi = mid;
            }
            const double half = 0.5 * (lo + hi);
            REQUIRE(design.responseAt(half) == Approx(level).margin(1e-9));
            return 2.0 * half;
        }
        prev = x;
    }
    FAIL("no -3 dB crossing within 8 channel widths");
    return 0.0;
}

// Independent ENBW (channel units): a 40000-step trapezoid over [-1, 1]. It uses its own step
// count, not the engine's 400-step rule, so a quadrature error in the engine shows up here.
double enbwByFineTrapezoid(const PfbFilterDesign &design) {
    constexpr int steps = 40000;
    double acc = 0.0;
    for (int i = 0; i <= steps; ++i) {
        const double h = design.responseAt(-1.0 + 2.0 * i / steps);
        const double weight = (i == 0 || i == steps) ? 0.5 : 1.0;
        acc += weight * h * h;
    }
    return acc * 2.0 / steps;
}

// Channel table of a PFB at Fs 400 MHz with M, K and beta set, on a 1 MHz input grid.
const PFBChannel &channelOf(PFBChannelizerEngine &pfb, Spectrum &in, int M, int K, double beta,
                            int channel) {
    in.frequencies.resize(401);
    for (int i = 0; i < 401; ++i)
        in.frequencies[i] = -200e6 + i * 1e6;
    in.noise_total_W.assign(in.frequencies.size(), 1e-20);
    pfb.setFs_Hz(400e6);
    pfb.setChannelCount(M);
    pfb.setTapsPerBranch(K);
    pfb.setKaiserBeta(beta);
    pfb.node().inputs[0] = &in;
    pfb.update(0.0);
    return pfb.channels().at(channel);
}
} // namespace

TEST_CASE("PfbFilterDesign -3 dB width brackets a wide main lobe", "[pfb_filter_design][enbw]") {
    // K=1, beta=12 has a main lobe wider than one channel width.
    const PfbFilterDesign wide(32, 1, 12.0);
    REQUIRE(wide.minus3dBWidth() > 2.0);
    REQUIRE(wide.minus3dBWidth() == Approx(bw3ByBisection(wide)).epsilon(1e-6));
    const PfbFilterDesign shipped(32, 8, 8.0);
    REQUIRE(shipped.minus3dBWidth() == Approx(bw3ByBisection(shipped)).epsilon(1e-6));
}

TEST_CASE("PFB channel bandwidth is the -3 dB width, and ENBW is at least it on the grid",
          "[pfb_filter_design][enbw][contract]") {
    // The documented grid: M 8, 32 and 128; K 2, 4, 8 and 16; beta 0, 4 and 8. Every point must
    // read ENBW >= the channel's -3 dB width, and both engine values must match the oracles.
    for (int M : {8, 32, 128})
        for (int K : {2, 4, 8, 16})
            for (double beta : {0.0, 4.0, 8.0}) {
                NodeGraphEngine graph;
                PFBChannelizerEngine pfb(0, graph);
                Spectrum in;
                const PFBChannel &ch = channelOf(pfb, in, M, K, beta, M / 2);
                const PfbFilterDesign design(M, K, beta);
                const double bw3_Hz = bw3ByBisection(design) * 400e6 / M;
                const double enbw_Hz = enbwByFineTrapezoid(design) * 400e6 / M;
                INFO("M=" << M << " K=" << K << " beta=" << beta);
                REQUIRE(ch.bw3dB_Hz == Approx(bw3_Hz).epsilon(1e-6));
                REQUIRE(ch.enbw_Hz == Approx(enbw_Hz).epsilon(1e-5));
                REQUIRE(ch.enbw_Hz >= ch.bw3dB_Hz);
            }
}

TEST_CASE("PFB shipped filter: displayed channel bandwidth is -3 dB, and ENBW is at least it",
          "[pfb_filter_design][enbw][contract]") {
    // Default M=32, K=8, beta=8. The support stays Fs/M; the displayed channel bandwidth is the
    // -3 dB width (0.8753 Fs/M). ENBW (0.8755 Fs/M) is measured 0.02% above it.
    NodeGraphEngine graph;
    PFBChannelizerEngine pfb(0, graph);
    Spectrum in;
    const PFBChannel &ch = channelOf(pfb, in, 32, 8, 8.0, 16);
    REQUIRE(ch.bandwidth_Hz == Approx(12.5e6)); // support radius, unchanged
    const PfbFilterDesign design(32, 8, 8.0);
    REQUIRE(ch.bw3dB_Hz == Approx(bw3ByBisection(design) * 400e6 / 32.0).epsilon(1e-6));
    REQUIRE(ch.enbw_Hz == Approx(enbwByFineTrapezoid(design) * 400e6 / 32.0).epsilon(1e-5));
    REQUIRE(ch.bw3dB_Hz < ch.bandwidth_Hz);
    REQUIRE(ch.enbw_Hz >= ch.bw3dB_Hz);
    REQUIRE(ch.enbw_Hz / ch.bw3dB_Hz == Approx(1.0002).epsilon(1e-3));
}

TEST_CASE("PFB quantized design keeps the float design and its metrics unchanged",
          "[pfb_filter_design]") {
    const PfbFilterDesign base(32, 8, 8.0);
    const auto before = computePfbMetrics(base);
    std::string error;
    const auto quantized = quantizePfbCoefficients(base.taps(), PfbCoefficientFormat::Int16, error);
    REQUIRE(error.empty());
    const auto design = base.withTaps(quantized);
    REQUIRE(design.has_value());
    REQUIRE(design->taps() != base.taps());
    REQUIRE(design->channelCount() == base.channelCount());
    REQUIRE(design->tapsPerBranch() == base.tapsPerBranch());
    REQUIRE(base.taps() == PfbFilterDesign(32, 8, 8.0).taps());
    const auto after = computePfbMetrics(base);
    REQUIRE(after.far_floor_db == before.far_floor_db);
    REQUIRE(after.adjacent_rejection_db == before.adjacent_rejection_db);
    REQUIRE(after.enbw_channels == before.enbw_channels);
    REQUIRE(after.dc_gain_db == before.dc_gain_db);
}

TEST_CASE("PFB withTaps refuses a tap count that does not match the design",
          "[pfb_filter_design]") {
    const PfbFilterDesign base(8, 2, 4.0);
    REQUIRE_FALSE(base.withTaps(std::vector<double>(15, 0.0)).has_value());
    REQUIRE(base.withTaps(base.taps()).has_value());
}

TEST_CASE("PFB metrics expose ENBW in channel units and the DC gain", "[pfb_filter_design]") {
    const PfbFilterDesign d(32, 8, 8.0);
    const auto m = computePfbMetrics(d);
    REQUIRE(m.enbw_channels == Approx(d.normalizedNoiseBandwidth()).margin(1e-12));
    REQUIRE(m.dc_gain_db == Approx(0.0).margin(1e-9));
}

TEST_CASE("PFB withTaps refuses taps that are not mirrored about the centre",
          "[pfb_filter_design]") {
    // responseAt folds the taps about their centre, so only mirrored taps give the response
    // of the taps themselves.
    const PfbFilterDesign base(8, 2, 4.0);
    auto asymmetric = base.taps();
    asymmetric.front() += 1e-3;
    REQUIRE_FALSE(base.withTaps(asymmetric).has_value());
}

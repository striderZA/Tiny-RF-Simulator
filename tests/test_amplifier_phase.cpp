#include "amplifier_engine.h"
#include "combiner_engine.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "spectrum.h"
#include "spectrum_analyzer_engine.h"
#include "splitter_engine.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <numbers>
#include <vector>

using Catch::Approx;

namespace {

constexpr double kFund_Hz = 1.0e9;
constexpr double kH3_Hz = 3.0e9;
constexpr double kBinWidth_Hz = 0.25e9;
constexpr size_t kFundBin = 2;
constexpr size_t kH3Bin = 10;

Spectrum makeSource() {
    Spectrum source;
    for (int i = 0; i < 13; ++i)
        source.frequencies.push_back(0.5e9 + static_cast<double>(i) * kBinWidth_Hz);
    source.tones = {{kFund_Hz, -10.0, 30.0}};
    source.noise_W.assign(source.frequencies.size(), 0.0);
    source.noise_added_W.assign(source.frequencies.size(), 0.0);
    source.noise_total_W.assign(source.frequencies.size(), 0.0);
    source.phase_deg.assign(source.frequencies.size(), 0.0);
    return source;
}

std::vector<Spectrum::Tone> copiesAt(const std::vector<Spectrum::Tone> &tones, double freq_Hz) {
    std::vector<Spectrum::Tone> copies;
    for (const auto &tone : tones) {
        if (std::abs(tone.freq_Hz - freq_Hz) < 1.0)
            copies.push_back(tone);
    }
    return copies;
}

double coherentDbm(const std::vector<Spectrum::Tone> &tones) {
    const auto watts = coherentToneWatts(tones);
    REQUIRE(watts.size() == 1);
    return 10.0 * std::log10(watts.front().second / 1.0e-3);
}

struct CoherenceResult {
    double analyzer_fund_dBm = 0.0;
    double expected_fund_dBm = 0.0;
    double analyzer_h3_dBm = 0.0;
    double expected_h3_dBm = 0.0;
    double fund_phase_a_deg = 0.0;
    double fund_phase_b_deg = 0.0;
};

// Source -> splitter -> two amplifiers (A has no AM-PM, B uses amp_b_am_pm) -> combiner ->
// spectrum analyzer. Both amplifiers compress equally; only AM-PM differs.
CoherenceResult runChain(double amp_b_am_pm) {
    NodeGraphEngine graph;
    Spectrum source = makeSource();

    SplitterEngine splitter(1, graph);
    splitter.node().inputs[0] = &source;
    splitter.update(0.0);

    AmplifierEngine amp_a(2, graph);
    amp_a.setGain_dB(20.0);
    amp_a.setEnableNonlinear(true);
    amp_a.setOIP2_dBm(10.0);
    amp_a.setOIP3_dBm(10.0);
    amp_a.node().inputs[0] = &splitter.node().outputs[0];
    amp_a.update(0.0);

    AmplifierEngine amp_b(3, graph);
    amp_b.setGain_dB(20.0);
    amp_b.setEnableNonlinear(true);
    amp_b.setOIP2_dBm(10.0);
    amp_b.setOIP3_dBm(10.0);
    amp_b.setAmPm_deg_per_dB(amp_b_am_pm);
    amp_b.node().inputs[0] = &splitter.node().outputs[1];
    amp_b.update(0.0);

    CombinerEngine combiner(4, graph);
    combiner.node().inputs[0] = &amp_a.node().outputs[0];
    combiner.node().inputs[1] = &amp_b.node().outputs[0];
    combiner.update(0.0);
    const auto &combined = combiner.node().outputs[0];

    const auto funds = copiesAt(combined.tones, kFund_Hz);
    REQUIRE(funds.size() == 2);
    const auto h3s = copiesAt(combined.tones, kH3_Hz);
    REQUIRE(h3s.size() == 2);

    SpectrumAnalyzerEngine analyzer;
    analyzer.setNoiseJitterEnabled(false);
    analyzer.setSpectrumSides(SpectrumSides::SingleSided);
    analyzer.setResBw(kBinWidth_Hz);
    analyzer.setVideoBw(kBinWidth_Hz);
    analyzer.setTraceMode(TraceMode::ClearWrite);
    const auto trace = analyzer.renderSpectrum(combined);
    REQUIRE(trace.size() == source.frequencies.size());

    CoherenceResult result;
    result.fund_phase_a_deg = funds[0].phase_deg;
    result.fund_phase_b_deg = funds[1].phase_deg;
    result.expected_fund_dBm = coherentDbm(funds);
    result.analyzer_fund_dBm = trace[kFundBin];
    result.expected_h3_dBm = coherentDbm(h3s);
    result.analyzer_h3_dBm = trace[kH3Bin];
    return result;
}

} // namespace

TEST_CASE("AM-PM phase stays coherent through splitter, combiner, and analyzer",
          "[amp][ampm][phase][coherence]") {
    const CoherenceResult in_phase = runChain(0.0);
    CHECK(in_phase.fund_phase_a_deg == Approx(30.0).margin(1e-6));
    CHECK(in_phase.fund_phase_b_deg == Approx(30.0).margin(1e-6));
    CHECK(in_phase.analyzer_fund_dBm == Approx(in_phase.expected_fund_dBm).margin(0.05));
    CHECK(in_phase.analyzer_h3_dBm == Approx(in_phase.expected_h3_dBm).margin(0.05));

    const CoherenceResult with_ampm = runChain(30.0);
    // Both paths compress by the -3.01 dB floor at this input; 30 deg/dB advances path B.
    const double expected_shift = 30.0 * 3.0102999566398;
    CHECK(with_ampm.fund_phase_a_deg == Approx(30.0).margin(1e-6));
    CHECK(with_ampm.fund_phase_b_deg == Approx(30.0 + expected_shift).margin(1e-3));
    CHECK(with_ampm.analyzer_fund_dBm == Approx(with_ampm.expected_fund_dBm).margin(0.05));
    CHECK(with_ampm.analyzer_h3_dBm == Approx(with_ampm.expected_h3_dBm).margin(0.05));

    // The AM-PM phase difference lowers the coherent combined level; the analyzer reads the
    // phase-shifted sum, not an incoherent power sum.
    const double expected_drop_dB =
        20.0 * std::log10(std::cos(expected_shift * std::numbers::pi / 360.0));
    CHECK(with_ampm.analyzer_fund_dBm - in_phase.analyzer_fund_dBm ==
          Approx(expected_drop_dB).margin(0.1));
}

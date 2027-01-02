#include "amplifier_engine.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

using Catch::Approx;

namespace {

// The magic line and DEVICE line that begin every amp-f file in these tests.
const std::string kHead = "# amp-f v1\nDEVICE TEST\n";

// A network section (S RI) so a legacy AMP file meets the MathWorks rule for S, Y, Z, or POUT.
const std::string kNetwork = "S RI R 50\nFREQ GHZ\n1.0 0.5 0.0 2.0 0.0 0.0 0.0 0.3 0.0\n";

// Writes files in a per-process directory that is removed when the test ends.
class Scratch_test_amplifier_ampf {
  public:
    Scratch_test_amplifier_ampf()
        : m_dir(std::filesystem::temp_directory_path() /
                ("rfsim_amplifier_ampf_" + test_temp_paths::processTag() + "_" +
                 std::to_string(++s_count))) {
        std::filesystem::create_directories(m_dir);
    }
    ~Scratch_test_amplifier_ampf() {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    Scratch_test_amplifier_ampf(const Scratch_test_amplifier_ampf &) = delete;
    Scratch_test_amplifier_ampf &operator=(const Scratch_test_amplifier_ampf &) = delete;

    std::string write(const std::string &name, const std::string &text) const {
        const auto path = m_dir / name;
        std::ofstream out(path, std::ios::binary);
        out << text;
        return path.string();
    }

  private:
    static inline int s_count = 0;
    std::filesystem::path m_dir;
};

// Power of the tone at freq_Hz. The test fails when no tone sits there.
double powerAt(const std::vector<Spectrum::Tone> &tones, double freq_Hz) {
    for (const auto &tone : tones) {
        if (std::abs(tone.freq_Hz - freq_Hz) < 1.0)
            return tone.power_dBm;
    }
    FAIL("no tone at " << freq_Hz << " Hz");
    return 0.0;
}

// Products of the scalar model with fixed intercepts, in ideal mode at the given gain.
NonlinearModel::Result scalarProducts(double oip2_dBm, double oip3_dBm,
                                      const std::vector<Spectrum::Tone> &tones, double gain_dB) {
    NonlinearModel model;
    model.setOIP2_dBm(oip2_dBm);
    model.setOIP3_dBm(oip3_dBm);
    model.setEnabled(true);
    const double amplitude = std::sqrt(std::pow(10.0, gain_dB / 10.0));
    return model.process(tones, [amplitude](double) { return amplitude; });
}

// Runs one update() with the tones as input and returns the output tones.
std::vector<Spectrum::Tone> runAmplifier(AmplifierEngine &amp,
                                         const std::vector<Spectrum::Tone> &tones) {
    Spectrum source;
    source.tones = tones;
    amp.node().inputs[0] = &source;
    amp.update(0.0);
    amp.node().inputs[0] = nullptr;
    return amp.node().outputs[0].tones;
}

const std::vector<Spectrum::Tone> kTwoTones = {{1.0e9, -30.0, 0.0}, {1.3e9, -30.0, 0.0}};

} // namespace

TEST_CASE("amp-f OIP3 column sets the third-order products of each tone", "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write(
        "oip3.ampf", kHead + "# COLUMNS: OIP3_dBm\nBEGIN\n1000 10.0\n1300 20.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0); // the file's column replaces this scalar
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfLoaded());
    REQUIRE(amp.ampfBlockSelected());

    const auto out = runAmplifier(amp, kTwoTones);
    const auto at_f1 = scalarProducts(100.0, 10.0, kTwoTones, 20.0); // 10 dBm at 1.0 GHz
    const auto at_f2 = scalarProducts(100.0, 20.0, kTwoTones, 20.0); // 20 dBm at 1.3 GHz
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(at_f1.extra_tones, 3.0e9)));
    CHECK(powerAt(out, 0.7e9) == Approx(powerAt(at_f1.extra_tones, 0.7e9)));
    CHECK(powerAt(out, 3.9e9) == Approx(powerAt(at_f2.extra_tones, 3.9e9)));
    CHECK(powerAt(out, 1.6e9) == Approx(powerAt(at_f2.extra_tones, 1.6e9)));
}

TEST_CASE("amp-f OIP2 column sets the second harmonic and the IM2 products", "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write(
        "oip2.ampf", kHead + "# COLUMNS: OIP2_dBm\nBEGIN\n1000 10.0\n1300 20.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfBlockSelected());

    const auto out = runAmplifier(amp, kTwoTones);
    const auto at_f1 = scalarProducts(10.0, 100.0, kTwoTones, 20.0);
    const auto at_f2 = scalarProducts(20.0, 100.0, kTwoTones, 20.0);
    // The second harmonic of each tone uses that tone's OIP2.
    CHECK(powerAt(out, 2.0e9) == Approx(powerAt(at_f1.extra_tones, 2.0e9)));
    CHECK(powerAt(out, 2.6e9) == Approx(powerAt(at_f2.extra_tones, 2.6e9)));
    // The IM2 products use the lower OIP2, 10 dBm, so they come from the first reference.
    CHECK(powerAt(out, 0.3e9) == Approx(powerAt(at_f1.extra_tones, 0.3e9)));
    CHECK(powerAt(out, 2.3e9) == Approx(powerAt(at_f1.extra_tones, 2.3e9)));
}

TEST_CASE("A NaN in the selected block falls back to the scalar and leaves no NaN tones",
          "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("nan.ampf", kHead + "# COLUMNS: OIP3_dBm\nBEGIN\n1000 NaN\n1300 20.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(12.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfBlockSelected());

    const auto out = runAmplifier(amp, kTwoTones);
    for (const auto &tone : out) {
        CHECK(std::isfinite(tone.freq_Hz));
        CHECK(std::isfinite(tone.power_dBm));
    }
    // At 1.0 GHz the NaN takes the scalar 12 dBm. At 1.3 GHz the file's 20 dBm applies.
    const auto scalar = scalarProducts(100.0, 12.0, kTwoTones, 20.0);
    const auto at_f2 = scalarProducts(100.0, 20.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(scalar.extra_tones, 3.0e9)));
    CHECK(powerAt(out, 3.9e9) == Approx(powerAt(at_f2.extra_tones, 3.9e9)));
}

TEST_CASE("amp-f OP1dB column seeds OIP3 at 9.6 dB above P1dB when OIP3 is absent",
          "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write(
        "op1db.ampf", kHead + "# COLUMNS: OP1dB_dBm\nBEGIN\n1000 0.4\n1300 0.4\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfBlockSelected());

    // 0.4 dBm P1dB plus 9.6 dB is an OIP3 of 10 dBm.
    const auto out = runAmplifier(amp, kTwoTones);
    const auto reference = scalarProducts(100.0, 10.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(reference.extra_tones, 3.0e9)));
    CHECK(powerAt(out, 3.9e9) == Approx(powerAt(reference.extra_tones, 3.9e9)));
}

TEST_CASE("amp-f IIP3 column gives OIP3 as IIP3 plus the gain where OIP3 is absent",
          "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write(
        "iip3.ampf",
        kHead + "# COLUMNS: OIP3_dBm IIP3_dBm\nBEGIN\n1000 NaN -10.0\n1300 NaN -8.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfBlockSelected());

    // With 20 dB of gain, OIP3 is 10 dBm at 1.0 GHz and 12 dBm at 1.3 GHz.
    const auto out = runAmplifier(amp, kTwoTones);
    const auto at_f1 = scalarProducts(100.0, 10.0, kTwoTones, 20.0);
    const auto at_f2 = scalarProducts(100.0, 12.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(at_f1.extra_tones, 3.0e9)));
    CHECK(powerAt(out, 3.9e9) == Approx(powerAt(at_f2.extra_tones, 3.9e9)));
}

TEST_CASE("amp-f selection picks the block with the selected VAR and COND values",
          "[ampf][select]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("select.ampf", kHead + "# COLUMNS: OIP3_dBm\n"
                                             "VAR VG=1\nBEGIN\n1000 10.0\n1300 10.0\nEND\n"
                                             "VAR VG=2\nBEGIN\n1000 30.0\n1300 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);

    // Two blocks and no selection: the file is loaded, but no block is active.
    CHECK(amp.ampfLoaded());
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK_FALSE(amp.ampfError().empty());

    amp.setAmpfSelection({{"VG", 2.0}});
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.ampfError().empty());
    const auto out = runAmplifier(amp, kTwoTones);
    const auto reference = scalarProducts(100.0, 30.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(reference.extra_tones, 3.0e9)));

    // A selection that matches no block falls back to the scalar and says why.
    amp.setAmpfSelection({{"VG", 3.0}});
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK_FALSE(amp.ampfError().empty());
    const auto fallback_out = runAmplifier(amp, kTwoTones);
    const auto fallback = scalarProducts(100.0, 0.0, kTwoTones, 20.0);
    CHECK(powerAt(fallback_out, 3.0e9) == Approx(powerAt(fallback.extra_tones, 3.0e9)));
}

TEST_CASE("Pinned amp-f data resolves the current block selection", "[ampf][select]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("pinned.ampf", kHead + "# COLUMNS: OIP3_dBm\n"
                                             "VAR VG=1\nBEGIN\n1000 10.0\n1300 10.0\nEND\n"
                                             "VAR VG=2\nBEGIN\n1000 30.0\n1300 30.0\nEND\n");
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setAmpfFilepath(path);
    amp.setAmpfSelection({{"VG", 1.0}});
    auto pinned = amp.captureFileBackedState();
    amp.setAmpfSelection({{"VG", 2.0}});
    amp.restoreFileBackedState(*pinned);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));
}

TEST_CASE("A rejected amp-f file keeps its path and error; with no AMP file, the scalar applies",
          "[ampf][parse]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write(
        "rejected.ampf", "# amp-f v2\nDEVICE TEST\n# COLUMNS: OIP3_dBm\nBEGIN\n1000 10.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);

    CHECK_FALSE(amp.ampfLoaded());
    CHECK(amp.ampfFilepath() == path);
    CHECK(amp.ampfError().find(path + ":1:") != std::string::npos);

    const auto out = runAmplifier(amp, kTwoTones);
    const auto scalar = scalarProducts(100.0, 0.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(scalar.extra_tones, 3.0e9)));
}

TEST_CASE("An amp-f block replaces the intercepts of a legacy AMP file", "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto legacy =
        scratch.write("legacy.amp", kNetwork + "OIP3 dBm\nFREQ GHZ\n1.0 10.0\n1.3 10.0\n");
    const auto ampf = scratch.write(
        "block.ampf", kHead + "# COLUMNS: OIP3_dBm\nBEGIN\n1000 30.0\n1300 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpFilepath(legacy);
    REQUIRE(amp.ampLoaded());
    amp.setAmpfFilepath(ampf);
    REQUIRE(amp.ampfBlockSelected());

    const auto out = runAmplifier(amp, kTwoTones);
    const auto reference = scalarProducts(100.0, 30.0, kTwoTones, 20.0);
    CHECK(powerAt(out, 3.0e9) == Approx(powerAt(reference.extra_tones, 3.0e9)));
}

TEST_CASE("A legacy AMP OIP3 applies unless an amp-f block is active", "[ampf][nonlinear]") {
    Scratch_test_amplifier_ampf scratch;
    const auto legacy = scratch.write("precedence_legacy.amp",
                                      kNetwork + "OIP3 dBm\nFREQ GHZ\n1.0 10.0\n1.3 10.0\n");
    const auto rejected =
        scratch.write("precedence_rejected.ampf",
                      "# amp-f v2\nDEVICE TEST\n# COLUMNS: OIP3_dBm\nBEGIN\n1000 30.0\nEND\n");
    const auto unmatched =
        scratch.write("precedence_unmatched.ampf",
                      kHead + "# COLUMNS: OIP3_dBm\nVAR VG=1\nBEGIN\n1000 30.0\n1300 30.0\nEND\n"
                              "VAR VG=2\nBEGIN\n1000 30.0\n1300 30.0\nEND\n");
    const auto nan_block = scratch.write(
        "precedence_nan.ampf", kHead + "# COLUMNS: OIP3_dBm\nBEGIN\n1000 NaN\n1300 NaN\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpFilepath(legacy);
    REQUIRE(amp.ampLoaded());

    // The legacy file gives 10 dBm at both tones. It has no OIP2, so OIP2 stays at the
    // scalar model default of 100 dBm.
    const auto legacy_ref = scalarProducts(100.0, 10.0, kTwoTones, 20.0);

    SECTION("a rejected amp-f file leaves the legacy OIP3 in use") {
        amp.setAmpfFilepath(rejected);
        REQUIRE_FALSE(amp.ampfBlockSelected());
        CHECK_FALSE(amp.ampfError().empty());
        const auto out = runAmplifier(amp, kTwoTones);
        CHECK(powerAt(out, 3.0e9) == Approx(powerAt(legacy_ref.extra_tones, 3.0e9)));
        CHECK(powerAt(out, 2.3e9) == Approx(powerAt(legacy_ref.extra_tones, 2.3e9)));
    }

    SECTION("an unmatched amp-f file leaves the legacy OIP3 in use") {
        amp.setAmpfFilepath(unmatched);
        REQUIRE(amp.ampfLoaded());
        REQUIRE_FALSE(amp.ampfBlockSelected());
        CHECK_FALSE(amp.ampfError().empty());
        const auto out = runAmplifier(amp, kTwoTones);
        CHECK(powerAt(out, 3.0e9) == Approx(powerAt(legacy_ref.extra_tones, 3.0e9)));
    }

    SECTION("an active block replaces the legacy file, and NaN falls back to the scalar") {
        amp.setOIP3_dBm(20.0);
        amp.setAmpfFilepath(nan_block);
        REQUIRE(amp.ampfBlockSelected());
        const auto out = runAmplifier(amp, kTwoTones);
        const auto scalar_ref = scalarProducts(100.0, 20.0, kTwoTones, 20.0);
        CHECK(powerAt(out, 3.0e9) == Approx(powerAt(scalar_ref.extra_tones, 3.0e9)));
    }
}

TEST_CASE("serialize and deserialize keep the amp-f reference and block selection",
          "[ampf][serialize]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("round_trip.ampf", kHead + "# COLUMNS: OIP3_dBm\n"
                                                 "VAR VG=1\nBEGIN\n1000 10.0\n1300 10.0\nEND\n"
                                                 "VAR VG=2\nBEGIN\n1000 30.0\n1300 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    amp.setAmpfSelection({{"VG", 2.0}});
    REQUIRE(amp.ampfBlockSelected());

    const auto saved = amp.serialize();
    CHECK(saved.at("ampf_filepath") == path);
    CHECK(saved.at("ampf_block").at("VG").get<double>() == Approx(2.0));

    AmplifierEngine restored(1, graph);
    restored.deserialize(saved);
    CHECK(restored.ampfFilepath() == path);
    REQUIRE(restored.ampfLoaded());
    REQUIRE(restored.ampfBlockSelected());
    CHECK(restored.ampfSelection().size() == 1);
    CHECK(restored.ampfSelection().at("VG") == Approx(2.0));

    const auto original_out = runAmplifier(amp, kTwoTones);
    const auto restored_out = runAmplifier(restored, kTwoTones);
    CHECK(powerAt(restored_out, 3.0e9) == Approx(powerAt(original_out, 3.0e9)));
}

TEST_CASE("amp-f OP1dB column puts the realised -1 dB input at P1dB (issue 273)",
          "[ampf][nonlinear][issue273]") {
    Scratch_test_amplifier_ampf scratch;
    for (double p1db : {0.0, 10.0, 15.0}) {
        CAPTURE(p1db);
        const std::string level = std::to_string(p1db);
        const auto path = scratch.write("r12_" + std::to_string(static_cast<int>(p1db)) + ".ampf",
                                        kHead + "# COLUMNS: OP1dB_dBm\nBEGIN\n1000 " + level +
                                            "\n1300 " + level + "\nEND\n");
        // Gain at 1 GHz for one input power. A fresh engine per probe, so no state carries over.
        const auto gain_at = [&path](double in_dBm) {
            NodeGraphEngine graph;
            AmplifierEngine amp(0, graph);
            amp.setGain_dB(0.0);
            amp.setEnableNonlinear(true);
            amp.setAmpfFilepath(path);
            REQUIRE(amp.ampfBlockSelected());
            const auto out = runAmplifier(amp, {{1.0e9, in_dBm, 0.0}});
            return powerAt(out, 1.0e9) - in_dBm;
        };
        // Gain falls as the input rises, so bisection finds the single -1 dB crossing.
        double lo = -20.0;
        double hi = 40.0;
        for (int i = 0; i < 60; ++i) {
            const double mid = 0.5 * (lo + hi);
            if (gain_at(mid) > -1.0)
                lo = mid;
            else
                hi = mid;
        }
        CHECK(0.5 * (lo + hi) == Approx(p1db).margin(0.2));
    }
}

TEST_CASE("amp-f OIP3 column compresses each tone by its own closed form (issue 273)",
          "[ampf][nonlinear][issue273]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("per_tone_compression.ampf",
                      kHead + "# COLUMNS: OIP3_dBm\nBEGIN\n1000 20.0\n2000 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfBlockSelected());

    // Equal 15 dBm tones. The 1 GHz tone (OIP3 20 dBm) reads the -3.01 dB floor. The 2 GHz tone
    // (OIP3 30 dBm) reads 20*log10(1 - 10^-1.5) = -0.28 dB. A shared worst-tone value would hit
    // both with -3.01 dB.
    const auto out = runAmplifier(amp, {{1.0e9, 15.0, 0.0}, {2.0e9, 15.0, 0.0}});
    REQUIRE(out.size() >= 2);
    REQUIRE(out[0].freq_Hz == Approx(1.0e9));
    REQUIRE(out[1].freq_Hz == Approx(2.0e9));
    CHECK(out[0].power_dBm == Approx(15.0 + 10.0 * std::log10(0.5)).margin(0.01));
    CHECK(out[1].power_dBm ==
          Approx(15.0 + 20.0 * std::log10(1.0 - std::pow(10.0, -1.5))).margin(0.01));
}

TEST_CASE("oip2At_Hz follows the amp-f OIP2 column, IIP2 plus gain, and the scalar",
          "[ampf][intercept]") {
    Scratch_test_amplifier_ampf scratch;
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP2_dBm(5.0);
    amp.setEnableNonlinear(true);

    SECTION("OIP2 column, with coverage outside its rows") {
        const auto path = scratch.write("oip2.ampf", kHead + "# COLUMNS: OIP2_dBm\n"
                                                             "BEGIN\n1000 10.0\n1300 20.0\nEND\n");
        amp.setAmpfFilepath(path);
        REQUIRE(amp.ampfBlockSelected());

        const auto at_f1 = amp.oip2At_Hz(1.0e9);
        CHECK(at_f1.covered);
        CHECK(at_f1.oip2_dBm == Approx(10.0));
        const auto at_f2 = amp.oip2At_Hz(1.3e9);
        CHECK(at_f2.covered);
        CHECK(at_f2.oip2_dBm == Approx(20.0));
        const auto outside = amp.oip2At_Hz(2.0e9);
        CHECK_FALSE(outside.covered);
        CHECK(outside.oip2_dBm == Approx(20.0));
        CHECK(outside.reason == "amp-f data does not cover this frequency.");
    }

    SECTION("IIP2 column gives OIP2 as IIP2 plus the gain") {
        const auto path = scratch.write("iip2.ampf", kHead + "# COLUMNS: IIP2_dBm\n"
                                                             "BEGIN\n1000 -10.0\n1300 -8.0\nEND\n");
        amp.setAmpfFilepath(path);
        REQUIRE(amp.ampfBlockSelected());

        const auto at_f1 = amp.oip2At_Hz(1.0e9);
        CHECK(at_f1.covered);
        CHECK(at_f1.oip2_dBm == Approx(10.0));
        const auto at_f2 = amp.oip2At_Hz(1.3e9);
        CHECK(at_f2.covered);
        CHECK(at_f2.oip2_dBm == Approx(12.0));
    }

    SECTION("a missing OIP2 cell falls back to the scalar") {
        const auto path = scratch.write("nan.ampf", kHead + "# COLUMNS: OIP2_dBm\n"
                                                            "BEGIN\n1000 NaN\n1300 20.0\nEND\n");
        amp.setAmpfFilepath(path);
        REQUIRE(amp.ampfBlockSelected());

        const auto at_nan = amp.oip2At_Hz(1.0e9);
        CHECK(at_nan.covered);
        CHECK(at_nan.oip2_dBm == Approx(5.0));
        const auto at_value = amp.oip2At_Hz(1.3e9);
        CHECK(at_value.covered);
        CHECK(at_value.oip2_dBm == Approx(20.0));
    }
}

TEST_CASE("amp-f temperature and supply conditions select the matching block",
          "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write("conditions.ampf",
                                    kHead + "# COLUMNS: OIP3_dBm\n"
                                            "COND TEMP=25\nCOND VCC=5\nBEGIN\n1000 10.0\nEND\n"
                                            "COND TEMP=85\nCOND VCC=5\nBEGIN\n1000 30.0\nEND\n"
                                            "COND TEMP=25\nCOND VCC=3.3\nBEGIN\n1000 20.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(20.0);
    amp.setOIP3_dBm(0.0);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    REQUIRE(amp.ampfLoaded());
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK_FALSE(amp.ampfError().empty());

    amp.setTemperature_C(85.0);
    amp.setSupply_V(5.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.ampfError().empty());
    CHECK(amp.ampfConditionSummary() == "TEMP=85 VCC=5");
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));

    amp.setTemperature_C(25.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(10.0));

    amp.setSupply_V(3.3);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(20.0));
    CHECK(amp.ampfConditionSummary() == "TEMP=25 VCC=3.3");

    // No block matches: warn, leave no block active, and fall back to the scalar.
    amp.setSupply_V(4.0);
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK(amp.ampfError().find("no amp-f block matches the selected conditions") !=
          std::string::npos);
    CHECK(amp.ampfError().find("TEMP=25 VCC=4") != std::string::npos);
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(0.0));

    // Several blocks match; adding the other condition narrows to one.
    amp.setTemperature_C(std::nullopt);
    amp.setSupply_V(5.0);
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK(amp.ampfError().find("more than one amp-f block matches the selected conditions") !=
          std::string::npos);
    amp.setTemperature_C(85.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));

    // An explicit block identity replaces the condition fields.
    amp.setAmpfSelection({{"TEMP", 25.0}, {"VCC", 3.3}});
    CHECK_FALSE(amp.temperature_C().has_value());
    CHECK_FALSE(amp.supply_V().has_value());
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(20.0));
}

TEST_CASE("amp-f condition matching accepts VDD, DEVICE defaults, and reports missing keys",
          "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;

    SECTION("VDD key and inherited DEVICE default") {
        const auto path =
            scratch.write("vdd.ampf", "# amp-f v1\nDEVICE TEST VDD=5\n# COLUMNS: OIP3_dBm\n"
                                      "COND TEMP=25\nBEGIN\n1000 10.0\nEND\n"
                                      "COND TEMP=85\nBEGIN\n1000 30.0\nEND\n");
        NodeGraphEngine graph;
        AmplifierEngine amp(0, graph);
        amp.setEnableNonlinear(true);
        amp.setAmpfFilepath(path);
        CHECK_FALSE(amp.ampfBlockSelected());

        amp.setTemperature_C(85.0);
        amp.setSupply_V(5.0);
        REQUIRE(amp.ampfBlockSelected());
        CHECK(amp.ampfConditionSummary() == "TEMP=85 VDD=5");
        CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));

        amp.setSupply_V(3.3);
        CHECK_FALSE(amp.ampfBlockSelected());
        CHECK(amp.ampfError().find("TEMP=85 VDD=3.3") != std::string::npos);
    }

    SECTION("temperature key absent from every block warns") {
        const auto path = scratch.write(
            "no_temp.ampf", kHead + "# COLUMNS: OIP3_dBm\nVAR VG=1\nBEGIN\n1000 10.0\nEND\n");
        NodeGraphEngine graph;
        AmplifierEngine amp(0, graph);
        amp.setEnableNonlinear(true);
        amp.setAmpfFilepath(path);
        REQUIRE(amp.ampfBlockSelected()); // one block, automatic

        amp.setTemperature_C(25.0);
        CHECK_FALSE(amp.ampfBlockSelected());
        CHECK(amp.ampfError().find("no amp-f block declares a temperature condition") !=
              std::string::npos);
        CHECK(amp.ampfConditionSummary() == "TEMP=25");
    }
}

TEST_CASE("serialize and deserialize keep the amp-f condition fields", "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write("condition_round_trip.ampf",
                                    kHead + "# COLUMNS: OIP3_dBm\n"
                                            "COND TEMP=25\nCOND VCC=5\nBEGIN\n1000 10.0\nEND\n"
                                            "COND TEMP=85\nCOND VCC=5\nBEGIN\n1000 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    amp.setTemperature_C(85.0);
    amp.setSupply_V(5.0);
    REQUIRE(amp.ampfBlockSelected());

    const auto saved = amp.serialize();
    CHECK(saved.at("enable_temperature") == true);
    CHECK(saved.at("temperature_C").get<double>() == Approx(85.0));
    CHECK(saved.at("enable_supply") == true);
    CHECK(saved.at("supply_V").get<double>() == Approx(5.0));

    AmplifierEngine restored(1, graph);
    restored.deserialize(saved);
    REQUIRE(restored.ampfLoaded());
    REQUIRE(restored.ampfBlockSelected());
    REQUIRE(restored.temperature_C().has_value());
    CHECK(*restored.temperature_C() == Approx(85.0));
    REQUIRE(restored.supply_V().has_value());
    CHECK(*restored.supply_V() == Approx(5.0));
    CHECK(restored.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));
}

TEST_CASE("amp-f supply condition tolerates spinner round-off", "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path = scratch.write("spinner.ampf",
                                    kHead + "# COLUMNS: OIP3_dBm\n"
                                            "COND TEMP=25\nCOND VDD=4.8\nBEGIN\n1000 10.0\nEND\n"
                                            "COND TEMP=25\nCOND VDD=3.3\nBEGIN\n1000 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    amp.setTemperature_C(25.0);

    // Two spinner steps down from 5.0 V drift in binary; the block declares 4.8 V.
    double supply = 5.0;
    supply -= 0.1;
    supply -= 0.1;
    CHECK(supply != 4.8);
    amp.setSupply_V(supply);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(10.0));

    // Seventeen steps down from 5.0 V drift too; the block declares 3.3 V.
    supply = 5.0;
    for (int i = 0; i < 17; ++i)
        supply -= 0.1;
    CHECK(supply != 3.3);
    amp.setSupply_V(supply);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));

    // A genuinely different value still does not match within round-off tolerance.
    amp.setSupply_V(4.80001);
    CHECK_FALSE(amp.ampfBlockSelected());
    CHECK(amp.ampfError().find("no amp-f block matches the selected conditions") !=
          std::string::npos);
}

TEST_CASE("amp-f supply condition matches the VEE rail with a negative voltage",
          "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("vee.ampf", kHead + "# COLUMNS: OIP3_dBm\n"
                                          "COND TEMP=25\nCOND VEE=-5\nBEGIN\n1000 10.0\nEND\n"
                                          "COND TEMP=25\nCOND VEE=-3\nBEGIN\n1000 30.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    amp.setTemperature_C(25.0);
    amp.setSupply_V(-5.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.ampfConditionSummary() == "TEMP=25 VEE=-5");
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(10.0));

    amp.setSupply_V(-3.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));
}

TEST_CASE("condition enable toggles preserve stored temperature and supply values",
          "[ampf][conditions]") {
    Scratch_test_amplifier_ampf scratch;
    const auto path =
        scratch.write("toggle.ampf", kHead + "# COLUMNS: OIP3_dBm\n"
                                             "COND TEMP=25\nCOND VCC=5\nBEGIN\n1000 10.0\nEND\n"
                                             "COND TEMP=85\nCOND VCC=5\nBEGIN\n1000 30.0\nEND\n"
                                             "COND TEMP=25\nCOND VCC=3.3\nBEGIN\n1000 20.0\nEND\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setEnableNonlinear(true);
    amp.setAmpfFilepath(path);
    amp.setTemperature_C(25.0);
    amp.setSupply_V(3.3);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.temperatureValue_C() == Approx(25.0));
    CHECK(amp.supplyValue_V() == Approx(3.3));

    amp.setSupplyEnabled(false);
    CHECK_FALSE(amp.supply_V().has_value());
    CHECK(amp.supplyValue_V() == Approx(3.3));
    CHECK(amp.serialize().at("supply_V").get<double>() == Approx(3.3));

    amp.setSupplyEnabled(true);
    REQUIRE(amp.supply_V().has_value());
    CHECK(*amp.supply_V() == Approx(3.3));
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(20.0));

    amp.setSupply_V(5.0);
    amp.setTemperature_C(85.0);
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));

    amp.setTemperatureEnabled(false);
    CHECK_FALSE(amp.temperature_C().has_value());
    CHECK(amp.temperatureValue_C() == Approx(85.0));
    CHECK_FALSE(amp.ampfBlockSelected()); // supply alone matches two blocks
    CHECK(amp.serialize().at("temperature_C").get<double>() == Approx(85.0));

    amp.setTemperatureEnabled(true);
    REQUIRE(amp.temperature_C().has_value());
    CHECK(*amp.temperature_C() == Approx(85.0));
    REQUIRE(amp.ampfBlockSelected());
    CHECK(amp.oip3At_Hz(1.0e9).oip3_dBm == Approx(30.0));
}

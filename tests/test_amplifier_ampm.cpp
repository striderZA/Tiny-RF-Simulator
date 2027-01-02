#include "amplifier_engine.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "test_temp_paths.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using Catch::Approx;

namespace {

class Scratch_test_amplifier_ampm {
  public:
    Scratch_test_amplifier_ampm()
        : m_dir(std::filesystem::temp_directory_path() /
                ("rfsim_amplifier_ampm_" + test_temp_paths::processTag() + "_" +
                 std::to_string(++s_count))) {
        std::filesystem::create_directories(m_dir);
    }
    ~Scratch_test_amplifier_ampm() {
        std::error_code ec;
        std::filesystem::remove_all(m_dir, ec);
    }
    Scratch_test_amplifier_ampm(const Scratch_test_amplifier_ampm &) = delete;
    Scratch_test_amplifier_ampm &operator=(const Scratch_test_amplifier_ampm &) = delete;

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

const Spectrum::Tone *findTone(const std::vector<Spectrum::Tone> &tones, double freq_Hz) {
    for (const auto &tone : tones) {
        if (std::abs(tone.freq_Hz - freq_Hz) < 1.0)
            return &tone;
    }
    return nullptr;
}

void requirePhase(const std::vector<Spectrum::Tone> &tones, double freq_Hz, double phase_deg) {
    const Spectrum::Tone *tone = findTone(tones, freq_Hz);
    REQUIRE(tone != nullptr);
    CHECK(tone->phase_deg == Approx(phase_deg).margin(1e-6));
}

std::vector<Spectrum::Tone> runAmplifier(AmplifierEngine &amp,
                                         const std::vector<Spectrum::Tone> &tones) {
    Spectrum source;
    source.tones = tones;
    amp.node().inputs[0] = &source;
    amp.update(0.0);
    amp.node().inputs[0] = nullptr;
    return amp.node().outputs[0].tones;
}

} // namespace

TEST_CASE("NonlinearModel product phases follow the input tone phases",
          "[nonlinear][ampm][phase]") {
    NonlinearModel model;
    model.setOIP2_dBm(20.0);
    model.setOIP3_dBm(20.0);
    model.setEnabled(true);

    const std::vector<Spectrum::Tone> tones = {
        {1.0e9, -60.0, 30.0},
        {1.3e9, -60.0, -40.0},
    };
    const auto result = model.process(tones, [](double) { return 1.0; });

    REQUIRE(result.tone_phase_shift_deg.size() == tones.size());
    CHECK(result.tone_phase_shift_deg[0] == Approx(0.0).margin(1e-12));
    CHECK(result.tone_phase_shift_deg[1] == Approx(0.0).margin(1e-12));

    requirePhase(result.extra_tones, 2.0e9, 60.0);   // H2: 2 * 30
    requirePhase(result.extra_tones, 3.0e9, 90.0);   // H3: 3 * 30
    requirePhase(result.extra_tones, 0.3e9, -70.0);  // IM2: f2 - f1 -> phi2 - phi1
    requirePhase(result.extra_tones, 2.3e9, -10.0);  // IM2 sum: phi1 + phi2
    requirePhase(result.extra_tones, 3.3e9, 20.0);   // IM3 2f1 + f2
    requirePhase(result.extra_tones, 0.7e9, 100.0);  // IM3 2f1 - f2
    requirePhase(result.extra_tones, 3.6e9, -50.0);  // IM3 2f2 + f1
    requirePhase(result.extra_tones, 1.6e9, -110.0); // IM3 2f2 - f1
}

TEST_CASE("NonlinearModel AM-PM shifts compressed fundamentals and products coherently",
          "[nonlinear][ampm][phase]") {
    NonlinearModel model;
    model.setOIP2_dBm(20.0);
    model.setOIP3_dBm(20.0);
    model.setEnabled(true);
    CHECK(model.am_pm_deg_per_dB() == Approx(0.0));
    model.setAmPm_deg_per_dB(4.0);
    CHECK(model.am_pm_deg_per_dB() == Approx(4.0));

    const double level = NonlinearModel::outputLevelForCompression_dBm(20.0, 1.0);
    const auto single = model.process({{1.0e9, level, 15.0}}, [](double) { return 1.0; });
    REQUIRE(single.tone_compression_dB.size() == 1);
    REQUIRE(single.tone_phase_shift_deg.size() == 1);
    CHECK(single.tone_compression_dB[0] == Approx(-1.0).margin(1e-9));
    CHECK(single.tone_phase_shift_deg[0] == Approx(4.0).margin(1e-9));
    // Effective phase: 15 + 4 = 19 deg.
    requirePhase(single.extra_tones, 2.0e9, 38.0);
    requirePhase(single.extra_tones, 3.0e9, 57.0);

    const std::vector<Spectrum::Tone> tones = {
        {1.0e9, level, 10.0},
        {1.3e9, level, -20.0},
    };
    const auto two = model.process(tones, [](double) { return 1.0; });
    REQUIRE(two.tone_phase_shift_deg.size() == tones.size());
    CHECK(two.tone_phase_shift_deg[0] == Approx(4.0).margin(1e-9));
    CHECK(two.tone_phase_shift_deg[1] == Approx(4.0).margin(1e-9));
    // Effective phases: 14 and -16 deg.
    requirePhase(two.extra_tones, 0.3e9, -30.0); // IM2 f2 - f1
    requirePhase(two.extra_tones, 2.3e9, -2.0);  // IM2 sum
    requirePhase(two.extra_tones, 0.7e9, 44.0);  // IM3 2f1 - f2
    requirePhase(two.extra_tones, 1.6e9, -46.0); // IM3 2f2 - f1
}

TEST_CASE("Amplifier ideal mode applies AM-PM to fundamentals and products", "[amp][ampm][phase]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setGain_dB(10.0);
    amp.setEnableNonlinear(true);
    amp.setOIP2_dBm(20.0);
    amp.setOIP3_dBm(20.0);
    amp.setAmPm_deg_per_dB(3.0);
    CHECK(amp.am_pm_deg_per_dB() == Approx(3.0));

    const double output_level = NonlinearModel::outputLevelForCompression_dBm(20.0, 1.0);
    const double input_level = output_level - 10.0;
    const auto out = runAmplifier(amp, {{1.0e9, input_level, 25.0}});
    // Compression is -1 dB by construction; 3 deg/dB advances the phase by 3 deg.
    requirePhase(out, 1.0e9, 28.0);
    requirePhase(out, 2.0e9, 56.0);
    requirePhase(out, 3.0e9, 84.0);
}

TEST_CASE("Amplifier S-parameter mode keeps S21 and AM-PM phases coherent",
          "[amp][ampm][sparam][phase]") {
    Scratch_test_amplifier_ampm scratch;
    const auto path = scratch.write("flat.s2p", "# GHz S MA R 50\n"
                                                "1.0 0 0 1.0 60 0 0 0 0\n"
                                                "2.0 0 0 1.0 60 0 0 0 0\n"
                                                "3.0 0 0 1.0 60 0 0 0 0\n");

    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setSParamFilepath(path);
    REQUIRE(amp.sparamLoaded());
    REQUIRE(amp.sparamMode());
    amp.setEnableNonlinear(true);
    amp.setOIP2_dBm(20.0);
    amp.setOIP3_dBm(20.0);
    amp.setAmPm_deg_per_dB(2.0);

    const double level = NonlinearModel::outputLevelForCompression_dBm(20.0, 1.0);
    const auto out = runAmplifier(amp, {{1.0e9, level, 25.0}});
    // Fundamental: input 25 + S21 60 + AM-PM 2 = 87.
    requirePhase(out, 1.0e9, 87.0);
    // Products: effective input phase 27, polynomial phase, then S21 at the product frequency.
    requirePhase(out, 2.0e9, 2.0 * 27.0 + 60.0);
    requirePhase(out, 3.0e9, 3.0 * 27.0 + 60.0);
}

TEST_CASE("Amplifier AM-PM coefficient is clamped to the supported range", "[amp][ampm]") {
    NodeGraphEngine graph;
    AmplifierEngine amp(0, graph);
    amp.setAmPm_deg_per_dB(1000.0);
    CHECK(amp.am_pm_deg_per_dB() == Approx(NonlinearModel::kMaxAbsAmPm_deg_per_dB));
    amp.setAmPm_deg_per_dB(-1000.0);
    CHECK(amp.am_pm_deg_per_dB() == Approx(-NonlinearModel::kMaxAbsAmPm_deg_per_dB));
}

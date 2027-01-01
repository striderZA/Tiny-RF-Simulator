#include "amplifier_engine.h"
#include "attenuator_engine.h"
#include "common.h"
#include "component_library.h"
#include "measurement_chain_runner.h"
#include "network_analyzer_engine.h"
#include "node_graph_engine.h"
#include "nonlinear_model.h"
#include "receiver_performance_measurement.h"
#include "receiver_requirements.h"
#include "receiver_requirements_widget.h"
#include "rf_budget.h"
#include "rf_budget_cascade.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_engine.h"
#include "signal_generator_engine.h"
#include "splitter_engine.h"
#include <algorithm>
#include <catch2/benchmark/catch_benchmark_all.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace {
enum class DroppedTone {
    None,
    LowerIm3,
    LowerIm3OnlyTwoLevels,
    LowerIm3AtOneLevel,
    UpperIm3,
    LowerFundamental,
    DuplicateSamePhase,
    DuplicateQuadrature,
    DuplicateOpposite
};

class TestAmplifier final : public AmplifierEngine {
  public:
    TestAmplifier(int id, NodeGraphEngine &graph, DroppedTone dropped)
        : AmplifierEngine(id, graph), m_dropped(dropped) {}
    void update(double dt) override {
        AmplifierEngine::update(dt);
        if (node().inputs.empty() || !node().inputs[0] || node().outputs.empty())
            return;
        const auto &tones = node().inputs[0]->tones;
        if (tones.size() == 1 && (m_dropped == DroppedTone::DuplicateSamePhase ||
                                  m_dropped == DroppedTone::DuplicateQuadrature ||
                                  m_dropped == DroppedTone::DuplicateOpposite)) {
            auto &output_tones = node().outputs[0].tones;
            const auto fundamental = std::find_if(
                output_tones.begin(), output_tones.end(), [&tones](const Spectrum::Tone &tone) {
                    return std::abs(tone.freq_Hz - tones.front().freq_Hz) < 1.0;
                });
            if (fundamental != output_tones.end()) {
                auto duplicate = *fundamental;
                if (m_dropped == DroppedTone::DuplicateQuadrature)
                    duplicate.phase_deg += 90.0;
                if (m_dropped == DroppedTone::DuplicateOpposite)
                    duplicate.phase_deg += 180.0;
                output_tones.push_back(duplicate);
            }
            return;
        }
        if (m_dropped == DroppedTone::None || tones.size() != 2)
            return;
        const double low = tones[0].freq_Hz;
        const double high = tones[1].freq_Hz;
        if (m_dropped == DroppedTone::LowerIm3OnlyTwoLevels && tones[0].power_dBm <= -78.0)
            return;
        if (m_dropped == DroppedTone::LowerIm3AtOneLevel &&
            std::abs(tones[0].power_dBm + 60.0) > 1e-9)
            return;
        const double target = m_dropped == DroppedTone::LowerIm3 ||
                                      m_dropped == DroppedTone::LowerIm3OnlyTwoLevels ||
                                      m_dropped == DroppedTone::LowerIm3AtOneLevel
                                  ? 2.0 * low - high
                              : m_dropped == DroppedTone::UpperIm3 ? 2.0 * high - low
                                                                   : low;
        auto &output_tones = node().outputs[0].tones;
        std::erase_if(output_tones, [target](const Spectrum::Tone &tone) {
            return std::abs(tone.freq_Hz - target) < 1.0;
        });
    }

  private:
    DroppedTone m_dropped;
};

class Scratch_test_receiver_performance_measurements final : public IMeasurementChainScratch {
  public:
    explicit Scratch_test_receiver_performance_measurements(DroppedTone dropped)
        : m_dropped(dropped) {}
    IComponentEngine *createClone(std::string_view type, int id) override {
        if (type == "attenuator")
            return make<AttenuatorEngine>(id);
        if (type == "amplifier" && m_dropped != DroppedTone::None)
            return make<TestAmplifier>(id, m_dropped);
        if (type == "amplifier")
            return make<AmplifierEngine>(id);
        if (type == "generator")
            return make<SignalGeneratorEngine>(id);
        if (type == "rf_switch_spdt")
            return make<RFSwitchEngine>(id);
        if (type == "rf_switch_spdt_2to1")
            return make<RFSwitch2to1Engine>(id);
        return nullptr;
    }

  private:
    DroppedTone m_dropped;
    NodeGraphEngine graph;
    std::vector<std::unique_ptr<IComponentEngine>> owned;
    template <typename T, typename... Args> IComponentEngine *make(int id, Args &&...args) {
        auto ptr = std::make_unique<T>(id, graph, std::forward<Args>(args)...);
        auto *result = ptr.get();
        owned.push_back(std::move(ptr));
        return result;
    }
};

class Host final : public IMeasurementChainHost {
  public:
    explicit Host(std::vector<IComponentEngine *> components,
                  DroppedTone dropped = DroppedTone::None)
        : m_dropped(dropped) {
        for (auto *component : components)
            by_node[component->graphNodeId()] = component;
    }
    IComponentEngine *componentForNode(int node) const override {
        const auto it = by_node.find(node);
        return it == by_node.end() ? nullptr : it->second;
    }
    std::unique_ptr<IMeasurementChainScratch> beginScratchPass() const override {
        ++scratch_passes;
        return std::make_unique<Scratch_test_receiver_performance_measurements>(m_dropped);
    }
    mutable int scratch_passes = 0;

  private:
    DroppedTone m_dropped;
    std::map<int, IComponentEngine *> by_node;
};

struct Circuit {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator{1, graph};
    AttenuatorEngine attenuator{2, graph};
    AmplifierEngine amplifier{3, graph};
    Host host{{&generator, &attenuator, &amplifier}};
    Circuit() {
        graph.addLink(generator.outputPinId(), attenuator.inputPinId());
        graph.addLink(attenuator.outputPinId(), amplifier.inputPinId());
        generator.addTone(1.0e9, -10.0);
    }
    int pointB() const { return amplifier.outputPinId(); }
};

ReceiverRequirementsConfig config() {
    ReceiverRequirementsConfig c;
    c.band_start_Hz = 1.0e9;
    c.band_stop_Hz = 2.0e9;
    c.output_power = ReceiverOutputPowerLimits{-100.0, 100.0};
    c.iip3_min_dBm = 0.0;
    c.measurement_conditions.input_level_dBm = -10.0;
    c.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -60.0, -40.0, 2.0};
    return c;
}

ReceiverMeasurementRequest toneRequest(std::optional<double> tone_Hz) {
    ReceiverMeasurementRequest request;
    request.output_power = true;
    request.reference_tone_Hz = tone_Hz;
    return request;
}

bool isFinite(double value) { return std::isfinite(value); }
void runToCompletion(ReceiverPerformanceMeasurementEngine &engine,
                     const ReceiverRequirementsConfig &settings, int point_a, int point_b,
                     const std::vector<double> &grid) {
    // update() spends a wall-clock budget per call; drive the sweep to completion so results do
    // not depend on how fast the machine is.
    engine.update(settings, point_a, point_b, grid);
    for (int update = 0; engine.isInProgress() && update < 1000; ++update)
        engine.update(settings, point_a, point_b, grid);
    REQUIRE_FALSE(engine.isInProgress());
}

// The same sweep loop as runToCompletion, driven through the request overload.
void runRequestToCompletion(ReceiverPerformanceMeasurementEngine &engine,
                            const ReceiverMeasurementRequest &request, int point_a, int point_b,
                            const std::vector<double> &grid) {
    engine.update(request, point_a, point_b, grid);
    for (int update = 0; engine.isInProgress() && update < 1000; ++update)
        engine.update(request, point_a, point_b, grid);
    REQUIRE_FALSE(engine.isInProgress());
}

} // namespace

TEST_CASE("Measured requirements context follows analyzer path and sweep",
          "[receiver_measurements]") {
    Circuit c;
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 1.0e9;
    settings.band_stop_Hz = 2.0e9;
    settings.gain = ReceiverGainLimits{-100.0, 100.0};
    ReceiverRequirementsState state{settings, {}};
    const std::vector<double> grid{0.5e9, 1.0e9, 2.0e9, 2.5e9};
    const std::vector<double> gain{0, 0, 0, 0};
    const auto verdict =
        evaluateReceiverRequirements(state, grid.front(), grid.back(), grid, gain, {}, {}, {});
    auto context = receiverMeasurementContext(c.graph, c.host, c.generator.outputPinId(),
                                              c.pointB(), grid, settings, verdict, false);
    CHECK(context.point_a.find("OUT1") != std::string::npos);
    CHECK(context.point_b.find("OUT1") != std::string::npos);
    CHECK(context.sweep_start_Hz == 0.5e9);
    CHECK(context.sweep_stop_Hz == 2.5e9);
    CHECK(context.reason.empty());

    context =
        receiverMeasurementContext(c.graph, c.host, -1, c.pointB(), grid, settings, verdict, false);
    CHECK(context.point_a == "Not selected");
    CHECK_FALSE(context.reason.empty());
    context = receiverMeasurementContext(c.graph, c.host, 999999, c.pointB(), grid, settings,
                                         verdict, false);
    CHECK(context.point_a == "Unavailable (stale selection)");
    CHECK_FALSE(context.reason.empty());
    c.graph.removeAllLinks();
    context = receiverMeasurementContext(c.graph, c.host, c.generator.outputPinId(), c.pointB(),
                                         grid, settings, verdict, false);
    CHECK(context.reason.find("path") != std::string::npos);
}

TEST_CASE("Measured requirements context explains incomplete coverage", "[receiver_measurements]") {
    Circuit c;
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 1.0e9;
    settings.band_stop_Hz = 2.0e9;
    settings.gain = ReceiverGainLimits{-100.0, 100.0};
    ReceiverRequirementsState state{settings, {}};
    const auto check = [&](const std::vector<double> &grid, const std::vector<double> &gain,
                           bool in_progress) {
        const auto verdict =
            evaluateReceiverRequirements(state, grid.empty() ? 0 : grid.front(),
                                         grid.empty() ? 0 : grid.back(), grid, gain, {}, {}, {});
        return receiverMeasurementContext(c.graph, c.host, c.generator.outputPinId(), c.pointB(),
                                          grid, settings, verdict, in_progress);
    };
    CHECK(check({}, {}, false).reason.find("sweep") != std::string::npos);
    const auto reversed = check({2.5e9, 1.5e9, 0.5e9}, {0, 0, 0}, false);
    CHECK(reversed.sweep_start_Hz == 2.5e9);
    CHECK(reversed.sweep_stop_Hz == 0.5e9);
    CHECK(reversed.reason.find("start") != std::string::npos);
    CHECK(check({1.2e9, 1.8e9}, {0, 0}, false).reason.find("cover") != std::string::npos);
    CHECK(check({0.5e9, 2.5e9}, {0, 0}, false).reason.find("sample") != std::string::npos);
    CHECK(check({1.0e9, 2.0e9}, {0, std::nan("")}, false).reason.find("unavailable") !=
          std::string::npos);
    const std::vector<double> full_band{1.0e9, 2.0e9};
    const std::vector<double> failed_gain{-101.0, std::nan("")};
    const auto failed = evaluateReceiverRequirements(state, full_band.front(), full_band.back(),
                                                     full_band, failed_gain, {}, {}, {});
    CHECK(failed.overall == ReceiverRequirementStatus::Fail);
    CHECK(check(full_band, failed_gain, false).reason.find("unavailable") != std::string::npos);
    settings.output_power = ReceiverOutputPowerLimits{-100.0, 100.0};
    settings.measurement_conditions.input_level_dBm = -30.0;
    state.config = settings;
    CHECK(check({1.0e9, 2.0e9}, {0, 0}, true).reason.find("progress") != std::string::npos);
    settings.gain.reset();
    settings.output_power.reset();
    settings.snr = ReceiverSNRLimit{10.0, 1.0e6};
    state.config = settings;
    CHECK(check({1.0e9, 2.0e9}, {0, 0}, false).reason.find("SNR") != std::string::npos);
    CHECK(check({1.0e9, 1.5e9}, {0, 0}, false).reason.find("SNR") != std::string::npos);
    CHECK(check({}, {}, false).reason.find("SNR") != std::string::npos);
}

TEST_CASE("Receiver measurements reject the wrong Point A output", "[receiver_measurements]") {
    NodeGraphEngine graph;
    SplitterEngine splitter(1, graph);
    AmplifierEngine amplifier(2, graph);
    amplifier.setGain_dB(10.0);
    graph.addLink(splitter.outputPinId(0), amplifier.inputPinId());
    Host host({&splitter, &amplifier});
    NetworkAnalyzerEngine analyzer(graph, host);
    analyzer.setStartFrequency(5.0e6);
    analyzer.setStopFrequency(10.0e6);
    analyzer.setPoints(2);
    analyzer.setPointA(splitter.outputPinId(0));
    analyzer.setPointB(amplifier.outputPinId());
    analyzer.update();
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 5.0e6;
    settings.band_stop_Hz = 10.0e6;
    settings.gain = ReceiverGainLimits{0.0, 20.0};
    settings.output_power = ReceiverOutputPowerLimits{-40.0, 0.0};
    settings.measurement_conditions.input_level_dBm = -20.0;
    ReceiverPerformanceMeasurementEngine receiver(graph, host);
    runToCompletion(receiver, settings, splitter.outputPinId(0), amplifier.outputPinId(),
                    analyzer.sweepFrequencies());
    REQUIRE(std::isfinite(receiver.measurements().output_power_dBm[0]));

    analyzer.setPointA(splitter.outputPinId(1));
    analyzer.update();
    runToCompletion(receiver, settings, splitter.outputPinId(1), amplifier.outputPinId(),
                    analyzer.sweepFrequencies());
    CHECK(std::isnan(receiver.measurements().output_power_dBm[0]));
    const ReceiverRequirementsState state{settings, {}};
    const auto verdict = evaluateReceiverRequirements(
        state, analyzer.startFrequency(), analyzer.stopFrequency(), analyzer.sweepFrequencies(),
        analyzer.gainDb(), analyzer.noiseFigureDb(), receiver.measurements().output_power_dBm, {});
    CHECK(verdict.overall == ReceiverRequirementStatus::Incomplete);
    const auto context =
        receiverMeasurementContext(graph, host, splitter.outputPinId(1), amplifier.outputPinId(),
                                   analyzer.sweepFrequencies(), settings, verdict, false);
    CHECK(context.point_a.find("OUT2") != std::string::npos);
    CHECK(context.reason.find("path") != std::string::npos);
}

TEST_CASE("Receiver measurement engine measures output power through the configured chain",
          "[receiver_measurements]") {
    Circuit c;
    c.attenuator.setAttenuation(7.0);
    c.amplifier.setGain_dB(12.0);
    const auto before = c.generator.serialize();
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, config(), c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    const auto &m = engine.measurements();
    REQUIRE(m.output_power_dBm.size() == 2);
    CHECK(m.output_power_dBm[0] == Catch::Approx(-5.0).margin(1e-8));
    CHECK(m.output_power_dBm[1] == Catch::Approx(-5.0).margin(1e-8));
    CHECK(c.generator.serialize() == before);
}

TEST_CASE("Receiver measurement engine measures SNR in the mode SNR bandwidth",
          "[receiver_measurements]") {
    Circuit c;
    // A 7 dB passive attenuator sets the cascade noise figure to 7 dB; the amplifier is noiseless.
    c.attenuator.setAttenuation(7.0);
    c.amplifier.setGain_dB(12.0);
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 1.0e9;
    settings.band_stop_Hz = 2.0e9;
    settings.snr = ReceiverSNRLimit{10.0, 1.0e6};
    settings.measurement_conditions.input_level_dBm = -30.0;
    const auto expectedSnr = [](double bandwidth_Hz) {
        const double kt_dBm = 10.0 * std::log10(k * T * bandwidth_Hz) + 30.0;
        return -30.0 - kt_dBm - 7.0;
    };
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    const auto &measured = engine.measurements();
    REQUIRE(measured.snr_dB.size() == 2);
    REQUIRE(isFinite(measured.snr_dB[0]));
    REQUIRE(isFinite(measured.snr_dB[1]));
    CHECK(measured.snr_dB[0] == Catch::Approx(expectedSnr(1.0e6)).margin(0.05));
    CHECK(measured.snr_dB[1] == Catch::Approx(expectedSnr(1.0e6)).margin(0.05));

    // The SNR limit bandwidth selects the noise bandwidth; 10x wider costs 10 dB.
    settings.snr->bandwidth_Hz = 10.0e6;
    ReceiverPerformanceMeasurementEngine wider(c.graph, c.host);
    runToCompletion(wider, settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    REQUIRE(wider.measurements().snr_dB.size() == 2);
    REQUIRE(isFinite(wider.measurements().snr_dB[0]));
    CHECK(wider.measurements().snr_dB[0] == Catch::Approx(expectedSnr(10.0e6)).margin(0.05));
    CHECK(measured.snr_dB[0] - wider.measurements().snr_dB[0] == Catch::Approx(10.0).margin(0.05));
}

TEST_CASE("Receiver SNR measurement stays unavailable without an input level and bandwidth",
          "[receiver_measurements]") {
    Circuit c;
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 1.0e9;
    settings.band_stop_Hz = 2.0e9;
    settings.snr = ReceiverSNRLimit{10.0, 1.0e6};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    CHECK_FALSE(engine.isInProgress());
    REQUIRE(engine.measurements().snr_dB.size() == 2);
    CHECK(std::isnan(engine.measurements().snr_dB[0]));
    CHECK(std::isnan(engine.measurements().snr_dB[1]));

    settings.measurement_conditions.input_level_dBm = -30.0;
    settings.snr->bandwidth_Hz = 0.0;
    ReceiverPerformanceMeasurementEngine no_bandwidth(c.graph, c.host);
    no_bandwidth.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    CHECK_FALSE(no_bandwidth.isInProgress());
    REQUIRE(no_bandwidth.measurements().snr_dB.size() == 2);
    CHECK(std::isnan(no_bandwidth.measurements().snr_dB[0]));
}

TEST_CASE("Receiver measurement engine measures out-of-band gain on the A/B path",
          "[receiver_measurements]") {
    Circuit c;
    c.attenuator.setAttenuation(7.0);
    c.amplifier.setGain_dB(12.0);
    ReceiverRequirementsConfig settings;
    settings.band_start_Hz = 1.0e9;
    settings.band_stop_Hz = 2.0e9;
    settings.gain = ReceiverGainLimits{0.0, 20.0};
    settings.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 4.0},
                                {ReceiverOOBSuppressionAnchor::BandStop, 2.5e6, 5.5}};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 2.0e9});
    const auto &measured = engine.measurements();
    REQUIRE(measured.oob_gain_dB.size() == 2);
    CHECK(measured.oob_gain_dB[0] == Catch::Approx(5.0).margin(1e-6));
    CHECK(measured.oob_gain_dB[1] == Catch::Approx(5.0).margin(1e-6));

    // The request form measures each OOB point with the given small-signal stimulus.
    ReceiverMeasurementRequest request;
    request.oob_frequencies_Hz = {2.0025e9, 0.995e9};
    request.oob_stimulus_power_dBm = -40.0;
    ReceiverPerformanceMeasurementEngine requested(c.graph, c.host);
    runRequestToCompletion(requested, request, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(requested.measurements().oob_gain_dB.size() == 2);
    CHECK(requested.measurements().oob_gain_dB[0] == Catch::Approx(5.0).margin(1e-6));
    CHECK(requested.measurements().oob_gain_dB[1] == Catch::Approx(5.0).margin(1e-6));

    // OOB needs gain limits; without gain there are no OOB points to measure.
    settings.gain.reset();
    ReceiverPerformanceMeasurementEngine none(c.graph, c.host);
    none.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9, 2.0e9});
    CHECK(none.measurements().oob_gain_dB.empty());
}

TEST_CASE("Receiver output power coherently combines duplicate-frequency tones by phase",
          "[receiver_measurements]") {
    Circuit c;
    const auto selected = toneRequest(1.0e9);

    ReceiverPerformanceMeasurementEngine single(c.graph, c.host);
    runRequestToCompletion(single, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(isFinite(single.measurements().output_power_dBm[0]));
    const double single_power = single.measurements().output_power_dBm[0];

    Host same_phase_host{{&c.generator, &c.attenuator, &c.amplifier},
                         DroppedTone::DuplicateSamePhase};
    ReceiverPerformanceMeasurementEngine same_phase(c.graph, same_phase_host);
    runRequestToCompletion(same_phase, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(same_phase.measurements().output_power_dBm[0] ==
          Catch::Approx(single_power + 6.020599913).margin(1e-6));

    Host quadrature_host{{&c.generator, &c.attenuator, &c.amplifier},
                         DroppedTone::DuplicateQuadrature};
    ReceiverPerformanceMeasurementEngine quadrature(c.graph, quadrature_host);
    runRequestToCompletion(quadrature, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(quadrature.measurements().output_power_dBm[0] ==
          Catch::Approx(single_power + 3.010299957).margin(1e-6));

    Host opposite_host{{&c.generator, &c.attenuator, &c.amplifier}, DroppedTone::DuplicateOpposite};
    ReceiverPerformanceMeasurementEngine opposite(c.graph, opposite_host);
    opposite.update(selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK_FALSE(isFinite(opposite.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver source resolves one tone automatically and explicit selection among tones",
          "[receiver_measurements]") {
    Circuit c;
    c.generator.addTone(1.1e9, -20.0);
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runRequestToCompletion(engine, toneRequest(1.1e9), c.generator.outputPinId(),
                           c.attenuator.outputPinId(), {1.0e9});
    CHECK(engine.measurements().output_power_dBm[0] == Catch::Approx(-20.0));
    runRequestToCompletion(engine, toneRequest(1.0e9), c.generator.outputPinId(),
                           c.attenuator.outputPinId(), {1.0e9});
    CHECK(engine.measurements().output_power_dBm[0] == Catch::Approx(-10.0));
    engine.update(toneRequest(1.2e9), c.generator.outputPinId(), c.attenuator.outputPinId(),
                  {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver measurement rejects missing, removed, duplicate and ambiguous sources",
          "[receiver_measurements]") {
    Circuit c;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(toneRequest(1.0e9), -1, c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
    c.generator.addTone(1.1e9, -20.0);
    engine.update(toneRequest(std::nullopt), c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
    c.generator.removeTone(1);
    c.generator.addTone(1.0e9, -11.0);
    engine.update(toneRequest(1.0e9), c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
    c.generator.removeTone(1);
    runRequestToCompletion(engine, toneRequest(1.0e9), c.generator.outputPinId(), c.pointB(),
                           {1.0e9});
    CHECK(isFinite(engine.measurements().output_power_dBm[0]));
    c.generator.updateTone(0, 1.2e9, -10.0);
    engine.update(toneRequest(1.0e9), c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver source requires a generator and a resolvable tone", "[receiver_measurements]") {
    Circuit c;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    const auto selected = toneRequest(std::nullopt);
    runRequestToCompletion(engine, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(engine.measurements().output_power_dBm[0] == Catch::Approx(-10.0));
    c.generator.removeTone(0);
    engine.update(selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
    c.generator.addTone(1.0e9, -10.0);
    engine.update(selected, c.attenuator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver config measures output power at the explicit input level",
          "[receiver_measurements]") {
    Circuit c; // generator tone stays at -10 dBm
    c.attenuator.setAttenuation(7.0);
    c.amplifier.setGain_dB(12.0);
    auto s = config();
    s.iip3_min_dBm.reset();
    s.measurement_conditions.input_level_dBm = -30.0;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, s, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    CHECK(engine.measurements().output_power_dBm[0] == Catch::Approx(-25.0).margin(1e-8));
    CHECK(engine.measurements().output_power_dBm[1] == Catch::Approx(-25.0).margin(1e-8));
}

TEST_CASE("Receiver config without an input level leaves output power unavailable",
          "[receiver_measurements]") {
    Circuit c;
    auto s = config();
    s.iip3_min_dBm.reset();
    s.measurement_conditions.input_level_dBm.reset();
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(s, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK_FALSE(engine.isInProgress());
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver request input level needs no generator at Point A",
          "[receiver_measurements][request]") {
    Circuit c;
    c.amplifier.setGain_dB(12.0);
    ReceiverMeasurementRequest r;
    r.output_power = true;
    r.input_level_dBm = -30.0;
    r.reference_tone_Hz = 1.2e9; // unmatched; must be ignored
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(r, c.attenuator.outputPinId(), c.pointB(), {1.0e9});
    for (int i = 0; engine.isInProgress() && i < 1000; ++i)
        engine.update(r, c.attenuator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(engine.measurements().output_power_dBm[0] == Catch::Approx(-18.0).margin(1e-8));
}

TEST_CASE("Receiver IIP3 estimates single and cascaded nonlinear stages on both IM3 sides",
          "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setGain_dB(10.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -80.0, -50.0, 2.0};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(isFinite(engine.measurements().iip3_dBm[0]));
    CHECK(engine.measurements().iip3_dBm[0] == Catch::Approx(30.0).margin(1.5));

    auto cascade = std::make_unique<AmplifierEngine>(4, c.graph);
    cascade->setGain_dB(5.0);
    cascade->setEnableNonlinear(true);
    cascade->setOIP3_dBm(36.0);
    cascade->setP1dB_dBm(90.0);
    c.graph.addLink(c.amplifier.outputPinId(), cascade->inputPinId());
    Host cascade_host{{&c.generator, &c.attenuator, &c.amplifier, cascade.get()}};
    ReceiverPerformanceMeasurementEngine cascade_engine(c.graph, cascade_host);
    runToCompletion(cascade_engine, settings, c.generator.outputPinId(), cascade->outputPinId(),
                    {1.0e9});
    REQUIRE(isFinite(cascade_engine.measurements().iip3_dBm[0]));
    const double expected =
        -10.0 * std::log10(std::pow(10.0, -30.0 / 10.0) + std::pow(10.0, -21.0 / 10.0));
    CHECK(cascade_engine.measurements().iip3_dBm[0] == Catch::Approx(expected).margin(2.0));
    CHECK(receiverIIP3LevelCount(*settings.measurement_conditions.iip3) == 16);
}
TEST_CASE("Receiver IIP3 preserves the analytic estimate with 1 Hz tone spacing",
          "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setGain_dB(10.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -80.0, -50.0, 2.0};

    ReceiverPerformanceMeasurementEngine ordinary_spacing(c.graph, c.host);
    runToCompletion(ordinary_spacing, settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(isFinite(ordinary_spacing.measurements().iip3_dBm[0]));

    settings.measurement_conditions.iip3->tone_spacing_Hz = 1.0;
    ReceiverPerformanceMeasurementEngine one_hz_spacing(c.graph, c.host);
    runToCompletion(one_hz_spacing, settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(isFinite(one_hz_spacing.measurements().iip3_dBm[0]));
    CHECK(one_hz_spacing.measurements().iip3_dBm[0] == Catch::Approx(30.0).margin(1.5));
    CHECK(one_hz_spacing.measurements().iip3_dBm[0] ==
          Catch::Approx(ordinary_spacing.measurements().iip3_dBm[0]).margin(1e-8));
}

TEST_CASE("Receiver measurement skips disabled metrics across a full sweep",
          "[receiver_measurements]") {
    Circuit c;
    auto disabled = config();
    disabled.output_power.reset();
    disabled.iip3_min_dBm.reset();

    std::vector<double> sweep;
    constexpr std::size_t points = 2001;
    sweep.reserve(points);
    for (std::size_t i = 0; i < points; ++i)
        sweep.push_back(1.0e9 + static_cast<double>(i) * 5.0e5);

    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(disabled, c.generator.outputPinId(), c.pointB(), sweep);
    CHECK_FALSE(engine.isInProgress());
    REQUIRE(engine.measurements().output_power_dBm.size() == points);
    CHECK(std::all_of(engine.measurements().output_power_dBm.begin(),
                      engine.measurements().output_power_dBm.end(),
                      [](double power) { return std::isnan(power); }));
}

TEST_CASE("Receiver IIP3 measurement leaves disabled output power unavailable",
          "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setGain_dB(10.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto iip3_only = config();
    iip3_only.output_power.reset();
    iip3_only.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -80.0, -50.0, 2.0};

    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runToCompletion(engine, iip3_only, c.generator.outputPinId(), c.pointB(), {1.0e9});
    REQUIRE(isFinite(engine.measurements().iip3_dBm[0]));
    REQUIRE(engine.measurements().output_power_dBm.size() == 1);
    CHECK(std::isnan(engine.measurements().output_power_dBm[0]));
}

TEST_CASE("Receiver IIP3 retains fixed spacing and rejects unsupported edges and invalid fits",
          "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(35.0);
    c.amplifier.setP1dB_dBm(90.0);
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{20.0e6, -60.0, -40.0, 2.0};
    runToCompletion(engine, settings, c.generator.outputPinId(), c.pointB(),
                    {5.0e6, 10.0e6, 1.1e9});
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
    CHECK(std::isnan(engine.measurements().iip3_dBm[1]));
    CHECK(isFinite(engine.measurements().iip3_dBm[2]));
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -60.0, -40.0, 2.0};
    const std::vector<double> boundary_frequencies = {19.999e9, 19.9995e9, 19.997e9, 1.1e9};
    engine.update(settings, c.generator.outputPinId(), c.pointB(), boundary_frequencies);
    for (int update = 0; engine.isInProgress() && update < 64; ++update)
        engine.update(settings, c.generator.outputPinId(), c.pointB(), boundary_frequencies);
    REQUIRE_FALSE(engine.isInProgress());
    // The first point puts only the upper IM3 product above MAX_FREQ; the
    // second puts the upper fundamental above it. The third lands the upper
    // IM3 product exactly on MAX_FREQ and remains measurable.
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
    CHECK(std::isnan(engine.measurements().iip3_dBm[1]));
    CHECK(isFinite(engine.measurements().iip3_dBm[2]));
    CHECK(isFinite(engine.measurements().iip3_dBm[3]));
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, 20.0, 40.0, 2.0};
    engine.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
    CHECK(receiverIIP3LevelCount(*settings.measurement_conditions.iip3) == 11);
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -50.0, -40.0, 0.09};
    CHECK_FALSE(receiverIIP3LevelCount(*settings.measurement_conditions.iip3).has_value());
}

TEST_CASE("Receiver IIP3 is unavailable when fundamentals or IM3 are absent or invalid",
          "[receiver_measurements]") {
    Circuit c;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -60.0, -40.0, 2.0};
    // A linear stage produces fundamentals but no third-order products.
    engine.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
    settings.measurement_conditions.iip3->input_step_dB = 0.0;
    engine.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
    CHECK(receiverIIP3LevelCount(*settings.measurement_conditions.iip3) == std::nullopt);
}

TEST_CASE("Receiver IIP3 rejects a missing fundamental and requires both IM3 side fits",
          "[receiver_measurements]") {
    // update() spends a wall-clock budget per call, so one call may leave the sweep
    // in progress on a slow or loaded machine. Drive each sweep to completion first.
    auto settle = [](ReceiverPerformanceMeasurementEngine &engine, const auto &settings,
                     const Circuit &c) {
        runToCompletion(engine, settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    };

    Circuit c;
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -80.0, -50.0, 2.0};
    ReceiverPerformanceMeasurementEngine reference(c.graph, c.host);
    settle(reference, settings, c);
    REQUIRE(isFinite(reference.measurements().iip3_dBm[0]));

    Host missing_side{{&c.generator, &c.attenuator, &c.amplifier}, DroppedTone::LowerIm3};
    ReceiverPerformanceMeasurementEngine one_side(c.graph, missing_side);
    settle(one_side, settings, c);
    CHECK(std::isnan(one_side.measurements().iip3_dBm[0]));

    Host one_missing_level{{&c.generator, &c.attenuator, &c.amplifier},
                           DroppedTone::LowerIm3AtOneLevel};
    ReceiverPerformanceMeasurementEngine one_missing_level_engine(c.graph, one_missing_level);
    settle(one_missing_level_engine, settings, c);
    CHECK(isFinite(one_missing_level_engine.measurements().iip3_dBm[0]));

    Host insufficient_side{{&c.generator, &c.attenuator, &c.amplifier},
                           DroppedTone::LowerIm3OnlyTwoLevels};
    ReceiverPerformanceMeasurementEngine insufficient(c.graph, insufficient_side);
    settle(insufficient, settings, c);
    CHECK(std::isnan(insufficient.measurements().iip3_dBm[0]));

    Host missing_fundamental{{&c.generator, &c.attenuator, &c.amplifier},
                             DroppedTone::LowerFundamental};
    ReceiverPerformanceMeasurementEngine no_fundamental(c.graph, missing_fundamental);
    settle(no_fundamental, settings, c);
    CHECK(std::isnan(no_fundamental.measurements().iip3_dBm[0]));
}

TEST_CASE("Receiver IIP3 rejects a compressed nonlinear power range", "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setGain_dB(10.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(20.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -20.0, 20.0, 2.0};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(settings, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(std::isnan(engine.measurements().iip3_dBm[0]));
}

TEST_CASE("Receiver measurement cache reuses unchanged request and invalidates changed request",
          "[receiver_measurements]") {
    Circuit c;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    auto selected = config();
    selected.iip3_min_dBm.reset();
    runToCompletion(engine, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    const int prepared = c.host.scratch_passes;
    const double result = engine.measurements().output_power_dBm[0];
    runToCompletion(engine, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(c.host.scratch_passes == prepared);
    CHECK(engine.measurements().output_power_dBm[0] == result);
    c.attenuator.setAttenuation(1.0);
    runToCompletion(engine, selected, c.generator.outputPinId(), c.pointB(), {1.0e9});
    CHECK(c.host.scratch_passes > prepared);
}

TEST_CASE(
    "Receiver measurement cache keeps samples across limit, band, dormant, and off-path edits",
    "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    SignalGeneratorEngine off_path_source{4, c.graph};
    AttenuatorEngine off_path_load{5, c.graph};
    const std::vector<double> grid{1.0e9};
    const int point_a = c.generator.outputPinId();

    SECTION("pass/fail limits, band edges, and off-path links do not change the request") {
        ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
        auto settings = config();
        runToCompletion(engine, settings, point_a, c.pointB(), grid);
        const int prepared = c.host.scratch_passes;
        const auto before = engine.measurements();
        REQUIRE(isFinite(before.output_power_dBm[0]));
        REQUIRE(isFinite(before.iip3_dBm[0]));

        const auto expectCached = [&](const ReceiverRequirementsConfig &edited) {
            engine.update(edited, point_a, c.pointB(), grid);
            CHECK_FALSE(engine.isInProgress());
            CHECK(c.host.scratch_passes == prepared);
            CHECK(engine.measurements().output_power_dBm == before.output_power_dBm);
            CHECK(engine.measurements().iip3_dBm == before.iip3_dBm);
        };

        settings.band_start_Hz = 0.9e9;
        settings.band_stop_Hz = 3.0e9;
        expectCached(settings);
        settings.gain = ReceiverGainLimits{-5.0, 30.0};
        settings.nf_max_dB = 6.0;
        expectCached(settings);
        settings.output_power = ReceiverOutputPowerLimits{-50.0, 10.0};
        settings.iip3_min_dBm = -25.0;
        expectCached(settings);
        c.graph.addLink(off_path_source.outputPinId(), off_path_load.inputPinId());
        expectCached(settings);
    }

    SECTION("conditions of a disabled metric do not change the request") {
        ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
        auto settings = config();
        settings.output_power.reset();
        settings.iip3_min_dBm.reset();
        engine.update(settings, point_a, c.pointB(), grid);
        const int prepared = c.host.scratch_passes;

        settings.measurement_conditions.input_level_dBm = -15.0;
        engine.update(settings, point_a, c.pointB(), grid);
        CHECK(c.host.scratch_passes == prepared);
        settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{4.0e6, -50.0, -30.0, 1.0};
        engine.update(settings, point_a, c.pointB(), grid);
        CHECK(c.host.scratch_passes == prepared);
    }
}

TEST_CASE("Receiver measurement cache invalidates on every measured input",
          "[receiver_measurements]") {
    Circuit c;
    const int point_a = c.generator.outputPinId();
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    auto settings = config();
    std::vector<double> grid{1.0e9};
    runToCompletion(engine, settings, point_a, c.pointB(), grid);

    const auto expectReset = [&](const char *edit) {
        INFO(edit);
        const int prepared = c.host.scratch_passes;
        engine.update(settings, point_a, c.pointB(), grid);
        CHECK(c.host.scratch_passes > prepared);
        runToCompletion(engine, settings, point_a, c.pointB(), grid);
    };

    grid.push_back(1.1e9);
    expectReset("sweep grid");
    c.generator.removeTone(0);
    c.generator.addTone(1.0e9, -12.0);
    expectReset("Point A generator state");
    c.amplifier.setGain_dB(3.0);
    expectReset("on-path component state");
    settings.measurement_conditions.input_level_dBm = -15.0;
    expectReset("enabled input level");
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{4.0e6, -60.0, -40.0, 2.0};
    expectReset("enabled IIP3 conditions");
    settings.output_power.reset();
    expectReset("output power disabled");
    settings.iip3_min_dBm.reset();
    expectReset("IIP3 disabled");
    settings.iip3_min_dBm = 0.0;
    expectReset("IIP3 re-enabled");
    settings.iip3_min_dBm.reset();
    settings.snr = ReceiverSNRLimit{10.0, 1.0e6};
    expectReset("SNR enabled");
    settings.snr->bandwidth_Hz = 2.0e6;
    expectReset("SNR bandwidth");
    settings.snr.reset();
    settings.input_p1db_min_dBm = 5.0;
    settings.measurement_conditions.p1db = ReceiverP1dBTestSettings{-20.0, 10.0, 2.0};
    expectReset("P1dB enabled");
    settings.measurement_conditions.p1db->input_step_dB = 4.0;
    expectReset("P1dB sweep settings");
    settings.input_p1db_min_dBm.reset();
    expectReset("P1dB disabled");
    settings.gain = ReceiverGainLimits{-5.0, 30.0};
    settings.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStart, -5.0e6, 4.0}};
    expectReset("OOB point added");
    settings.oob_suppression = {{ReceiverOOBSuppressionAnchor::BandStop, 2.5e6, 4.0}};
    expectReset("OOB point frequency");
    const int prepared = c.host.scratch_passes;
    engine.update(settings, point_a, c.pointB(), grid, -20.0);
    CHECK(c.host.scratch_passes > prepared);
}

TEST_CASE("Receiver limit edits keep in-progress work and re-evaluate retained samples",
          "[receiver_measurements]") {
    Circuit c;
    const int point_a = c.generator.outputPinId();
    auto settings = config();
    settings.iip3_min_dBm.reset();
    std::vector<double> grid;
    constexpr std::size_t points = 1000;
    for (std::size_t i = 0; i < points; ++i)
        grid.push_back(1.0e9 + static_cast<double>(i) * (1.0e9 / (points - 1)));
    const auto finiteCount = [](const std::vector<double> &values) {
        return std::count_if(values.begin(), values.end(), isFinite);
    };

    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(settings, point_a, c.pointB(), grid);
    for (int update = 0; engine.isInProgress() && update < 1000 &&
                         finiteCount(engine.measurements().output_power_dBm) == 0;
         ++update)
        engine.update(settings, point_a, c.pointB(), grid);
    const auto measured_before = finiteCount(engine.measurements().output_power_dBm);
    REQUIRE(measured_before > 0);
    const int prepared = c.host.scratch_passes;

    settings.output_power = ReceiverOutputPowerLimits{-40.0, 40.0};
    engine.update(settings, point_a, c.pointB(), grid);
    CHECK(c.host.scratch_passes == prepared);
    CHECK(finiteCount(engine.measurements().output_power_dBm) >= measured_before);
    runToCompletion(engine, settings, point_a, c.pointB(), grid);
    CHECK(c.host.scratch_passes == prepared);

    const auto &output = engine.measurements().output_power_dBm;
    REQUIRE(finiteCount(output) == static_cast<std::ptrdiff_t>(points));
    const double observed = *std::min_element(output.begin(), output.end());
    ReceiverRequirementsState state;
    const std::vector<double> unavailable(points, std::numeric_limits<double>::quiet_NaN());
    const auto evaluate = [&](double minimum_dBm) {
        settings.output_power = ReceiverOutputPowerLimits{minimum_dBm, 40.0};
        state.config = settings;
        engine.update(settings, point_a, c.pointB(), grid);
        return evaluateReceiverRequirements(state, grid.front(), grid.back(), grid, unavailable,
                                            unavailable, engine.measurements().output_power_dBm,
                                            engine.measurements().iip3_dBm)
            .output_power.status;
    };
    CHECK(evaluate(observed - 1.0) == ReceiverRequirementStatus::Pass);
    CHECK(evaluate(observed + 1.0) == ReceiverRequirementStatus::Fail);
    CHECK(c.host.scratch_passes == prepared);
}
TEST_CASE("Receiver measurement resumes incremental in-band work and resets changed requests",
          "[receiver_measurements]") {
    Circuit c;
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -120.0, -20.0, 1.0};
    REQUIRE(receiverIIP3LevelCount(*settings.measurement_conditions.iip3) == 101);

    std::vector<double> full_band_grid;
    constexpr std::size_t points = 1000;
    full_band_grid.reserve(points);
    for (std::size_t i = 0; i < points; ++i)
        full_band_grid.push_back(1.0e9 + static_cast<double>(i) * (1.0e9 / (points - 1)));

    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.update(settings, c.generator.outputPinId(), c.pointB(), full_band_grid);
    CHECK(engine.isInProgress());
    const auto &partial = engine.measurements();
    REQUIRE(partial.output_power_dBm.size() == points);
    REQUIRE(partial.iip3_dBm.size() == points);
    CHECK(isFinite(partial.output_power_dBm.front()));
    CHECK(std::isnan(partial.output_power_dBm.back()));
    CHECK(std::isnan(partial.iip3_dBm.back()));

    ReceiverRequirementsState state;
    state.config = settings;
    std::vector<double> unavailable(points, std::numeric_limits<double>::quiet_NaN());
    const auto evaluation = evaluateReceiverRequirements(
        state, full_band_grid.front(), full_band_grid.back(), full_band_grid, unavailable,
        unavailable, partial.output_power_dBm, partial.iip3_dBm);
    CHECK(evaluation.overall == ReceiverRequirementStatus::Incomplete);

    const int prepared_passes = c.host.scratch_passes;
    const double retained_front = partial.output_power_dBm.front();
    engine.update(settings, c.generator.outputPinId(), c.pointB(), full_band_grid);
    CHECK(engine.isInProgress());
    CHECK(c.host.scratch_passes == prepared_passes);

    settings.measurement_conditions.input_level_dBm = -12.0;
    engine.update(settings, c.generator.outputPinId(), c.pointB(), full_band_grid);
    CHECK(engine.isInProgress());
    CHECK(c.host.scratch_passes > prepared_passes);
    const auto &reset = engine.measurements();
    REQUIRE(reset.output_power_dBm.size() == points);
    REQUIRE(reset.iip3_dBm.size() == points);
    // A changed input level resets the retained samples, then the same update
    // call immediately measures the first center at the new level. The chain is
    // linear and flat, so the fresh sample is 2 dB below the retained -10 dBm
    // one and every finite sample equals the -12 dBm value; a stale sample
    // would still be finite and would pass an is-finite check alone. The sweep
    // still cannot reach the far end.
    const double fresh_front = reset.output_power_dBm.front();
    CHECK(fresh_front == Catch::Approx(retained_front - 2.0).margin(1e-6));
    std::size_t finite_samples = 0;
    for (const double power : reset.output_power_dBm) {
        if (!isFinite(power))
            continue;
        ++finite_samples;
        CHECK(power == Catch::Approx(fresh_front).margin(1e-3));
    }
    CHECK(finite_samples > 0);
    CHECK(std::isnan(reset.output_power_dBm.back()));
}

TEST_CASE("Receiver measurement run cap bounds the chain runs of every update",
          "[receiver_measurements]") {
    Circuit c;
    auto output_only = config();
    output_only.iip3_min_dBm.reset();
    constexpr std::size_t points = 10;
    std::vector<double> grid;
    grid.reserve(points);
    for (std::size_t i = 0; i < points; ++i)
        grid.push_back(1.0e9 + static_cast<double>(i) * 1.0e6);
    const auto finiteCount = [](const std::vector<double> &values) {
        return std::count_if(values.begin(), values.end(), isFinite);
    };

    // Output power alone costs one chain run per sweep point, so a cap of 3
    // leaves this sweep running after the first update and needs at least
    // ceil(10 / 3) = 4 updates, however fast the build runs.
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    engine.setMaxRunsPerUpdate(3);
    engine.update(output_only, c.generator.outputPinId(), c.pointB(), grid);
    CHECK(engine.isInProgress());
    CHECK(finiteCount(engine.measurements().output_power_dBm) <= 3);
    int updates = 1;
    for (; engine.isInProgress() && updates < 100; ++updates)
        engine.update(output_only, c.generator.outputPinId(), c.pointB(), grid);
    REQUIRE_FALSE(engine.isInProgress());
    CHECK(updates >= 4);
    CHECK(finiteCount(engine.measurements().output_power_dBm) ==
          static_cast<std::ptrdiff_t>(points));

    // Clearing the cap restores the time-only budget, within which a fresh
    // request this small completes in one update.
    engine.setMaxRunsPerUpdate(std::nullopt);
    grid.pop_back();
    engine.update(output_only, c.generator.outputPinId(), c.pointB(), grid);
    CHECK_FALSE(engine.isInProgress());
    CHECK(finiteCount(engine.measurements().output_power_dBm) ==
          static_cast<std::ptrdiff_t>(points - 1));
}

TEST_CASE("Receiver IIP3 benchmark covers maximum 101 levels on full analyzer grid",
          "[.bench][bench]") {
    Circuit c;
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(40.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -120.0, -20.0, 1.0};
    REQUIRE(receiverIIP3LevelCount(*settings.measurement_conditions.iip3) == 101);
    std::vector<double> full_grid;
    constexpr std::size_t points = 2001;
    for (std::size_t i = 0; i < points; ++i)
        full_grid.push_back(1.0e9 + static_cast<double>(i) * (5.0e9 / 2000.0));
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    int sample = 0;
    BENCHMARK("full-grid 101-level receiver recompute") {
        // Force a fresh request on every sample by nudging the Point A generator
        // tone, a real measured input, without changing the workload.
        c.generator.removeTone(0);
        c.generator.addTone(1.0e9, (++sample % 2 == 0) ? -10.0 : -10.001);
        engine.update(settings, c.generator.outputPinId(), c.pointB(), full_grid);
        for (int update = 0; engine.isInProgress() && update < 1000; ++update)
            engine.update(settings, c.generator.outputPinId(), c.pointB(), full_grid);
        REQUIRE_FALSE(engine.isInProgress());
        return engine.measurements().iip3_dBm;
    };
    BENCHMARK("unchanged cached full-grid 101-level update") {
        engine.update(settings, c.generator.outputPinId(), c.pointB(), full_grid);
        return engine.measurements().iip3_dBm;
    };
}

namespace {
// Issue #169's switched filter bank: a 1:2 switch fans out to two parallel
// branches that rejoin at a 2:1 switch. Attenuators stand in for the filters
// so expected values are exact; both switches keep their 0.5 dB insertion
// loss and 40 dB isolation.
struct FilterBank_test_receiver_performance_measurements {
    NodeGraphEngine graph;
    SignalGeneratorEngine generator{1, graph};
    RFSwitchEngine fan_out{2, graph};
    AttenuatorEngine branch_1{3, graph};
    AttenuatorEngine branch_2{4, graph};
    RFSwitch2to1Engine fan_in{5, graph};
    Host host{{&generator, &fan_out, &branch_1, &branch_2, &fan_in}};
    FilterBank_test_receiver_performance_measurements() {
        branch_1.setAttenuation(3.0);
        branch_2.setAttenuation(10.0);
        graph.addLink(generator.outputPinId(), fan_out.inputPinId(0));
        graph.addLink(fan_out.outputPinId(0), branch_1.inputPinId());
        graph.addLink(fan_out.outputPinId(1), branch_2.inputPinId());
        graph.addLink(branch_1.outputPinId(), fan_in.inputPinId(0));
        graph.addLink(branch_2.outputPinId(), fan_in.inputPinId(1));
        generator.addTone(1.0e9, -10.0);
    }
};

// Power of two in-phase tones combined as RMS-voltage phasors.
double inPhaseSum_dBm(double a_dBm, double b_dBm) {
    return 20.0 * std::log10(std::pow(10.0, a_dBm / 20.0) + std::pow(10.0, b_dBm / 20.0));
}
} // namespace

TEST_CASE("Receiver output power measures through a switched filter bank",
          "[receiver_measurements][issue169]") {
    FilterBank_test_receiver_performance_measurements bank;
    auto settings = config();
    settings.iip3_min_dBm.reset();
    const auto measure = [&](int fan_out_throw, int fan_in_throw) {
        bank.fan_out.setActiveThrow(fan_out_throw);
        bank.fan_in.setActiveThrow(fan_in_throw);
        ReceiverPerformanceMeasurementEngine engine(bank.graph, bank.host);
        runToCompletion(engine, settings, bank.generator.outputPinId(), bank.fan_in.outputPinId(),
                        {1.0e9});
        REQUIRE(engine.measurements().output_power_dBm.size() == 1);
        return engine.measurements().output_power_dBm[0];
    };

    // Matched throws: the selected branch at insertion loss plus the other
    // branch leaking through both switches' isolation. Neither path shifts
    // phase, so the two add in phase; the leakage sits 86 dB below the
    // selected tone on T1 and 72 dB on T2 (the branches differ by 7 dB),
    // raising output power above the selected path alone by 0.0004 dB and
    // 0.0022 dB.
    CHECK(measure(0, 0) ==
          Catch::Approx(inPhaseSum_dBm(-10.0 - 0.5 - 3.0 - 0.5, -10.0 - 40.0 - 10.0 - 40.0))
              .margin(1e-9));
    CHECK(measure(1, 1) ==
          Catch::Approx(inPhaseSum_dBm(-10.0 - 0.5 - 10.0 - 0.5, -10.0 - 40.0 - 3.0 - 40.0))
              .margin(1e-9));
    // Mismatched throws: each branch passes one switch at isolation, and the
    // stronger T1 leakage is summed in. The analyzer's first-tone Gain keeps
    // only the selected (T2) throw, so the generator tone plus that Gain
    // (-60.5 dBm) reads 10.2 dB below this output power (-50.29 dBm).
    CHECK(measure(0, 1) ==
          Catch::Approx(inPhaseSum_dBm(-10.0 - 40.0 - 10.0 - 0.5, -10.0 - 0.5 - 3.0 - 40.0))
              .margin(1e-9));
}

TEST_CASE("Receiver IIP3 through a switched filter bank matches the selected branch alone",
          "[receiver_measurements][issue169]") {
    const auto make_nonlinear = [](AmplifierEngine &amplifier) {
        amplifier.setGain_dB(10.0);
        amplifier.setEnableNonlinear(true);
        amplifier.setOIP3_dBm(40.0);
        amplifier.setP1dB_dBm(90.0);
    };
    auto settings = config();
    settings.measurement_conditions.iip3 = ReceiverIIP3TestSettings{2.0e6, -80.0, -50.0, 2.0};

    // Reference: the selected branch alone, behind the fan-out's 0.5 dB
    // insertion loss.
    Circuit branch_alone;
    branch_alone.attenuator.setAttenuation(0.5);
    make_nonlinear(branch_alone.amplifier);
    ReceiverPerformanceMeasurementEngine reference(branch_alone.graph, branch_alone.host);
    runToCompletion(reference, settings, branch_alone.generator.outputPinId(),
                    branch_alone.pointB(), {1.0e9});
    const double reference_iip3 = reference.measurements().iip3_dBm[0];
    REQUIRE(isFinite(reference_iip3));

    // The bank: the nonlinear amplifier on T1, a linear attenuator on T2, and
    // both switches on T1.
    NodeGraphEngine graph;
    SignalGeneratorEngine generator(1, graph);
    RFSwitchEngine fan_out(2, graph);
    AmplifierEngine amplifier(3, graph);
    AttenuatorEngine other(4, graph);
    RFSwitch2to1Engine fan_in(5, graph);
    make_nonlinear(amplifier);
    other.setAttenuation(10.0);
    generator.addTone(1.0e9, -10.0);
    graph.addLink(generator.outputPinId(), fan_out.inputPinId(0));
    graph.addLink(fan_out.outputPinId(0), amplifier.inputPinId());
    graph.addLink(fan_out.outputPinId(1), other.inputPinId());
    graph.addLink(amplifier.outputPinId(), fan_in.inputPinId(0));
    graph.addLink(other.outputPinId(), fan_in.inputPinId(1));
    Host host{{&generator, &fan_out, &amplifier, &other, &fan_in}};
    ReceiverPerformanceMeasurementEngine engine(graph, host);
    runToCompletion(engine, settings, generator.outputPinId(), fan_in.outputPinId(), {1.0e9});

    // The fan-in's insertion loss lowers the fundamental and IM3 lines alike,
    // and the T2 leakage is linear and 99 dB below the selected fundamental
    // (shifting it by at most 1e-4 dB), so the input-referred intercept is the
    // branch's own.
    const double bank_iip3 = engine.measurements().iip3_dBm[0];
    REQUIRE(isFinite(bank_iip3));
    CHECK(bank_iip3 == Catch::Approx(reference_iip3).margin(1e-3));
}

namespace {
// Element-wise equality that treats NaN as equal to NaN, so unavailable values compare equal.
bool sameSamples(const std::vector<double> &left, const std::vector<double> &right) {
    if (left.size() != right.size())
        return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        const bool both_nan = std::isnan(left[index]) && std::isnan(right[index]);
        if (!both_nan && left[index] != right[index])
            return false;
    }
    return true;
}
} // namespace

TEST_CASE("Receiver request overload measures exactly what the config overload measures",
          "[receiver_measurements][request]") {
    Circuit c;
    c.attenuator.setAttenuation(7.0);
    c.amplifier.setGain_dB(12.0);
    const std::vector<double> grid{1.0e9, 1.1e9};

    SECTION("output power only") {
        auto settings = config();
        settings.iip3_min_dBm.reset();
        settings.measurement_conditions.iip3.reset();
        ReceiverMeasurementRequest request;
        request.output_power = true;
        request.reference_tone_Hz = 1.0e9;

        ReceiverPerformanceMeasurementEngine by_config(c.graph, c.host);
        ReceiverPerformanceMeasurementEngine by_request(c.graph, c.host);
        runToCompletion(by_config, settings, c.generator.outputPinId(), c.pointB(), grid);
        runRequestToCompletion(by_request, request, c.generator.outputPinId(), c.pointB(), grid);
        REQUIRE(by_request.measurements().output_power_dBm.size() == 2);
        CHECK(isFinite(by_request.measurements().output_power_dBm[0]));
        CHECK(sameSamples(by_request.measurements().output_power_dBm,
                          by_config.measurements().output_power_dBm));
        CHECK(sameSamples(by_request.measurements().iip3_dBm, by_config.measurements().iip3_dBm));
    }

    SECTION("output power and IIP3") {
        c.amplifier.setEnableNonlinear(true);
        const auto settings = config();
        ReceiverMeasurementRequest request;
        request.output_power = true;
        request.reference_tone_Hz = 1.0e9;
        request.iip3 = true;
        request.iip3_settings = ReceiverIIP3TestSettings{2.0e6, -60.0, -40.0, 2.0};

        ReceiverPerformanceMeasurementEngine by_config(c.graph, c.host);
        ReceiverPerformanceMeasurementEngine by_request(c.graph, c.host);
        runToCompletion(by_config, settings, c.generator.outputPinId(), c.pointB(), grid);
        runRequestToCompletion(by_request, request, c.generator.outputPinId(), c.pointB(), grid);
        REQUIRE(by_request.measurements().output_power_dBm.size() == 2);
        CHECK(isFinite(by_request.measurements().output_power_dBm[0]));
        CHECK(sameSamples(by_request.measurements().output_power_dBm,
                          by_config.measurements().output_power_dBm));
        CHECK(sameSamples(by_request.measurements().iip3_dBm, by_config.measurements().iip3_dBm));
    }
}

TEST_CASE("Receiver request with an unmatched reference tone leaves output power unavailable",
          "[receiver_measurements][request]") {
    Circuit c;
    c.amplifier.setGain_dB(12.0);
    ReceiverMeasurementRequest request;
    request.output_power = true;
    request.reference_tone_Hz = -1.0;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runRequestToCompletion(engine, request, c.generator.outputPinId(), c.pointB(), {1.0e9, 1.1e9});
    const auto &measured = engine.measurements().output_power_dBm;
    REQUIRE(measured.size() == 2);
    for (const double power : measured)
        CHECK(std::isnan(power));
}

TEST_CASE("Receiver P1dB power sweep finds interpolated input and output compression",
          "[receiver_measurements][p1db]") {
    Circuit c;
    c.attenuator.setAttenuation(6.0);
    c.amplifier.setGain_dB(20.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(30.0);
    c.amplifier.setP1dB_dBm(90.0);
    ReceiverMeasurementRequest request;
    request.p1db = true;
    request.p1db_settings = ReceiverP1dBTestSettings{-20.0, 15.0, 0.5};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runRequestToCompletion(engine, request, c.generator.outputPinId(), c.pointB(), {1.0e9});
    const auto &measured = engine.measurements();
    REQUIRE(measured.input_p1db_dBm.size() == 1);
    REQUIRE(measured.output_p1db_dBm.size() == 1);
    REQUIRE(measured.p1db_input_levels_dBm.size() == 71);
    REQUIRE(measured.p1db_gain_dB.size() == 1);
    REQUIRE(measured.p1db_gain_dB[0].size() == 71);
    // The 6 dB attenuator before the 20 dB amplifier makes the chain 14 dB small-signal; the
    // amplifier's 30 dBm output intercept gives the RF Budget compression law's 1 dB point.
    const double expected_output = NonlinearModel::outputLevelForCompression_dBm(30.0, 1.0);
    const double expected_input = expected_output - 14.0;
    REQUIRE(isFinite(measured.input_p1db_dBm[0]));
    REQUIRE(isFinite(measured.output_p1db_dBm[0]));
    CHECK(measured.input_p1db_dBm[0] == Catch::Approx(expected_input).margin(0.05));
    CHECK(measured.output_p1db_dBm[0] == Catch::Approx(expected_output).margin(0.05));
    CHECK(measured.output_p1db_dBm[0] - measured.input_p1db_dBm[0] ==
          Catch::Approx(14.0).margin(0.05));
    CHECK(measured.p1db_gain_dB[0].front() == Catch::Approx(14.0).margin(0.01));
    CHECK(measured.p1db_gain_dB[0].back() < 14.0);
}

TEST_CASE("Receiver P1dB sweep reports no compression for a linear chain and invalid centers",
          "[receiver_measurements][p1db]") {
    Circuit c;
    c.attenuator.setAttenuation(3.0);
    c.amplifier.setGain_dB(10.0);
    c.amplifier.setEnableNonlinear(false);
    ReceiverMeasurementRequest request;
    request.p1db = true;
    request.p1db_settings = ReceiverP1dBTestSettings{-20.0, 0.0, 1.0};
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runRequestToCompletion(engine, request, c.generator.outputPinId(), c.pointB(), {1.0e9, 0.0});
    const auto &measured = engine.measurements();
    REQUIRE(measured.input_p1db_dBm.size() == 2);
    REQUIRE(measured.output_p1db_dBm.size() == 2);
    CHECK(std::isnan(measured.input_p1db_dBm[0]));
    CHECK(std::isnan(measured.output_p1db_dBm[0]));
    CHECK(std::isnan(measured.input_p1db_dBm[1]));
    CHECK(std::isnan(measured.output_p1db_dBm[1]));
    REQUIRE(measured.p1db_input_levels_dBm.size() == 21);
    REQUIRE(measured.p1db_gain_dB.size() == 2);
    REQUIRE(measured.p1db_gain_dB[0].size() == 21);
    CHECK(measured.p1db_gain_dB[0].front() == Catch::Approx(7.0).margin(1e-8));
    CHECK(measured.p1db_gain_dB[0].back() == Catch::Approx(7.0).margin(1e-8));
    CHECK(std::all_of(measured.p1db_gain_dB[1].begin(), measured.p1db_gain_dB[1].end(),
                      [](double gain) { return std::isnan(gain); }));
}

TEST_CASE("Receiver P1dB sweep agrees with RF Budget predicted compression",
          "[receiver_measurements][p1db]") {
    Circuit c;
    c.attenuator.setAttenuation(6.0);
    c.amplifier.setGain_dB(20.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(30.0);
    c.amplifier.setP1dB_dBm(90.0);
    const ReceiverP1dBTestSettings p1db{-20.0, 15.0, 0.5};
    ReceiverMeasurementRequest request;
    request.p1db = true;
    request.p1db_settings = p1db;
    ReceiverPerformanceMeasurementEngine engine(c.graph, c.host);
    runRequestToCompletion(engine, request, c.generator.outputPinId(), c.pointB(), {1.0e9});
    const auto &measured = engine.measurements();
    REQUIRE(isFinite(measured.input_p1db_dBm[0]));
    REQUIRE(isFinite(measured.output_p1db_dBm[0]));

    // The same 6 dB loss then 20 dB gain / 30 dBm OIP3 chain as an ideal RF Budget.
    RfBudget budget;
    budget.point_count = 5;
    RfBudgetStage attenuator;
    attenuator.name = "ATT";
    attenuator.type = "attenuator";
    attenuator.source = RfBudgetStageSource::Idealized;
    attenuator.params = nlohmann::ordered_json{{"atten_dB", 6.0}};
    attenuator.inputs = {RfBudgetFeed{std::nullopt, 0}};
    budget.stages.push_back(std::move(attenuator));
    RfBudgetStage amplifier;
    amplifier.name = "LNA";
    amplifier.type = "amplifier";
    amplifier.source = RfBudgetStageSource::Idealized;
    amplifier.params = nlohmann::ordered_json{
        {"gain_dB", 20.0}, {"nf_dB", 3.0}, {"enable_nonlinear", true}, {"oip3_dBm", 30.0}};
    amplifier.inputs = {RfBudgetFeed{"ATT", 0}};
    budget.stages.push_back(std::move(amplifier));
    budget.outputs.push_back({"RX", "LNA", 0});
    RfBudgetModeRecord record;
    record.mode_id = 1;
    budget.modes.push_back(record);

    ReceiverRequirementsMode mode;
    mode.name = "P1dB";
    mode.id = 1;
    ReceiverRequirementsConfig requirements_config;
    requirements_config.band_start_Hz = 1.0e9;
    requirements_config.band_stop_Hz = 2.0e9;
    requirements_config.input_p1db_min_dBm = 5.0;
    requirements_config.measurement_conditions.p1db = p1db;
    mode.config = requirements_config;
    ReceiverRequirementsSet requirements;
    requirements.modes.push_back(mode);
    requirements.next_mode_id = 2;
    ComponentLibrary library;
    const RfBudgetEvaluation evaluation = evaluateRfBudget(budget, requirements, library);
    REQUIRE(evaluation.modes.size() == 1);
    REQUIRE(evaluation.modes[0].cascades.size() == 1);
    const RfBudgetCascade &cascade = evaluation.modes[0].cascades[0];
    REQUIRE(cascade.stages.size() == 2);
    const double predicted_output = cascade.stages.back().p1db_out_dBm.values.front();
    const double predicted_input =
        predicted_output - cascade.stages.back().cumulative_gain_dB.values.front();
    REQUIRE(std::isfinite(predicted_output));
    CHECK(measured.output_p1db_dBm[0] == Catch::Approx(predicted_output).margin(0.1));
    CHECK(measured.input_p1db_dBm[0] == Catch::Approx(predicted_input).margin(0.1));
    CHECK(cascade.verdict.p1db.status == ReceiverRequirementStatus::Pass);
    REQUIRE(cascade.verdict.p1db.observed_min.has_value());
    CHECK(*cascade.verdict.p1db.observed_min == Catch::Approx(predicted_input).margin(1e-9));
}

TEST_CASE("Receiver request overload with P1dB matches the config overload",
          "[receiver_measurements][request]") {
    Circuit c;
    c.attenuator.setAttenuation(6.0);
    c.amplifier.setGain_dB(20.0);
    c.amplifier.setEnableNonlinear(true);
    c.amplifier.setOIP3_dBm(30.0);
    c.amplifier.setP1dB_dBm(90.0);
    auto settings = config();
    settings.output_power.reset();
    settings.iip3_min_dBm.reset();
    settings.measurement_conditions.iip3.reset();
    settings.input_p1db_min_dBm = 5.0;
    settings.measurement_conditions.p1db = ReceiverP1dBTestSettings{-20.0, 15.0, 1.0};
    ReceiverMeasurementRequest request;
    request.p1db = true;
    request.p1db_settings = settings.measurement_conditions.p1db;
    const std::vector<double> grid{1.0e9, 1.1e9};
    ReceiverPerformanceMeasurementEngine by_config(c.graph, c.host);
    ReceiverPerformanceMeasurementEngine by_request(c.graph, c.host);
    runToCompletion(by_config, settings, c.generator.outputPinId(), c.pointB(), grid);
    runRequestToCompletion(by_request, request, c.generator.outputPinId(), c.pointB(), grid);
    CHECK(sameSamples(by_request.measurements().input_p1db_dBm,
                      by_config.measurements().input_p1db_dBm));
    CHECK(sameSamples(by_request.measurements().output_p1db_dBm,
                      by_config.measurements().output_p1db_dBm));
    CHECK(by_request.measurements().p1db_gain_dB == by_config.measurements().p1db_gain_dB);
}

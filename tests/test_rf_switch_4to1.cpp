#include "combiner4_engine.h"
#include "common.h"
#include "node_graph_engine.h"
#include "rf_switch_1to3_engine.h"
#include "rf_switch_1to4_engine.h"
#include "rf_switch_2to1_engine.h"
#include "rf_switch_3to1_engine.h"
#include "rf_switch_4to1_engine.h"
#include "rf_switch_engine.h"
#include "spectrum.h"
#include "splitter4_engine.h"
#include "splitter_engine.h"
#include "test_temp_paths.h"
#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <type_traits>
#include <vector>

TEMPLATE_TEST_CASE("Switch nonlinearity uses only the selected path's transfer",
                   "[switch_nonlinear]", RFSwitchEngine, RFSwitch2to1Engine, RFSwitch1to3Engine,
                   RFSwitch3to1Engine, RFSwitch1to4Engine, RFSwitch4to1Engine) {
    NodeGraphEngine graph;
    TestType sw(1, graph);
    const bool fanout = sw.node().inputs.size() == 1;
    const int throws =
        static_cast<int>(fanout ? sw.node().outputs.size() : sw.node().inputs.size());
    constexpr double f1 = 100e6, f2 = 110e6;
    Spectrum source;
    source.frequencies = {f1, f2};
    source.noise_total_W = {1e-18, 1e-18};
    for (auto &input : sw.node().inputs)
        input = &source;
    const auto path = std::filesystem::temp_directory_path() /
                      ("switch_transfer.s" + std::to_string(throws + 1) + "p");
    {
        std::ofstream file(path);
        REQUIRE(file.good());
        file << "# MHz S DB R 50\n";
        for (int sample = 0; sample < 2; ++sample) {
            file << 100 + 10 * sample;
            for (int row = 0; row <= throws; ++row) {
                for (int col = 0; col <= throws; ++col) {
                    // Deliberately non-reciprocal and frequency/throw dependent.
                    const int loss = row == 0 && col > 0   ? 3 + 5 * (col - 1) + 2 * sample
                                     : col == 0 && row > 0 ? 2 + 5 * (row - 1) + 2 * sample
                                                           : 80;
                    file << ' ' << -loss << " 30";
                }
            }
            file << '\n';
        }
    }
    const auto toneAt = [](const Spectrum &out, double freq, bool distortion) {
        const auto tone = std::find_if(out.tones.begin(), out.tones.end(), [&](const auto &t) {
            return t.freq_Hz == freq && t.is_distortion == distortion;
        });
        return tone == out.tones.end() ? std::numeric_limits<double>::quiet_NaN() : tone->power_dBm;
    };
    for (const bool measured : {false, true}) {
        CAPTURE(measured);
        nlohmann::json state = {{"insertion_loss_dB", 6.0},
                                {"isolation_dB", 42.0},
                                {"sparam_mode", measured},
                                {"sparam_filepath", path.string()}};
        for (int active = 0; active < throws; ++active) {
            CAPTURE(active);
            const double loss1 = measured ? (fanout ? 2.0 : 3.0) + 5.0 * active : 6.0;
            const double loss2 = measured ? loss1 + 2.0 : loss1;
            sw.deserialize(state);
            sw.setActiveThrow(active);
            state["active_throw"] = active;
            const auto &out = sw.node().outputs[fanout ? active : 0];
            source.tones = {{f1, 0.0}, {f2, 0.0}};
            source.bumpGeneration();
            sw.update(0.0);
            CHECK(toneAt(out, f1, false) == Catch::Approx(-loss1));
            CHECK(toneAt(out, f2, false) == Catch::Approx(-loss2));
            CHECK(out.tones.front().phase_deg == Catch::Approx(measured ? 30.0 : 0.0));
            const auto linear_noise = out.noise_total_W;
            CHECK(out.noise_W[0] ==
                  Catch::Approx(1e-18 * (std::pow(10.0, -loss1 / 10.0) +
                                         (fanout ? 0 : throws - 1) * std::pow(10.0, -4.2)))
                      .margin(1e-26));

            auto nonlinear = state;
            nonlinear["enable_nonlinear"] = true;
            nonlinear["oip3_dBm"] = 20.0;
            sw.deserialize(nonlinear);
            sw.update(0.0);
            CHECK(toneAt(out, 2 * f1 - f2, true) == Catch::Approx(-2 * loss1 - loss2 - 40));
            CHECK(toneAt(out, 2 * f2 - f1, true) == Catch::Approx(-2 * loss2 - loss1 - 40));
            CHECK(out.noise_total_W == linear_noise);
            CHECK(std::none_of(out.tones.begin(), out.tones.end(),
                               [](const auto &t) { return t.freq_Hz == f2 - f1; }));
            if (fanout) {
                const auto &isolated = sw.node().outputs[(active + 1) % throws];
                REQUIRE(isolated.tones.size() == 2);
                CHECK(toneAt(isolated, f1, false) == Catch::Approx(-42.0));
            } else {
                // The selected tone stays first, and other inputs leak linearly.
                REQUIRE(out.tones.size() >= static_cast<size_t>(throws * 2));
                CHECK(out.tones[2].power_dBm == Catch::Approx(-42.0));
            }

            nonlinear.erase("oip3_dBm");
            nonlinear["p1db_dBm"] = 10.0;
            sw.deserialize(nonlinear);
            source.tones = {{f1, 10.0 + loss1}};
            source.bumpGeneration();
            sw.update(0.0);
            CHECK(toneAt(out, f1, false) == Catch::Approx(9.0).margin(0.03));

            sw.deserialize(state);
            sw.update(0.0);
            CHECK(toneAt(out, f1, false) == Catch::Approx(10.0));
            CHECK(out.tones.size() == static_cast<size_t>(fanout ? 1 : throws));
        }
    }
}

TEST_CASE("A wrong-port Touchstone file falls back to the ideal switch transfer",
          "[switch_nonlinear]") {
    NodeGraphEngine graph;
    RFSwitchEngine sw(1, graph);
    const auto path = std::filesystem::temp_directory_path() / "switch_bad_ports.s2p";
    {
        std::ofstream file(path);
        REQUIRE(file.good());
        file << "# MHz S DB R 50\n100 -40 0 -12 0 -12 0 -40 0\n";
    }
    Spectrum source;
    source.frequencies = {100e6, 110e6};
    source.tones = {{100e6, 6.0}};
    sw.node().inputs[0] = &source;
    sw.deserialize({{"sparam_mode", true},
                    {"sparam_filepath", path.string()},
                    {"enable_nonlinear", true},
                    {"p1db_dBm", 0.0},
                    {"insertion_loss_dB", 6.0}});
    sw.update(0.0);
    CHECK_FALSE(sw.sparamMode());
    const auto &tones = sw.node().outputs[0].tones;
    REQUIRE(tones.size() == 2);
    CHECK(tones[0].power_dBm == Catch::Approx(-1.0).margin(0.03));
}

TEMPLATE_TEST_CASE("Secondary input edits reach a downstream splitter", "[routing]",
                   RFSwitch3to1Engine, RFSwitch4to1Engine, Combiner4Engine) {
    NodeGraphEngine graph;
    Spectrum source;
    source.frequencies = {1e9, 2e9};
    source.tones = {{1e9, -20.0, 12.0}};
    TestType upstream(1, graph);
    SplitterEngine downstream(2, graph);
    auto &secondary = upstream.node().inputs.back();
    secondary = &source;
    const auto &mid = upstream.node().outputs[0];
    downstream.node().inputs[0] = &mid;
    const auto &out = downstream.node().outputs[0];
    const auto update = [&] {
        upstream.update(0.0);
        downstream.update(0.0);
    };
    update();
    REQUIRE(out.tones.size() == 1);
    const auto initial = out.generation;
    const double initial_power = out.tones[0].power_dBm;
    update();
    CHECK(out.generation == initial);

    source.tones[0].power_dBm += 5.0;
    source.bumpGeneration();
    update();
    REQUIRE(out.tones.size() == 1);
    CHECK(out.generation > initial);
    CHECK(out.tones[0].power_dBm == Catch::Approx(initial_power + 5.0));
    const auto edited = out.generation;

    secondary = nullptr;
    update();
    CHECK(out.generation > edited);
    CHECK(out.tones.empty());
    const auto disconnected = out.generation;
    secondary = &source;
    update();
    REQUIRE(out.tones.size() == 1);
    CHECK(out.generation > disconnected);
    const auto reconnected = out.generation;
    if constexpr (requires { upstream.setIsolation_dB(20.0); }) {
        upstream.setIsolation_dB(20.0);
        update();
        CHECK(out.generation > reconnected);
        CHECK(out.tones[0].power_dBm == Catch::Approx(initial_power + 25.0));
    } else {
        upstream.setSParamMode(true); // No file: still manual, but the parameter edit is dirty.
        update();
        CHECK(out.generation > reconnected);
        CHECK(out.tones[0].power_dBm == Catch::Approx(initial_power + 5.0));
    }
}

TEMPLATE_TEST_CASE("Fanout preserves per-family one-bin phase, noise and mask policy", "[routing]",
                   SplitterEngine, Splitter4Engine, RFSwitchEngine, RFSwitch1to3Engine,
                   RFSwitch1to4Engine) {
    NodeGraphEngine graph;
    Spectrum source;
    source.frequencies = {1e9};
    source.phase_deg = {27.0};
    source.noise_total_W = {1e-19};
    source.out_of_band = {true};
    TestType engine(1, graph);
    engine.node().inputs[0] = &source;
    engine.update(0.0);
    for (const auto &out : engine.node().outputs) {
        CHECK(out.frequencies == source.frequencies);
        REQUIRE(out.phase_deg.size() == 1);
        REQUIRE(out.noise_total_W.size() == 1);
        if constexpr (std::is_same_v<TestType, SplitterEngine> ||
                      std::is_same_v<TestType, Splitter4Engine>) {
            CHECK(out.out_of_band == source.out_of_band);
            CHECK(out.phase_deg[0] == 0.0);
            CHECK(out.noise_total_W[0] == 0.0);
        } else {
            CHECK(out.out_of_band.empty());
            if constexpr (std::is_same_v<TestType, RFSwitchEngine>) {
                CHECK(out.phase_deg[0] == 0.0);
                CHECK(out.noise_total_W[0] == 0.0);
            } else {
                CHECK(out.phase_deg[0] == 27.0);
                CHECK(out.noise_total_W[0] > 0.0);
            }
        }
    }
}

TEST_CASE("SP4T 4:1 prioritizes each selected input over isolated leakage", "[rf_switch_4to1]") {
    NodeGraphEngine graph;
    RFSwitch4to1Engine sw(1, graph);
    Spectrum inputs[4];
    for (int port = 0; port < 4; ++port) {
        inputs[port].frequencies = {1e9, 2e9};
        inputs[port].tones = {{(port + 1) * 1e9, -10.0, 0.0}};
        inputs[port].noise_total_W = {1e-21, 1e-21};
        sw.node().inputs[port] = &inputs[port];
    }

    for (int selected = 0; selected < 4; ++selected) {
        sw.setActiveThrow(selected);
        sw.update(0.0);
        const auto &tones = sw.node().outputs[0].tones;
        REQUIRE(tones.size() == 4);
        CHECK(tones[0].freq_Hz == Catch::Approx((selected + 1) * 1e9));
        CHECK(tones[0].power_dBm == Catch::Approx(-10.5));
        int output = 1;
        for (int port = 0; port < 4; ++port) {
            if (port == selected)
                continue;
            CHECK(tones[output].freq_Hz == Catch::Approx((port + 1) * 1e9));
            CHECK(tones[output].power_dBm == Catch::Approx(-50.0));
            ++output;
        }
    }
    CHECK(graph.nodes()[0].input_labels == std::vector<std::string>{"T1", "T2", "T3", "T4"});
    CHECK(graph.nodes()[0].output_labels == std::vector<std::string>{"COM"});
}

TEST_CASE("SP4T 4:1 active throw serializes and clamps", "[rf_switch_4to1]") {
    NodeGraphEngine graph;
    RFSwitch4to1Engine source(1, graph), restored(2, graph);
    source.setActiveThrow(3);
    restored.deserialize(source.serialize());
    CHECK(restored.activeThrow() == 3);
    restored.setActiveThrow(-1);
    CHECK(restored.activeThrow() == 0);
}

TEST_CASE("SP4T 4:1 refuses leakage noise on a different frequency grid", "[rf_switch_4to1]") {
    NodeGraphEngine graph;
    RFSwitch4to1Engine sw(1, graph);
    Spectrum selected;
    selected.frequencies = {1e9, 2e9};
    selected.tones = {{1e9, -10.0, 0.0}};
    selected.noise_total_W = {1e-21, 1e-21};
    Spectrum leakage;
    leakage.frequencies = {1.5e9, 2.5e9};
    leakage.tones = {{1.5e9, -20.0, 0.0}};
    leakage.noise_total_W = {2e-21, 2e-21};
    sw.node().inputs[0] = &selected;
    sw.node().inputs[3] = &leakage;

    sw.update(0.0);

    const Spectrum &out = sw.node().outputs[0];
    CHECK(out.frequencies == selected.frequencies);
    CHECK(out.tones.empty());
    CHECK(out.noise_W == std::vector<double>{0.0, 0.0});
    CHECK(out.noise_added_W == std::vector<double>{0.0, 0.0});
    CHECK(out.noise_total_W == std::vector<double>{0.0, 0.0});
}

TEST_CASE("SP4T 4:1 ignores an empty inactive ADC throw", "[rf_switch_4to1]") {
    NodeGraphEngine graph;
    RFSwitch4to1Engine sw(1, graph);
    Spectrum selected;
    selected.frequencies = {1e9, 2e9};
    selected.tones = {{1e9, -20.0, 0.0}};
    selected.noise_total_W = {1e-21, 1e-21};
    selected.fs_Hz = 2e9;
    Spectrum inactive_adc;
    inactive_adc.is_complex_baseband = true;
    inactive_adc.fs_Hz = 500e6;
    sw.node().inputs[0] = &selected;
    sw.node().inputs[3] = &inactive_adc;

    sw.update(0.0);

    const Spectrum &out = sw.node().outputs[0];
    REQUIRE(out.tones.size() == 1);
    CHECK(out.tones[0].freq_Hz == Catch::Approx(1e9));
    CHECK(out.tones[0].power_dBm == Catch::Approx(-20.5));
    REQUIRE(out.noise_W.size() == selected.noise_total_W.size());
    for (std::size_t bin = 0; bin < selected.noise_total_W.size(); ++bin)
        CHECK(out.noise_W[bin] ==
              Catch::Approx(dbToLinear(-0.5) * selected.noise_total_W[bin]).epsilon(1e-12));
    CHECK(out.frequencies == selected.frequencies);
    CHECK(out.fs_Hz == Catch::Approx(selected.fs_Hz));
    CHECK_FALSE(out.is_complex_baseband);
}

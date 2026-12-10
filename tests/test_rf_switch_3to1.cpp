#include "node_graph_engine.h"
#include "rf_switch_3to1_engine.h"
#include "spectrum.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

TEST_CASE("SP3T 3:1 routes the selected input with other throws isolated", "[rf_switch_3to1]") {
    NodeGraphEngine graph;
    RFSwitch3to1Engine sw(1, graph);
    Spectrum inputs[3];
    for (int port = 0; port < 3; ++port) {
        inputs[port].frequencies = {1e9, 2e9};
        inputs[port].tones = {{(port + 1) * 1e9, -10.0, 0.0}};
        inputs[port].noise_total_W = {1e-21, 1e-21};
        sw.node().inputs[port] = &inputs[port];
    }

    for (int selected = 0; selected < 3; ++selected) {
        sw.setActiveThrow(selected);
        sw.update(0.0);
        const auto &tones = sw.node().outputs[0].tones;
        REQUIRE(tones.size() == 3);
        const int ports_in_output_order[] = {selected, selected == 0 ? 1 : 0,
                                             selected == 2 ? 1 : 2};
        for (int output = 0; output < 3; ++output) {
            const int port = ports_in_output_order[output];
            CHECK(tones[output].freq_Hz == Catch::Approx((port + 1) * 1e9));
            CHECK(tones[output].power_dBm ==
                  Catch::Approx(-10.0 - (port == selected ? 0.5 : 40.0)));
        }
    }
    CHECK(graph.nodes()[0].input_labels == std::vector<std::string>{"T1", "T2", "T3"});
    CHECK(graph.nodes()[0].output_labels == std::vector<std::string>{"COM"});
}

TEST_CASE("SP3T 3:1 active throw serializes", "[rf_switch_3to1]") {
    NodeGraphEngine graph;
    RFSwitch3to1Engine source(1, graph), restored(2, graph);
    source.setActiveThrow(2);
    restored.deserialize(source.serialize());
    CHECK(restored.activeThrow() == 2);
}

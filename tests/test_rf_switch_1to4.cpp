#include "node_graph_engine.h"
#include "rf_switch_1to4_engine.h"
#include "spectrum.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

TEST_CASE("SP4T 1:4 routes every selected throw and isolates the others", "[rf_switch_1to4]") {
    NodeGraphEngine graph;
    RFSwitch1to4Engine sw(1, graph);
    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W = {1e-21, 1e-21};
    sw.node().inputs[0] = &in;

    for (int selected = 0; selected < 4; ++selected) {
        sw.setActiveThrow(selected);
        sw.update(0.0);
        REQUIRE(sw.node().outputs.size() == 4);
        for (int port = 0; port < 4; ++port) {
            REQUIRE(sw.node().outputs[port].tones.size() == 1);
            CHECK(sw.node().outputs[port].tones[0].power_dBm ==
                  Catch::Approx(-10.0 - (port == selected ? 0.5 : 40.0)));
        }
    }
    CHECK(graph.nodes()[0].input_labels == std::vector<std::string>{"COM"});
    CHECK(graph.nodes()[0].output_labels == std::vector<std::string>{"T1", "T2", "T3", "T4"});
}

TEST_CASE("SP4T 1:4 active throw serializes and clamps", "[rf_switch_1to4]") {
    NodeGraphEngine graph;
    RFSwitch1to4Engine source(1, graph), restored(2, graph);
    source.setActiveThrow(3);
    restored.deserialize(source.serialize());
    CHECK(restored.activeThrow() == 3);
    restored.setActiveThrow(4);
    CHECK(restored.activeThrow() == 3);
}

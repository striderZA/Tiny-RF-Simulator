#include "node_graph_engine.h"
#include "rf_switch_1to3_engine.h"
#include "spectrum.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

TEST_CASE("SP3T 1:3 routes the selected throw at insertion loss", "[rf_switch_1to3]") {
    NodeGraphEngine graph;
    RFSwitch1to3Engine sw(1, graph);
    Spectrum in;
    in.frequencies = {1e9, 2e9};
    in.tones = {{1e9, -10.0, 0.0}};
    in.noise_total_W = {1e-21, 1e-21};
    sw.node().inputs[0] = &in;

    for (int selected = 0; selected < 3; ++selected) {
        sw.setActiveThrow(selected);
        sw.update(0.0);
        REQUIRE(sw.node().outputs.size() == 3);
        for (int port = 0; port < 3; ++port) {
            REQUIRE(sw.node().outputs[port].tones.size() == 1);
            CHECK(sw.node().outputs[port].tones[0].power_dBm ==
                  Catch::Approx(-10.0 - (port == selected ? 0.5 : 40.0)));
        }
    }
    CHECK(graph.nodes()[0].input_labels == std::vector<std::string>{"COM"});
    CHECK(graph.nodes()[0].output_labels == std::vector<std::string>{"T1", "T2", "T3"});
}

TEST_CASE("SP3T 1:3 active throw serializes", "[rf_switch_1to3]") {
    NodeGraphEngine graph;
    RFSwitch1to3Engine source(1, graph), restored(2, graph);
    source.setActiveThrow(2);
    restored.deserialize(source.serialize());
    CHECK(restored.activeThrow() == 2);
}

// Antenna role is serialized engine state. RX accepts EIRP from a generator or
// a TX antenna's radiated output; its received output may feed normal receiver
// components. TX keeps the historic link behavior, and both outputs remain
// measurable.
#include "graph_link_policy.h"
#include <catch2/catch_test_macros.hpp>
#include <string_view>

namespace {

class FakeEngine final : public IComponentEngine {
  public:
    FakeEngine(std::string_view type, int input_pin, int output_pin, int antenna_role = -1)
        : m_type(type), m_input_pin(input_pin), m_output_pin(output_pin),
          m_antenna_role(antenna_role) {}

    int id() const override { return 0; }
    int graphNodeId() const override { return 0; }
    int outputPinId() const override { return m_output_pin; }
    int outputPinId(int port) const override { return port == 0 ? m_output_pin : -1; }
    int inputPinId() const override { return m_input_pin; }
    int inputPinId(int port) const override { return port == 0 ? m_input_pin : -1; }
    std::string hoverSummary() const override { return {}; }
    SignalNode &node() override { return m_node; }
    const SignalNode &node() const override { return m_node; }
    void update(double) override {}
    std::string_view type_name() const override { return m_type; }
    int antennaRole() const override { return m_antenna_role; }

  private:
    std::string_view m_type;
    int m_input_pin;
    int m_output_pin;
    int m_antenna_role;
    SignalNode m_node;
};

TEST_CASE("role-less antenna-like engines retain generic link policy",
          "[node_graph][link_policy][antenna]") {
    // Only the concrete AntennaEngine exposes a persisted role; this generic fake keeps
    // the default policy for other component implementations that use the same type key.
    FakeEngine antenna("antenna", 3, 4);
    FakeEngine generator("generator", 0, 1);
    FakeEngine amplifier("amplifier", 5, 6);
    CHECK(graphLinkAllowed(&generator, &antenna, 1, 3)); // TX into the input
    CHECK(graphLinkAllowed(&antenna, &amplifier, 4, 5)); // RX out of the output
}

TEST_CASE("graph link policy allows an antenna output into a receiver chain input",
          "[node_graph][link_policy][antenna]") {
    FakeEngine antenna("antenna", 3, 4);
    FakeEngine amplifier("amplifier", 5, 6);
    FakeEngine filter("filter", 7, 8);
    FakeEngine attenuator("attenuator", 9, 10);
    FakeEngine mixer("mixer", 11, 12);
    FakeEngine coax("coax", 13, 14);
    FakeEngine splitter("splitter", 15, 16);

    CHECK(graphLinkAllowed(&antenna, &amplifier, 4, 5));
    CHECK(graphLinkAllowed(&antenna, &filter, 4, 7));
    CHECK(graphLinkAllowed(&antenna, &attenuator, 4, 9));
    CHECK(graphLinkAllowed(&antenna, &mixer, 4, 11));
    CHECK(graphLinkAllowed(&antenna, &coax, 4, 13));
    CHECK(graphLinkAllowed(&antenna, &splitter, 4, 15));
}

TEST_CASE("graph link policy refuses an antenna output into a PFB",
          "[node_graph][link_policy][antenna]") {
    // The PFB accepts ADC outputs only; an antenna output does not satisfy
    // that rule, so the antenna cannot drive a channelizer directly.
    FakeEngine antenna("antenna", 3, 4);
    FakeEngine pfb("pfb", 13, 14);
    FakeEngine adc("adc", 0, 7);

    CHECK_FALSE(graphLinkAllowed(&antenna, &pfb, 4, 13));
    // The pre-existing ADC→PFB rule survives unchanged.
    CHECK(graphLinkAllowed(&adc, &pfb, 7, 13));
}

TEST_CASE("graph policy restricts RX inputs but keeps TX input behavior",
          "[node_graph][link_policy][antenna]") {
    FakeEngine rx_antenna("antenna", 3, 4, 1);
    FakeEngine tx_antenna("antenna", 3, 4, 0);
    FakeEngine generator("generator", 0, 1);
    FakeEngine amplifier("amplifier", 5, 6);

    CHECK(graphLinkAllowed(&generator, &rx_antenna, 1, 3));
    CHECK_FALSE(graphLinkAllowed(&amplifier, &rx_antenna, 6, 3));
    CHECK(graphLinkAllowed(&rx_antenna, &amplifier, 4, 5));
    CHECK(graphLinkAllowed(&amplifier, &tx_antenna, 6, 3));
}

TEST_CASE("graph policy allows a TX antenna output into an RX antenna input",
          "[node_graph][link_policy][antenna]") {
    FakeEngine tx_antenna("antenna", 3, 4, 0);
    FakeEngine rx_antenna("antenna", 3, 4, 1);
    FakeEngine other_rx_antenna("antenna", 3, 4, 1);
    FakeEngine role_less_antenna("antenna", 3, 4, -1);

    CHECK(graphLinkAllowed(&tx_antenna, &rx_antenna, 4, 3));
    // Only a TX antenna output is EIRP; an RX antenna output is circuit-side power.
    CHECK_FALSE(graphLinkAllowed(&other_rx_antenna, &rx_antenna, 4, 3));
    CHECK_FALSE(graphLinkAllowed(&role_less_antenna, &rx_antenna, 4, 3));
    // Pin identity still has to match the source output and target input.
    CHECK_FALSE(graphLinkAllowed(&tx_antenna, &rx_antenna, 99, 3));
    CHECK_FALSE(graphLinkAllowed(&tx_antenna, &rx_antenna, 4, 99));
}

} // namespace

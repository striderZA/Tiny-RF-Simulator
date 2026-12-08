// Antenna link policy (common/graph_link_policy.h).
//
// TX/RX semantics (TRS-73): the antenna is a one-port transducer. Its input
// pin accepts the conducted feed from a chain (TX: a generator feeds the
// antenna); its output pin carries the received/radiated Spectrum and is
// linkable like any other output, so an RX antenna can feed a receiver chain
// (amplifier, filter, coax, splitter, ...). graphLinkAllowed() therefore adds
// no antenna-specific rule: the only standing refusal for an antenna source is
// the pre-existing ADC-only PFB rule, which the antenna output does not
// satisfy. The output pin also stays probe- and meter-readable.
#include "graph_link_policy.h"
#include <catch2/catch_test_macros.hpp>
#include <string_view>

namespace {

class FakeEngine final : public IComponentEngine {
  public:
    FakeEngine(std::string_view type, int input_pin, int output_pin)
        : m_type(type), m_input_pin(input_pin), m_output_pin(output_pin) {}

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

  private:
    std::string_view m_type;
    int m_input_pin;
    int m_output_pin;
    SignalNode m_node;
};

TEST_CASE("graph link policy lets TX and RX links coexist on one antenna node",
          "[node_graph][link_policy][antenna]") {
    // Bistatic/full-duplex setup: a generator feeds the antenna's input (TX) while the
    // antenna's output feeds a receiver chain (RX). The engine is a pure scalar-gain
    // pass-through, so the policy forbids neither direction.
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

TEST_CASE("graph link policy: other sources into an antenna input behave as normal",
          "[node_graph][link_policy][antenna]") {
    // The antenna's own input pin is not policed: a generator or chain feeding
    // it (TX semantics) is an ordinary link the canvas policy governs.
    FakeEngine antenna("antenna", 3, 4);
    FakeEngine amplifier("amplifier", 5, 6);
    FakeEngine generator("generator", 0, 1);
    CHECK(graphLinkAllowed(&amplifier, &antenna, 6, 3));
    CHECK(graphLinkAllowed(&generator, &antenna, 1, 3));
}

} // namespace

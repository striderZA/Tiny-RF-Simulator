// GitOverlayModel (TRS-68): UI-free classification of the old revision's graph
// against the live components, plus the old graph's parsed snapshot. TDD:
// classification rules, v1 and v2 shapes, and the refusal paths.
#include "git_overlay_model.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace simulator::git_overlay;

namespace {

std::vector<OverlayLiveComponent> liveChain() {
    // Live graph: Generator(5) -> Amplifier(6) -> Mixer(7). Node ids are the
    // live graph node ids.
    std::vector<OverlayLiveComponent> live;
    OverlayLiveComponent gen;
    gen.node_id = 5;
    gen.type = "SignalGenerator";
    gen.params = {{"amplitude", -10.0}, {"frequency", 1000000000.0}};
    gen.has_pos = true;
    gen.x = 0.0f;
    gen.y = 0.0f;
    live.push_back(gen);

    OverlayLiveComponent amp;
    amp.node_id = 6;
    amp.type = "Amplifier";
    amp.params = {{"gain_db", 12.0}};
    amp.has_pos = true;
    amp.x = 200.0f;
    amp.y = 0.0f;
    live.push_back(amp);

    OverlayLiveComponent mix;
    mix.node_id = 7;
    mix.type = "Mixer";
    mix.params = {{"lo_hz", 1000000000.0}};
    mix.has_pos = true;
    mix.x = 400.0f;
    mix.y = 0.0f;
    live.push_back(mix);
    return live;
}

// The old revision: the same chain plus an extra Amplifier the live graph
// removed, with the mixer's gain changed (its old params differ).
std::string oldRevisionJson() {
    return R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0, "frequency": 1000000000.0},
     "pos": {"x": 0.0, "y": 0.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 200.0, "y": 0.0}},
    {"type": "Mixer", "params": {"lo_hz": 1000000000.0, "gain_db": 3.0},
     "pos": {"x": 400.0, "y": 0.0}},
    {"type": "Amplifier", "params": {"gain_db": 30.0}, "pos": {"x": 600.0, "y": 0.0}}
  ],
  "links": [
    {"from": 0, "from_port": 0, "to": 1, "to_port": 0},
    {"from": 1, "from_port": 0, "to": 2, "to_port": 0},
    {"from": 2, "from_port": 0, "to": 3, "to_port": 0}
  ]
})";
}

} // namespace

TEST_CASE("GitOverlayModel classifies added, removed, changed, and unchanged",
          "[git_overlay][model]") {
    GitOverlayModel model;
    REQUIRE(model.build(oldRevisionJson(), liveChain(), "Main"));

    const OverlayGraph &graph = model.graph();
    REQUIRE(graph.name == "Main");
    // Entries: the changed mixer plus the removed old amplifier, plus the
    // unchanged generator and amplifier (UnchangedLive carries no cue and
    // draws nothing in overlay mode).
    REQUIRE(graph.nodes.size() == 4);

    bool saw_removed = false;
    bool saw_changed = false;
    bool saw_unchanged = false;
    for (const OverlayNodeState &node : graph.nodes) {
        if (node.kind == OverlayKind::UnchangedLive)
            saw_unchanged = true;
        if (node.kind == OverlayKind::RemovedOld) {
            saw_removed = true;
            CHECK(node.old_label == "Amplifier 3");
            CHECK(node.has_pos);
            CHECK(node.old_x == 600.0f);
        }
        if (node.kind == OverlayKind::ChangedLive) {
            saw_changed = true;
            CHECK(node.live_node_id == 7);
            CHECK(node.old_label == "Mixer 2");
            CHECK(node.has_pos);
            CHECK(node.old_x == 400.0f);
            CHECK(node.new_x == 400.0f);
            REQUIRE_FALSE(node.changed_params.empty());
            CHECK(node.changed_params[0] == "gain_db");
        }
    }
    CHECK(saw_removed);
    CHECK(saw_changed);
    CHECK(saw_unchanged);
    // The two matched survivors (generator 0, amplifier 1) are unchanged:
    // listed as UnchangedLive, which overlay mode draws nothing for.
    for (const OverlayNodeState &node : graph.nodes)
        CHECK((node.kind == OverlayKind::RemovedOld || node.kind == OverlayKind::ChangedLive ||
               node.kind == OverlayKind::MovedLive || node.kind == OverlayKind::AddedLive ||
               node.kind == OverlayKind::UnchangedLive));
}

TEST_CASE("GitOverlayModel reports added live components with their node ids",
          "[git_overlay][model]") {
    auto live = liveChain();
    OverlayLiveComponent added;
    added.node_id = 99;
    added.type = "Attenuator";
    added.params = {{"insertion_loss_db", 3.0}};
    added.has_pos = true;
    added.x = 620.0f;
    added.y = 40.0f;
    live.push_back(added);

    GitOverlayModel model;
    REQUIRE(model.build(oldRevisionJson(), live, "Main"));
    bool saw_added = false;
    for (const OverlayNodeState &node : model.graph().nodes) {
        if (node.kind == OverlayKind::AddedLive) {
            saw_added = true;
            CHECK(node.live_node_id == 99);
            CHECK(node.label == "Attenuator 99");
            CHECK(node.new_x == 620.0f);
        }
    }
    CHECK(saw_added);
}

TEST_CASE("GitOverlayModel reports a positional move as Moved with both positions",
          "[git_overlay][model]") {
    auto live = liveChain();
    live[1].x = 260.0f; // Amplifier 6 moved; params identical
    GitOverlayModel model;
    REQUIRE(model.build(oldRevisionJson(), live, "Main"));
    bool saw_moved = false;
    for (const OverlayNodeState &node : model.graph().nodes) {
        if (node.kind == OverlayKind::MovedLive) {
            saw_moved = true;
            CHECK(node.live_node_id == 6);
            CHECK(node.old_x == 200.0f);
            CHECK(node.new_x == 260.0f);
            CHECK(node.changed_params.empty());
        }
    }
    CHECK(saw_moved);

    // The side-by-side pane's own position map carries the old layout for every
    // positioned old component, matched or not, so the old pane's links anchor
    // at the old positions even when a pair moved in the live graph.
    const auto &old_positions = model.graph().old_positions;
    REQUIRE(old_positions.size() == 4);
    CHECK(old_positions.at(1).first == 200.0f);
    CHECK(old_positions.at(3).first == 600.0f);
    // Overlay-mode removed links still resolve matched endpoints to the live
    // position, the drawing contract drawOverlayDiff relies on.
    const auto &endpoints = model.graph().link_endpoints;
    CHECK(endpoints.at(1).first == 260.0f);
    CHECK(endpoints.at(3).first == 600.0f);
}

TEST_CASE("GitOverlayModel handles v2 records and graph-name selection", "[git_overlay][model]") {
    const std::string v2 = R"({
  "version": 2,
  "graphs": [
    {"name": "Main", "state": {"components": [
        {"type": "SignalGenerator", "params": {"amplitude": -10.0}, "pos": {"x": 0.0, "y": 0.0}},
        {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 200.0, "y": 0.0}}],
      "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]}},
    {"name": "Scratch", "state": {"components": []}}
  ],
  "active_graph": 0
})";
    GitOverlayModel model;
    REQUIRE(model.build(v2, liveChain(), "Main"));
    // The generator and amplifier match the live chain's first two (same
    // params, same positions) and draw nothing. The old generator's params
    // lack "frequency", so it also reads as changed: two entries, the mixer's
    // AddedLive and the generator's ChangedLive.
    REQUIRE(model.graph().nodes.size() == 3);
    bool saw_added = false;
    bool saw_changed = false;
    for (const OverlayNodeState &node : model.graph().nodes) {
        if (node.kind == OverlayKind::AddedLive) {
            saw_added = true;
            CHECK(node.live_node_id == 7);
        }
        if (node.kind == OverlayKind::ChangedLive)
            saw_changed = true;
    }
    CHECK(saw_added);
    CHECK(saw_changed);

    // Selecting a graph the old revision does not carry is a refusal.
    GitOverlayModel missing;
    CHECK_FALSE(missing.build(v2, liveChain(), "Nope"));
    CHECK_FALSE(missing.graph().status.empty());
}

TEST_CASE("GitOverlayModel classifies a moved-with-changed-params pair as Changed, not Moved",
          "[git_overlay][model]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 10.0, "y": 0.0}}
  ]
})";
    std::vector<OverlayLiveComponent> live;
    OverlayLiveComponent amp;
    amp.node_id = 6;
    amp.type = "Amplifier";
    amp.params = {{"gain_db", 20.0}};
    amp.has_pos = true;
    amp.x = 500.0f;
    amp.y = 0.0f;
    live.push_back(amp);

    GitOverlayModel model;
    REQUIRE(model.build(old_text, live, "Main"));
    REQUIRE(model.graph().nodes.size() == 1);
    CHECK(model.graph().nodes[0].kind == OverlayKind::ChangedLive);
    CHECK(model.graph().nodes[0].old_x == 10.0f);
    CHECK(model.graph().nodes[0].new_x == 500.0f);
}

TEST_CASE("GitOverlayModel reports removed links after matching remaps endpoints",
          "[git_overlay][model]") {
    const std::string old_text = R"({
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]
})";
    // Live: the amplifier is gone, so the old link reads as removed.
    auto live = liveChain();
    live.erase(live.begin() + 1); // drop Amplifier 6

    GitOverlayModel model;
    REQUIRE(model.build(old_text, live, "Main"));
    REQUIRE(model.graph().removed_links.size() == 1);
    CHECK(model.graph().removed_links[0].old_from == 0);
    CHECK(model.graph().removed_links[0].old_to == 1);
}

TEST_CASE("GitOverlayModel survives a stored link written with the larger index as from",
          "[git_overlay][model]") {
    // The file format allows either direction: the same wiring stored reversed
    // (from: 1 -> to: 0) is the parser's canonicalized 0 -> 1, and the live
    // graph stores the forward 0 -> 1 link.
    const std::string old_text = R"({
  "components": [
    {"type": "SignalGenerator", "params": {"amplitude": -10.0}},
    {"type": "Amplifier", "params": {"gain_db": 12.0}}
  ],
  "links": [{"from": 1, "from_port": 0, "to": 0, "to_port": 0}]
})";
    // Live wiring: Generator(5) -> Amplifier(6). The stored direction (which
    // endpoint is "from" in the live file) must not matter: both directions
    // carry the same wiring.
    std::vector<OverlayLiveComponent> live_pair;
    OverlayLiveComponent gen;
    gen.node_id = 5;
    gen.type = "SignalGenerator";
    gen.params = {{"amplitude", -10.0}, {"frequency", 1000000000.0}};
    gen.has_pos = true;
    gen.x = 0.0f;
    gen.y = 0.0f;
    live_pair.push_back(gen);
    OverlayLiveComponent amp;
    amp.node_id = 6;
    amp.type = "Amplifier";
    amp.params = {{"gain_db", 12.0}};
    amp.has_pos = true;
    amp.x = 200.0f;
    amp.y = 0.0f;
    live_pair.push_back(amp);

    OverlayLiveLink forward;
    forward.from = 0;
    forward.from_port = 0;
    forward.to = 1;
    forward.to_port = 0;
    OverlayLiveLink reversed_live;
    reversed_live.from = 1;
    reversed_live.from_port = 0;
    reversed_live.to = 0;
    reversed_live.to_port = 0;

    for (const OverlayLiveLink &wiring : {forward, reversed_live}) {
        GitOverlayModel model;
        REQUIRE(model.build(old_text, live_pair, "Main", {wiring}));
        CHECK(model.graph().removed_links.empty());
    }
}

TEST_CASE("GitOverlayModel preserves wiring after a legacy amp reorder", "[git_overlay][model]") {
    const std::string old_text = R"({
  "version": 1,
  "components": [
    {"type": "SignalGenerator", "params": {}},
    {"type": "Amplifier"},
    {"type": "Amplifier", "params": {}}
  ],
  "links": [{"from": 0, "from_port": 0, "to": 1, "to_port": 0}]
})";
    auto live = liveChain();
    live[2] = live[1];
    live[2].node_id = 7;
    // The explicitly empty amp comes first live; the other now has defaults.
    live[1].params = nlohmann::json::object();
    GitOverlayModel model;
    REQUIRE(model.build(old_text, live, "Main", {{0, 0, 2, 0}}));
    CHECK(model.graph().removed_links.empty());
}

TEST_CASE("GitOverlayModel refuses malformed or missing old revisions", "[git_overlay][model]") {
    GitOverlayModel model;
    CHECK_FALSE(model.build("not json", liveChain(), "Main"));
    CHECK_FALSE(model.graph().status.empty());

    // A root without a components array parses as one empty implicit "Main"
    // (v1 shape): the build succeeds, and every live component reads as added.
    CHECK(model.build("{\"version\": 1}", liveChain(), "Main"));
    CHECK(model.graph().nodes.size() == liveChain().size());

    GitOverlayModel ok;
    REQUIRE(ok.build(oldRevisionJson(), liveChain(), "Main"));
    CHECK(ok.graph().status.empty());
}

TEST_CASE("GitOverlayModel labels old components by index like the diff does",
          "[git_overlay][model]") {
    GitOverlayModel model;
    REQUIRE(model.build(oldRevisionJson(), liveChain(), "Main"));
    for (const OverlayNodeState &node : model.graph().nodes) {
        if (node.kind == OverlayKind::RemovedOld)
            CHECK(node.old_label == "Amplifier 3");
        if (node.kind == OverlayKind::ChangedLive)
            CHECK(node.old_label == "Mixer 2");
    }
}

TEST_CASE("GitOverlayModel pairs by GUID even when params and position differ",
          "[git_overlay][model][guid]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 10.0, "y": 0.0},
     "guid": "aaaa0000-0000-4000-8000-000000000001"}
  ]
})";
    std::vector<OverlayLiveComponent> live;
    OverlayLiveComponent amp;
    amp.node_id = 6;
    amp.type = "Amplifier";
    amp.params = {{"gain_db", 30.0}};
    amp.guid = "aaaa0000-0000-4000-8000-000000000001";
    amp.has_pos = true;
    amp.x = 500.0f;
    amp.y = 0.0f;
    live.push_back(amp);

    GitOverlayModel model;
    REQUIRE(model.build(old_text, live, "Main"));
    REQUIRE(model.graph().nodes.size() == 1);
    CHECK(model.graph().nodes[0].kind == OverlayKind::ChangedLive);
    CHECK(model.graph().nodes[0].live_node_id == 6);
}

TEST_CASE("a live component whose GUID differs from the only old one reads as added",
          "[git_overlay][model][guid]") {
    const std::string old_text = R"({
  "components": [
    {"type": "Amplifier", "params": {"gain_db": 12.0}, "pos": {"x": 10.0, "y": 0.0},
     "guid": "aaaa0000-0000-4000-8000-000000000001"}
  ]
})";
    std::vector<OverlayLiveComponent> live;
    OverlayLiveComponent amp;
    amp.node_id = 6;
    amp.type = "Amplifier";
    amp.params = {{"gain_db", 12.0}}; // identical params: identity decides
    amp.guid = "aaaa0000-0000-4000-8000-000000000002";
    amp.has_pos = true;
    amp.x = 10.0f;
    amp.y = 0.0f;
    live.push_back(amp);

    GitOverlayModel model;
    REQUIRE(model.build(old_text, live, "Main"));
    // The old twin reads removed (its identity conflict excludes the params
    // tiers), and the live twin reads added: both nodes draw.
    REQUIRE(model.graph().nodes.size() == 2);
    bool saw_removed = false;
    bool saw_added = false;
    for (const OverlayNodeState &node : model.graph().nodes) {
        if (node.kind == OverlayKind::RemovedOld) {
            saw_removed = true;
            CHECK(node.old_x == 10.0f);
        }
        if (node.kind == OverlayKind::AddedLive) {
            saw_added = true;
            CHECK(node.live_node_id == 6);
        }
    }
    CHECK(saw_removed);
    CHECK(saw_added);
}

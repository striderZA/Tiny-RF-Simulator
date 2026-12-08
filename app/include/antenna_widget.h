#pragma once

#include "node_graph_engine.h"
#include <string>
#include <vector>

class AntennaEngine;

// The Antenna's dedicated editing surface (TRS-78). Owns the four parameter
// fields (gain, feed loss, polarization, reference distance), the
// effective-gain line, the P_in / EIRP / S_boresight(R) readouts, and the
// TX/RX link badges. The InspectorPanel's antenna drawer delegates here, so
// the app keeps exactly one antenna editing surface and one dirty/undo path
// (the panel's `param_edited`, fed through the draw call).
class AntennaWidget {
  public:
    // Link-level direction, derived per frame from the graph (never engine
    // state, never serialized): TX = a link into the input pin (a generator
    // feeds the conducted chain); RX = a link out of the output pin (the
    // antenna feeds a receiver chain). Both may coexist on one node
    // (antenna/AGENTS.md semantics).
    struct LinkState {
        bool tx = false;
        bool rx = false;
    };
    static LinkState linkState(const NodeGraphEngine &graph, const AntennaEngine &engine);

    // What the last draw() drew: the badges shown, and the readout lines shown,
    // in draw order. The test seam (the SpectrumAnalyzerWidget precedent).
    struct Drawn {
        bool tx_badge = false;
        bool rx_badge = false;
        std::vector<std::string> readout_lines;
    };
    const Drawn &lastDrawn() const { return m_drawn; }

    // Draws the surface into the current ImGui window. Sets `param_edited`
    // when an accepted field edit changes the engine; an edit that changes
    // nothing reports no change.
    void draw(AntennaEngine &engine, const LinkState &links, bool &param_edited);

  private:
    Drawn m_drawn;
};

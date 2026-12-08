// The Antenna's dedicated editing surface (TRS-78). The InspectorPanel's
// antenna drawer delegates here; see antenna_widget.h.
#include "antenna_widget.h"

#include "antenna_engine.h"
#include "imgui.h"
#include "rf_view_ui.h"
#include "utils.h"
#include <cmath>
#include <cstdio>

AntennaWidget::LinkState AntennaWidget::linkState(const NodeGraphEngine &graph,
                                                  const AntennaEngine &engine) {
    const int node_id = engine.graphNodeId();
    // TX: a link terminates at the input pin. RX: a link starts at the output
    // pin. Both may coexist on one node.
    const bool tx = graph.inputHasLink(graph.inputPinId(node_id));
    bool rx = false;
    const int out_pin = graph.outputPinId(node_id);
    for (const auto &link : graph.links())
        if (link.start_pin_id == out_pin) {
            rx = true;
            break;
        }
    return {tx, rx};
}

void AntennaWidget::draw(AntennaEngine &engine, const LinkState &links, bool &param_edited) {
    m_drawn = Drawn{};
    m_drawn.tx_badge = links.tx;
    m_drawn.rx_badge = links.rx;

    // The link-level direction, as the engine header states it: a link into
    // the input marks TX, a link out of the output marks RX, and both may
    // coexist. Colours are the shared status tokens; a link-level fact is a
    // state, so a present direction reads as pass and an absent one is not
    // shown at all.
    if (links.tx)
        rf_view_ui::tag("TX", rf_view_ui::passColor(), true);
    if (links.rx)
        rf_view_ui::tag("RX", rf_view_ui::passColor(), true);
    if (!links.tx && !links.rx)
        ImGui::TextDisabled("Not connected");

    double gain = engine.gain_dBi();
    if (utils::inputDouble("Gain (dBi)", gain, 1, 10, "%.1f", -60.0, 80.0)) {
        engine.setGain_dBi(gain);
        param_edited = true;
    }

    double feed_loss = engine.feedLoss_dB();
    if (utils::inputDouble("Feed Loss (dB)", feed_loss, 1, 10, "%.1f", 0.0, 30.0)) {
        engine.setFeedLoss_dB(feed_loss);
        param_edited = true;
    }

    // Free-text label only in this version (no physics).
    char pol_buf[64];
    std::snprintf(pol_buf, sizeof(pol_buf), "%s", engine.polarization().c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputText("Polarization", pol_buf, sizeof(pol_buf))) {
        engine.setPolarization(pol_buf);
        param_edited = true;
    }

    // Reference distance for the boresight power-density readout (TRS-71 §3). It is
    // serialized project data: the edit dirties and records like any other param; it
    // never touches the Spectrum.
    double ref_m = engine.referenceDistance_m();
    if (utils::inputDouble("S_boresight at R (m)", ref_m, 1, 10, "%.1f", 0.1, 1e9)) {
        engine.setReferenceDistance_m(ref_m);
        param_edited = true;
    }

    ImGui::TextDisabled("Effective gain: %.1f dB (no added noise)", engine.effectiveGain_dB());
    const double p_in = engine.portPower_dBm();
    if (!std::isnan(p_in)) {
        // Readout-only radiated quantities; density lives here, never in Spectrum bins.
        const double s_wm2 = engine.boresightDensityAtReference();
        std::string line = "P_in: " + rf_view_ui::formatDb(p_in, 2) +
                           " dBm | EIRP: " + rf_view_ui::formatDb(engine.eirp_dBm(), 2) + " dBm";
        if (std::isfinite(s_wm2)) {
            const double s_dBW = 10.0 * std::log10(s_wm2);
            // The density is a small physical quantity (0 dBm EIRP at 100 m is
            // 7.96e-09 W/m²): a fixed-decimal format would print it as 0.000,
            // so it keeps the three-significant-digit %g form it has always had.
            char density[32];
            std::snprintf(density, sizeof(density), "%.3g", s_wm2);
            m_drawn.readout_lines.push_back(line);
            m_drawn.readout_lines.push_back(
                "S_boresight(" + rf_view_ui::formatDb(engine.referenceDistance_m(), 1) +
                " m): " + density + " W/m² (" + rf_view_ui::formatDb(s_dBW, 2) + " dBW/m²)");
        } else {
            m_drawn.readout_lines.push_back(line);
        }
        for (const std::string &readout : m_drawn.readout_lines)
            ImGui::TextDisabled("%s", readout.c_str());
    }
}

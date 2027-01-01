// Role-specific antenna inspector surfaces share controls in this file; see antenna_widget.h.
#include "antenna_widget.h"

#include "antenna_engine.h"
#include "imgui.h"
#include "property_fields.h"
#include "rf_view_ui.h"
#include <cmath>
#include <cstdio>
#include <limits>

void AntennaWidget::draw(AntennaEngine &engine, bool rx_surface, bool &param_edited) {
    m_drawn = Drawn{};
    const bool rx = rx_surface;
    m_drawn.tx_badge = !rx;
    m_drawn.rx_badge = rx;
    rf_view_ui::tag(rx ? "RX" : "TX", rf_view_ui::passColor(), true);
    double gain = engine.gain_dBi();
    if (property_fields::inputDouble("##Gain (dBi)", gain, 1, 10, "%.1f", -60.0, 80.0)) {
        engine.setGain_dBi(gain);
        param_edited = true;
    }
    double feed_loss = engine.feedLoss_dB();
    if (property_fields::inputDouble("##Feed Loss (dB)", feed_loss, 1, 10, "%.1f", 0.0, 30.0)) {
        engine.setFeedLoss_dB(feed_loss);
        param_edited = true;
    }

    char pol_buf[64];
    std::snprintf(pol_buf, sizeof(pol_buf), "%s", engine.polarization().c_str());
    property_fields::field("##Polarization label");
    if (ImGui::InputText("##Polarization label", pol_buf, sizeof(pol_buf))) {
        engine.setPolarization(pol_buf);
        param_edited = true;
    }

    ImGui::SeparatorText(rx ? "Path" : "Radiation");
    if (rx) {
        int mode = static_cast<int>(engine.pathLossMode());
        static const char *path_modes[] = {"None", "Explicit dB loss", "Free-space (distance)"};
        property_fields::field("##Path loss");
        if (ImGui::Combo("##Path loss", &mode, path_modes, IM_ARRAYSIZE(path_modes)) &&
            engine.setPathLossMode(static_cast<AntennaEngine::PathLossMode>(mode)))
            param_edited = true;

        if (engine.pathLossMode() == AntennaEngine::PathLossMode::ExplicitDb) {
            double loss = engine.pathLoss_dB();
            if (property_fields::inputDouble("##Path Loss (dB)", loss, 1, 10, "%.2f", 0.0, 600.0) &&
                engine.setPathLoss_dB(loss))
                param_edited = true;
        } else if (engine.pathLossMode() == AntennaEngine::PathLossMode::FreeSpace) {
            double distance = engine.distance_m();
            if (property_fields::inputDouble("##Path Distance (m)", distance, 1, 10, "%.3g", 1e-9,
                                             1e12) &&
                engine.setDistance_m(distance))
                param_edited = true;
        }
        double noise_temperature = engine.noiseTemperatureK();
        if (property_fields::inputDouble("##Noise Temperature (K)", noise_temperature, 10.0, 100.0,
                                         "%.1f", 0.0, 1e6) &&
            engine.setNoiseTemperatureK(noise_temperature))
            param_edited = true;
        double mismatch = engine.polarizationMismatch_dB();
        if (property_fields::inputDouble("##Polarization Mismatch (dB)", mismatch, 0.1, 1.0, "%.2f",
                                         0.0, 60.0) &&
            engine.setPolarizationMismatch_dB(mismatch))
            param_edited = true;
    } else {
        double ref_m = engine.referenceDistance_m();
        if (property_fields::inputDouble("##S_boresight at R (m)", ref_m, 1, 10, "%.1f", 0.1,
                                         1e9)) {
            engine.setReferenceDistance_m(ref_m);
            param_edited = true;
        }
    }

    ImGui::SeparatorText("Readout");
    char header[192];
    if (rx) {
        const double g_over_t = engine.gOverT_dB_per_K();
        if (std::isfinite(g_over_t))
            std::snprintf(header, sizeof(header),
                          "Effective gain: %.1f dB | Noise temp: %.1f K | G/T: %.2f dB/K",
                          engine.effectiveGain_dB(), engine.noiseTemperatureK(), g_over_t);
        else
            std::snprintf(header, sizeof(header),
                          "Effective gain: %.1f dB | Noise temp: %.1f K | G/T: --",
                          engine.effectiveGain_dB(), engine.noiseTemperatureK());
    } else {
        std::snprintf(header, sizeof(header), "Effective gain: %.1f dB (no added noise)",
                      engine.effectiveGain_dB());
    }
    m_drawn.header_line = header;
    ImGui::TextDisabled("%s", header);
    const double p_in = engine.portPower_dBm();
    if (!std::isnan(p_in)) {
        if (!rx) {
            const double s_wm2 = engine.boresightDensityAtReference();
            const std::string line = "P_in: " + rf_view_ui::formatDb(p_in, 2) +
                                     " dBm | EIRP: " + rf_view_ui::formatDb(engine.eirp_dBm(), 2) +
                                     " dBm";
            m_drawn.readout_lines.push_back(line);
            if (std::isfinite(s_wm2)) {
                char density[32];
                std::snprintf(density, sizeof(density), "%.3g", s_wm2);
                m_drawn.readout_lines.push_back(
                    "S_boresight(" + rf_view_ui::formatDb(engine.referenceDistance_m(), 1) +
                    " m): " + density + " W/m² (" +
                    rf_view_ui::formatDb(10.0 * std::log10(s_wm2), 2) + " dBW/m²)");
            }
        } else {
            const double frequency_Hz = engine.strongestToneFrequency_Hz();
            const double path_loss = engine.pathLoss_dB(frequency_Hz);
            std::string path_loss_line = "Path loss: ";
            if (std::isfinite(path_loss))
                path_loss_line += rf_view_ui::formatDb(path_loss, 2) + " dB";
            else
                path_loss_line += "unavailable";
            if (std::isfinite(frequency_Hz)) {
                char frequency[32];
                std::snprintf(frequency, sizeof(frequency), " at %.3g MHz", frequency_Hz / 1e6);
                path_loss_line += frequency;
            }
            m_drawn.readout_lines.push_back(path_loss_line);
            const double received = engine.outputTonePower_dBm(frequency_Hz);
            const std::string received_text =
                std::isfinite(received) ? rf_view_ui::formatDb(received, 2) : "--";
            m_drawn.readout_lines.push_back("EIRP input: " + rf_view_ui::formatDb(p_in, 2) +
                                            " dBm | Received at input peak: " + received_text +
                                            " dBm");
        }
        for (const std::string &readout : m_drawn.readout_lines)
            ImGui::TextDisabled("%s", readout.c_str());
    }
}

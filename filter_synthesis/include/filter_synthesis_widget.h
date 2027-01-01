#pragma once

#include "filter_synthesis.h"

#include <functional>
#include <string>
#include <vector>

// Utility Space panel for filter synthesis: pick a response (lowpass, highpass, bandpass), a
// family (Butterworth, Chebyshev, Bessel, or elliptic), set the order and cutoff or band
// edges, read the ladder's insertion loss, ripple, return loss, and rejection, and export the
// design as an S2P part in the project library. The panel is view state: it never touches the
// circuit, the project, or a simulation engine.
class FilterSynthesisWidget {
  public:
    struct Inputs {
        filter_synthesis::FilterFamily family = filter_synthesis::FilterFamily::Butterworth;
        filter_synthesis::FilterResponse response = filter_synthesis::FilterResponse::Lowpass;
        int order = 5;
        double cutoff_Hz = 100e6;              // Lowpass/Highpass cutoff
        double low_cutoff_Hz = 100e6;          // Bandpass lower passband edge
        double high_cutoff_Hz = 200e6;         // Bandpass upper passband edge
        double ripple_dB = 0.5;                // Chebyshev and elliptic passband ripple
        double stopband_attenuation_dB = 40.0; // Elliptic minimum stopband attenuation
        // Rejection target used for the minimum-order hint; the stopband must be outside the
        // passband (above the cutoff for lowpass, below it for highpass, outside the band for
        // bandpass).
        double stopband_Hz = 200e6;
        double rejection_dB = 40.0;
        // Part metadata written with the exported S2P.
        std::string part_number = "LPF-100M";
        std::string manufacturer = "Tiny RF";
        std::string description = "Synthesized lowpass filter";
    };

    // Writes the current design and metadata as a project-library part. Returns true on
    // success; otherwise `error` says why. The app owns the library root and refresh.
    using ExportCallback = std::function<bool(
        const filter_synthesis::Design &design, const std::string &part_number,
        const std::string &manufacturer, const std::string &description, std::string &error)>;

    FilterSynthesisWidget() = default;

    Inputs &inputs() { return m_inputs; }
    const Inputs &inputs() const { return m_inputs; }

    // Draws the panel. `export_callback` hides the export button when empty.
    void draw(const char *title, bool *open = nullptr, const ExportCallback &export_callback = {});

    // Builds the export request from the current inputs and runs it. The panel's button
    // calls this; a headless test calls it directly.
    bool runExport(const ExportCallback &export_callback);

    // Test seams: the design, metrics, response, and order hint produced by the last draw().
    const filter_synthesis::Design &design() const { return m_design; }
    const filter_synthesis::Metrics &metrics() const { return m_metrics; }
    const std::vector<filter_synthesis::ResponsePoint> &responsePoints() const {
        return m_response;
    }
    int suggestedOrder() const { return m_suggested_order; }
    const std::string &exportMessage() const { return m_export_message; }
    bool exportSucceeded() const { return m_export_succeeded; }

    // Test seam: the export request the last button press built, without writing a file.
    // Empty until the button is pressed.
    struct ExportSnapshot {
        bool pressed = false;
        filter_synthesis::Design design;
        std::string part_number;
        std::string manufacturer;
        std::string description;
    };
    const ExportSnapshot &exportSnapshot() const { return m_export_snapshot; }

  private:
    void refresh();

    Inputs m_inputs;
    filter_synthesis::Design m_design;
    filter_synthesis::Metrics m_metrics;
    std::vector<filter_synthesis::ResponsePoint> m_response;
    int m_suggested_order = 0;
    std::string m_export_message;
    bool m_export_succeeded = false;
    ExportSnapshot m_export_snapshot;
};

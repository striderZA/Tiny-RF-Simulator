#pragma once
#include "spectrum.h"
#include "spectrum_analyzer_channel_power.h"
#include "spectrum_analyzer_display.h"
#include "spectrum_analyzer_engine.h"
#include "spectrum_analyzer_harmonics.h"
#include "spectrum_analyzer_im3.h"
#include "spectrum_analyzer_markers.h"
#include "spectrum_analyzer_measurement.h"
#include "spectrum_analyzer_occupied_bandwidth.h"
#include "spectrum_analyzer_peak_table.h"
#include "view_manager.h"
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class PFBChannelizerEngine;

struct DragZoomState {
    bool active = false;
    double start_freq_Hz = 0.0;
    double end_freq_Hz = 0.0;
};

class SpectrumAnalyzerWidget {
  public:
    // Marker line thickness: a 1 px hairline so the spectrum tone under the
    // marker stays visible on either side of and under the line, selected or not;
    // a marker stays identifiable through its colour, point symbol, and label.
    static constexpr float kMarkerLineWidthPx = 1.0f;

    SpectrumAnalyzerWidget(SpectrumAnalyzerEngine &engine, const ViewManager &vm);

    void draw(const char *title, bool *p_open = nullptr);
    struct Probe {
        int pin_id;
        SignalNode *node;
        int output_index;
        std::string label;
        int color_slot;
        std::string antenna_readout;
    };
    // Pin order, including unresolved slots (node == nullptr).
    void setProbes(std::vector<Probe> probes);
    void setProbeLabels(const std::vector<std::string> &labels) { m_probe_labels = labels; }
    // Colour slot per probe, parallel to setProbeTargets() and in the same order. The app
    // passes NodeGraphEngine::probeColorSlotForPin() values so a legend trace and its canvas
    // probe ring always share a colour.
    void setProbeColorSlots(const std::vector<int> &slots) { m_probe_color_slots = slots; }
    void setProbeTargets(const std::vector<std::pair<SignalNode *, int>> &targets);
    // Per-probe antenna radiated readout (TRS-71 item 4), parallel to setProbeTargets():
    // non-empty when the probed output comes from an AntennaEngine, naming P_in, EIRP, and
    // the boresight density at the antenna's reference distance. The widget renders it as
    // the probe-list suffix; the math lives in the engine, not here.
    void setAntennaReadouts(const std::vector<std::string> &readouts) {
        m_antenna_readouts = readouts;
    }
    void setPFBs(const std::vector<PFBChannelizerEngine *> &pfbs);

    // The plot fills the window's remaining vertical space and never shrinks
    // below this floor (issue #88).
    static constexpr float kMinPlotHeight = 180.0f;

    // The jitter-free combined trace the last draw() used for the Peak text, snap-to-peak
    // and markers (issue #292). Empty when the last draw() had no visible trace.
    const std::vector<double> &readoutTrace() const { return m_readout_dBm; }
    // The combined axis readoutTrace() is sampled on (the Peak/marker axis).
    const std::vector<double> &readoutAxis() const { return m_readout_axis; }

    // Test seam: the absolute-frequency display spectrum a raw output resolves
    // to after setPFBs(). A PFB channel output is translated by its centre;
    // every other output (including the PFB full band) is returned unchanged.
    const Spectrum &displaySpectrumForTest(const Spectrum &raw) { return displaySpectrumFor(raw); }

    // Measurement source state: all visible traces, or one probe's trace. View state, not
    // project data; the resolution reports a hidden/removed fallback for the readout.
    const MeasurementSelection &measurementSelection() const { return m_measurement; }
    const MeasurementSelection::Resolution &measurementResolution() const {
        return m_measurement_resolution;
    }

    // Marker view state: four markers, M1 is the reference. Not project data.
    const MarkerModel &markers() const { return m_markers; }
    MarkerModel &markers() { return m_markers; }
    std::string markerSessionState() const { return m_markers.serialize(); }
    bool setMarkerSessionState(const std::string &token) { return m_markers.restore(token); }

    // Peak table view state: up to five strongest peaks of the measurement source.
    // Not project data; its visibility persists with the panel like the marker table.
    const PeakTableModel &peakTable() const { return m_peaks; }
    void setPeakTableVisible(bool visible) { m_peaks.setVisible(visible); }

    // Harmonic measurement view state: the fundamental and its 2nd/3rd harmonics on the
    // measurement source. Not project data; its visibility persists like the peak table.
    const HarmonicModel &harmonics() const { return m_harmonics; }
    void setHarmonicsVisible(bool visible) { m_harmonics.setVisible(visible); }

    // IM3 measurement view state: two fundamental tones and their 2*f1-f2 / 2*f2-f1
    // products on the measurement source. Not project data; its visibility persists like
    // the harmonic block.
    const Im3Model &im3() const { return m_im3; }
    void setIm3Visible(bool visible) { m_im3.setVisible(visible); }

    // Channel power / ACLR (tone-model surrogate) view state. Not project data; its
    // visibility persists like the harmonic and IM3 blocks.
    const ChannelPowerModel &channelPower() const { return m_channel_power; }
    void setChannelPowerVisible(bool visible) { m_channel_power.setVisible(visible); }

    // Occupied bandwidth view state. Not project data; its visibility persists like the
    // channel-power block.
    const OccupiedBandwidthModel &occupiedBandwidth() const { return m_obw; }
    void setOccupiedBandwidthVisible(bool visible) { m_obw.setVisible(visible); }

    // Test seam: whether every channel-power parameter field and its label fitted inside
    // the panel content width in the last draw(). False means a label is clipped.
    bool lastChannelPowerFieldsFit() const { return m_channel_power_fields_fit; }

    // The pixel rect of the plot's data area in the last draw(); test seam for
    // frequency-to-pixel mapping in the headless UI test.
    struct PlotArea {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
    };
    PlotArea lastPlotArea() const { return m_last_plot_area; }

    // Top configuration block of the last draw(): whether its fields used two columns, the
    // block's height (first control to plot, px), the content width the layout decided on, and
    // the narrowest width two columns need. Test seam for the panel layout.
    struct ConfigLayout {
        bool two_columns = false;
        float height = 0.0f;
        float avail_width = 0.0f;
        float two_column_min_width = 0.0f;
    };
    ConfigLayout lastConfigLayout() const { return m_last_config_layout; }

    // Y limits the last draw() gave the plot. Test seam for the rendered level axis: a
    // 60 dBm reference must reach the plot, not just the engine.
    struct YAxisLimits {
        double lower = 0.0;
        double upper = 0.0;
    };
    YAxisLimits lastYAxisLimits() const { return m_last_y_axis; }

    // One drawn trace's legend. A trace is identified by its probe (node and output), not by
    // its slot in the probe list, so its label and colour stay with it when another probe is
    // added or removed. Test seam for the plot legend.
    struct TraceLegendEntry {
        SignalNode *node = nullptr;
        std::string label;
        int color_slot = 0; // index into the four trace colours
        bool visible = true;
    };
    const std::vector<TraceLegendEntry> &legendEntries() const { return m_legend_entries; }

    // Test seam: the per-probe antenna radiated readout lines the last draw() rendered below
    // the probe list (one per non-empty antenna-readout slot, in probe order). A draw()
    // without antenna readouts leaves it empty.
    const std::vector<std::string> &antennaReadoutLines() const { return m_antenna_readout_lines; }

  private:
    SpectrumAnalyzerEngine &m_engine;
    const ViewManager &m_view_manager;
    std::vector<std::string> m_probe_labels;
    std::vector<int> m_probe_color_slots; // parallel to m_probe_targets; from the node graph
    std::vector<std::pair<SignalNode *, int>> m_probe_targets; // probe-pin order
    std::vector<std::string>
        m_antenna_readouts; // parallel to m_probe_targets; "" when not an antenna
    std::unordered_map<SignalNode *, int> m_probe_output_index; // node -> probed output port
    MarkerModel m_markers;
    PeakTableModel m_peaks;
    HarmonicModel m_harmonics;
    Im3Model m_im3;
    ChannelPowerModel m_channel_power;
    OccupiedBandwidthModel m_obw;
    bool m_channel_power_fields_fit = true;
    DragZoomState m_zoom;
    int m_drag_marker = -1;
    std::unordered_map<SignalNode *, PFBChannelizerEngine *> m_pfb_map;
    // The PFB channel output (output 0) is channel-relative. Translated copies
    // put it back on the absolute axis for plotting and readouts; keyed by the
    // raw Spectrum address so an OUT1/OUT2 probe pair cannot collide.
    std::unordered_map<const Spectrum *, PFBChannelizerEngine *> m_pfb_output0_map;
    std::unordered_map<const Spectrum *, ChannelSpectrumTranslation> m_pfb_display_specs;
    // Trace view state keyed by stable identity, never by the probe-list slot: a probe's
    // visibility and colour must survive another probe being added or removed.
    std::unordered_map<SignalNode *, bool> m_trace_visible;
    std::map<std::pair<SignalNode *, int>, int> m_trace_color_slots;
    std::vector<TraceLegendEntry> m_legend_entries;
    std::vector<std::string> m_antenna_readout_lines; // rendered per-probe radiated lines
    std::vector<double> m_readout_dBm;  // readout trace of the last draw() (issue #292)
    std::vector<double> m_readout_axis; // combined axis of the last draw()
    PlotArea m_last_plot_area;
    ConfigLayout m_last_config_layout;
    YAxisLimits m_last_y_axis;

    MeasurementSelection m_measurement;
    MeasurementSelection::Resolution m_measurement_resolution;
    std::string m_measure_label; // label of the chosen probe, kept for the removed fallback
    bool m_measure_source_known = false;
    bool m_last_measure_all_visible = true;
    MeasurementProbeId m_last_measure_probe;

    const Spectrum &outputSpectrumFor(SignalNode *node) const;
    // Absolute-frequency view of a spectrum: a PFB channel output is shifted by
    // its active channel centre; every other spectrum is returned unchanged.
    const Spectrum &displaySpectrumFor(const Spectrum &raw);
    const Spectrum &displaySpectrumFor(SignalNode *node);
    const Spectrum *displaySpectrumForProbeSlot(size_t slot);
    void prunePfbDisplaySpectra();
    std::vector<MeasurementProbeId> measurementProbeIds() const;
    const Spectrum *spectrumForProbeSlot(size_t slot) const;

    // Stable trace identity helpers. A trace's identity is its probe (node and output), so
    // lookup never depends on the probe-list slot, which shifts when a probe is removed.
    int displayedOutputIndex(SignalNode *node) const;
    int probeSlotForNode(SignalNode *node) const;
    int colorSlotForProbe(SignalNode *node, int output_index);
    bool traceVisible(SignalNode *node) const;
    void rebuildLegendEntries(const std::vector<SignalNode *> &active_nodes);

    // Vertical space the marker controls, readout strip, and optional table need.
    float markerAreaReserve() const;
    bool drawMarkersOnPlot(const std::vector<double> &freq_axis,
                           const std::vector<double> &display_dBm);
    void drawMarkerControls(const std::vector<double> &freq_axis,
                            const std::vector<double> &display_dBm);
    void drawMarkerTable(const std::vector<double> &freq_axis,
                         const std::vector<double> &display_dBm);
    void drawPeakTable();
    void drawHarmonicTable();
    void drawIm3Table();
    void drawChannelPowerTable();
    void drawOccupiedBandwidthTable();
    // Top configuration block: the fields drawn as one column or two (see draw()).
    void drawFrequencyFields();
    void drawTraceFields();
    void drawLevelFields();
    void drawMeasureOnField(const std::vector<MeasurementProbeId> &probe_ids,
                            const std::vector<bool> &probe_visible);
    void drawMeasureOnSource();
    std::string probeLabelAt(int index) const;
    // Moves the selected marker onto the selected table row, enabling it first if needed.
    void applySelectedPeak();
};

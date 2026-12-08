#pragma once

#include "s_parameter_viewer_markers.h"
#include "s_parameter_viewer_model.h"

#include <string>
#include <vector>

// Test seam for the component list's horizontal layout, like the spectrum analyzer's
// ConfigLayout: each added component occupies one column starting at `x` (window-local
// content px) on the row whose top is `y`; x increases with each column, y repeats while a
// column fits on the current row.
struct ComponentListLayout {
    struct Column {
        int index = 0;
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
    };
    std::vector<Column> columns;
    int row_count = 1;
};

// Frequency-axis drag-zoom band, like the spectrum analyzer's DragZoomState: the x range only.
struct SParameterDragZoomState {
    bool active = false;
    double start_freq_Hz = 0.0;
    double end_freq_Hz = 0.0;
    // Band width in pixels while active, 0 otherwise: the release gate compares pixels while
    // the plot is still current, not after EndPlot.
    double band_px = 0.0;
};

// Floating/utility panel for comparing the S-parameter files already linked to components.
// The app feeds the available sources each frame; the model owns the added components and
// their visibility. The widget only reads the model.
class SParameterViewerWidget {
  public:
    // Marker line thickness: a 1 px hairline like the spectrum analyzer's, so
    // the trace under the marker stays visible; identification stays with the
    // marker's colour, point symbol, and label.
    static constexpr float kMarkerLineWidthPx = 1.0f;

    struct Source {
        std::string key;
        std::string label;
        std::string path;
    };

    // What the plot draws. The marker overlay remains on the magnitude plot, because markers
    // are placed and read in dB.
    enum class PlotMode { Magnitude, Phase, GroupDelay };

    explicit SParameterViewerWidget(SParameterViewerModel &model);

    void setPlotMode(PlotMode mode) { m_plot_mode = mode; }
    PlotMode plotMode() const { return m_plot_mode; }

    // Available components for the Add control. Replaced every frame by the app.
    void setSources(std::vector<Source> sources);

    void draw(const char *title, bool *p_open = nullptr);

    // Test seam: the legend rows built by the last draw(), including hidden ones.
    const std::vector<SParameterViewerModel::LegendEntry> &legendEntries() const {
        return m_legend_entries;
    }
    // Test seam: the last Add refusal or load failure, empty when the last Add succeeded.
    const std::string &addError() const { return m_add_error; }
    // Test seams for the zoom and marker view state the plot drives.
    const SParameterDragZoomState &lastZoom() const { return m_zoom; }
    void setZoomRange(double start_freq_Hz, double stop_freq_Hz) {
        m_zoom_range_lo = start_freq_Hz;
        m_zoom_range_hi = stop_freq_Hz;
        m_zoom_set = true;
        m_zoom_pending = true;
    }
    bool zoomRangeSet() const { return m_zoom_set; }
    double zoomRangeLo() const { return m_zoom_range_lo; }
    double zoomRangeHi() const { return m_zoom_range_hi; }
    SParameterMarkerModel &markers() { return m_markers; }
    const SParameterMarkerModel &markers() const { return m_markers; }
    // Test seam: the axis and values the last draw() resolved the marker readout to, empty
    // when no visible trace filled it.
    const std::vector<double> &readoutAxis() const { return m_readout_freqs; }
    const std::vector<double> &readoutMagnitude() const { return m_readout_magnitude; }
    const std::vector<double> &readoutPhase() const { return m_readout_phase; }
    const std::string &readoutLabel() const { return m_readout_label; }
    // Test seam: the series drawn for the first visible trace in the last draw().
    const std::vector<double> &lastPlottedValues() const { return m_last_plotted_values; }
    // Test seam: the component list's layout from the last draw(), with one column per
    // component in model order.
    const ComponentListLayout &lastComponentListLayout() const {
        return m_last_component_list_layout;
    }

  private:
    bool drawMarkersOnPlot();
    double plotCentreX() const;
    SParameterViewerModel &m_model;
    PlotMode m_plot_mode = PlotMode::Magnitude;
    std::vector<Source> m_sources;
    int m_selected_source = 0;
    std::string m_add_error;
    std::vector<SParameterViewerModel::LegendEntry> m_legend_entries;
    SParameterDragZoomState m_zoom;
    bool m_zoom_set = false;
    bool m_zoom_pending = false;
    double m_zoom_range_lo = 0.0;
    double m_zoom_range_hi = 0.0;
    SParameterMarkerModel m_markers;
    // The first visible trace's axis and values, re-resolved every frame; the markers read it.
    std::vector<double> m_readout_freqs;
    std::vector<double> m_readout_magnitude;
    std::vector<double> m_readout_phase;
    std::vector<double> m_last_plotted_values;
    std::string m_readout_label;
    ComponentListLayout m_last_component_list_layout;
};

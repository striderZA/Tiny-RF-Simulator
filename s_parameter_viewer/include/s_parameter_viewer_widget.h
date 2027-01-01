#pragma once

#include "s_parameter_viewer_markers.h"
#include "s_parameter_viewer_model.h"

#include <complex>
#include <functional>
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

// Complex-plane drag-zoom band for the Smith chart. The selection is applied as a square in
// data units (the plot area is square) so the chart keeps one scale on both axes.
struct SParameterSmithDragZoomState {
    bool active = false;
    double start_real = 0.0;
    double start_imag = 0.0;
    double end_real = 0.0;
    double end_imag = 0.0;
    double box_px = 0.0;
};

// The Smith chart's effective complex-plane limits from the last draw. Test seam: verifies the
// default ImPlot double-click fit does not rescale the chart.
struct SParameterSmithViewLimits {
    double x_min = -1.05;
    double x_max = 1.05;
    double y_min = -1.05;
    double y_max = 1.05;
};

// Floating/utility panel for comparing S-parameter files linked to components or chosen
// directly as files. The app feeds the available linked sources each frame and opens the file
// dialog; the model owns the added components and their visibility. The widget only reads the
// model.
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

    // What the plot draws. Magnitude, phase, group delay, return loss, and VSWR share the
    // frequency x axis; Smith chart draws reflection traces in the complex plane. The marker
    // lines remain on the magnitude plot, because they are placed and read in dB; the Smith
    // chart marks the enabled markers' frequency points on the plotted curve.
    enum class PlotMode { Magnitude, Phase, GroupDelay, ReturnLoss, VSWR, SmithChart };

    explicit SParameterViewerWidget(SParameterViewerModel &model);

    // Switching to the Smith chart re-applies its stored complex-plane limits; switching back
    // to a frequency plot re-applies the frequency zoom range when one is set.
    void setPlotMode(PlotMode mode);
    PlotMode plotMode() const { return m_plot_mode; }

    // Add File request, wired by the app to its FileDialogService. The completion calls
    // addSource() with the picked path. Empty in bare widget tests.
    std::function<void()> onAddFile;

    // Adds a source through the shared SParameterData reader (same size/format limits as the
    // linked sources), updating addError() with the refusal or load failure.
    SParameterViewerModel::AddResult addSource(const std::string &key, const std::string &label,
                                               const std::string &filepath);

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
    // Test seams for the Smith chart's drag zoom, view limits, plot centre, and drawn trace
    // count.
    const SParameterSmithDragZoomState &lastSmithZoom() const { return m_smith_zoom; }
    const SParameterSmithViewLimits &lastSmithView() const { return m_last_smith_view; }
    bool smithZoomed() const { return m_smith_zoomed; }
    int lastSmithTraceCount() const { return m_last_smith_trace_count; }
    float lastSmithPlotCenterX() const { return m_smith_plot_center_x; }
    float lastSmithPlotCenterY() const { return m_smith_plot_center_y; }
    // Test seam: the Add File button's centre in screen coordinates from the last draw().
    float lastAddFileButtonCx() const { return m_add_file_button_cx; }
    float lastAddFileButtonCy() const { return m_add_file_button_cy; }

  private:
    bool drawMarkersOnPlot();
    void drawSmithMarkersOnPlot(const SParameterViewerModel::Trace &trace);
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
    SParameterSmithDragZoomState m_smith_zoom;
    bool m_smith_view_pending = true;
    bool m_smith_zoomed = false;
    double m_smith_x_min = -1.05;
    double m_smith_x_max = 1.05;
    double m_smith_y_min = -1.05;
    double m_smith_y_max = 1.05;
    SParameterSmithViewLimits m_last_smith_view;
    float m_smith_plot_center_x = 0.0f;
    float m_smith_plot_center_y = 0.0f;
    int m_last_smith_trace_count = 0;
    SParameterMarkerModel m_markers;
    // The first plotted trace's axis and values, re-resolved every frame; the markers read it.
    std::vector<double> m_readout_freqs;
    std::vector<double> m_readout_magnitude;
    std::vector<double> m_readout_phase;
    std::vector<double> m_last_plotted_values;
    std::string m_readout_label;
    ComponentListLayout m_last_component_list_layout;
    float m_add_file_button_cx = 0.0f;
    float m_add_file_button_cy = 0.0f;
};

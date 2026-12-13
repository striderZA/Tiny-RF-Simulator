#pragma once
#include "network_analyzer_engine.h"
#include <functional>
#include <optional>
#include <string>

class NodeGraphEngine;

class NetworkAnalyzerWidget {
  public:
    // engine: the singleton instrument engine (params + results); graph: used
    // to enumerate every real output pin for the Point A/B pickers.
    NetworkAnalyzerWidget(NetworkAnalyzerEngine &engine, const NodeGraphEngine &graph);

    // Fired once at the end of a draw() frame in which the user changed any
    // sweep parameter or the Point A/B pickers. Wired to
    // RfSimulatorApp::markDirty() (mirrors InspectorPanel::onParamChange).
    std::function<void()> onParamChange;

    void draw(const char *title, bool *p_open = nullptr);

    // Session-only display of a selected past measurement (for example a requirement
    // failure from a trace run). Marks frequency_Hz with a vertical line on the gain/NF plot
    // and names the metric. It asserts nothing about the current circuit.
    // metric "Gain" or "Noise figure" is plotted here; any other name (for
    // example IIP3 or output power) is reported as not plotted by this view.
    // Nothing is serialized and the sweep and probe points are not changed.
    // The marker is hidden once any analyzer setting that defines the
    // measurement differs from its values when showFailure() was called.
    // The Clear button in the panel dismisses it.
    void showFailure(double frequency_Hz, const char *metric);

    // Dismisses the selected measurement. The app calls it wherever the circuit is replaced
    // (new, load, reload, graph switch or delete, tutorial, checkpoint revert): a marker from
    // the old circuit must not sit on a new circuit that happens to share the same settings.
    void clearFailure() { m_failure.reset(); }

  private:
    // Analyzer settings that determine the plotted measurement.
    struct SweepSnapshot {
        double start_Hz;
        double stop_Hz;
        int points;
        double stimulus_power_dBm;
        NetworkAnalyzerEngine::NoiseFigureMode noise_figure_mode;
        double source_enr_dB;
        int point_a_pin;
        int point_b_pin;
        NetworkAnalyzerEngine::MeasurementMode measurement_mode;
        bool operator==(const SweepSnapshot &) const = default;
    };
    enum class FailurePlot { Gain, NoiseFigure, NotPlotted };
    struct FailureMarker {
        double frequency_Hz;
        std::string metric;
        FailurePlot plot;
        SweepSnapshot settings;
    };

    SweepSnapshot currentSnapshot() const;

    NetworkAnalyzerEngine &m_engine;
    const NodeGraphEngine &m_graph;
    bool m_param_edited = false;
    std::optional<FailureMarker> m_failure;
};

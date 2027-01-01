#pragma once

#include "touchstone_parser.h"

#include <string>
#include <vector>

// UI-free model for the S-Parameter Viewer: a list of compared components, one trace per
// S-parameter present in each linked file, and the visibility state the user toggles. A trace's
// identity is its (component key, parameter index) pair; the colour slot is assigned when the
// component is added and never changes, so toggling visibility only hides a trace.
class SParameterViewerModel {
  public:
    enum class AddResult { Added, AlreadyAdded, LoadFailed };

    struct Trace {
        int index = 0; // row-major S index in the file: S11, S12, S21, S22, ...
        std::string label;
        bool visible = true;
        int color_slot = -1;
        // True for a diagonal reflection trace (S11, S22, ...). Return loss, VSWR, and the
        // Smith chart draw reflection traces only.
        bool reflection = false;
        std::vector<double> frequencies_Hz;
        std::vector<double> magnitude_dB;
        // Unwrapped phase in degrees, same point count as magnitude_dB.
        std::vector<double> phase_deg;
        // Group delay in seconds, derived from the unwrapped phase on the same grid.
        std::vector<double> group_delay_s;
        // Complex reflection coefficient samples for a reflection trace (empty otherwise),
        // same point count as frequencies_Hz: the Smith chart plots these directly.
        std::vector<std::complex<double>> gamma;
        // Return loss in dB, -20*log10(max(|Gamma|, 1e-12)), for a reflection trace.
        std::vector<double> return_loss_dB;
        // VSWR, (1+|Gamma|)/(1-|Gamma|), for a reflection trace; +infinity when |Gamma| >= 1
        // (undefined for a passive reflection).
        std::vector<double> vswr;
    };

    struct Component {
        std::string key;
        std::string label;
        std::string source_path;
        bool visible = true;
        int num_ports = 0;
        // Band coverage, port count, reference impedance, provenance, and header metadata
        // read from the linked file when the component was added.
        TouchstoneFileInfo file_info;
        std::vector<Trace> traces;
    };

    // One legend row per trace, in component order then parameter order. `visible` is the
    // combined component and trace flag; hidden rows stay in the list.
    struct LegendEntry {
        std::string component_key;
        std::string component_label;
        std::string parameter_label;
        int color_slot = -1;
        bool visible = false;
        bool operator==(const LegendEntry &) const = default;
    };

    // Loads `filepath` through the shared SParameterData reader. The label is what the legend
    // shows; a label already in use gets a numeric suffix so legend text stays unambiguous.
    AddResult addComponent(const std::string &key, const std::string &label,
                           const std::string &filepath);
    bool removeComponent(const std::string &key);
    void clear();
    bool contains(const std::string &key) const;

    bool setComponentVisible(const std::string &key, bool visible);
    bool setParameterVisible(const std::string &key, int parameter_index, bool visible);
    bool componentVisible(const std::string &key) const;
    bool parameterVisible(const std::string &key, int parameter_index) const;

    const std::vector<Component> &components() const { return m_components; }
    const Component *findComponent(const std::string &key) const;

    // Every added trace (visible or not), and only the traces the plot draws.
    std::vector<LegendEntry> legendEntries() const;
    std::vector<LegendEntry> visibleEntries() const;

    // "S11", "S12", ... for a row-major index in an n-port matrix.
    static std::string parameterName(int parameter_index, int num_ports);

  private:
    std::string uniqueLabel(const std::string &label) const;

    std::vector<Component> m_components;
    int m_next_color_slot = 0;
};

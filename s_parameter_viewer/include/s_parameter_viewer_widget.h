#pragma once

#include "s_parameter_viewer_model.h"

#include <string>
#include <vector>

// Floating/utility panel for comparing the S-parameter files already linked to components.
// The app feeds the available sources each frame; the model owns the added components and
// their visibility. The widget only reads the model.
class SParameterViewerWidget {
  public:
    struct Source {
        std::string key;
        std::string label;
        std::string path;
    };

    explicit SParameterViewerWidget(SParameterViewerModel &model);

    // Available components for the Add control. Replaced every frame by the app.
    void setSources(std::vector<Source> sources);

    void draw(const char *title, bool *p_open = nullptr);

    // Test seam: the legend rows built by the last draw(), including hidden ones.
    const std::vector<SParameterViewerModel::LegendEntry> &legendEntries() const {
        return m_legend_entries;
    }
    // Test seam: the last Add refusal or load failure, empty when the last Add succeeded.
    const std::string &addError() const { return m_add_error; }

  private:
    SParameterViewerModel &m_model;
    std::vector<Source> m_sources;
    int m_selected_source = 0;
    std::string m_add_error;
    std::vector<SParameterViewerModel::LegendEntry> m_legend_entries;
};

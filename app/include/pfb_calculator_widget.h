#pragma once

#include <functional>
#include <vector>

#include "pfb_coefficient_export.h"
#include "pfb_filter_design.h"

class ComponentRegistry;
class PFBChannelizerEngine;
struct ImDrawList;
struct ImVec2;

// Dockable PFB filter calculator: shows the achieved prototype metrics for
// M/K/beta against a rejection target, plots the response, and applies M/K/beta
// to a targeted PFB via the engine's existing setters. Pure DSP lives in the
// pfb_channelizer core (PfbFilterDesign); this widget only binds/renders.
class PfbCalculatorWidget {
  public:
    PfbCalculatorWidget(const ComponentRegistry &components);
    void draw(const char *title, bool *p_open = nullptr);
    std::function<void()> onParamChange; // fired after Apply writes engine params
    std::function<void(const PfbFilterDesign &, PfbCoefficientFormat)> onExport;
    // Rejection verdict from the last draw(): the target against the far-band floor.
    RejectionStatus verdict() const { return m_verdict; }
    // Sampling ratio of the PFB bound by the last draw(): the filter basis,
    // ENBW, and verdict are the same at 1x and 2x, so this only names the rate.
    int basisSamplingRatio() const { return m_basis_ratio; }

  private:
    PFBChannelizerEngine *resolveTarget(const std::vector<PFBChannelizerEngine *> &pfbs);
    void pullFrom(PFBChannelizerEngine &pfb);
    void refreshDesignCache();
    void drawPlot(ImDrawList *dl, const ImVec2 &origin, float w, float h,
                  const std::vector<float> &db, double y_min, double y_max);

    const ComponentRegistry *m_components;
    int m_M = 32;
    int m_K = 8;
    float m_beta = 8.0f; // float for ImGui::SliderFloat
    float m_target_db = 80.0f;
    PfbCoefficientFormat m_export_format = PfbCoefficientFormat::Float64;
    int m_target_node_id = -1; // selected graph node ID; -1 = auto
    int m_bound_pfb_id = -1;   // graph node ID the controls were pulled from
    int m_basis_ratio = 1;     // sampling ratio of the PFB bound by the last draw()
    PfbFilterDesign m_cached_design;
    PfbFilterMetrics m_cached_metrics;
    PfbRecommendation
        m_cached_rec; // recomputed with the design: it synthesizes candidate prototypes
    int m_cached_M = 0;
    int m_cached_K = 0;
    double m_cached_beta = -1.0;
    std::vector<float> m_plot_db; // 151 samples over x in [0, 1.5]
    double m_plot_ymin_raw = 0.0; // raw sampled-data floor; target clamps run per frame in draw()
    double m_plot_ymax = 0.0;
    RejectionStatus m_verdict = RejectionStatus::Misses;
};

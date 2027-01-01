#pragma once

#include "component_provenance.h"
#include "flow_result.h"
#include "frequency_plan_widget.h"
#include "receiver_requirements.h"
#include "rf_budget_cascade.h"
#include "schematic_export.h"

#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

struct ReceiverMeasurementSnapshot;

// Self-contained design review: separate requirements predictions and live
// measurements, RF budget cascades, inline SVG plots, and the last test flow result.
// UI-free so the writer is testable without a window.
namespace design_report {

struct PlacedComponent {
    std::string label;
    std::string part_number;
    ComponentProvenance provenance;
};

// Everything the report renders, captured at export time. `generated_at` is
// supplied by the caller so tests stay deterministic; an empty value omits the
// line. `flow` is optional; a null pointer reports that no flow result is
// available.
struct Inputs {
    std::string project_name;
    std::string project_path;
    std::string active_graph;
    std::string app_version;
    std::string generated_at;
    // The app's applied UI font family, if one is set; it leads the report's
    // body font stack. Empty keeps the default system stack alone.
    std::string font_family;
    const ReceiverRequirementsSet *requirements = nullptr;
    const RfBudgetEvaluation *evaluation = nullptr;
    // Frequency Planner inputs (plan, candidate-search sweep, and phase-noise section). A
    // null pointer omits the frequency-plan and phase-noise sections.
    const FrequencyPlanWidget::Inputs *frequency_plan = nullptr;
    const FlowResult *flow = nullptr;
    // The active graph's topology plus node positions from the serialized
    // project data or the widget (never from the engine, which is
    // position-free). A null snapshot omits the schematic section.
    std::shared_ptr<const schematic_export::GraphSnapshot> schematic;
    // Live result for requirements->selected, captured alongside its analyzer settings.
    const ReceiverMeasurementSnapshot *measured = nullptr;
    std::string measurement_correspondence;
    std::optional<double> measurement_y_factor_enr_dB;
    std::optional<double> measurement_stimulus_dBm;
    std::vector<PlacedComponent> placed_components;
    std::optional<nlohmann::json> dependencies;
};

// The complete HTML document. Every text value is escaped; a NaN or +/-inf
// budget point reads "unavailable" with the series reason.
std::string renderHtml(const Inputs &inputs);

// The CSV companion. Tables are separated by a blank line and a `#` section
// comment; every field is RFC 4180 quoted when needed.
std::string renderCsv(const Inputs &inputs);

// Escapes a string for an HTML text node or a double-quoted attribute value.
std::string htmlEscape(const std::string &text);

// Quotes one CSV field: always for a field with a comma, quote, or line break,
// and doubling embedded quotes.
std::string csvField(const std::string &text);

// Writes HTML and a sibling CSV, plus <stem>.dependencies.json when supplied.
// On failure `error` names the file; already written companions stay in place.
bool writeReport(const std::string &path, const Inputs &inputs, std::string &error);

} // namespace design_report

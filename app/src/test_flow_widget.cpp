#include "test_flow_widget.h"

#include "component_interface.h"
#include "component_params.h"
#include "component_registry.h"
#include "component_type_registry.h"
#include "flow_author.h"
#include "flow_boundary.h"
#include "flow_metrics.h"
#include "flow_monte_carlo.h"
#include "flow_params.h"
#include "flow_statistics.h"
#include "imgui.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "signal_node.h"
#include "ui_theme.h"
#include "ui_tokens.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

// Flow files address engines by IComponentEngine::id(). ComponentRegistry::find()
// is keyed by graph-node id, so it would resolve the wrong engine (or none) —
// every lookup here scans ComponentRegistry::all() instead.
IComponentEngine *findById(std::span<IComponentEngine *const> components, int id) {
    for (IComponentEngine *component : components) {
        if (component && component->id() == id)
            return component;
    }
    return nullptr;
}

// How many sweep values a condition row previews before it is truncated.
constexpr size_t kPreviewValues = 4;

// How many results rows fit the table before it scrolls (and how many are
// submitted per frame — the rest are clipped).
constexpr float kResultTableRows = 12.0f;

// The values text field's ImGui buffer grows from the model text (see
// drawAuthoringForms): this is the typing headroom kept past the text's end, so
// the field never silently truncates a long sweep. The repo does not link
// imgui_stdlib, so the field renders through a std::vector<char> copy.
constexpr size_t kValuesBufferHeadroom = 64;

// The metric a scaffolded measurement starts at, and the measurement form's
// default. "power_dBm" is the total-power measurement the GUI's own power meter
// reports; it is registered by flow_metrics.cpp. The registry's names() is
// unordered, so the default is named rather than taken from it.
constexpr const char *kDefaultMetric = "power_dBm";

const ImVec4 kIssueColor(1.0f, 0.45f, 0.45f, 1.0f);

// Appends a notice on its own line, so one status can carry a second fact (the
// latched restoration failure, or a draft a load discarded) without overwriting
// the first.
std::string appendLine(const std::string &text, const std::string &line) {
    if (text.empty())
        return line;
    return text + "\n" + line;
}

std::string formatValue(double value) {
    if (!std::isfinite(value))
        return "N/A";
    char buffer[64] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    return buffer;
}

// Parses a whole text as a finite number. An empty text means "not set" and is
// accepted as an absent value.
bool parseOptionalNumber(const std::string &text, std::optional<double> &value, std::string &error,
                         const char *field) {
    value.reset();
    if (text.empty())
        return true;
    char *end = nullptr;
    errno = 0;
    const double parsed = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') {
        error = std::string(field) + " must be a number";
        return false;
    }
    if (errno == ERANGE || !std::isfinite(parsed)) {
        error = std::string(field) + " must be a finite number";
        return false;
    }
    value = parsed;
    return true;
}

// "a, b, c" with a trailing hint when the sweep has more values than the
// preview keeps.
std::string formatDistribution(const Distribution &distribution) {
    switch (distribution.kind) {
    case DistributionKind::None:
        return "values";
    case DistributionKind::Uniform:
        return "uniform(" + formatValue(distribution.min) + " .. " + formatValue(distribution.max) +
               ")";
    case DistributionKind::Gaussian:
        return "gaussian(mean " + formatValue(distribution.mean) + ", sigma " +
               formatValue(distribution.sigma) + ")";
    case DistributionKind::LogNormal:
        return "log-normal(mean " + formatValue(distribution.mean) + ", sigma " +
               formatValue(distribution.sigma) + ")";
    }
    return "distribution";
}

bool parseDistributionTexts(DistributionKind kind, const std::string &mean_text,
                            const std::string &sigma_text, const std::string &min_text,
                            const std::string &max_text, Distribution *distribution,
                            std::string *error) {
    Distribution parsed;
    parsed.kind = kind;
    std::optional<double> value;
    if (kind == DistributionKind::Uniform) {
        if (!parseOptionalNumber(min_text, value, *error, "Minimum"))
            return false;
        if (!value)
            return *error = "A uniform distribution needs a minimum.", false;
        parsed.min = *value;
        parsed.has_min = true;
        if (!parseOptionalNumber(max_text, value, *error, "Maximum"))
            return false;
        if (!value)
            return *error = "A uniform distribution needs a maximum.", false;
        parsed.max = *value;
        parsed.has_max = true;
    } else {
        if (!parseOptionalNumber(mean_text, value, *error, "Mean"))
            return false;
        if (!value)
            return *error = "Mean is required.", false;
        parsed.mean = *value;
        if (!parseOptionalNumber(sigma_text, value, *error, "Sigma"))
            return false;
        if (!value)
            return *error = "Sigma is required.", false;
        parsed.sigma = *value;
        if (!parseOptionalNumber(min_text, value, *error, "Minimum"))
            return false;
        if (value) {
            parsed.min = *value;
            parsed.has_min = true;
        }
        if (!parseOptionalNumber(max_text, value, *error, "Maximum"))
            return false;
        if (value) {
            parsed.max = *value;
            parsed.has_max = true;
        }
    }
    if (!validateDistribution(parsed, error))
        return false;
    *distribution = parsed;
    return true;
}

std::string formatValueList(const std::vector<double> &values, size_t total) {
    std::string out;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i > 0)
            out += ", ";
        out += formatValue(values[i]);
    }
    if (total > values.size())
        out += ", ...";
    return out;
}

void recordItemRect(float out[4]) {
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    out[0] = min.x;
    out[1] = min.y;
    out[2] = max.x;
    out[3] = max.y;
}

void sameLineIfFits(const char *label) {
    const float width = ImGui::CalcTextSize(label).x + 2.0f * ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        ImGui::SameLine();
}

void fieldWidth(const char *label, float preferred) {
    const float label_width = ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(
        std::max(1.0f, std::min(preferred, ImGui::GetContentRegionAvail().x - label_width)));
}

void wrappedIssue(const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kIssueColor);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

} // namespace

TestFlowWidget::TestFlowWidget(const ComponentRegistry &components, const NodeGraphEngine &graph)
    : m_components(components), m_graph(graph) {
    // The measurement form is usable as soon as a component is picked, so its
    // metric starts at the panel's default rather than empty.
    m_form_meas_metric = kDefaultMetric;
}

TestFlowWidget::~TestFlowWidget() = default;

size_t TestFlowWidget::completedRows() const {
    return m_run_session ? m_run_session->outcome().result.rows.size() : 0;
}

bool TestFlowWidget::startRun() {
    if (m_run_session || m_restore_failed || !hasSpec() || expectedRowCount(spec()) > kMaxRunRows)
        return false;
    m_result.reset();
    m_run_total = expectedRowCount(spec());
    try {
        m_result_identity = resultIdentity();
        m_result_sparameters = captureSParameters();
        m_run_version =
            circuitVersion ? circuitVersion() : std::pair<std::uint64_t, std::uint64_t>{};
        m_run_session = std::make_unique<FlowRunSession>(spec(), m_components.all(), m_graph);
    } catch (const std::exception &error) {
        setStatus("Run refused: cannot snapshot the circuit (" + std::string(error.what()) + ")");
        return false;
    }
    setStatus("Flow running.");
    return true;
}

void TestFlowWidget::advanceRun() {
    if (!m_run_session)
        return;
    if (!(m_run_session->complete() &&
          m_run_session->outcome().status == BoundaryStatus::RestoreFailed) &&
        ((circuitVersion && circuitVersion() != m_run_version) ||
         resultIdentity() != m_result_identity || !sParametersMatch())) {
        m_run_session->abandon();
        m_run_session.reset();
        setStatus("Run stopped: the flow or circuit changed. Partial results discarded.");
        return;
    }
    if (!m_run_session->advance(64, std::chrono::milliseconds(6)))
        return;
    BoundaryOutcome outcome = m_run_session->takeOutcome();
    if (outcome.status == BoundaryStatus::RestoreFailed) {
        m_restore_failure =
            "Restore failed: " + outcome.message + " — reload the circuit to run flows again.";
        m_restore_failed = true;
        m_status = m_restore_failure;
    } else if (outcome.status != BoundaryStatus::Completed) {
        setStatus("Run failed: " + outcome.message);
    } else if (!outcome.result.ok) {
        setStatus(outcome.result.error.message);
    } else {
        m_result = std::move(outcome.result);
        setStatus("Flow completed: " + std::to_string(m_result->rows.size()) + " row(s).");
    }
    m_run_session.reset();
}

void TestFlowWidget::cancelRun() {
    if (!m_run_session)
        return;
    if (m_run_session->complete()) {
        advanceRun();
        return;
    }
    if ((circuitVersion && circuitVersion() != m_run_version) ||
        resultIdentity() != m_result_identity || !sParametersMatch()) {
        m_run_session->abandon();
        m_run_session.reset();
        setStatus("Run stopped: the flow or circuit changed. Partial results discarded.");
        return;
    }
    const size_t completed = completedRows();
    m_run_session->cancel();
    const BoundaryOutcome &outcome = m_run_session->outcome();
    if (outcome.status == BoundaryStatus::RestoreFailed) {
        m_restore_failure =
            "Restore failed: " + outcome.message + " — reload the circuit to run flows again.";
        m_restore_failed = true;
        m_status = m_restore_failure;
    } else {
        setStatus("Run cancelled after " + std::to_string(completed) + " of " +
                  std::to_string(m_run_total) + " rows. Partial results discarded.");
    }
    m_run_session.reset();
}

void TestFlowWidget::setStatus(const std::string &message) {
    m_status = message;
    if (m_restore_failed)
        m_status = appendLine(m_status, m_restore_failure);
}

const FlowSpec &TestFlowWidget::spec() const {
    // The draft wins while it exists: every edit goes there, and preview(), run()
    // and saveFlow() read this one accessor, so the panel can never validate one
    // spec and run another.
    if (m_draft)
        return *m_draft;
    return m_load_state.spec;
}

bool TestFlowWidget::hasSpec() const { return m_draft.has_value() || m_load_state.ok; }

nlohmann::json TestFlowWidget::resultIdentity() const {
    nlohmann::json identity;
    identity["flow"] = buildFlowDocument(spec());
    identity["components"] = nlohmann::json::array();
    for (const IComponentEngine *component : m_components.all()) {
        identity["components"].push_back({component->id(), component->graphNodeId(),
                                          std::string(component->type_name()),
                                          component->serialize()});
    }
    identity["links"] = nlohmann::json::array();
    for (const GraphLink &link : m_graph.links())
        identity["links"].push_back({link.start_pin_id, link.end_pin_id});
    return identity;
}

std::vector<std::optional<SParameterData>> TestFlowWidget::captureSParameters() const {
    std::vector<std::optional<SParameterData>> data;
    data.reserve(m_components.all().size());
    for (const IComponentEngine *component : m_components.all()) {
        const SParameterData *current = component->sparamDataPtr();
        if (current)
            data.emplace_back(*current);
        else
            data.emplace_back(std::nullopt);
    }
    return data;
}

bool TestFlowWidget::sParametersMatch() const {
    const auto components = m_components.all();
    if (components.size() != m_result_sparameters.size())
        return false;
    for (size_t i = 0; i < components.size(); ++i) {
        const SParameterData *current = components[i]->sparamDataPtr();
        const auto &saved = m_result_sparameters[i];
        if (static_cast<bool>(current) != saved.has_value())
            return false;
        if (current && (current->numPorts() != saved->numPorts() ||
                        current->freqs() != saved->freqs() || current->params() != saved->params()))
            return false;
    }
    return true;
}

const std::optional<FlowResult> &TestFlowWidget::result() const {
    if (m_result && (resultIdentity() != m_result_identity || !sParametersMatch())) {
        m_result.reset();
        m_status = "Results cleared: the flow or circuit changed. Run again to export.";
    }
    return m_result;
}

bool TestFlowWidget::draftActive() const {
    if (!m_draft)
        return false;
    if (!m_load_state.ok)
        return true;
    if (!m_draft_changed)
        m_draft_changed = buildFlowDocument(*m_draft) != buildFlowDocument(m_load_state.spec);
    return *m_draft_changed;
}

FlowSpec &TestFlowWidget::mutableDraft() {
    m_draft_changed.reset();
    if (!m_draft) {
        // The first edit copies whatever is effective — a loaded file's spec, or
        // an empty one when nothing is loaded — so an author who starts from a
        // file edits that flow rather than an empty document.
        m_draft = m_load_state.ok ? m_load_state.spec : FlowSpec{};
    }
    return *m_draft;
}

IComponentEngine *TestFlowWidget::componentById(int component) const {
    return findById(m_components.all(), component);
}

bool TestFlowWidget::loadFlow(const std::string &path) {
    // The new selection replaces the old one outright: a parse failure must
    // never leave the previous flow's rows on screen next to its error. Any
    // in-tool draft goes the same way — the file is the truth again — but that
    // is a discard of unsaved edits, so the status says so rather than letting it
    // disappear quietly.
    const bool had_draft = draftActive();
    m_selected_path = path;
    m_result.reset();
    m_status.clear();
    m_draft.reset();
    m_draft_changed.reset();
    m_form_edit_index = -1;
    m_form_meas_edit_index = -1;
    m_pending_meas_removal.reset();
    m_form_error.clear();
    m_form_check_min.clear();
    m_form_check_max.clear();
    m_check_error.clear();
    m_missing_check_ref.clear();
    m_load_state = LoadFlowFile(path);
    // The latch notice, when there is one, rides along with this load's own
    // error (or with the empty status of a clean load).
    std::string message = m_load_state.ok ? std::string() : m_load_state.error.message;
    if (had_draft)
        message = appendLine(message, "The in-tool edits were discarded: the file is the flow.");
    setStatus(message);
    return m_load_state.ok;
}

bool TestFlowWidget::reloadFlow() {
    if (m_selected_path.empty()) {
        setStatus("Nothing to reload: no flow file is selected.");
        return false;
    }
    // loadFlow() re-reads the same path, so a hand edit is picked up without
    // re-picking the file; the selection is unchanged by construction.
    return loadFlow(m_selected_path);
}

void TestFlowWidget::performReplacement(Replacement action,
                                        const std::function<void()> &open_dialog) {
    if (action == Replacement::Open) {
        if (open_dialog)
            open_dialog();
    } else if (action == Replacement::Reload) {
        loadFlow(m_reload_path);
    } else if (action == Replacement::New) {
        newFlowFromCircuit();
    }
}

void TestFlowWidget::requestReplacement(Replacement action,
                                        const std::function<void()> &open_dialog) {
    if (m_replacement != Replacement::None)
        return;
    m_reload_path = m_selected_path;
    if (draftActive()) {
        m_replacement = action;
        ImGui::OpenPopup("Unsaved Test Flow");
    } else {
        performReplacement(action, open_dialog);
    }
}

void TestFlowWidget::finishReplacementSave(bool saved) {
    if (m_replacement != Replacement::None) {
        if (saved && !draftActive())
            m_replacement_saved = true;
        else
            m_replacement = Replacement::None;
    }
}

bool TestFlowWidget::run() {
    if (m_restore_failed) {
        // Re-state the original failure (which names the reload) rather than a
        // generic line: the latch, not this call, is why the run is refused.
        m_status = m_restore_failure;
        return false;
    }
    if (!hasSpec()) {
        setStatus("Load or author a flow before running.");
        return false;
    }
    // A sweep above the panel's budget would block the UI thread for minutes and
    // build a row vector the panel cannot render, so it is refused here rather
    // than discovered mid-run. preview() reports the same limit, so the disabled
    // Run button always has a reason on screen.
    if (expectedRowCount(spec()) > kMaxRunRows) {
        setStatus("Run refused: the sweep exceeds the panel's " + std::to_string(kMaxRunRows) +
                  "-row limit.");
        return false;
    }

    // This one-shot boundary snapshots every engine, runs the flow, restores each snapshot
    // independently, and rewires. AgentServer's FlowRunSession keeps the same restore invariant
    // between slices; this outcome decides what the panel shows.
    m_result_sparameters = captureSParameters();
    const BoundaryOutcome outcome = RunFlowWithinBoundary(spec(), m_components.all(), m_graph);
    switch (outcome.status) {
    case BoundaryStatus::SnapshotFailed:
        m_result.reset();
        setStatus("Run refused: cannot snapshot the circuit (" + outcome.message + ")");
        return false;
    case BoundaryStatus::ExecutionFailed:
        m_result.reset();
        setStatus("Execution failed: " + outcome.message);
        return false;
    case BoundaryStatus::RestoreFailed:
        // A restore failure outranks everything: the live circuit may no longer match the
        // project, so the panel latches until a circuit reload.
        m_result.reset();
        // Store the notice before taking the latch: later status writes read it back so the
        // reason for the blocked panel survives new selections.
        m_restore_failure =
            "Restore failed: " + outcome.message + " — reload the circuit to run flows again.";
        m_status = m_restore_failure;
        m_restore_failed = true;
        return false;
    case BoundaryStatus::Completed:
        break;
    }
    // An ordinary FlowResult error is the user's diagnostic and is kept, because restoration
    // succeeded.
    m_result = outcome.result;
    m_result_identity = resultIdentity();
    if (!result())
        return false;
    if (!outcome.result.ok) {
        setStatus(outcome.result.error.message);
        return false;
    }
    setStatus("Flow completed: " + std::to_string(outcome.result.rows.size()) + " row(s).");
    return true;
}

bool TestFlowWidget::exportResult(const std::string &path) {
    // The result stays in memory whatever the write does: a failed export is a
    // report, not a discard, so the user can pick another path and retry.
    if (m_restore_failed || !result() || !m_result->ok) {
        setStatus("Export unavailable: no successful run to export.");
        return false;
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        setStatus("Export failed: cannot write '" + path + "'.");
        return false;
    }
    out << m_result->toJson().dump(2) << '\n';
    out.flush();
    if (!out) {
        out.close();
        setStatus("Export failed: write error on '" + path + "'.");
        return false;
    }
    out.close();
    if (!out.good()) {
        setStatus("Export failed: close error on '" + path + "'.");
        return false;
    }
    setStatus("Exported results to '" + path + "'.");
    return true;
}

std::string TestFlowWidget::formatMetricValue(const MetricSample &sample) {
    if (!sample.valid || !std::isfinite(sample.value))
        return "N/A";
    std::string text = formatValue(sample.value);
    if (!sample.unit.empty()) {
        text += ' ';
        text += sample.unit;
    }
    return text;
}

size_t TestFlowWidget::saturatingMultiply(size_t left, size_t right) {
    if (left == 0 || right == 0)
        return 0;
    if (left > std::numeric_limits<size_t>::max() / right)
        return std::numeric_limits<size_t>::max();
    return left * right;
}

size_t TestFlowWidget::expectedRowCount(const FlowSpec &spec) {
    const std::uint64_t rows = flowRowCount(spec);
    return static_cast<size_t>(std::min<std::uint64_t>(
        rows, static_cast<std::uint64_t>(std::numeric_limits<size_t>::max())));
}

// ---------------------------------------------------------------------------
// Authoring (issue #155)
// ---------------------------------------------------------------------------

std::vector<TestFlowWidget::AuthoringComponent> TestFlowWidget::authoringComponents() const {
    const FlowSpec &flow = spec();
    std::vector<AuthoringComponent> out;
    for (IComponentEngine *component : m_components.all()) {
        if (!component)
            continue;
        AuthoringComponent entry;
        entry.component = component->id();
        // The id is what a flow file stores; the type name is what makes it
        // recognisable, because two attenuators differ only by their id.
        entry.label = std::to_string(entry.component) + " " + std::string(component->type_name());
        for (const ConditionPathInfo &path :
             describeConditionPaths(component->conditionSnapshot())) {
            AuthoringPath offer;
            offer.path = path.path;
            offer.type_name = path.type_name;
            offer.numeric = path.numeric;
            offer.value = path.value;
            for (const Condition &condition : flow.conditions) {
                if (condition.component == entry.component && condition.path == offer.path) {
                    offer.used = true;
                    break;
                }
            }
            entry.paths.push_back(std::move(offer));
        }
        out.push_back(std::move(entry));
    }
    return out;
}

bool TestFlowWidget::newFlowFromCircuit() {
    // A flow must measure something, and that is the one thing a scaffold cannot
    // leave to the author: the first component with an output port supplies it,
    // read from the registry — the id a flow file stores.
    int measure_component = -1;
    for (IComponentEngine *component : m_components.all()) {
        if (component && !component->node().outputs.empty()) {
            measure_component = component->id();
            break;
        }
    }
    if (measure_component < 0) {
        setStatus("New flow: this circuit has nothing to measure — no component has an output "
                  "port.");
        return false;
    }

    // The sweep itself stays the author's choice. The form is pre-filled with the
    // first component that exposes a sweepable key and that key's current value,
    // so one click on Add condition completes a flow that sweeps the circuit from
    // where it already is — and no key is guessed into the flow.
    int form_component = -1;
    ConditionPathInfo form_path;
    for (IComponentEngine *component : m_components.all()) {
        if (!component)
            continue;
        for (const ConditionPathInfo &path :
             describeConditionPaths(component->conditionSnapshot())) {
            if (!path.numeric)
                continue;
            form_component = component->id();
            form_path = path;
            break;
        }
        if (form_component >= 0)
            break;
    }

    FlowSpec seeded;
    seeded.name = "from circuit";
    seeded.measure.push_back(Measurement{measure_component, 0, kDefaultMetric});

    // A scaffold is a new, unsaved flow: the previous file's identity and load
    // record no longer describe what the panel holds, and its result is stale.
    // A draft it replaces is unsaved work, so the status names that too.
    const bool replaced_draft = draftActive();
    m_selected_path.clear();
    m_load_state = FlowLoadResult{};
    m_result.reset();
    m_form_edit_index = -1;
    m_form_meas_edit_index = -1;
    m_pending_meas_removal.reset();
    m_form_error.clear();
    m_form_check_min.clear();
    m_form_check_max.clear();
    m_check_error.clear();
    m_missing_check_ref.clear();
    m_draft = std::move(seeded);
    m_draft_changed.reset();

    setAuthoringComponent(form_component >= 0 ? form_component : measure_component);
    if (form_component >= 0)
        setAuthoringPath(form_path.path);
    std::string message =
        "New flow seeded from the circuit: measuring component " +
        std::to_string(measure_component) + " port 0 with " + kDefaultMetric + "." +
        (form_component >= 0
             ? " " + form_path.path + " on component " + std::to_string(form_component) +
                   " is pre-filled with its current value — Add condition sweeps it."
             : " This circuit exposes no sweepable key.");
    if (replaced_draft)
        message = appendLine(message, "The previous in-tool edits were replaced.");
    setStatus(message);
    return true;
}

void TestFlowWidget::setAuthoringComponent(int component) {
    m_form_component = component;
    m_form_path.clear();
    m_form_values.clear();
    m_form_distribution = DistributionKind::None;
    m_form_dist_mean.clear();
    m_form_dist_sigma.clear();
    m_form_dist_min.clear();
    m_form_dist_max.clear();
    m_form_error.clear();
}

bool TestFlowWidget::setAuthoringPath(const std::string &path) {
    IComponentEngine *component = componentById(m_form_component);
    if (!component) {
        m_form_error = "Pick a component before picking a key.";
        return false;
    }
    // Resolve through the harness's own call: this both rejects a key the slot
    // cannot take and yields the current value to seed the field with.
    ConditionSlotKind kind = ConditionSlotKind::Float;
    std::string error;
    if (!resolveConditionSlot(component->conditionSnapshot(), path, &kind, &error)) {
        m_form_error = error;
        return false;
    }
    double current = 0.0;
    for (const ConditionPathInfo &candidate :
         describeConditionPaths(component->conditionSnapshot())) {
        if (candidate.path == path && candidate.numeric) {
            current = candidate.value;
            break;
        }
    }
    m_form_path = path;
    m_form_values = formatConditionValues({current});
    m_form_error.clear();
    return true;
}

bool TestFlowWidget::setAuthoringValuesText(const std::string &text) {
    // The field is the author's text, kept verbatim even when it does not parse:
    // a rejected keystroke that erased itself would be worse than a red note.
    m_form_values = text;
    std::vector<double> parsed;
    if (!parseConditionValues(text, &parsed, &m_form_error))
        return false;
    m_form_error.clear();
    return true;
}

bool TestFlowWidget::beginEditingCondition(size_t index) {
    if (index >= spec().conditions.size()) {
        setStatus("No such condition to edit.");
        return false;
    }
    const Condition condition = spec().conditions[index];
    setAuthoringComponent(condition.component);
    if (!setAuthoringPath(condition.path)) {
        // The path no longer resolves (a circuit edit since the flow was written);
        // keep the text so the author can see what the flow says.
        m_form_path = condition.path;
    }
    // The row's own values win over the seed setAuthoringPath() just took from the
    // circuit: editing starts from what the flow says.
    m_form_values = formatConditionValues(condition.values);
    if (condition.sampled()) {
        m_form_distribution = condition.distribution.kind;
        m_form_dist_mean = condition.distribution.kind == DistributionKind::Uniform
                               ? std::string()
                               : formatConditionValues({condition.distribution.mean});
        m_form_dist_sigma = condition.distribution.kind == DistributionKind::Uniform
                                ? std::string()
                                : formatConditionValues({condition.distribution.sigma});
        m_form_dist_min = condition.distribution.has_min
                              ? formatConditionValues({condition.distribution.min})
                              : std::string();
        m_form_dist_max = condition.distribution.has_max
                              ? formatConditionValues({condition.distribution.max})
                              : std::string();
    } else {
        m_form_distribution = DistributionKind::None;
        m_form_dist_mean.clear();
        m_form_dist_sigma.clear();
        m_form_dist_min.clear();
        m_form_dist_max.clear();
    }
    m_form_edit_index = static_cast<int>(index);
    m_form_error.clear();
    return true;
}

bool TestFlowWidget::setAuthoringDistribution(DistributionKind kind, const std::string &mean_text,
                                              const std::string &sigma_text,
                                              const std::string &min_text,
                                              const std::string &max_text) {
    m_form_distribution = kind;
    m_form_dist_mean = mean_text;
    m_form_dist_sigma = sigma_text;
    m_form_dist_min = min_text;
    m_form_dist_max = max_text;
    if (kind == DistributionKind::None) {
        m_form_error.clear();
        return true;
    }
    Distribution parsed;
    if (!parseDistributionTexts(kind, mean_text, sigma_text, min_text, max_text, &parsed,
                                &m_form_error))
        return false;
    m_form_error.clear();
    return true;
}

void TestFlowWidget::cancelEditingCondition() {
    m_form_edit_index = -1;
    m_form_error.clear();
}

bool TestFlowWidget::placeCondition(std::optional<size_t> editing, int component,
                                    const std::string &path, const std::vector<double> &values,
                                    const Distribution *distribution) {
    const bool sampled = distribution != nullptr;
    if (!sampled && values.empty()) {
        setStatus("A condition needs at least one value.");
        return false;
    }
    if (sampled && !distribution->active()) {
        setStatus("A distribution condition needs a type.");
        return false;
    }

    // The candidate is checked by the harness's own pre-flight, on its own, so a
    // refusal here is exactly the verdict Run would reach later — same rule, same
    // wording — and a value the slot cannot take is caught at the edit instead of
    // being authored into a flow that cannot run.
    FlowSpec candidate;
    candidate.monte_carlo = spec().monte_carlo;
    Condition condition{component, path, sampled ? std::vector<double>{} : values};
    if (sampled)
        condition.distribution = *distribution;
    candidate.conditions.push_back(std::move(condition));
    const std::vector<FlowError> issues = ValidateFlow(candidate, m_components.all());
    if (!issues.empty()) {
        setStatus(issues.front().message);
        return false;
    }

    // Duplicate targets are the loader's rule (DuplicateConditionTarget), not
    // ValidateFlow()'s, so it is checked here: a draft the panel runs must also be
    // a file the loader accepts, and two conditions on one key would collide.
    // This runs against the *effective* spec before any draft exists, so a
    // refused edit cannot leave one behind — a refusal must not flip the panel
    // into "unsaved edits" for a flow the author never changed.
    const std::vector<Condition> &existing_conditions = spec().conditions;
    for (size_t i = 0; i < existing_conditions.size(); ++i) {
        if (editing && *editing == i)
            continue;
        if (existing_conditions[i].component == component && existing_conditions[i].path == path) {
            setStatus("Component " + std::to_string(component) + " already sweeps '" + path +
                      "' — edit that condition instead of adding a second one.");
            return false;
        }
    }

    FlowSpec &draft = mutableDraft();
    Condition placed{component, path, sampled ? std::vector<double>{} : values};
    if (sampled)
        placed.distribution = *distribution;
    const bool updating = editing.has_value() && *editing < draft.conditions.size();
    if (updating)
        draft.conditions[*editing] = std::move(placed);
    else
        draft.conditions.push_back(std::move(placed));
    (void)result();

    std::string detail = sampled ? " (" + formatDistribution(*distribution) + ")."
                                 : " (" + std::to_string(values.size()) +
                                       (values.size() == 1 ? " value)." : " values).");
    setStatus((updating ? "Condition updated: " : "Condition added: ") + std::to_string(component) +
              " " + path + detail);
    return true;
}

bool TestFlowWidget::addCondition(int component, const std::string &path,
                                  const std::vector<double> &values) {
    return placeCondition(std::nullopt, component, path, values, nullptr);
}

bool TestFlowWidget::addDistributionCondition(int component, const std::string &path,
                                              const Distribution &distribution) {
    return placeCondition(std::nullopt, component, path, {}, &distribution);
}

bool TestFlowWidget::updateCondition(size_t index, int component, const std::string &path,
                                     const std::vector<double> &values) {
    if (index >= spec().conditions.size()) {
        setStatus("No such condition to update.");
        return false;
    }
    return placeCondition(index, component, path, values, nullptr);
}

bool TestFlowWidget::updateDistributionCondition(size_t index, int component,
                                                 const std::string &path,
                                                 const Distribution &distribution) {
    if (index >= spec().conditions.size()) {
        setStatus("No such condition to update.");
        return false;
    }
    return placeCondition(index, component, path, {}, &distribution);
}

bool TestFlowWidget::removeCondition(size_t index) {
    if (index >= spec().conditions.size()) {
        setStatus("No such condition to remove.");
        return false;
    }
    FlowSpec &draft = mutableDraft();
    draft.conditions.erase(draft.conditions.begin() + static_cast<std::ptrdiff_t>(index));
    (void)result();
    // The form's edit target is an index; keep it pointing at the same row after
    // the erase, or leave edit mode when that row was the one removed.
    if (m_form_edit_index == static_cast<int>(index))
        m_form_edit_index = -1;
    else if (m_form_edit_index > static_cast<int>(index))
        --m_form_edit_index;
    setStatus("Condition removed.");
    return true;
}

bool TestFlowWidget::setMonteCarlo(bool enabled, std::size_t samples, std::uint64_t seed,
                                   MonteCarloSampling sampling) {
    if (!enabled) {
        for (const Condition &condition : spec().conditions) {
            if (condition.sampled()) {
                setStatus("Monte Carlo cannot be turned off while a condition uses a "
                          "distribution.");
                return false;
            }
        }
    }
    if (enabled)
        samples = std::clamp<std::size_t>(samples, 1, kMaxMonteCarloSamples);

    FlowSpec candidate = spec();
    candidate.monte_carlo.enabled = enabled;
    candidate.monte_carlo.samples = enabled ? samples : 0;
    candidate.monte_carlo.seed = seed;
    candidate.monte_carlo.sampling = sampling;
    std::string error;
    if (!validateMonteCarlo(candidate, &error)) {
        setStatus("Monte Carlo refused: " + error);
        return false;
    }

    FlowSpec &draft = mutableDraft();
    draft.monte_carlo = candidate.monte_carlo;
    (void)result();
    if (!enabled) {
        setStatus("Monte Carlo sampling off.");
        return true;
    }
    setStatus(
        "Monte Carlo: " + std::to_string(samples) + " sample(s), seed " + std::to_string(seed) +
        ", " +
        (sampling == MonteCarloSampling::LatinHypercube ? "Latin hypercube." : "random sampling."));
    return true;
}

namespace {

// The measurement a form or API call names. A band or SNR bandwidth is set only
// when given, as the flow file itself records it.
Measurement buildMeasurement(int component, int port, const std::string &metric,
                             std::optional<double> band_start_Hz,
                             std::optional<double> band_stop_Hz,
                             std::optional<double> snr_bandwidth_Hz) {
    Measurement measurement{component, port, metric};
    if (band_start_Hz) {
        measurement.has_band = true;
        measurement.band_start_Hz = *band_start_Hz;
        measurement.band_stop_Hz = *band_stop_Hz;
    }
    if (snr_bandwidth_Hz) {
        measurement.has_snr_bandwidth = true;
        measurement.snr_bandwidth_Hz = *snr_bandwidth_Hz;
    }
    return measurement;
}

} // namespace

bool TestFlowWidget::addMeasurement(int component, int port, const std::string &metric) {
    return addMeasurement(component, port, metric, std::nullopt, std::nullopt, std::nullopt);
}

bool TestFlowWidget::addMeasurement(int component, int port, const std::string &metric,
                                    std::optional<double> band_start_Hz,
                                    std::optional<double> band_stop_Hz) {
    return addMeasurement(component, port, metric, band_start_Hz, band_stop_Hz, std::nullopt);
}

bool TestFlowWidget::addMeasurement(int component, int port, const std::string &metric,
                                    std::optional<double> band_start_Hz,
                                    std::optional<double> band_stop_Hz,
                                    std::optional<double> snr_bandwidth_Hz) {
    if (band_start_Hz.has_value() != band_stop_Hz.has_value()) {
        setStatus("A band needs both a start and a stop, or neither.");
        return false;
    }
    if (!placeMeasurement(std::nullopt,
                          buildMeasurement(component, port, metric, band_start_Hz, band_stop_Hz,
                                           snr_bandwidth_Hz),
                          false))
        return false;
    setStatus("Measurement added: " + std::to_string(component) + " port " + std::to_string(port) +
              " " + metric + ".");
    return true;
}

bool TestFlowWidget::removeMeasurement(size_t index) {
    if (index >= spec().measure.size()) {
        setStatus("No such measurement to remove.");
        return false;
    }
    const std::string ref = metricRef(spec().measure[index].component, spec().measure[index].port,
                                      spec().measure[index].metric);
    FlowSpec &draft = mutableDraft();
    draft.measure.erase(draft.measure.begin() + static_cast<std::ptrdiff_t>(index));
    // A check on a measurement that no longer exists could not run, so it goes
    // with it rather than leaving the flow un-saveable.
    draft.checks.erase(std::remove_if(draft.checks.begin(), draft.checks.end(),
                                      [&](const Check &check) { return check.metric_ref == ref; }),
                       draft.checks.end());
    // The edit form's row follows the erase: removing the edited row ends the edit,
    // and a row after it moves up one.
    if (m_form_meas_edit_index == static_cast<int>(index))
        m_form_meas_edit_index = -1;
    else if (m_form_meas_edit_index > static_cast<int>(index))
        --m_form_meas_edit_index;
    m_pending_meas_removal.reset();
    (void)result();
    setStatus("Measurement removed.");
    return true;
}

bool TestFlowWidget::placeMeasurement(std::optional<size_t> editing, const Measurement &measurement,
                                      bool discard_check) {
    FlowSpec candidate;
    candidate.measure.push_back(measurement);
    const std::vector<FlowError> issues = ValidateFlow(candidate, m_components.all());
    if (!issues.empty()) {
        setStatus(issues.front().message);
        return false;
    }

    // Checked against the effective spec, like the condition duplicate rule, so a
    // refusal happens before any draft is created. The row being edited is exempt.
    for (size_t i = 0; i < spec().measure.size(); ++i) {
        const Measurement &existing = spec().measure[i];
        if (editing == i)
            continue;
        if (existing.component == measurement.component && existing.port == measurement.port &&
            existing.metric == measurement.metric) {
            setStatus("Component " + std::to_string(measurement.component) + " already reports '" +
                      measurement.metric + "' at port " + std::to_string(measurement.port) + "'.");
            return false;
        }
    }

    std::optional<std::string> lost;
    if (editing) {
        lost = checkLossForMeasurementEdit(*editing, measurement.component, measurement.port,
                                           measurement.metric);
        if (lost && !discard_check) {
            setStatus("Changing this measurement's target drops its check on '" + *lost +
                      "'. Confirm to discard that check.");
            return false;
        }
    }

    FlowSpec &draft = mutableDraft();
    if (editing) {
        draft.measure[*editing] = measurement;
        if (lost) {
            draft.checks.erase(
                std::remove_if(draft.checks.begin(), draft.checks.end(),
                               [&](const Check &check) { return check.metric_ref == *lost; }),
                draft.checks.end());
        }
    } else {
        draft.measure.push_back(measurement);
        if (metricRef(measurement.component, measurement.port, measurement.metric) ==
            m_missing_check_ref) {
            m_check_error.clear();
            m_missing_check_ref.clear();
        }
    }
    (void)result();
    return true;
}

bool TestFlowWidget::updateMeasurement(size_t index, int component, int port,
                                       const std::string &metric,
                                       std::optional<double> band_start_Hz,
                                       std::optional<double> band_stop_Hz,
                                       std::optional<double> snr_bandwidth_Hz, bool discard_check) {
    if (index >= spec().measure.size()) {
        setStatus("No such measurement to update.");
        return false;
    }
    if (band_start_Hz.has_value() != band_stop_Hz.has_value()) {
        setStatus("A band needs both a start and a stop, or neither.");
        return false;
    }
    Measurement replacement =
        buildMeasurement(component, port, metric, band_start_Hz, band_stop_Hz, snr_bandwidth_Hz);
    // The form edits the target, band and SNR bandwidth only; a loaded measurement's
    // cross-point source and metric-specific settings survive an unchanged target.
    const Measurement &current = spec().measure[index];
    if (current.component == component && current.port == port && current.metric == metric) {
        replacement.source_component = current.source_component;
        replacement.source_port = current.source_port;
        replacement.settings = current.settings;
    }
    if (!placeMeasurement(index, replacement, discard_check))
        return false;
    setStatus("Measurement updated: " + std::to_string(component) + " port " +
              std::to_string(port) + " " + metric + ".");
    return true;
}

std::optional<std::string>
TestFlowWidget::checkLossForMeasurementEdit(size_t index, int component, int port,
                                            const std::string &metric) const {
    if (index >= spec().measure.size())
        return std::nullopt;
    const Measurement &current = spec().measure[index];
    const std::string old_ref = metricRef(current.component, current.port, current.metric);
    if (metricRef(component, port, metric) == old_ref)
        return std::nullopt;
    for (const Check &check : spec().checks) {
        if (check.metric_ref == old_ref)
            return old_ref;
    }
    return std::nullopt;
}

bool TestFlowWidget::beginEditingMeasurement(size_t index) {
    if (index >= spec().measure.size()) {
        setStatus("No such measurement to edit.");
        return false;
    }
    const Measurement measurement = spec().measure[index];
    setAuthoringMeasurement(measurement.component, measurement.port, measurement.metric);
    // The shortest round-trip text, so committing the unchanged fields stores
    // exactly the numbers the flow holds.
    m_form_meas_band_start =
        measurement.has_band ? formatConditionValues({measurement.band_start_Hz}) : std::string();
    m_form_meas_band_stop =
        measurement.has_band ? formatConditionValues({measurement.band_stop_Hz}) : std::string();
    m_form_meas_snr_bandwidth = measurement.has_snr_bandwidth
                                    ? formatConditionValues({measurement.snr_bandwidth_Hz})
                                    : std::string();
    // The check on this row, if any, supplies the acceptance limits.
    const std::string ref = metricRef(measurement.component, measurement.port, measurement.metric);
    m_form_check_min.clear();
    m_form_check_max.clear();
    for (const Check &check : spec().checks) {
        if (check.metric_ref != ref)
            continue;
        if (check.has_min)
            m_form_check_min = formatConditionValues({check.min});
        if (check.has_max)
            m_form_check_max = formatConditionValues({check.max});
        break;
    }
    m_form_meas_edit_index = static_cast<int>(index);
    m_measurement_error.clear();
    setStatus("Editing measurement " + std::to_string(index + 1) + ".");
    return true;
}

void TestFlowWidget::cancelEditingMeasurement() {
    m_form_meas_edit_index = -1;
    m_measurement_error.clear();
}

bool TestFlowWidget::requestMeasurementRemoval(size_t index) {
    if (index >= spec().measure.size()) {
        setStatus("No such measurement to remove.");
        return false;
    }
    const Measurement &measurement = spec().measure[index];
    const std::string ref = metricRef(measurement.component, measurement.port, measurement.metric);
    const bool has_check = std::any_of(spec().checks.begin(), spec().checks.end(),
                                       [&](const Check &check) { return check.metric_ref == ref; });
    if (!has_check)
        return removeMeasurement(index);
    m_pending_meas_removal = index;
    m_pending_meas_removal_ref = ref;
    setStatus("This measurement has a check on '" + ref + "'. Confirm to remove both.");
    return true;
}

bool TestFlowWidget::confirmMeasurementRemoval() {
    if (!m_pending_meas_removal) {
        setStatus("No measurement removal is waiting for confirmation.");
        return false;
    }
    const size_t index = *m_pending_meas_removal;
    const std::string ref = m_pending_meas_removal_ref;
    cancelMeasurementRemoval();
    if (index >= spec().measure.size() ||
        metricRef(spec().measure[index].component, spec().measure[index].port,
                  spec().measure[index].metric) != ref) {
        setStatus("The measurement changed before the removal was confirmed; nothing was removed.");
        return false;
    }
    return removeMeasurement(index);
}

void TestFlowWidget::cancelMeasurementRemoval() {
    m_pending_meas_removal.reset();
    m_pending_meas_removal_ref.clear();
}

bool TestFlowWidget::addCheck(int component, int port, const std::string &metric,
                              std::optional<double> min, std::optional<double> max) {
    m_missing_check_ref.clear();
    if (!min && !max) {
        setStatus("A check needs a minimum, a maximum, or both.");
        return false;
    }
    if (min && max && *min > *max) {
        setStatus("A check's minimum must not exceed its maximum.");
        return false;
    }
    const std::string ref = metricRef(component, port, metric);
    bool measured = false;
    for (const Measurement &measurement : spec().measure) {
        if (metricRef(measurement.component, measurement.port, measurement.metric) == ref) {
            measured = true;
            break;
        }
    }
    if (!measured) {
        m_missing_check_ref = ref;
        setStatus("Add the measurement '" + ref + "' before checking it.");
        return false;
    }

    Check check;
    check.metric_ref = ref;
    check.has_min = min.has_value();
    check.min = min.value_or(0.0);
    check.has_max = max.has_value();
    check.max = max.value_or(0.0);

    // Validate the whole spec with the new check, so the panel refuses exactly
    // what the harness would.
    FlowSpec candidate = spec();
    bool replaced = false;
    for (Check &existing : candidate.checks) {
        if (existing.metric_ref == ref) {
            existing = check;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        candidate.checks.push_back(check);
    const std::vector<FlowError> issues = ValidateFlow(candidate, m_components.all());
    if (!issues.empty()) {
        setStatus(issues.front().message);
        return false;
    }

    FlowSpec &draft = mutableDraft();
    bool applied = false;
    for (Check &existing : draft.checks) {
        if (existing.metric_ref == ref) {
            existing = check;
            applied = true;
            break;
        }
    }
    if (!applied)
        draft.checks.push_back(check);
    (void)result();
    setStatus("Check " + (replaced ? std::string("updated") : std::string("added")) + " on '" +
              ref + "'.");
    return true;
}

bool TestFlowWidget::removeCheck(const std::string &metric_ref) {
    bool present = false;
    for (const Check &check : spec().checks) {
        if (check.metric_ref == metric_ref) {
            present = true;
            break;
        }
    }
    if (!present) {
        setStatus("No check on '" + metric_ref + "'.");
        return false;
    }
    FlowSpec &draft = mutableDraft();
    draft.checks.erase(
        std::remove_if(draft.checks.begin(), draft.checks.end(),
                       [&](const Check &check) { return check.metric_ref == metric_ref; }),
        draft.checks.end());
    (void)result();
    setStatus("Check removed.");
    return true;
}

bool TestFlowWidget::commitAuthoringForm() {
    if (m_form_component < 0) {
        m_form_error = "Pick a component first.";
        setStatus(m_form_error);
        return false;
    }
    if (m_form_path.empty()) {
        m_form_error = "Pick a serialize() key first.";
        setStatus(m_form_error);
        return false;
    }
    const std::optional<size_t> editing =
        m_form_edit_index >= 0 ? std::optional<size_t>(static_cast<size_t>(m_form_edit_index))
                               : std::nullopt;
    if (m_form_distribution != DistributionKind::None) {
        Distribution distribution;
        std::string error;
        if (!parseDistributionTexts(m_form_distribution, m_form_dist_mean, m_form_dist_sigma,
                                    m_form_dist_min, m_form_dist_max, &distribution, &error)) {
            m_form_error = error;
            setStatus(error);
            return false;
        }
        if (!placeCondition(editing, m_form_component, m_form_path, {}, &distribution)) {
            m_form_error = m_status;
            return false;
        }
        m_form_error.clear();
        m_form_edit_index = -1;
        return true;
    }
    std::vector<double> values;
    if (!parseConditionValues(m_form_values, &values, &m_form_error)) {
        setStatus(m_form_error);
        return false;
    }
    if (!placeCondition(editing, m_form_component, m_form_path, values, nullptr)) {
        // Also surface it beside the field: a form-level refusal belongs where the
        // author is looking, and the status line carries the same wording.
        m_form_error = m_status;
        return false;
    }
    m_form_error.clear();
    // A committed update leaves edit mode; an append leaves the form as it is, so
    // a component that needs two sweeps does not have to be picked twice.
    m_form_edit_index = -1;
    return true;
}

void TestFlowWidget::setAuthoringMeasurement(int component, int port, const std::string &metric) {
    if (component != m_form_meas_component || port != m_form_meas_port ||
        metric != m_form_meas_metric) {
        m_form_check_min.clear();
        m_form_check_max.clear();
        m_check_error.clear();
    }
    if (!m_missing_check_ref.empty() && metricRef(component, port, metric) != m_missing_check_ref) {
        m_check_error.clear();
        m_missing_check_ref.clear();
    }
    m_form_meas_component = component;
    m_form_meas_port = port;
    m_form_meas_metric = metric;
}

bool TestFlowWidget::setAuthoringMeasurementBand(const std::string &start_text,
                                                 const std::string &stop_text) {
    m_form_meas_band_start = start_text;
    m_form_meas_band_stop = stop_text;
    std::optional<double> start;
    std::optional<double> stop;
    std::string error;
    if (!parseOptionalNumber(start_text, start, error, "Band start") ||
        !parseOptionalNumber(stop_text, stop, error, "Band stop")) {
        setStatus(error);
        return false;
    }
    if (start.has_value() != stop.has_value()) {
        setStatus("A band needs both a start and a stop, or neither.");
        return false;
    }
    if (start && !(*start < *stop)) {
        setStatus("The band start must be below its stop.");
        return false;
    }
    return true;
}
bool TestFlowWidget::setAuthoringMeasurementSnrBandwidth(const std::string &bandwidth_text) {
    m_form_meas_snr_bandwidth = bandwidth_text;
    std::optional<double> bandwidth;
    std::string error;
    if (!parseOptionalNumber(bandwidth_text, bandwidth, error, "SNR bandwidth")) {
        setStatus(error);
        return false;
    }
    if (bandwidth && !(*bandwidth > 0.0)) {
        setStatus("The SNR bandwidth must be positive.");
        return false;
    }
    return true;
}

bool TestFlowWidget::setAuthoringCheckLimits(const std::string &min_text,
                                             const std::string &max_text) {
    m_form_check_min = min_text;
    m_form_check_max = max_text;
    std::optional<double> min;
    std::optional<double> max;
    std::string error;
    if (!parseOptionalNumber(min_text, min, error, "Check minimum") ||
        !parseOptionalNumber(max_text, max, error, "Check maximum")) {
        setStatus(error);
        return false;
    }
    if (!min && !max) {
        setStatus("A check needs a minimum, a maximum, or both.");
        return false;
    }
    if (min && max && *min > *max) {
        setStatus("A check's minimum must not exceed its maximum.");
        return false;
    }
    return true;
}

bool TestFlowWidget::commitAuthoringMeasurement(bool discard_check) {
    if (m_form_meas_component < 0) {
        setStatus("Pick a measurement component first.");
        return false;
    }
    std::optional<double> start;
    std::optional<double> stop;
    std::optional<double> bandwidth;
    std::string error;
    if (!parseOptionalNumber(m_form_meas_band_start, start, error, "Band start") ||
        !parseOptionalNumber(m_form_meas_band_stop, stop, error, "Band stop") ||
        !parseOptionalNumber(m_form_meas_snr_bandwidth, bandwidth, error, "SNR bandwidth")) {
        setStatus(error);
        return false;
    }
    if (start.has_value() != stop.has_value()) {
        setStatus("A band needs both a start and a stop, or neither.");
        return false;
    }
    if (bandwidth && !(*bandwidth > 0.0)) {
        setStatus("The SNR bandwidth must be positive.");
        return false;
    }
    if (m_form_meas_edit_index >= 0) {
        if (!updateMeasurement(static_cast<size_t>(m_form_meas_edit_index), m_form_meas_component,
                               m_form_meas_port, m_form_meas_metric, start, stop, bandwidth,
                               discard_check))
            return false;
        m_form_meas_edit_index = -1;
        return true;
    }
    return addMeasurement(m_form_meas_component, m_form_meas_port, m_form_meas_metric, start, stop,
                          bandwidth);
}

bool TestFlowWidget::commitAuthoringCheck() {
    m_missing_check_ref.clear();
    if (m_form_meas_component < 0) {
        setStatus("Pick the measurement to check first.");
        return false;
    }
    std::optional<double> min;
    std::optional<double> max;
    std::string error;
    if (!parseOptionalNumber(m_form_check_min, min, error, "Check minimum") ||
        !parseOptionalNumber(m_form_check_max, max, error, "Check maximum")) {
        setStatus(error);
        return false;
    }
    return addCheck(m_form_meas_component, m_form_meas_port, m_form_meas_metric, min, max);
}

bool TestFlowWidget::saveFlow(const std::string &path) {
    if (!hasSpec()) {
        setStatus("Save unavailable: no flow to write.");
        return false;
    }
    // The panel only writes flows it could run, so the file on disk is always one
    // its own loader accepts and the pre-flight has nothing left to complain
    // about. `measure` is checked separately because an empty one is a loader
    // rule (EmptyMeasurement), not a ValidateFlow() one.
    if (spec().measure.empty()) {
        setStatus("Save refused: a flow needs at least one measurement.");
        return false;
    }
    const std::vector<FlowError> issues = ValidateFlow(spec(), m_components.all());
    if (!issues.empty()) {
        setStatus("Save refused: " + issues.front().message);
        return false;
    }

    std::string error;
    if (!writeFlowFile(path, buildFlowDocument(spec()), &error)) {
        setStatus("Save failed: " + error);
        return false;
    }
    // Load it straight back, so the panel holds exactly what the file holds and
    // the draft is cleared by the same path that cleared it for a fresh
    // selection. A written-but-unloadable file would be a bug here, and this
    // reports it rather than claiming a save that cannot be read.
    FlowLoadResult saved = LoadFlowFile(path);
    if (!saved.ok) {
        setStatus(saved.error.message);
        return false;
    }
    m_selected_path = path;
    m_result.reset();
    m_draft.reset();
    m_draft_changed.reset();
    m_form_edit_index = -1;
    m_form_meas_edit_index = -1;
    m_pending_meas_removal.reset();
    m_form_error.clear();
    m_form_check_min.clear();
    m_form_check_max.clear();
    m_check_error.clear();
    m_missing_check_ref.clear();
    m_load_state = std::move(saved);
    setStatus("Saved flow to '" + path + "'.");
    return true;
}

TestFlowWidget::FlowPreview TestFlowWidget::preview() const {
    FlowPreview out;
    if (!hasSpec())
        return out;
    const FlowSpec &flow = spec();
    out.loaded = true;
    out.name = flow.name;

    const std::span<IComponentEngine *const> components = m_components.all();

    for (const Condition &condition : flow.conditions) {
        ConditionEntry entry;
        entry.component = condition.component;
        entry.path = condition.path;
        entry.sampled = condition.sampled();
        entry.distribution = condition.distribution;
        entry.value_count = entry.sampled ? flow.monte_carlo.samples : condition.values.size();
        if (!entry.sampled) {
            const size_t shown = std::min(entry.value_count, kPreviewValues);
            entry.values.assign(condition.values.begin(), condition.values.begin() + shown);
        }
        if (IComponentEngine *component = findById(components, condition.component)) {
            entry.resolved = true;
            entry.component_label = std::string(component->type_name());
            // The path is resolved by the very call the pre-flight makes, so the
            // table cannot show a path as fine that Run is about to refuse — and
            // a path that does not resolve can be answered with the keys the
            // engine does expose instead of only "it failed".
            const nlohmann::json snapshot = component->conditionSnapshot();
            ConditionSlotKind kind = ConditionSlotKind::Float;
            std::string error;
            entry.path_resolved = resolveConditionSlot(snapshot, condition.path, &kind, &error);
            if (!entry.path_resolved) {
                for (const ConditionPathInfo &path : describeConditionPaths(snapshot)) {
                    if (!path.numeric)
                        continue;
                    entry.path_hints.push_back(path.path);
                    if (entry.path_hints.size() >= kMaxPathHints)
                        break;
                }
            }
        }
        out.conditions.push_back(std::move(entry));
    }

    for (const Measurement &measurement : flow.measure) {
        MeasurementEntry entry;
        entry.component = measurement.component;
        entry.port = measurement.port;
        entry.metric = measurement.metric;
        entry.has_band = measurement.has_band;
        entry.band_start_Hz = measurement.band_start_Hz;
        entry.band_stop_Hz = measurement.band_stop_Hz;
        entry.has_snr_bandwidth = measurement.has_snr_bandwidth;
        entry.snr_bandwidth_Hz = measurement.snr_bandwidth_Hz;
        if (IComponentEngine *component = findById(components, measurement.component)) {
            entry.component_resolved = true;
            entry.component_label = std::string(component->type_name());
            entry.output_ports = component->node().outputs.size();
            entry.port_resolved =
                measurement.port >= 0 && static_cast<size_t>(measurement.port) < entry.output_ports;
        }
        out.measurements.push_back(std::move(entry));
    }

    // Every issue is the harness's own verdict, in RunFlow()'s order and
    // wording, so the panel can never call a flow runnable that RunFlow() would
    // refuse: a condition `path` addresses serialize() keys (never inspector
    // labels), and a typo — or a value the slot cannot take — there is the
    // mistake this pre-flight exists to catch before Run is enabled.
    for (const FlowError &error : ValidateFlow(flow, components))
        out.issues.push_back(error.message);

    out.expected_rows = expectedRowCount(flow);
    // A sweep above the panel's budget is refused by run() too; saying so here is
    // what keeps the disabled Run button explained.
    if (out.expected_rows > kMaxRunRows)
        out.issues.push_back("sweep exceeds the panel's " + std::to_string(kMaxRunRows) +
                             "-row limit");
    // A latched restoration failure outranks a resolvable flow: the live circuit
    // no longer matches the project, so nothing may run until a reload.
    out.runnable = out.issues.empty() && !m_restore_failed;
    return out;
}

void TestFlowWidget::draw(const char *title, bool *open, const std::function<void()> &open_dialog,
                          const std::function<void()> &export_dialog,
                          const std::function<void()> &save_dialog,
                          const std::string &portability_note) {
    if (open && !*open)
        return;
    if (!ImGui::Begin(title, open)) {
        ImGui::End();
        return;
    }
    (void)result();
    m_button_rects = ButtonRects{};

    if (m_selected_path.empty())
        ImGui::TextUnformatted(draftActive() ? "Flow: authored in the panel (unsaved)."
                                             : "No flow selected.");
    else
        ImGui::TextWrapped("Flow: %s%s", m_selected_path.c_str(),
                           draftActive() ? " (unsaved)" : "");
    if (!portability_note.empty())
        ImGui::TextColored(ImColor(ui_tokens::imU32FromRgb(ui_tokens::kStatusWarn)), "%s",
                           portability_note.c_str());
    if (!m_status.empty())
        ImGui::TextWrapped("%s", m_status.c_str());

    const FlowPreview state = preview();
    if (state.loaded)
        ImGui::Text("Name: %s", state.name.c_str());

    // Each callback runs only for its own clicked button: a canceled native
    // dialog is a no-op because the app lambda never entered the model.
    ImGui::BeginDisabled(m_replacement != Replacement::None || runActive());
    if (ImGui::Button("Open Flow..."))
        requestReplacement(Replacement::Open, open_dialog);
    recordItemRect(m_button_rects.open);

    sameLineIfFits("Reload");
    // Reload re-reads the selected file, so a hand edit outside the app can be
    // picked up without going through the open dialog again.
    ImGui::BeginDisabled(m_selected_path.empty());
    if (ImGui::Button("Reload"))
        requestReplacement(Replacement::Reload, open_dialog);
    recordItemRect(m_button_rects.reload);
    ImGui::EndDisabled();

    sameLineIfFits("New from Circuit");
    if (ImGui::Button("New from Circuit"))
        requestReplacement(Replacement::New, open_dialog);
    recordItemRect(m_button_rects.new_from_circuit);

    sameLineIfFits("Save Flow...");
    ImGui::BeginDisabled(!state.loaded);
    if (ImGui::Button("Save Flow...")) {
        if (save_dialog)
            save_dialog();
    }
    recordItemRect(m_button_rects.save_flow);
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    sameLineIfFits("Run");
    ImGui::BeginDisabled(!state.runnable || runActive());
    if (ImGui::Button("Run"))
        startRun();
    recordItemRect(m_button_rects.run);
    ImGui::EndDisabled();

    sameLineIfFits("Export...");
    ImGui::BeginDisabled(!m_result || !m_result->ok || m_restore_failed);
    if (ImGui::Button("Export...")) {
        if (export_dialog)
            export_dialog();
    }
    recordItemRect(m_button_rects.export_button);
    ImGui::EndDisabled();
    if (runActive()) {
        ImGui::Text("Completed: %zu / %zu", completedRows(), totalRows());
        if (ImGui::Button("Cancel run"))
            cancelRun();
        recordItemRect(m_button_rects.cancel_run);
    }

    if (m_replacement_saved) {
        m_replacement_saved = false;
        const Replacement action = m_replacement;
        m_replacement = Replacement::None;
        performReplacement(action, open_dialog);
    }
    if (ImGui::BeginPopupModal("Unsaved Test Flow", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Save changes to the current flow before replacing it?");
        if (ImGui::Button("Save")) {
            ImGui::CloseCurrentPopup();
            if (save_dialog) {
                m_requesting_replacement_save = true;
                save_dialog();
                m_requesting_replacement_save = false;
            } else {
                finishReplacementSave(false);
            }
        }
        recordItemRect(m_button_rects.guard_save);
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            const Replacement action = m_replacement;
            m_replacement = Replacement::None;
            ImGui::CloseCurrentPopup();
            performReplacement(action, open_dialog);
        }
        recordItemRect(m_button_rects.guard_discard);
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            m_replacement = Replacement::None;
            ImGui::CloseCurrentPopup();
        }
        recordItemRect(m_button_rects.guard_cancel);
        ImGui::EndPopup();
    }

    if (state.loaded) {
        ImGui::SeparatorText("Conditions");
        if (state.conditions.empty()) {
            ImGui::TextUnformatted("None: a single row.");
        } else if (ImGui::BeginTable(
                       "conditions", 5,
                       ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                           ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX,
                       ImVec2(0, ImGui::GetTextLineHeightWithSpacing() *
                                     (static_cast<float>(state.conditions.size()) + 2.5f)))) {
            ImGui::TableSetupColumn("Component");
            ImGui::TableSetupColumn("Path");
            ImGui::TableSetupColumn("Values");
            ImGui::TableSetupColumn("Count");
            ImGui::TableSetupColumn("##actions");
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < state.conditions.size(); ++i) {
                const ConditionEntry &entry = state.conditions[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                if (entry.resolved)
                    ImGui::Text("%d (%s)", entry.component, entry.component_label.c_str());
                else
                    ImGui::TextColored(kIssueColor, "%d (unresolved)", entry.component);

                ImGui::TableNextColumn();
                // A key that is not a key of this engine's serialize() is the
                // likeliest hand-authoring mistake, so it is marked here and the
                // keys that do exist are listed below the table.
                if (entry.resolved && !entry.path_resolved)
                    ImGui::TextColored(kIssueColor, "%s", entry.path.c_str());
                else
                    ImGui::TextUnformatted(entry.path.c_str());

                ImGui::TableNextColumn();
                if (entry.sampled)
                    ImGui::TextUnformatted(formatDistribution(entry.distribution).c_str());
                else
                    ImGui::TextUnformatted(
                        formatValueList(entry.values, entry.value_count).c_str());

                ImGui::TableNextColumn();
                ImGui::Text("%zu", entry.value_count);

                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Edit"))
                    beginEditingCondition(i);
                ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                if (ui::dangerSmallButton("Remove"))
                    removeCondition(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        // The answer to a mistyped key: what this engine's serialize() actually
        // exposes, so the next attempt is an informed one rather than another guess.
        for (const ConditionEntry &entry : state.conditions) {
            if (!entry.resolved || entry.path_resolved)
                continue;
            std::string hint = "sweepable keys on " + std::to_string(entry.component) + " (" +
                               entry.component_label + "): ";
            if (entry.path_hints.empty()) {
                hint += "none";
            } else {
                for (size_t i = 0; i < entry.path_hints.size(); ++i) {
                    if (i > 0)
                        hint += ", ";
                    hint += entry.path_hints[i];
                }
            }
            wrappedIssue(hint);
        }

        ImGui::SeparatorText("Measurements");
        if (ImGui::BeginTable(
                "measurements", 7,
                ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit |
                    ImGuiTableFlags_ScrollX,
                ImVec2(0, ImGui::GetTextLineHeightWithSpacing() *
                              (static_cast<float>(state.measurements.size()) + 2.5f)))) {
            ImGui::TableSetupColumn("Component");
            ImGui::TableSetupColumn("Output Port");
            ImGui::TableSetupColumn("Metric");
            ImGui::TableSetupColumn("Band");
            ImGui::TableSetupColumn("Check");
            ImGui::TableSetupColumn("Status");
            ImGui::TableSetupColumn("##actions");
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < state.measurements.size(); ++i) {
                const MeasurementEntry &entry = state.measurements[i];
                const std::string ref = metricRef(entry.component, entry.port, entry.metric);
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                if (entry.component_resolved)
                    ImGui::Text("%d (%s)", entry.component, entry.component_label.c_str());
                else
                    ImGui::TextColored(kIssueColor, "%d (unresolved)", entry.component);

                ImGui::TableNextColumn();
                if (entry.port_resolved)
                    ImGui::Text("%d", entry.port);
                else
                    ImGui::TextColored(kIssueColor, "%d (unresolved)", entry.port);

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.metric.c_str());

                ImGui::TableNextColumn();
                if (entry.has_band)
                    ImGui::Text("%s .. %s Hz", formatValue(entry.band_start_Hz).c_str(),
                                formatValue(entry.band_stop_Hz).c_str());
                else if (entry.has_snr_bandwidth)
                    ImGui::Text("%s Hz about peak tone",
                                formatValue(entry.snr_bandwidth_Hz).c_str());
                else
                    ImGui::TextUnformatted("full grid");

                ImGui::TableNextColumn();
                const Check *check = nullptr;
                for (const Check &candidate : spec().checks) {
                    if (candidate.metric_ref == ref) {
                        check = &candidate;
                        break;
                    }
                }
                if (check) {
                    if (check->has_min && check->has_max)
                        ImGui::Text("%s .. %s", formatValue(check->min).c_str(),
                                    formatValue(check->max).c_str());
                    else if (check->has_min)
                        ImGui::Text(">= %s", formatValue(check->min).c_str());
                    else
                        ImGui::Text("<= %s", formatValue(check->max).c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("clear check"))
                        removeCheck(ref);
                } else {
                    ImGui::TextUnformatted("-");
                }

                ImGui::TableNextColumn();
                if (entry.port_resolved)
                    ImGui::TextUnformatted("resolved");
                else
                    ImGui::TextColored(kIssueColor, "unresolved");

                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Edit"))
                    beginEditingMeasurement(i);
                ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                if (ui::dangerSmallButton("Remove"))
                    requestMeasurementRemoval(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        if (measurementRemovalPending()) {
            wrappedIssue("This measurement has a check. Removing it also removes that check.");
            if (ui::dangerSmallButton("Confirm remove"))
                confirmMeasurementRemoval();
            sameLineIfFits("Keep measurement");
            if (ImGui::SmallButton("Keep measurement"))
                cancelMeasurementRemoval();
        }

        ImGui::Text("Expected rows: %zu", state.expected_rows);
        for (const std::string &issue : state.issues)
            wrappedIssue(issue);

        ImGui::SeparatorText("Monte Carlo");
        MonteCarloConfig monte_carlo = spec().monte_carlo;
        bool enabled = monte_carlo.enabled;
        if (ImGui::Checkbox("Sample distributions", &enabled)) {
            if (setMonteCarlo(enabled,
                              enabled && monte_carlo.samples == 0 ? 100 : monte_carlo.samples,
                              monte_carlo.seed, monte_carlo.sampling)) {
                monte_carlo = spec().monte_carlo;
            }
        }
        if (monte_carlo.enabled) {
            int samples = static_cast<int>(std::min<std::size_t>(
                monte_carlo.samples, static_cast<std::size_t>(std::numeric_limits<int>::max())));
            ImGui::SetNextItemWidth(120);
            if (ImGui::InputInt("Samples", &samples)) {
                samples = std::clamp(samples, 1, static_cast<int>(kMaxMonteCarloSamples));
                setMonteCarlo(true, static_cast<std::size_t>(samples), monte_carlo.seed,
                              monte_carlo.sampling);
            }
            ImU64 seed = static_cast<ImU64>(monte_carlo.seed);
            ImGui::SetNextItemWidth(180);
            if (ImGui::InputScalar("Seed", ImGuiDataType_U64, &seed))
                setMonteCarlo(true, monte_carlo.samples, static_cast<std::uint64_t>(seed),
                              monte_carlo.sampling);
            ImGui::SetNextItemWidth(150);
            int sampling = monte_carlo.sampling == MonteCarloSampling::LatinHypercube ? 1 : 0;
            if (ImGui::Combo("Sampling", &sampling, "Random\0Latin hypercube\0"))
                setMonteCarlo(true, monte_carlo.samples, monte_carlo.seed,
                              sampling == 1 ? MonteCarloSampling::LatinHypercube
                                            : MonteCarloSampling::Random);
        } else if (!state.conditions.empty()) {
            ImGui::TextDisabled(
                "Enable sampling to run a condition's distribution instead of its values.");
        }
    }

    drawAuthoringForms();

    if (m_result && m_result->ok) {
        ImGui::SeparatorText("Results");
        size_t condition_columns = 0;
        size_t metric_columns = 0;
        bool has_checks = false;
        size_t checks_passed = 0;
        size_t checks_failed = 0;
        size_t rows_passed = 0;
        size_t rows_failed = 0;
        for (const FlowRow &row : m_result->rows) {
            condition_columns = std::max(condition_columns, row.conditions.size());
            metric_columns = std::max(metric_columns, row.metrics.size());
            has_checks = has_checks || row.hasChecks();
            if (row.hasChecks()) {
                if (row.passed())
                    ++rows_passed;
                else
                    ++rows_failed;
            }
            for (const CheckResult &check : row.checks) {
                if (check.passed)
                    ++checks_passed;
                else
                    ++checks_failed;
            }
        }
        if (has_checks) {
            ImGui::Text("Rows: %zu passed / %zu failed", rows_passed, rows_failed);
            ImGui::Text("Checks: %zu passed / %zu failed", checks_passed, checks_failed);
            ImGui::Checkbox("Show failed rows only", &m_results_failed_only);
        }

        // The filter lists failed rows by index; the clipper then walks that list.
        const bool filter_rows = has_checks && m_results_failed_only;
        std::vector<size_t> failed_rows;
        if (filter_rows) {
            failed_rows.reserve(rows_failed);
            for (size_t i = 0; i < m_result->rows.size(); ++i) {
                const FlowRow &row = m_result->rows[i];
                if (row.hasChecks() && !row.passed())
                    failed_rows.push_back(i);
            }
        }
        const size_t shown_rows = filter_rows ? failed_rows.size() : m_result->rows.size();

        // One row per FlowRow, addressed by its index so every cell keeps a
        // stable ImGui id across frames. The table is height-bounded and its rows
        // are clipped: submitting every row of a 10000-row result each frame
        // costs tens of milliseconds and would auto-fit the window to the whole
        // result instead of scrolling inside it.
        const int columns =
            (has_checks ? 2 : 1) + static_cast<int>(condition_columns + metric_columns);
        const float table_height = ImGui::GetTextLineHeightWithSpacing() * kResultTableRows;
        if (columns > 1 && ImGui::BeginTable("results", columns,
                                             ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                                 ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                                 ImGuiTableFlags_SizingFixedFit,
                                             ImVec2(0.0f, table_height))) {
            ImGui::TableSetupColumn("Row");
            if (has_checks)
                ImGui::TableSetupColumn("Pass/Fail");
            std::string label;
            for (size_t i = 0; i < condition_columns; ++i) {
                label = "Condition " + std::to_string(i);
                ImGui::TableSetupColumn(label.c_str());
            }
            for (size_t i = 0; i < metric_columns; ++i) {
                label = "Metric " + std::to_string(i);
                ImGui::TableSetupColumn(label.c_str());
            }
            ImGui::TableHeadersRow();

            const int row_count = static_cast<int>(
                std::min<size_t>(shown_rows, static_cast<size_t>(std::numeric_limits<int>::max())));
            ImGuiListClipper clipper;
            clipper.Begin(row_count);
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    const size_t row_index =
                        filter_rows ? failed_rows[static_cast<size_t>(r)] : static_cast<size_t>(r);
                    const FlowRow &row = m_result->rows[row_index];
                    ImGui::PushID(r);
                    ImGui::TableNextRow();

                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", row_index);

                    if (has_checks) {
                        ImGui::TableNextColumn();
                        const CheckResult *failed = row.firstFailedCheck();
                        if (!row.hasChecks())
                            ImGui::TextUnformatted("-");
                        else if (failed)
                            ImGui::TextColored(kIssueColor, "Fail (%s)",
                                               failed->metric_ref.c_str());
                        else
                            ImGui::TextUnformatted("Pass");
                    }

                    for (size_t c = 0; c < condition_columns; ++c) {
                        ImGui::TableNextColumn();
                        ImGui::PushID(static_cast<int>(c));
                        if (c < row.conditions.size()) {
                            const ConditionValue &value = row.conditions[c];
                            ImGui::Text("%d:%s = %s", value.component, value.path.c_str(),
                                        formatValue(value.value).c_str());
                        } else {
                            ImGui::TextUnformatted("-");
                        }
                        ImGui::PopID();
                    }

                    for (size_t c = 0; c < metric_columns; ++c) {
                        ImGui::TableNextColumn();
                        ImGui::PushID(static_cast<int>(condition_columns + c));
                        if (c < row.metrics.size()) {
                            const MetricSample &sample = row.metrics[c];
                            ImGui::Text("%d:%d:%s = %s", sample.component, sample.port,
                                        sample.name.c_str(), formatMetricValue(sample).c_str());
                            if (sample.snr_bandwidth_Hz) {
                                ImGui::SameLine();
                                ImGui::TextDisabled("(%s Hz, peak-tone-centered)",
                                                    formatValue(*sample.snr_bandwidth_Hz).c_str());
                            }
                        } else {
                            ImGui::TextUnformatted("-");
                        }
                        ImGui::PopID();
                    }

                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        // A metric can be unavailable even when no acceptance check exists.
        // Keep this separate from failed checks so every unavailable sample is named.
        std::vector<std::pair<size_t, size_t>> unavailable;
        for (size_t r = 0; r < m_result->rows.size(); ++r) {
            const FlowRow &row = m_result->rows[r];
            for (size_t m = 0; m < row.metrics.size(); ++m) {
                if (!row.metrics[m].valid)
                    unavailable.emplace_back(r, m);
            }
        }
        if (!unavailable.empty() &&
            ImGui::CollapsingHeader("Unavailable measurements", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("unavailable_measurements", 4,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_SizingFixedFit,
                                  ImVec2(0.0f, table_height))) {
                for (const char *column : {"Row", "Metric", "Check", "Reason"})
                    ImGui::TableSetupColumn(column);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(unavailable.size()));
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const auto [row_index, metric_index] = unavailable[static_cast<size_t>(i)];
                        const FlowRow &row = m_result->rows[row_index];
                        const MetricSample &sample = row.metrics[metric_index];
                        const std::string ref =
                            metricRef(sample.component, sample.port, sample.name);
                        const bool checked = std::any_of(
                            row.checks.begin(), row.checks.end(),
                            [&](const CheckResult &check) { return check.metric_ref == ref; });
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::Text("%zu", row_index);
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(ref.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(checked ? "Check applies" : "No check");
                        ImGui::TableNextColumn();
                        if (!sample.unavailable_reason.empty())
                            ImGui::TextUnformatted(sample.unavailable_reason.c_str());
                        else if (sample.name == "peak_freq_Hz" || sample.name == "peak_power_dBm")
                            ImGui::TextUnformatted("Requires a finite tone; none is usable.");
                        else if (sample.name == "snr_dB" || sample.name == "peak_to_noise_dB")
                            ImGui::TextUnformatted(
                                "Requires a usable tone and measurable spectrum/noise.");
                        else
                            ImGui::TextUnformatted("Metric cannot be computed from the port "
                                                   "spectrum; check the signal and band.");
                    }
                }
                ImGui::EndTable();
            }
        }

        // Every failed check, not only each row's first, with the measured value
        // (when a reading exists), the limits it was judged against, and why it
        // failed. The list is built only while the section is open.
        if (checks_failed > 0 &&
            ImGui::CollapsingHeader("Failed checks", ImGuiTreeNodeFlags_DefaultOpen)) {
            std::vector<std::pair<size_t, size_t>> failed_checks;
            failed_checks.reserve(checks_failed);
            for (size_t r = 0; r < m_result->rows.size(); ++r) {
                const FlowRow &row = m_result->rows[r];
                for (size_t k = 0; k < row.checks.size(); ++k) {
                    if (!row.checks[k].passed)
                        failed_checks.emplace_back(r, k);
                }
            }

            const int failed_count = static_cast<int>(std::min<size_t>(
                failed_checks.size(), static_cast<size_t>(std::numeric_limits<int>::max())));
            if (ImGui::BeginTable("failed_checks", 6,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_SizingFixedFit,
                                  ImVec2(0.0f, table_height))) {
                for (const char *column : {"Row", "Check", "Metric", "Measured", "Limit", "Reason"})
                    ImGui::TableSetupColumn(column);
                ImGui::TableHeadersRow();

                ImGuiListClipper clipper;
                clipper.Begin(failed_count);
                while (clipper.Step()) {
                    for (int f = clipper.DisplayStart; f < clipper.DisplayEnd; ++f) {
                        const auto [row_index, check_index] = failed_checks[static_cast<size_t>(f)];
                        const CheckResult &check = m_result->rows[row_index].checks[check_index];
                        const bool readable = check.valid && !std::isnan(check.value);
                        const auto exactValue = [](double value) {
                            if (std::isinf(value))
                                return value < 0 ? std::string("-inf") : std::string("+inf");
                            return formatConditionValues({value});
                        };
                        const std::string unit_suffix = check.unit.empty() ? "" : " " + check.unit;

                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::Text("%zu", row_index);
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(check.metric_ref.c_str());
                        ImGui::TableNextColumn();
                        ImGui::Text("%d:%d:%s", check.component, check.port, check.metric.c_str());
                        ImGui::TableNextColumn();
                        if (readable)
                            ImGui::Text("%s%s", exactValue(check.value).c_str(),
                                        unit_suffix.c_str());
                        else
                            ImGui::TextUnformatted("N/A");
                        ImGui::TableNextColumn();
                        std::string limit;
                        if (check.has_min)
                            limit += "min " + exactValue(check.min);
                        if (check.has_max) {
                            if (!limit.empty())
                                limit += ", ";
                            limit += "max " + exactValue(check.max);
                        }
                        if (limit.empty())
                            ImGui::TextUnformatted("none");
                        else
                            ImGui::Text("%s%s", limit.c_str(), unit_suffix.c_str());
                        ImGui::TableNextColumn();
                        // A failed check is either unreadable or outside a limit; a
                        // readable value that failed must have broken min or max.
                        if (!readable)
                            ImGui::TextUnformatted("Unavailable: no valid reading");
                        else if (check.has_min && check.value < check.min)
                            ImGui::TextUnformatted("Out of range: below min");
                        else
                            ImGui::TextUnformatted("Out of range: above max");
                    }
                }
                ImGui::EndTable();
            }
        }

        if (m_result->monte_carlo.enabled) {
            const FlowStatistics statistics = computeStatistics(*m_result);
            ImGui::SeparatorText("Monte Carlo statistics");
            if (statistics.has_yield)
                ImGui::Text("Yield: %.2f%% (%zu of %zu rows passed)", statistics.yield * 100.0,
                            statistics.passed_rows, statistics.rows_with_checks);
            else
                ImGui::TextUnformatted("Yield: unavailable (the flow has no checks).");

            if (!statistics.metrics.empty() &&
                ImGui::BeginTable("statistics", 14,
                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit)) {
                for (const char *column : {"Metric", "N", "Valid", "Mean", "SD", "Min", "Max", "P1",
                                           "P5", "P50", "P95", "P99", "Yield", "Cpk"})
                    ImGui::TableSetupColumn(column);
                ImGui::TableHeadersRow();
                for (const MetricStatistics &metric : statistics.metrics) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(metric.metric_ref.c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", metric.count);
                    ImGui::TableNextColumn();
                    ImGui::Text("%zu", metric.valid_count);
                    for (double value : {metric.mean, metric.sd, metric.min, metric.max, metric.p1,
                                         metric.p5, metric.p50, metric.p95, metric.p99}) {
                        ImGui::TableNextColumn();
                        const std::string text =
                            formatValue(value) +
                            (std::isfinite(value) && !metric.unit.empty() ? " " + metric.unit : "");
                        ImGui::TextUnformatted(text.c_str());
                    }
                    ImGui::TableNextColumn();
                    if (metric.has_yield)
                        ImGui::Text("%.2f%%", metric.yield * 100.0);
                    else
                        ImGui::TextUnformatted("-");
                    ImGui::TableNextColumn();
                    if (metric.cpk_valid)
                        ImGui::TextUnformatted(formatValue(metric.cpk).c_str());
                    else
                        ImGui::TextUnformatted("-");
                }
                ImGui::EndTable();
            }

            for (const MetricStatistics &metric : statistics.metrics) {
                if (metric.valid_count == 0)
                    continue;
                const std::string header = "Histogram: " + metric.metric_ref;
                if (!ImGui::CollapsingHeader(header.c_str()))
                    continue;
                const std::vector<HistogramBin> bins =
                    metricHistogram(*m_result, metric.metric_ref, 20);
                if (bins.empty())
                    continue;
                std::vector<double> centres;
                std::vector<double> counts;
                centres.reserve(bins.size());
                counts.reserve(bins.size());
                double width = 0.0;
                for (const HistogramBin &bin : bins) {
                    centres.push_back((bin.lower + bin.upper) * 0.5);
                    counts.push_back(static_cast<double>(bin.count));
                    width = bin.upper - bin.lower;
                }
                const std::string plot = "##histogram_" + metric.metric_ref;
                if (ImPlot::BeginPlot(plot.c_str(), ImVec2(-1.0f, 140.0f))) {
                    ImPlot::SetupAxes((metric.name + " (" + metric.unit + ")").c_str(), "Count");
                    ImPlot::PlotBars("Count", centres.data(), counts.data(),
                                     static_cast<int>(centres.size()),
                                     width > 0.0 ? width * 0.8 : 1.0);
                    ImPlot::EndPlot();
                }
            }

            const FlowSensitivity sensitivity = computeSensitivity(*m_result);
            if (!sensitivity.metrics.empty()) {
                bool any_parameters = false;
                for (const MetricSensitivity &metric : sensitivity.metrics) {
                    if (!metric.parameters.empty())
                        any_parameters = true;
                }
                if (any_parameters) {
                    ImGui::SeparatorText("Sensitivity");
                    for (const MetricSensitivity &metric : sensitivity.metrics) {
                        if (metric.parameters.empty())
                            continue;
                        const std::string header = "Sensitivity: " + metric.metric_ref;
                        if (!ImGui::CollapsingHeader(header.c_str()))
                            continue;
                        if (ImGui::BeginTable(("sensitivity_" + metric.metric_ref).c_str(), 4,
                                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                                  ImGuiTableFlags_ScrollX |
                                                  ImGuiTableFlags_SizingFixedFit)) {
                            for (const char *column :
                                 {"Parameter", "Correlation", "Std. coeff.", "Effect / SD"})
                                ImGui::TableSetupColumn(column);
                            ImGui::TableHeadersRow();
                            for (const ParameterSensitivity &parameter : metric.parameters) {
                                ImGui::TableNextRow();
                                ImGui::TableNextColumn();
                                const std::string label =
                                    std::to_string(parameter.component) + ":" + parameter.path;
                                ImGui::TextUnformatted(label.c_str());
                                ImGui::TableNextColumn();
                                ImGui::TextUnformatted(
                                    parameter.correlation_valid
                                        ? formatValue(parameter.correlation).c_str()
                                        : "-");
                                ImGui::TableNextColumn();
                                ImGui::TextUnformatted(
                                    parameter.regression_valid
                                        ? formatValue(parameter.standardized_coefficient).c_str()
                                        : "-");
                                ImGui::TableNextColumn();
                                const std::string effect =
                                    parameter.effect_valid
                                        ? formatValue(parameter.effect_per_sigma) +
                                              (metric.unit.empty() ? "" : " " + metric.unit)
                                        : "-";
                                ImGui::TextUnformatted(effect.c_str());
                            }
                            ImGui::EndTable();
                        }
                    }
                }
            }

            if (!statistics.metrics.empty() && !m_result->rows.empty()) {
                const size_t condition_count = m_result->rows.front().conditions.size();
                if (condition_count > 0) {
                    ImGui::SeparatorText("Scatter");
                    if (m_scatter_condition < 0 ||
                        static_cast<size_t>(m_scatter_condition) >= condition_count)
                        m_scatter_condition = 0;
                    const auto conditionLabel = [](const ConditionValue &condition) {
                        return std::to_string(condition.component) + ":" + condition.path;
                    };
                    std::string condition_label =
                        conditionLabel(m_result->rows.front()
                                           .conditions[static_cast<size_t>(m_scatter_condition)]);
                    if (ImGui::BeginCombo("Parameter", condition_label.c_str())) {
                        for (size_t index = 0; index < condition_count; ++index) {
                            const std::string label =
                                conditionLabel(m_result->rows.front().conditions[index]);
                            if (ImGui::Selectable(label.c_str(), static_cast<size_t>(
                                                                     m_scatter_condition) == index))
                                m_scatter_condition = static_cast<int>(index);
                        }
                        ImGui::EndCombo();
                    }
                    bool metric_known = false;
                    for (const MetricStatistics &metric : statistics.metrics) {
                        if (metric.metric_ref == m_scatter_metric)
                            metric_known = true;
                    }
                    if (!metric_known)
                        m_scatter_metric = statistics.metrics.front().metric_ref;
                    ImGui::SameLine();
                    if (ImGui::BeginCombo("Metric", m_scatter_metric.c_str())) {
                        for (const MetricStatistics &metric : statistics.metrics) {
                            if (ImGui::Selectable(metric.metric_ref.c_str(),
                                                  metric.metric_ref == m_scatter_metric))
                                m_scatter_metric = metric.metric_ref;
                        }
                        ImGui::EndCombo();
                    }

                    const std::vector<ScatterPoint> points = metricScatter(
                        *m_result, static_cast<size_t>(m_scatter_condition), m_scatter_metric);
                    std::vector<double> pass_x;
                    std::vector<double> pass_y;
                    std::vector<double> fail_x;
                    std::vector<double> fail_y;
                    for (const ScatterPoint &point : points) {
                        if (!point.valid)
                            continue;
                        if (point.has_verdict && !point.passed) {
                            fail_x.push_back(point.x);
                            fail_y.push_back(point.y);
                        } else {
                            pass_x.push_back(point.x);
                            pass_y.push_back(point.y);
                        }
                    }
                    if (ImPlot::BeginPlot("##scatter", ImVec2(-1.0f, 180.0f))) {
                        ImPlot::SetupAxes(condition_label.c_str(), m_scatter_metric.c_str());
                        if (!pass_x.empty())
                            ImPlot::PlotScatter("Pass", pass_x.data(), pass_y.data(),
                                                static_cast<int>(pass_x.size()));
                        if (!fail_x.empty())
                            ImPlot::PlotScatter("Fail", fail_x.data(), fail_y.data(),
                                                static_cast<int>(fail_x.size()));
                        ImPlot::EndPlot();
                    }
                }
            }
        }
    }

    ImGui::End();
}

void TestFlowWidget::drawAuthoringForms() {
    ImGui::SeparatorText("Authoring");
    const std::vector<AuthoringComponent> components = authoringComponents();

    const auto label_for = [&components](int component) -> const AuthoringComponent * {
        for (const AuthoringComponent &entry : components) {
            if (entry.component == component)
                return &entry;
        }
        return nullptr;
    };
    const auto path_offer = [&](const AuthoringComponent *entry,
                                const std::string &path) -> const AuthoringPath * {
        if (!entry)
            return nullptr;
        for (const AuthoringPath &offer : entry->paths) {
            if (offer.path == path)
                return &offer;
        }
        return nullptr;
    };

    // ---- Condition form -----------------------------------------------------
    const AuthoringComponent *chosen = label_for(m_form_component);
    IComponentEngine *condition_engine = componentById(m_form_component);
    const ComponentTypeDescriptor *condition_type =
        condition_engine ? ComponentTypeRegistry::instance().find(condition_engine->type_name())
                         : nullptr;
    const auto pathLabel = [condition_type](const AuthoringPath &path) {
        std::string text = path.path;
        if (condition_type) {
            if (const ParameterField *field = findStateField(*condition_type, path.path)) {
                if (!field->label.empty())
                    text += " — " + field->label;
                if (!field->unit.empty())
                    text += " (" + field->unit + ")";
            }
        }
        return text;
    };
    fieldWidth("Component", 240);
    if (ImGui::BeginCombo("Component", chosen ? chosen->label.c_str() : "<pick a component>")) {
        for (const AuthoringComponent &entry : components) {
            const bool selected = entry.component == m_form_component;
            if (ImGui::Selectable(entry.label.c_str(), selected))
                setAuthoringComponent(entry.component);
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    // The key picker lists exactly the component's serialize() keys: numeric ones
    // are selectable and show the value a new sweep would start from, a key the
    // draft already sweeps is marked, and a non-numeric key is shown but disabled
    // with its JSON type as the reason. This is the picker that removes the
    // `atten_dB` / `attenuation_dB` class of mistake.
    const AuthoringPath *offer = path_offer(chosen, m_form_path);
    std::string key_label = "<pick a key>";
    if (offer)
        key_label =
            pathLabel(*offer) + " (" + offer->type_name + " = " + formatValue(offer->value) + ")";
    else if (!m_form_path.empty())
        key_label = m_form_path + " (not a key here)";
    fieldWidth("Key", 340);
    if (ImGui::BeginCombo("Key", key_label.c_str())) {
        if (!chosen) {
            ImGui::TextDisabled("Pick a component first");
        } else if (chosen->paths.empty()) {
            ImGui::TextDisabled("This component exposes no keys");
        }
        if (chosen) {
            for (const AuthoringPath &candidate : chosen->paths) {
                std::string label = pathLabel(candidate) + "  (" + candidate.type_name + " = " +
                                    formatValue(candidate.value) + ")";
                if (candidate.used)
                    label += "  [already swept]";
                if (!candidate.numeric) {
                    ImGui::BeginDisabled();
                    ImGui::Selectable(label.c_str(), false);
                    ImGui::EndDisabled();
                    continue;
                }
                const bool selected = candidate.path == m_form_path;
                if (ImGui::Selectable(label.c_str(), selected))
                    setAuthoringPath(candidate.path);
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }

    int distribution_mode = static_cast<int>(m_form_distribution);
    fieldWidth("Definition", 170);
    if (ImGui::Combo("Definition", &distribution_mode, "Values\0Uniform\0Gaussian\0Log-normal\0")) {
        setAuthoringDistribution(static_cast<DistributionKind>(distribution_mode), m_form_dist_mean,
                                 m_form_dist_sigma, m_form_dist_min, m_form_dist_max);
    }

    if (m_form_distribution == DistributionKind::None) {
        // The values field is the model's own text, so the parse verdict and the
        // refusal a commit would give are visible while typing. The ImGui buffer
        // is sized from that text (with headroom for typing) rather than fixed: a
        // fixed one truncated a long sweep on the next keystroke, which stored the
        // truncated text back and silently dropped values from the list.
        if (m_values_buffer.size() < m_form_values.size() + kValuesBufferHeadroom)
            m_values_buffer.resize(m_form_values.size() + kValuesBufferHeadroom);
        std::snprintf(m_values_buffer.data(), m_values_buffer.size(), "%s", m_form_values.c_str());
        fieldWidth("Values", 420);
        if (ImGui::InputTextWithHint("Values", "e.g. -30, -20, -10", m_values_buffer.data(),
                                     m_values_buffer.size()))
            setAuthoringValuesText(m_values_buffer.data());
    } else {
        char mean_text[64] = {};
        char sigma_text[64] = {};
        char min_text[64] = {};
        char max_text[64] = {};
        std::snprintf(mean_text, sizeof(mean_text), "%s", m_form_dist_mean.c_str());
        std::snprintf(sigma_text, sizeof(sigma_text), "%s", m_form_dist_sigma.c_str());
        std::snprintf(min_text, sizeof(min_text), "%s", m_form_dist_min.c_str());
        std::snprintf(max_text, sizeof(max_text), "%s", m_form_dist_max.c_str());
        bool changed = false;
        if (m_form_distribution != DistributionKind::Uniform) {
            if (m_form_distribution == DistributionKind::LogNormal)
                ImGui::TextWrapped("Mean and Sigma are in log-space (natural logarithm).");
            fieldWidth("Mean", 140);
            changed |= ImGui::InputText("Mean", mean_text, sizeof(mean_text));
            fieldWidth("Sigma", 140);
            changed |= ImGui::InputText("Sigma", sigma_text, sizeof(sigma_text));
        }
        fieldWidth(m_form_distribution == DistributionKind::Uniform ? "Min" : "Min (optional)",
                   140);
        changed |= ImGui::InputTextWithHint(
            m_form_distribution == DistributionKind::Uniform ? "Min" : "Min (optional)",
            m_form_distribution == DistributionKind::Uniform ? "lower bound" : "no clamp", min_text,
            sizeof(min_text));
        fieldWidth(m_form_distribution == DistributionKind::Uniform ? "Max" : "Max (optional)",
                   140);
        changed |= ImGui::InputTextWithHint(
            m_form_distribution == DistributionKind::Uniform ? "Max" : "Max (optional)",
            m_form_distribution == DistributionKind::Uniform ? "upper bound" : "no clamp", max_text,
            sizeof(max_text));
        if (changed)
            setAuthoringDistribution(m_form_distribution, mean_text, sigma_text, min_text,
                                     max_text);
    }
    if (!m_form_error.empty())
        wrappedIssue(m_form_error);

    const bool editing = m_form_edit_index >= 0;
    ImGui::BeginDisabled(m_form_component < 0 || m_form_path.empty());
    if (ImGui::Button(editing ? "Update condition" : "Add condition"))
        commitAuthoringForm();
    recordItemRect(m_button_rects.add_condition);
    ImGui::EndDisabled();
    if (editing) {
        sameLineIfFits("Cancel edit");
        if (ImGui::Button("Cancel edit"))
            cancelEditingCondition();
        recordItemRect(m_button_rects.cancel_edit);
        ImGui::Text("editing condition %d", m_form_edit_index + 1);
    }

    // ---- Measurement form ---------------------------------------------------
    ImGui::SeparatorText(m_form_meas_edit_index >= 0 ? "Edit measurement" : "Author a measurement");
    const AuthoringComponent *measured = label_for(m_form_meas_component);
    ImGui::TextUnformatted("Measure component");
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##Measure component",
                          measured ? measured->label.c_str() : "<pick a component>")) {
        for (const AuthoringComponent &entry : components) {
            IComponentEngine *component = componentById(entry.component);
            // Only something with an output port can be measured; listing the rest
            // would offer a reference the harness refuses.
            if (!component || component->node().outputs.empty()) {
                ImGui::BeginDisabled();
                ImGui::Selectable((entry.label + "  (no output port)").c_str(), false);
                ImGui::EndDisabled();
                continue;
            }
            const bool selected = entry.component == m_form_meas_component;
            if (ImGui::Selectable(entry.label.c_str(), selected))
                setAuthoringMeasurement(entry.component, 0, m_form_meas_metric);
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    IComponentEngine *measured_component = componentById(m_form_meas_component);
    const size_t ports = measured_component ? measured_component->node().outputs.size() : 0;
    fieldWidth("Port", 80);
    if (ImGui::BeginCombo("Port", std::to_string(m_form_meas_port).c_str())) {
        for (size_t port = 0; port < ports; ++port) {
            const std::string label = std::to_string(port);
            if (ImGui::Selectable(label.c_str(), static_cast<size_t>(m_form_meas_port) == port))
                setAuthoringMeasurement(m_form_meas_component, static_cast<int>(port),
                                        m_form_meas_metric);
        }
        if (ports == 0)
            ImGui::TextDisabled("Pick a component first");
        ImGui::EndCombo();
    }

    // The registry's names() is unordered; sorting gives the combo a stable order.
    std::vector<std::string> metrics = MetricRegistry::instance().names();
    std::sort(metrics.begin(), metrics.end());
    fieldWidth("Metric", 220);
    if (ImGui::BeginCombo("Metric", m_form_meas_metric.c_str())) {
        for (const std::string &metric : metrics) {
            const bool selected = metric == m_form_meas_metric;
            if (ImGui::Selectable(metric.c_str(), selected)) {
                if (!selected) {
                    m_form_meas_band_start.clear();
                    m_form_meas_band_stop.clear();
                    m_form_meas_snr_bandwidth.clear();
                    m_measurement_error.clear();
                }
                setAuthoringMeasurement(m_form_meas_component, m_form_meas_port, metric);
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    const MetricDefinition *definition = MetricRegistry::instance().find(m_form_meas_metric);
    if (definition && definition->isContextual()) {
        ImGui::TextWrapped(
            "This metric reads the circuit or metric settings (source_component/settings); "
            "author or edit those in the flow JSON and reload the flow.");
    }
    if (definition && definition->acceptsBand()) {
        ImGui::TextWrapped("Fixed endpoints in Hz; leave both empty to use the whole grid.");
        char band_start[64] = {};
        char band_stop[64] = {};
        std::snprintf(band_start, sizeof(band_start), "%s", m_form_meas_band_start.c_str());
        std::snprintf(band_stop, sizeof(band_stop), "%s", m_form_meas_band_stop.c_str());
        ImGui::TextUnformatted("Band start (Hz)");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##Band start (Hz)", "whole grid", band_start,
                                     sizeof(band_start)))
            m_measurement_error =
                setAuthoringMeasurementBand(band_start, m_form_meas_band_stop) ? "" : m_status;
        ImGui::TextUnformatted("Band stop (Hz)");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##Band stop (Hz)", "whole grid", band_stop,
                                     sizeof(band_stop)))
            m_measurement_error =
                setAuthoringMeasurementBand(m_form_meas_band_start, band_stop) ? "" : m_status;
    } else if (definition && definition->compute_snr_bandwidth) {
        ImGui::TextWrapped(
            "Bandwidth in Hz is centered on the strongest tone; leave empty for whole-grid noise.");
        char snr_bandwidth[64] = {};
        std::snprintf(snr_bandwidth, sizeof(snr_bandwidth), "%s",
                      m_form_meas_snr_bandwidth.c_str());
        ImGui::TextUnformatted("SNR bandwidth (Hz)");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##SNR bandwidth (Hz)", "full grid", snr_bandwidth,
                                     sizeof(snr_bandwidth)))
            m_measurement_error =
                setAuthoringMeasurementSnrBandwidth(snr_bandwidth) ? "" : m_status;
    }
    // A row being edited is named by this form. Moving it to another target would
    // drop that row's check, so the button then says so and is the confirmation.
    const bool editing_measurement = m_form_meas_edit_index >= 0;
    std::optional<std::string> check_loss;
    if (editing_measurement)
        check_loss = checkLossForMeasurementEdit(static_cast<size_t>(m_form_meas_edit_index),
                                                 m_form_meas_component, m_form_meas_port,
                                                 m_form_meas_metric);
    ImGui::BeginDisabled(m_form_meas_component < 0);
    const char *commit_label = !editing_measurement ? "Add measurement"
                               : check_loss         ? "Update and discard check"
                                                    : "Update measurement";
    if (ImGui::Button(commit_label))
        m_measurement_error = commitAuthoringMeasurement(check_loss.has_value()) ? "" : m_status;
    ImGui::EndDisabled();
    if (editing_measurement) {
        sameLineIfFits("Cancel measurement edit");
        if (ImGui::Button("Cancel measurement edit"))
            cancelEditingMeasurement();
    }
    if (check_loss)
        wrappedIssue("Saving this target drops the check on '" + *check_loss + "'.");
    if (!m_measurement_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kIssueColor);
        ImGui::TextWrapped("%s", m_measurement_error.c_str());
        ImGui::PopStyleColor();
    }

    // Acceptance limits for the measurement the form names. The measurement must
    // already be in the flow; the button says so when it is not.
    ImGui::SeparatorText("Acceptance check");
    ImGui::Text("Target: %d:%d:%s", m_form_meas_component, m_form_meas_port,
                m_form_meas_metric.c_str());
    if (definition && !definition->unit.empty())
        ImGui::Text("Limit units: %s", definition->unit.c_str());
    char check_min[64] = {};
    char check_max[64] = {};
    std::snprintf(check_min, sizeof(check_min), "%s", m_form_check_min.c_str());
    std::snprintf(check_max, sizeof(check_max), "%s", m_form_check_max.c_str());
    fieldWidth("Check min", 140);
    if (ImGui::InputTextWithHint("Check min", "no minimum", check_min, sizeof(check_min))) {
        m_missing_check_ref.clear();
        m_check_error = setAuthoringCheckLimits(check_min, m_form_check_max) ? "" : m_status;
    }
    fieldWidth("Check max", 140);
    if (ImGui::InputTextWithHint("Check max", "no maximum", check_max, sizeof(check_max))) {
        m_missing_check_ref.clear();
        m_check_error = setAuthoringCheckLimits(m_form_check_min, check_max) ? "" : m_status;
    }
    ImGui::BeginDisabled(m_form_meas_component < 0);
    if (ImGui::Button("Add check"))
        m_check_error = commitAuthoringCheck() ? "" : m_status;
    ImGui::EndDisabled();
    if (!m_check_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kIssueColor);
        ImGui::TextWrapped("%s", m_check_error.c_str());
        ImGui::PopStyleColor();
    }
}

void TestFlowWidget::resetAfterCircuitReload() {
    if (m_run_session) {
        m_run_session->abandon();
        m_run_session.reset();
    }
    m_restore_failed = false;
    m_restore_failure.clear();
    m_result.reset();
    m_status.clear();
    // The selection, its parsed spec and any in-tool draft are retained on
    // purpose: preview() revalidates them against the new circuit every frame, so
    // an id or port the replacement circuit no longer has keeps Run disabled
    // without discarding the user's work.
}

std::string flowPortabilityNote(const std::string &project_path, const std::string &flow_path) {
    if (project_path.empty() || flow_path.empty())
        return {};
    if (pathWithinRoot(std::filesystem::path(project_path).parent_path(),
                       std::filesystem::path(flow_path)))
        return {};
    return "The flow file is outside the project folder: " + flow_path +
           " — the project is not relocatable as a unit.";
}

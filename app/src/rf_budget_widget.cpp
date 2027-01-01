#include "rf_budget_widget.h"

#include "component_library.h"
#include "component_type_registry.h"
#include "group_delay.h"
#include "imgui.h"
#include "implot.h"
#include "implot_internal.h"
#include "rf_budget_plot_metrics.h"
#include "rf_view_ui.h"
#include "ui_theme.h"
#include "utils.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char *kRenameStageTitle = "Rename stage";
constexpr const char *kRenameOutputTitle = "Rename output";
constexpr const char *kParamsTitle = "Stage parameters";
constexpr const char *kRemoveStageTitle = "Remove stage?";
constexpr const char *kChangeTypeTitle = "Change stage type?";

// Fixed signal-chain block widths. Fixed widths keep the left-to-right reading
// stable at any dock width; the strip scrolls horizontally when they do not fit.
constexpr float kInputBlockWidth = 120.0f;
constexpr float kStageBlockWidth = 240.0f;
constexpr float kOutputBlockWidth = 240.0f;
// The cascade section's two selector combos; they share a line only when both
// fit beside each other in the dock.
constexpr float kCascadeModeComboWidth = 240.0f;
constexpr float kCascadeOutputComboWidth = 200.0f;

const RfBudgetStageType *stageTypeInfo(std::string_view type) {
    for (const auto &entry : rfBudgetStageTypes()) {
        if (entry.type == type)
            return &entry;
    }
    return nullptr;
}

std::vector<std::string> typeChangeLosses(const RfBudget &budget,
                                          const ReceiverRequirementsSet &requirements,
                                          std::size_t index, const RfBudgetStageType &type) {
    const auto &stage = budget.stages[index];
    std::vector<std::string> losses;
    if (!stage.part_number.empty())
        losses.push_back("Library part: " + stage.part_number);
    for (auto it = stage.params.begin(); it != stage.params.end(); ++it)
        losses.push_back("Parameter: " + it.key());
    for (const auto &mode : budget.modes) {
        const auto found = mode.overrides.find(stage.name);
        if (found != mode.overrides.end()) {
            const auto *requirement = findReceiverRequirementsMode(requirements, mode.mode_id);
            const std::string label = requirement ? "Mode '" + requirement->name + "'"
                                                  : "Orphaned mode " + std::to_string(mode.mode_id);
            for (const auto &[key, value] : found->second) {
                (void)value;
                losses.push_back(label + " override: " + key);
            }
        }
    }
    for (std::size_t port = static_cast<std::size_t>(type.inputs); port < stage.inputs.size();
         ++port) {
        if (stage.inputs[port])
            losses.push_back("Input " + std::to_string(port) + " feed: " +
                             (stage.inputs[port]->stage
                                  ? *stage.inputs[port]->stage + " out " +
                                        std::to_string(stage.inputs[port]->port)
                                  : "Budget input"));
    }
    for (const auto &other : budget.stages) {
        for (std::size_t port = 0; port < other.inputs.size(); ++port) {
            const auto &feed = other.inputs[port];
            if (feed && feed->stage && *feed->stage == stage.name && feed->port >= type.outputs)
                losses.push_back(other.name + " input " + std::to_string(port) + " from output " +
                                 std::to_string(feed->port));
        }
    }
    for (const auto &output : budget.outputs) {
        if (output.stage == stage.name && output.port >= type.outputs)
            losses.push_back("Budget output " + output.name + " from output " +
                             std::to_string(output.port));
    }
    return losses;
}

const ComponentTypeDescriptor *descriptorFor(std::string_view type) {
    return ComponentTypeRegistry::instance().find(type);
}

// The registry's display name, so the stage table reads "Amplifier" rather than "amplifier".
std::string stageTypeLabel(std::string_view type) {
    const ComponentTypeDescriptor *descriptor = descriptorFor(type);
    if (descriptor && !descriptor->display_name.empty())
        return descriptor->display_name;
    return std::string(type);
}

// Fields a stage's params editor offers. Data-file paths and read-only metadata are project
// state, not budget settings; the budget refuses them (applyComponentParams returns
// PathParamUnsupported).
struct ParamArrayColumn {
    const ParameterField *field = nullptr;
    std::string member;
};

struct ParamArrayGroup {
    std::string key;
    std::string label;
    std::vector<ParamArrayColumn> columns;
};

bool isArrayTemplateKey(std::string_view key) { return key.find("[].") != std::string_view::npos; }

std::string arrayGroupLabel(std::string_view key) {
    std::string label(key);
    if (!label.empty())
        label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
    std::replace(label.begin(), label.end(), '_', ' ');
    return label;
}

// Array-of-object state fields (for example points[].freq_Hz) are one editable table in the
// stage's params JSON under the root key ("points"), never scalar keys.
std::vector<ParamArrayGroup> editableArrayGroups(std::string_view type) {
    std::vector<ParamArrayGroup> groups;
    const ComponentTypeDescriptor *descriptor = descriptorFor(type);
    if (!descriptor)
        return groups;
    for (const ParameterField &field : descriptor->state_fields) {
        if (field.read_only || field.kind == FieldKind::FilePath)
            continue;
        const std::size_t marker = field.key.find("[].");
        if (marker == std::string::npos)
            continue;
        const std::string root = field.key.substr(0, marker);
        const std::string member = field.key.substr(marker + 3);
        auto group =
            std::find_if(groups.begin(), groups.end(),
                         [&](const ParamArrayGroup &candidate) { return candidate.key == root; });
        if (group == groups.end()) {
            groups.push_back({root, arrayGroupLabel(root), {}});
            group = groups.end() - 1;
        }
        group->columns.push_back({&field, member});
    }
    return groups;
}

std::vector<const ParameterField *> editableFields(std::string_view type) {
    std::vector<const ParameterField *> fields;
    const ComponentTypeDescriptor *descriptor = descriptorFor(type);
    if (!descriptor)
        return fields;
    for (const ParameterField &field : descriptor->state_fields) {
        if (field.read_only || field.kind == FieldKind::FilePath || isArrayTemplateKey(field.key))
            continue;
        // A budget stage reads an idealized model, never a data file; the S-parameter
        // switches would only make the stage refuse to build.
        if (field.key == "sparam_mode" || field.key == "sparam_fwd_idx")
            continue;
        if (field.kind == FieldKind::Number || field.kind == FieldKind::Enum ||
            field.kind == FieldKind::Bool)
            fields.push_back(&field);
    }
    // Mixer spur/leakage/image settings are shared with the engine state; the budget-only IIP3
    // and any mixer setting without a state field come from the mixer setting list.
    if (type == "mixer") {
        for (const ParameterField &field : rfBudgetMixerSettingFields()) {
            const bool present =
                std::any_of(fields.begin(), fields.end(), [&field](const ParameterField *existing) {
                    return existing->key == field.key;
                });
            if (!present)
                fields.push_back(&field);
        }
    }
    return fields;
}

// Numeric mode overrides: any number, an enum as its stored index, and a mixer's boolean
// spur_mode as 0 or 1 (the mixer setting parser converts it). Other boolean fields stay
// param-only because generic engine parameter application requires a JSON boolean.
std::vector<const ParameterField *> overrideFields(std::string_view type) {
    std::vector<const ParameterField *> fields;
    for (const ParameterField *field : editableFields(type)) {
        if (field->kind == FieldKind::Number || field->kind == FieldKind::Enum ||
            (field->kind == FieldKind::Bool && type == "mixer" && field->key == "spur_mode"))
            fields.push_back(field);
    }
    return fields;
}

const ParameterField *findField(std::string_view type, std::string_view key) {
    for (const ParameterField *field : editableFields(type)) {
        if (field->key == key)
            return field;
    }
    return nullptr;
}

bool isKnownParamKey(std::string_view type, std::string_view key) {
    if (findField(type, key))
        return true;
    for (const ParamArrayGroup &group : editableArrayGroups(type))
        if (group.key == key)
            return true;
    return false;
}

bool paramsHas(const RfBudgetStage &stage, const std::string &key) {
    return stage.params.contains(key) && !stage.params[key].is_null();
}

// "RF", "IF1", "IF2": the plane a stage reads. A mixer starts the next plane.
std::string planeName(int plane) { return plane <= 0 ? "RF" : "IF" + std::to_string(plane); }

std::string formatFrequencyShort(double hz) {
    const double magnitude = std::abs(hz);
    const double scale = magnitude >= 1.0e9   ? 1.0e9
                         : magnitude >= 1.0e6 ? 1.0e6
                         : magnitude >= 1.0e3 ? 1.0e3
                                              : 1.0;
    const char *unit = scale == 1.0e9   ? "GHz"
                       : scale == 1.0e6 ? "MHz"
                       : scale == 1.0e3 ? "kHz"
                                        : "Hz";
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "%.9f", hz / scale);
    std::string number(buffer);
    if (number.find('.') != std::string::npos) {
        while (number.back() == '0')
            number.pop_back();
        if (number.back() == '.')
            number.pop_back();
    }
    return number + " " + unit;
}

int frequencyAxisLabel(double value, char *buffer, int size, void *data) {
    const double scale = *static_cast<const double *>(data);
    const int written =
        std::snprintf(buffer, static_cast<std::size_t>(size), "%.9f", value / scale);
    if (written < 0 || written >= size)
        return written;
    int end = written;
    while (end > 0 && buffer[end - 1] == '0')
        --end;
    if (end > 0 && buffer[end - 1] == '.')
        --end;
    buffer[end] = '\0';
    return end;
}

// The default locator prunes only once; long engineering labels can still overlap.
void frequencyTickLocator(ImPlotTicker &ticker, const ImPlotRange &range, float pixels,
                          bool vertical, ImPlotFormatter formatter, void *formatter_data) {
    ImPlot::Locator_Default(ticker, range, pixels, vertical, formatter, formatter_data);
    float last_right = -FLT_MAX;
    for (ImPlotTick &tick : ticker.Ticks) {
        if (!tick.ShowLabel || tick.TextOffset < 0)
            continue;
        const float center = static_cast<float>((tick.PlotPos - range.Min) / range.Size()) * pixels;
        const float left = center - tick.LabelSize.x * 0.5f;
        if (left < last_right + ImGui::GetStyle().ItemSpacing.x) {
            tick.ShowLabel = false;
        } else {
            last_right = center + tick.LabelSize.x * 0.5f;
        }
    }
}

std::optional<double> stageParamNumber(const RfBudgetStage &stage, const char *key) {
    const auto it = stage.params.find(key);
    if (it == stage.params.end() || !it->is_number())
        return std::nullopt;
    return it->get<double>();
}

// The mixer block's one-line settings summary.
std::string mixerSummary(const RfBudgetStage &stage) {
    std::string text;
    const auto append = [&text](const std::string &part) {
        text += (text.empty() ? "" : " | ") + part;
    };
    if (const auto lo = stageParamNumber(stage, "lo_freq_Hz"))
        append("LO " + formatFrequencyShort(*lo));
    if (const auto side = stageParamNumber(stage, "sideband"))
        append(*side >= 0.5 ? "LO side: high" : "LO side: low");
    if (const auto irr = stageParamNumber(stage, "image_rejection_dB"))
        append("IRR " + std::to_string(static_cast<int>(std::lround(*irr))) + " dB");
    if (stage.params.contains("spur_mode") && stage.params["spur_mode"].is_boolean()) {
        if (stage.params["spur_mode"].get<bool>()) {
            std::string spur = "Spurs on";
            if (const auto order = stageParamNumber(stage, "spur_order_limit"))
                spur += " (order " + std::to_string(static_cast<int>(std::lround(*order))) + ")";
            append(spur);
        } else {
            append("Spurs off");
        }
    }
    if (const auto iso = stageParamNumber(stage, "lo_if_isolation_dB"); iso && *iso < 200.0)
        append("LO-IF iso " + std::to_string(static_cast<int>(std::lround(*iso))) + " dB");
    if (const auto iso = stageParamNumber(stage, "rf_if_isolation_dB"); iso && *iso < 200.0)
        append("RF-IF iso " + std::to_string(static_cast<int>(std::lround(*iso))) + " dB");
    if (const auto iip3 = stageParamNumber(stage, "iip3_dBm"))
        append("IIP3 " + std::to_string(static_cast<int>(std::lround(*iip3))) + " dBm");
    return text.empty() ? "Mixer settings in Params..." : text;
}

int stagePlane(const RfBudget &budget, std::size_t index) {
    int plane = 0;
    for (std::size_t i = 0; i < index && i < budget.stages.size(); ++i) {
        if (budget.stages[i].type == "mixer")
            ++plane;
    }
    return plane;
}

// A mode combo entry says whether the mode has a budget record, so the difference between
// "no overrides" and "not budgeted" is visible before opening the Requirements view.
std::string modeLabel(const ReceiverRequirementsSet &requirements, const RfBudget &budget,
                      std::size_t index) {
    const bool budgeted = findRfBudgetModeRecord(budget, requirements.modes[index].id) != nullptr;
    return rf_view_ui::modeLabel(requirements.modes[index].name, budgeted);
}

std::optional<RfBudgetFeed> feedFromOption(int option, const RfBudget &budget,
                                           std::size_t self_index) {
    if (option == 0)
        return std::nullopt;
    if (option == 1)
        return RfBudgetFeed{std::nullopt, 0};
    int cursor = 2;
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (i == self_index)
            continue;
        const RfBudgetStageType *info = stageTypeInfo(budget.stages[i].type);
        const int outputs = info ? info->outputs : 0;
        for (int port = 0; port < outputs; ++port) {
            if (cursor++ == option)
                return RfBudgetFeed{budget.stages[i].name, port};
        }
    }
    return std::nullopt;
}

std::vector<std::string> feedOptions(const RfBudget &budget, std::size_t self_index) {
    std::vector<std::string> options{"Unfed", "Budget input"};
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (i == self_index)
            continue;
        const RfBudgetStageType *info = stageTypeInfo(budget.stages[i].type);
        const int outputs = info ? info->outputs : 0;
        for (int port = 0; port < outputs; ++port) {
            options.push_back(budget.stages[i].name + " out " + std::to_string(port));
        }
    }
    return options;
}

int feedOptionIndex(const RfBudget &budget, std::size_t self_index,
                    const std::optional<RfBudgetFeed> &feed) {
    if (!feed)
        return 0;
    if (!feed->stage)
        return 1;
    int cursor = 2;
    for (std::size_t i = 0; i < budget.stages.size(); ++i) {
        if (i == self_index)
            continue;
        const RfBudgetStageType *info = stageTypeInfo(budget.stages[i].type);
        const int outputs = info ? info->outputs : 0;
        for (int port = 0; port < outputs; ++port) {
            if (budget.stages[i].name == *feed->stage && port == feed->port)
                return cursor;
            ++cursor;
        }
    }
    return 0;
}

// {x0, y0, x1, y1} of the last submitted item, for the recorded test rects.
void recordRect(float out[4]) {
    out[0] = ImGui::GetItemRectMin().x;
    out[1] = ImGui::GetItemRectMin().y;
    out[2] = ImGui::GetItemRectMax().x;
    out[3] = ImGui::GetItemRectMax().y;
}

// The height of a ScrollX table with `rows` body rows under its header. A ScrollX table given no
// height fills the rest of its window (ImGui sizes the scroll child to the available space), which
// pushes everything below it off the panel. Each row is one text line plus the cell padding; a
// horizontal scrollbar is reserved for columns that overflow.
float scrollTableHeight(int rows) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float row_height = ImGui::GetTextLineHeight() + 2.0f * style.CellPadding.y;
    return row_height * static_cast<float>(rows + 1) + style.ScrollbarSize;
}

// The sweep plots' height bounds: 40% of the space the Sweep section has, clamped so a plot is
// never a sliver and never eats the panel.
constexpr float kSweepPlotMinHeight = 120.0f;
constexpr float kSweepPlotMaxHeight = 240.0f;
// Two plots sit side by side from this content width up; narrower docks stack them.
constexpr float kSweepSideBySideWidth = 760.0f;
// The worst-case table keeps at least a header and this many rows when the sweep's reservation
// would take more of the panel than that.
constexpr int kBandSummaryMinRows = 3;

// The height the Sweep section needs between the worst-case table and the panel's content edge:
// the item spacing after the table, the "Gain ripple over the band" line the table draws under
// itself, the spacing to the "Sweep" separator line with its own spacing, and the plots at their
// minimum height — two stacked, or one row (plus its cell padding) when they sit side by side.
// Reserving this before the table is drawn keeps the plots inside the panel whatever the stage
// count.
float sweepReserveHeight(bool stacked) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float spacing = style.ItemSpacing.y;
    const float separator =
        std::max(ImGui::CalcTextSize("Sweep").y + 2.0f * style.SeparatorTextPadding.y,
                 style.SeparatorTextBorderSize);
    const float ripple_line = ImGui::GetTextLineHeight();
    const float plots = stacked ? 2.0f * kSweepPlotMinHeight + spacing
                                : kSweepPlotMinHeight + 2.0f * style.CellPadding.y;
    return 3.0f * spacing + ripple_line + separator + plots;
}

// `text` clipped to `max_width` with a trailing "..."; the tooltip keeps the
// full name readable.
std::string elidedText(const std::string &text, float max_width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= max_width)
        return text;
    std::string out = text;
    while (!out.empty() && ImGui::CalcTextSize((out + "...").c_str()).x > max_width)
        out.pop_back();
    // Back up past UTF-8 continuation bytes, so the elided name never ends
    // inside a multi-byte sequence.
    while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80)
        out.pop_back();
    return out.empty() ? "..." : out + "...";
}

// The source combo's width: its widest label plus the frame padding on both sides and the
// arrow. Sized from the labels, so "Idealized" is not cut and the width holds when the value
// changes to "Library".
float sourceComboWidth() {
    const float widest =
        std::max(ImGui::CalcTextSize("Idealized").x, ImGui::CalcTextSize("Library").x);
    return widest + 2.0f * ImGui::GetStyle().FramePadding.x + ImGui::GetFrameHeight();
}

// A combo's preview text, elided to the combo's `combo_width` like a block name. The frame padding
// and the arrow take their share; `suffix` (a port number) stays whole, and the name before it is
// elided.
std::string comboPreview(const std::string &name, const std::string &suffix, float combo_width) {
    const float text_width =
        combo_width - 2.0f * ImGui::GetStyle().FramePadding.x - ImGui::GetFrameHeight();
    return elidedText(name, text_width - ImGui::CalcTextSize(suffix.c_str()).x) + suffix;
}

// The full text of an elided combo preview, as a tooltip while the combo is hovered (the block
// names carry the same tooltip).
void elidedPreviewTooltip(const std::string &shown, const std::string &full) {
    if (shown != full && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", full.c_str());
}

// One cascade cell. A NaN point is blank and carries a reason; an infinity is a real value
// (no transmission, linear OIP3, infinite headroom) and carries its reason too.
void drawSeriesCell(const RfBudgetSeries &series, std::size_t point,
                    const RfBudgetReasonTable &reasons) {
    if (point >= series.values.size()) {
        ImGui::TextDisabled("-");
        return;
    }
    const double value = series.values[point];
    const std::uint16_t reason_index = point < series.reasons.size() ? series.reasons[point] : 0;
    const std::string &reason = reasons.at(reason_index);
    if (std::isnan(value)) {
        ImGui::TextDisabled("-");
    } else {
        char text[32];
        rf_view_ui::formatSeriesValue(value, text, sizeof(text));
        ImGui::TextUnformatted(text);
    }
    if (!reason.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", reason.c_str());
}

std::string zoneLabel(double value) {
    if (!std::isfinite(value))
        return "-";
    const long zone = std::lround(value);
    if (zone < 0)
        return "-Z" + std::to_string(-zone);
    return "Z" + std::to_string(zone);
}

// ADC Nyquist zone per point ("Z3", "-Z2", or "-" for a non-ADC/blank point).
void drawZoneCell(const RfBudgetSeries &series, std::size_t point,
                  const RfBudgetReasonTable &reasons) {
    if (point >= series.values.size() || std::isnan(series.values[point])) {
        ImGui::TextDisabled("-");
        return;
    }
    ImGui::TextUnformatted(zoneLabel(series.values[point]).c_str());
    const std::uint16_t reason_index = point < series.reasons.size() ? series.reasons[point] : 0;
    const std::string &reason = reasons.at(reason_index);
    if (!reason.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", reason.c_str());
}

void drawZoneRangeCell(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons,
                       const std::vector<double> &frequencies, double low_Hz, double high_Hz) {
    double low = 0.0;
    double high = 0.0;
    std::size_t high_index = 0;
    bool any = false;
    const std::size_t count = std::min(series.values.size(), frequencies.size());
    for (std::size_t index = 0; index < count; ++index) {
        const double frequency = frequencies[index];
        if (!std::isfinite(frequency) || frequency < low_Hz || frequency > high_Hz)
            continue;
        const double value = series.values[index];
        if (std::isnan(value))
            continue;
        if (!any) {
            low = high = value;
            high_index = index;
            any = true;
            continue;
        }
        low = std::min(low, value);
        if (value > high) {
            high = value;
            high_index = index;
        }
    }
    if (!any) {
        ImGui::TextDisabled("-");
        return;
    }
    if (low == high)
        ImGui::TextUnformatted(zoneLabel(low).c_str());
    else
        ImGui::Text("%s to %s", zoneLabel(low).c_str(), zoneLabel(high).c_str());
    const std::uint16_t reason_index =
        high_index < series.reasons.size() ? series.reasons[high_index] : 0;
    const std::string &reason = reasons.at(reason_index);
    if (!reason.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", reason.c_str());
}

// The same cell over the whole band: "low to high" of the finite in-band points, blank when
// none. Out-of-band suppression samples are not part of the in-band worst case.
void drawSeriesRangeCell(const RfBudgetSeries &series, const RfBudgetReasonTable &reasons,
                         const std::vector<double> &frequencies, double low_Hz, double high_Hz) {
    double low = 0.0;
    double high = 0.0;
    std::size_t high_index = 0;
    bool any = false;
    const std::size_t count = std::min(series.values.size(), frequencies.size());
    for (std::size_t index = 0; index < count; ++index) {
        const double frequency = frequencies[index];
        if (!std::isfinite(frequency) || frequency < low_Hz || frequency > high_Hz)
            continue;
        const double value = series.values[index];
        if (std::isnan(value))
            continue;
        if (!any) {
            low = high = value;
            high_index = index;
            any = true;
            continue;
        }
        if (value < low)
            low = value;
        if (value > high) {
            high = value;
            high_index = index;
        }
    }
    if (!any) {
        ImGui::TextDisabled("-");
        return;
    }
    char low_text[32];
    char high_text[32];
    rf_view_ui::formatSeriesValue(low, low_text, sizeof(low_text));
    rf_view_ui::formatSeriesValue(high, high_text, sizeof(high_text));
    if (low == high)
        ImGui::TextUnformatted(low_text);
    else
        ImGui::Text("%s to %s", low_text, high_text);
    const std::uint16_t reason_index =
        high_index < series.reasons.size() ? series.reasons[high_index] : 0;
    const std::string &reason = reasons.at(reason_index);
    if (!reason.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", reason.c_str());
}

// Match the sample used by the verdict, never a merely nearby in-band point.
std::optional<std::size_t> failurePoint(const RfBudgetCascade &cascade,
                                        const RfBudgetFailure &failure,
                                        const ReceiverRequirementsConfig *config) {
    const bool oob = failure.metric == "Out-of-band suppression";
    std::optional<std::size_t> result;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < cascade.frequencies_Hz.size(); ++i) {
        const double frequency = cascade.frequencies_Hz[i];
        if (!std::isfinite(frequency) || !std::isfinite(failure.worst_frequency_Hz))
            continue;
        if (!oob &&
            (!config || frequency < config->band_start_Hz || frequency > config->band_stop_Hz))
            continue;
        const double distance = std::abs(frequency - failure.worst_frequency_Hz);
        if ((oob ? distance <= 1.0 : distance == 0.0) && distance < best) {
            result = i;
            best = distance;
        }
    }
    return result;
}

} // namespace

void RfBudgetWidget::markChanged() {
    m_mismatch_dirty = true;
    if (onChange)
        onChange();
}

void RfBudgetWidget::openRenameStage(std::size_t index, const RfBudget &budget) {
    if (index >= budget.stages.size())
        return;
    m_modal = Modal::RenameStage;
    m_modal_stage = index;
    std::snprintf(m_name_buffer.data(), m_name_buffer.size(), "%s",
                  budget.stages[index].name.c_str());
    m_error.clear();
}

void RfBudgetWidget::openRenameOutput(std::size_t index, const RfBudget &budget) {
    if (index >= budget.outputs.size())
        return;
    m_modal = Modal::RenameOutput;
    m_modal_output = index;
    std::snprintf(m_name_buffer.data(), m_name_buffer.size(), "%s",
                  budget.outputs[index].name.c_str());
    m_error.clear();
}

void RfBudgetWidget::draw(const char *title, bool *p_open, RfBudget &budget,
                          const ReceiverRequirementsSet &requirements,
                          const ComponentLibrary &library, const RfBudgetEvaluation &evaluation) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    // The Budget view opens on the receiver mode selected in the Requirements view, and follows
    // that selection. Choosing another mode here edits that mode's record without changing the
    // Requirements view's selection.
    const std::size_t selected =
        requirements.selected < requirements.modes.size() ? requirements.selected : 0;
    if (!m_initialized) {
        m_override_mode = selected;
        m_cascade_mode = selected;
        m_initialized = true;
    } else if (requirements.selected != m_last_requirements_selected) {
        m_override_mode = selected;
        m_cascade_mode = selected;
        m_override_stage = 0;
        m_override_key = 0;
        m_restore_context = true;
        m_jump_failure.reset();
    }
    m_last_requirements_selected = requirements.selected;

    m_item_rects = ItemRects{}; // the last draw's rects only, for the headless tests
    drawToolbar(budget);
    drawStatus(budget, evaluation);
    drawSignalChain(budget, requirements, library);
    drawOverrides(budget, requirements);
    if (m_analysis_mode == AnalysisMode::PowerBudget) {
        if (!budget.stages.empty())
            drawBlockers(budget);
        drawCascade(budget, requirements, evaluation);
    } else {
        drawMismatchAnalysis(budget, requirements, library, evaluation);
    }
    drawModals(budget);
    ImGui::End();
}

void RfBudgetWidget::drawToolbar(RfBudget &budget) {
    if (ImGui::Button("Add Stage")) {
        std::string error;
        if (addRfBudgetStage(budget, "amplifier", error)) {
            m_error.clear();
            markChanged();
        } else {
            m_error = std::move(error);
        }
    }
    recordRect(m_item_rects.add_stage);
    ImGui::SameLine();
    ImGui::BeginDisabled(budget.stages.empty());
    if (ImGui::Button("Add Output")) {
        std::string error;
        if (addRfBudgetOutput(budget, 0, 0, error)) {
            m_error.clear();
            markChanged();
        } else {
            m_error = std::move(error);
        }
    }
    recordRect(m_item_rects.add_output);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        m_mismatch_dirty = true;
        if (onRefresh)
            onRefresh();
    }
    ImGui::SameLine();
    int points = budget.point_count;
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt("Points", &points)) {
        points = std::clamp(points, kMinRfBudgetPoints, kMaxRfBudgetPoints);
        if (points != budget.point_count) {
            budget.point_count = points;
            markChanged();
        }
    }
    ImGui::SetNextItemWidth(230.0f);
    const char *analysis_preview =
        m_analysis_mode == AnalysisMode::PowerBudget ? "Power budget" : "S-parameter mismatch";
    if (ImGui::BeginCombo("Analysis##budget_analysis_mode", analysis_preview)) {
        if (ImGui::Selectable("Power budget", m_analysis_mode == AnalysisMode::PowerBudget) &&
            m_analysis_mode != AnalysisMode::PowerBudget) {
            m_analysis_mode = AnalysisMode::PowerBudget;
            m_error.clear();
        }
        if (ImGui::Selectable("S-parameter mismatch", m_analysis_mode == AnalysisMode::Mismatch) &&
            m_analysis_mode != AnalysisMode::Mismatch) {
            m_analysis_mode = AnalysisMode::Mismatch;
            m_mismatch_dirty = true;
            m_error.clear();
        }
        ImGui::EndCombo();
    }
    recordRect(m_item_rects.analysis_mode_combo);
    // A refusal takes its own line below the toolbar: it is a sentence, so it wraps rather than
    // clipping at the window edge. Nothing below the toolbar was under the pointer when the
    // refusal was produced.
    if (!m_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s", m_error.c_str());
        ImGui::PopStyleColor();
    }
}

void RfBudgetWidget::drawStatus(RfBudget &budget, const RfBudgetEvaluation &evaluation) {
    // A retained invalid marker is a decoded shape failure with no table behind it. Show it
    // before the empty hint and offer the only way out: discard the marker.
    if (!budget.invalid_reason.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s", budget.invalid_reason.c_str());
        ImGui::PopStyleColor();
        if (ui::dangerButton("Discard invalid budget")) {
            budget = RfBudget{};
            m_error.clear();
            markChanged();
        }
        return;
    }
    // An empty budget is not an error: a fresh project opens the view with the hint below.
    if (budget.empty()) {
        rf_view_ui::hint("No stages yet. Add a stage to describe the chain, then add an output "
                         "and budget a requirement mode.");
        return;
    }
    if (auto reason = validateRfBudget(budget)) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s", reason->c_str());
        ImGui::PopStyleColor();
        return;
    }
    if (!evaluation.not_evaluated_reason.empty()) {
        rf_view_ui::hint(evaluation.not_evaluated_reason.c_str());
    } else {
        ImGui::TextDisabled("%zu stage(s), %zu output(s), %zu mode(s) evaluated",
                            budget.stages.size(), budget.outputs.size(), evaluation.modes.size());
    }
    if (!evaluation.orphaned_mode_ids.empty())
        ImGui::TextColored(rf_view_ui::warnColor(),
                           "%zu budget record(s) name a mode that no longer exists.",
                           evaluation.orphaned_mode_ids.size());
}

void RfBudgetWidget::drawSignalChain(RfBudget &budget, const ReceiverRequirementsSet &requirements,
                                     const ComponentLibrary &library) {
    rf_view_ui::sectionHeader("Signal chain");
    if (budget.stages.empty()) {
        rf_view_ui::hint("Add Stage appends an amplifier block. Give it a name you recognize, "
                         "choose its type and source, and feed it from the budget input or "
                         "another stage.");
        return;
    }
    m_item_rects.stages.assign(budget.stages.size(), StageRects{});

    // Blocks follow table order, not necessarily wiring order. Feed controls name connections.
    // Fixed widths let a narrow dock scroll horizontally without reflowing the blocks.
    if (!ImGui::BeginChild("budget_chain", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f),
                           ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::EndChild();
        return;
    }

    // Budget input block: the comb source every feed can select.
    if (ImGui::BeginChild("budget_chain_input", ImVec2(kInputBlockWidth, 0.0f),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted("Budget input");
        ImGui::TextDisabled("comb at -30 dBm over the band");
    }
    ImGui::EndChild();
    recordRect(m_item_rects.input_block);

    for (std::size_t index = 0; index < budget.stages.size(); ++index) {
        ImGui::SameLine();
        drawStageBlock(budget, requirements, library, index);
    }
    ImGui::SameLine();
    drawOutputsBlock(budget);

    m_item_rects.chain_scroll_max_x = ImGui::GetScrollMaxX();
    ImGui::EndChild();
}

void RfBudgetWidget::drawStageBlock(RfBudget &budget, const ReceiverRequirementsSet &requirements,
                                    const ComponentLibrary &library, std::size_t index) {
    RfBudgetStage &stage = budget.stages[index];
    StageRects &rects = m_item_rects.stages[index];
    ImGui::PushID(static_cast<int>(index));

    const std::string child_name = "budget_stage_" + std::to_string(index);
    if (ImGui::BeginChild(child_name.c_str(), ImVec2(kStageBlockWidth, 0.0f),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders)) {
        // Name, elided to the block; the tooltip carries the full name.
        const std::string shown = elidedText(stage.name, ImGui::GetContentRegionAvail().x);
        ImGui::TextUnformatted(shown.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", stage.name.c_str());

        // The frequency plane this block reads; a mixer starts the next one.
        const int plane = stagePlane(budget, index);
        if (stage.type == "mixer")
            ImGui::TextDisabled("%s -> %s", planeName(plane).c_str(), planeName(plane + 1).c_str());
        else
            ImGui::TextDisabled("%s", planeName(plane).c_str());

        // Type.
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##type", stageTypeLabel(stage.type).c_str())) {
            for (const RfBudgetStageType &type : rfBudgetStageTypes()) {
                const bool selected = type.type == stage.type;
                if (ImGui::Selectable(stageTypeLabel(type.type).c_str(), selected) && !selected) {
                    auto losses = typeChangeLosses(budget, requirements, index, type);
                    if (losses.empty()) {
                        setRfBudgetStageType(budget, index, type.type);
                        m_error.clear();
                        markChanged();
                    } else {
                        m_type_budget = budget;
                        m_type_stage_name = stage.name;
                        m_type_target = type.type;
                        m_type_losses = std::move(losses);
                        m_type_open_request = true;
                        m_modal = Modal::ChangeType;
                    }
                }
            }
            ImGui::EndCombo();
        }
        recordRect(rects.type_combo);

        // Source, then the part picker (library) or the idealized params editor.
        const char *source_preview =
            stage.source == RfBudgetStageSource::Library ? "Library" : "Idealized";
        ImGui::SetNextItemWidth(sourceComboWidth());
        if (ImGui::BeginCombo("##source", source_preview)) {
            if (ImGui::Selectable("Idealized", stage.source == RfBudgetStageSource::Idealized)) {
                if (stage.source != RfBudgetStageSource::Idealized) {
                    stage.source = RfBudgetStageSource::Idealized;
                    stage.part_number.clear();
                    markChanged();
                }
            }
            if (ImGui::Selectable("Library", stage.source == RfBudgetStageSource::Library)) {
                if (stage.source != RfBudgetStageSource::Library) {
                    stage.source = RfBudgetStageSource::Library;
                    stage.params = nlohmann::ordered_json::object();
                    markChanged();
                }
            }
            ImGui::EndCombo();
        }
        recordRect(rects.source_combo);
        if (stage.source == RfBudgetStageSource::Library) {
            const auto parts = library.byType(stage.type);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const std::string part_full =
                stage.part_number.empty() ? "(choose part)" : stage.part_number;
            const std::string part_preview =
                comboPreview(part_full, "", ImGui::GetContentRegionAvail().x);
            const bool part_open = ImGui::BeginCombo("##part", part_preview.c_str());
            elidedPreviewTooltip(part_preview, part_full);
            if (part_open) {
                for (const auto &group : library.parts()) {
                    const auto *part = group.definitions.front();
                    if (part->type != stage.type)
                        continue;
                    const bool selected = partNumberMatches(part->part_number, stage.part_number);
                    if (ImGui::Selectable(part->part_number.c_str(), selected) && !selected) {
                        stage.part_number = part->part_number;
                        markChanged();
                    }
                }
                ImGui::EndCombo();
            }
            recordRect(rects.part_combo);
            rects.part_preview = part_preview;
            if (parts.empty())
                ImGui::TextDisabled("No %s parts in the library.",
                                    stageTypeLabel(stage.type).c_str());
            else if (!stage.part_number.empty()) {
                const auto matches = library.highestRankedMatches(stage.type, stage.part_number);
                const DataFileRef *sparam =
                    matches.size() == 1 ? sparamDataFile(*matches.front()) : nullptr;
                if (sparam && sparam->info.loaded) {
                    const TouchstoneFileInfo &info = sparam->info;
                    const std::string coverage =
                        "S-param " +
                        touchstoneBandText(info.frequency_min_Hz, info.frequency_max_Hz);
                    ImGui::TextDisabled(
                        "%s", elidedText(coverage, ImGui::GetContentRegionAvail().x).c_str());
                    if (ImGui::IsItemHovered()) {
                        std::string tooltip = std::string(touchstoneOriginLabel(info.origin)) +
                                              "\n" + touchstoneCoverageText(info);
                        const std::string header = touchstoneHeaderText(info.header);
                        if (!header.empty())
                            tooltip += "\n" + header;
                        ImGui::SetTooltip("%s", tooltip.c_str());
                    }
                }
            }
            // A library mixer still edits its mixer settings (IRR, LO side, spurs, leakage,
            // IIP3); LO, conversion gain, and NF come from the part.
            if (stage.type == "mixer") {
                if (ImGui::Button("Params...", ImVec2(-FLT_MIN, 0.0f))) {
                    m_modal = Modal::StageParams;
                    m_modal_stage = index;
                    m_error.clear();
                }
                recordRect(rects.params_button);
            }
        } else {
            ImGui::SameLine();
            if (ImGui::Button("Params...", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f))) {
                m_modal = Modal::StageParams;
                m_modal_stage = index;
                m_error.clear();
            }
            recordRect(rects.params_button);
        }

        // One feed combo per input port: unfed, the budget input, or another
        // stage's output. The unfed preview is a warning, since an unfed stage
        // never reaches the cascade.
        for (std::size_t port = 0; port < stage.inputs.size(); ++port) {
            ImGui::PushID(static_cast<int>(port));
            ImGui::TextDisabled("in %zu", port);
            ImGui::SameLine();
            const std::optional<RfBudgetFeed> &feed = stage.inputs[port];
            std::string shown_name = "Unfed";
            std::string suffix;
            if (feed && !feed->stage)
                shown_name = "Budget input";
            else if (feed) {
                shown_name = *feed->stage;
                suffix = " out " + std::to_string(feed->port);
            }
            const std::string full = shown_name + suffix;
            const std::string preview =
                comboPreview(shown_name, suffix, ImGui::GetContentRegionAvail().x);
            // The unfed preview is drawn as a warning; the color is popped right after the
            // preview is drawn, so the popup's items keep the normal color and the style
            // stack stays balanced whichever way the combo call went (the same
            // push-around-BeginCombo pattern the imgui demo uses).
            ImGui::PushStyleColor(ImGuiCol_Text, feed ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                      : rf_view_ui::warnColor());
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool feed_open = ImGui::BeginCombo("##feed", preview.c_str());
            ImGui::PopStyleColor();
            elidedPreviewTooltip(preview, full);
            if (feed_open) {
                const auto options = feedOptions(budget, index);
                const int current = feedOptionIndex(budget, index, feed);
                for (std::size_t option = 0; option < options.size(); ++option) {
                    const bool selected = static_cast<int>(option) == current;
                    if (ImGui::Selectable(options[option].c_str(), selected) && !selected) {
                        stage.inputs[port] =
                            feedFromOption(static_cast<int>(option), budget, index);
                        markChanged();
                    }
                }
                ImGui::EndCombo();
            }
            recordRect(rects.feed_combo[port < 2 ? port : 1]);
            rects.feed_preview[port < 2 ? port : 1] = preview;
            if (!feed)
                rects.feed_unfed[port < 2 ? port : 1] = true;
            ImGui::PopID();
        }

        if (stage.type == "mixer")
            ImGui::TextDisabled("%s", mixerSummary(stage).c_str());

        if (ImGui::SmallButton("Rename..."))
            openRenameStage(index, budget);
        recordRect(rects.rename_button);
        ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
        if (ui::dangerSmallButton("Remove")) {
            // Removing a stage drops its feeds and outputs, so it asks first (drawModals).
            m_remove_stage_name = stage.name;
            m_modal = Modal::RemoveStage;
            m_remove_stage_open_request = true;
        }
        recordRect(rects.remove_button);
    }
    ImGui::EndChild();
    recordRect(rects.block);
    ImGui::PopID();
}

void RfBudgetWidget::drawOutputsBlock(RfBudget &budget) {
    // A block scrolled out of the visible strip is culled (BeginChild returns
    // false); its rect is still recorded, so the chain layout stays readable
    // from the recorded rects at any dock width.
    if (ImGui::BeginChild("budget_chain_outputs", ImVec2(kOutputBlockWidth, 0.0f),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted("Outputs");
        if (budget.outputs.empty()) {
            rf_view_ui::hint("Add Output names a stage port the cascade ends at.");
        }
        for (std::size_t index = 0; index < budget.outputs.size(); ++index) {
            RfBudgetOutput &output = budget.outputs[index];
            ImGui::PushID(static_cast<int>(index));
            if (index > 0)
                ImGui::Spacing();

            const std::string shown = elidedText(output.name, ImGui::GetContentRegionAvail().x);
            ImGui::TextUnformatted(shown.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", output.name.c_str());

            ImGui::SetNextItemWidth(-FLT_MIN);
            const char *stage_preview =
                output.stage.empty() ? "(choose stage)" : output.stage.c_str();
            if (ImGui::BeginCombo("##stage", stage_preview)) {
                for (const RfBudgetStage &stage : budget.stages) {
                    const bool selected = stage.name == output.stage;
                    if (ImGui::Selectable(stage.name.c_str(), selected) && !selected) {
                        output.stage = stage.name;
                        markChanged();
                    }
                }
                ImGui::EndCombo();
            }

            const RfBudgetStage *stage = nullptr;
            for (const RfBudgetStage &candidate : budget.stages) {
                if (candidate.name == output.stage) {
                    stage = &candidate;
                    break;
                }
            }
            const RfBudgetStageType *info = stage ? stageTypeInfo(stage->type) : nullptr;
            const int ports = info ? info->outputs : 0;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##port", std::to_string(output.port).c_str())) {
                for (int port = 0; port < ports; ++port) {
                    const bool selected = port == output.port;
                    if (ImGui::Selectable(std::to_string(port).c_str(), selected) && !selected) {
                        output.port = port;
                        markChanged();
                    }
                }
                ImGui::EndCombo();
            }

            if (ImGui::SmallButton("Rename..."))
                openRenameOutput(index, budget);
            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
            if (ui::dangerSmallButton("Remove")) {
                if (removeRfBudgetOutput(budget, index)) {
                    markChanged();
                    ImGui::PopID();
                    break;
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    recordRect(m_item_rects.outputs_block);
}

void RfBudgetWidget::drawOverrides(RfBudget &budget, const ReceiverRequirementsSet &requirements) {
    rf_view_ui::sectionHeader("Mode overrides");
    if (requirements.modes.empty()) {
        rf_view_ui::hint("No requirement modes. Add a mode in Receiver Requirements first.");
        return;
    }
    m_override_mode = std::min(m_override_mode, requirements.modes.size() - 1);
    ImGui::SetNextItemWidth(240.0f);
    m_override_mode_labels.clear();
    for (std::size_t index = 0; index < requirements.modes.size(); ++index)
        m_override_mode_labels.push_back(modeLabel(requirements, budget, index));
    const std::string &override_preview = m_override_mode_labels[m_override_mode];
    if (ImGui::BeginCombo("Override mode##override_mode", override_preview.c_str())) {
        for (std::size_t index = 0; index < requirements.modes.size(); ++index) {
            ImGui::PushID(static_cast<int>(index));
            const bool selected = index == m_override_mode;
            const std::string label = m_override_mode_labels[index];
            if (ImGui::Selectable(label.c_str(), selected) && !selected) {
                m_override_mode = index;
                m_override_stage = 0;
                m_override_key = 0;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    const std::uint32_t mode_id = requirements.modes[m_override_mode].id;
    RfBudgetModeRecord *record = findRfBudgetModeRecord(budget, mode_id);
    bool clear_record = false;
    if (record) {
        rf_view_ui::tag("Budgeted", rf_view_ui::passColor(), true);
        ImGui::SameLine();
        ImGui::BeginDisabled(!record->overrides.empty());
        if (ui::dangerButton("Clear budget record"))
            clear_record = true;
        ImGui::EndDisabled();
        if (!record->overrides.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Remove the overrides first.");
    } else {
        rf_view_ui::tag("Not budgeted", rf_view_ui::warnColor(), true);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A mode is budgeted only after it has a record.");
        ImGui::SameLine();
        if (ImGui::Button("Budget this mode")) {
            record = &ensureRfBudgetModeRecord(budget, mode_id);
            markChanged();
        }
    }
    if (clear_record) {
        eraseRfBudgetModeRecord(budget, mode_id);
        record = nullptr;
        markChanged();
    }
    int override_rows = 0;
    if (record) {
        for (const auto &[stage, overrides] : record->overrides) {
            (void)stage;
            override_rows += static_cast<int>(overrides.size());
        }
    }
    const ImGuiStyle &style = ImGui::GetStyle();
    const float override_table_height =
        ImGui::GetTextLineHeight() + 2.0f * style.CellPadding.y +
        override_rows * (ImGui::GetFrameHeight() + 2.0f * style.CellPadding.y) +
        style.ScrollbarSize;
    if (record && ImGui::BeginTable("budget_overrides", 4,
                                    ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
                                        ImGuiTableFlags_Resizable | ImGuiTableFlags_NoSavedSettings,
                                    ImVec2(0.0f, override_table_height))) {
        ImGui::TableSetupColumn("Stage", ImGuiTableColumnFlags_WidthFixed, 120.0f);
        ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed,
                                std::max(140.0f, ImGui::GetFrameHeight() * 4.0f));
        ImGui::TableSetupColumn(
            "Actions", ImGuiTableColumnFlags_WidthFixed,
            std::max(90.0f, ImGui::CalcTextSize("Remove").x + 2.0f * style.FramePadding.x));
        ImGui::TableHeadersRow();

        std::optional<std::pair<std::string, std::string>> erase;
        for (auto &[stage_name, overrides] : record->overrides) {
            for (auto &[key, value] : overrides) {
                const std::string row_id = stage_name + "##" + key;
                ImGui::PushID(row_id.c_str());
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(stage_name.c_str());

                ImGui::TableNextColumn();
                const RfBudgetStage *stage = nullptr;
                for (const RfBudgetStage &candidate : budget.stages) {
                    if (candidate.name == stage_name) {
                        stage = &candidate;
                        break;
                    }
                }
                const ParameterField *field = stage ? findField(stage->type, key) : nullptr;
                ImGui::TextUnformatted(field ? field->label.c_str() : key.c_str());

                ImGui::TableNextColumn();
                if (field && field->kind == FieldKind::Bool) {
                    bool enabled = value >= 0.5;
                    if (ImGui::Checkbox("##bool", &enabled)) {
                        value = enabled ? 1.0 : 0.0;
                        markChanged();
                    }
                } else if (field && field->kind == FieldKind::Enum) {
                    const int current = static_cast<int>(value);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const char *preview =
                        current >= 0 &&
                                static_cast<std::size_t>(current) < field->enum_values.size()
                            ? field->enum_values[static_cast<std::size_t>(current)].c_str()
                            : "(index)";
                    if (ImGui::BeginCombo("##enum", preview)) {
                        for (std::size_t option = 0; option < field->enum_values.size(); ++option) {
                            const bool selected = static_cast<int>(option) == current;
                            if (ImGui::Selectable(field->enum_values[option].c_str(), selected) &&
                                !selected) {
                                value = static_cast<double>(option);
                                markChanged();
                            }
                        }
                        ImGui::EndCombo();
                    }
                } else {
                    double edited = value;
                    const std::string label = "##value";
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (utils::inputDouble(
                            label, edited, 0.1, 1.0, "%.6g",
                            field ? field->min : -std::numeric_limits<double>::infinity(),
                            field ? field->max : std::numeric_limits<double>::infinity())) {
                        value = edited;
                        markChanged();
                    }
                }
                recordRect(m_item_rects.override_value);

                ImGui::TableNextColumn();
                if (ui::dangerSmallButton("Remove"))
                    erase = std::make_pair(stage_name, key);
                recordRect(m_item_rects.override_remove);
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
        if (erase && eraseRfBudgetOverride(budget, mode_id, erase->first, erase->second))
            markChanged();
    }

    ImGui::Separator();
    if (budget.stages.empty()) {
        rf_view_ui::hint("Add a stage before overriding a setting.");
        return;
    }
    m_override_stage = std::min(m_override_stage, budget.stages.size() - 1);
    // Wrap each control when its frame and label no longer fit on the current line.
    const float override_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float override_combo_width =
        std::min(180.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("Setting").x -
                             ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(override_combo_width);
    if (ImGui::BeginCombo("Stage##override_stage", budget.stages[m_override_stage].name.c_str())) {
        for (std::size_t index = 0; index < budget.stages.size(); ++index) {
            const bool selected = index == m_override_stage;
            if (ImGui::Selectable(budget.stages[index].name.c_str(), selected) && !selected) {
                m_override_stage = index;
                m_override_key = 0;
            }
        }
        ImGui::EndCombo();
    }
    const auto fields = overrideFields(budget.stages[m_override_stage].type);
    const float setting_width = override_combo_width + ImGui::GetStyle().ItemInnerSpacing.x +
                                ImGui::CalcTextSize("Setting").x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + setting_width <=
        override_right)
        ImGui::SameLine();
    ImGui::BeginDisabled(fields.empty());
    m_override_key = fields.empty() ? 0 : std::min(m_override_key, fields.size() - 1);
    const char *key_preview =
        fields.empty() ? "(no numeric settings)" : fields[m_override_key]->label.c_str();
    ImGui::SetNextItemWidth(override_combo_width);
    if (ImGui::BeginCombo("Setting##override_key", key_preview)) {
        for (std::size_t index = 0; index < fields.size(); ++index) {
            const bool selected = index == m_override_key;
            if (ImGui::Selectable(fields[index]->label.c_str(), selected) && !selected)
                m_override_key = index;
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    const float button_width =
        ImGui::CalcTextSize("Add override").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + button_width <=
        override_right)
        ImGui::SameLine();
    bool already_overridden = false;
    if (record && !fields.empty()) {
        const auto stage_it = record->overrides.find(budget.stages[m_override_stage].name);
        already_overridden = stage_it != record->overrides.end() &&
                             stage_it->second.contains(fields[m_override_key]->key);
    }
    ImGui::BeginDisabled(fields.empty() || already_overridden);
    if (ImGui::Button("Add override")) {
        const ParameterField &field = *fields[m_override_key];
        double value = 0.0;
        if (paramsHas(budget.stages[m_override_stage], field.key)) {
            const auto &stored = budget.stages[m_override_stage].params[field.key];
            if (stored.is_number())
                value = stored.get<double>();
            else if (stored.is_boolean())
                value = stored.get<bool>() ? 1.0 : 0.0;
        }
        // An override the evaluator refuses is useless; the base param may be unset (0.0) or a
        // number outside the field's range.
        if (field.kind == FieldKind::Bool) {
            value = std::clamp(value, 0.0, 1.0);
        } else if (field.kind == FieldKind::Enum && !field.enum_values.empty()) {
            value = std::clamp(value, 0.0, static_cast<double>(field.enum_values.size() - 1));
        } else {
            value = std::clamp(value, field.min, field.max);
        }
        setRfBudgetOverride(budget, mode_id, budget.stages[m_override_stage].name, field.key,
                            value);
        markChanged();
    }
    recordRect(m_item_rects.override_add);
    ImGui::EndDisabled();
    if (already_overridden && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("This setting already has an override; edit its row above.");
}

void RfBudgetWidget::drawBlockers(RfBudget &budget) {
    rf_view_ui::sectionHeader("Phase-noise blockers");
    rf_view_ui::hint("Blockers for analytic LO reciprocal mixing at the budget input; offsets "
                     "are from the wanted channel.");
    if (ImGui::BeginTable("budget_blockers", 3,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Offset from wanted (Hz)");
        ImGui::TableSetupColumn("Level at input (dBm)");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        int remove_index = -1;
        for (std::size_t i = 0; i < budget.blockers.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::SetNextItemWidth(-1.0f);
            double offset = budget.blockers[i].offset_Hz;
            if (utils::inputFrequency("##budget_blocker_offset", offset, 100.0, 1000.0, "%.4g",
                                      1e-3, 1e12, 1.0)) {
                budget.blockers[i].offset_Hz = offset;
                markChanged();
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            double level = budget.blockers[i].level_dBm;
            if (utils::inputDouble("##budget_blocker_level", level, 1.0, 10.0, "%.2f", -300.0,
                                   100.0)) {
                budget.blockers[i].level_dBm = level;
                markChanged();
            }
            ImGui::TableSetColumnIndex(2);
            if (ImGui::SmallButton("Remove"))
                remove_index = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove_index >= 0) {
            budget.blockers.erase(budget.blockers.begin() + remove_index);
            markChanged();
        }
    }
    const bool can_add = budget.blockers.size() < kMaxRfBudgetBlockers;
    if (!can_add)
        ImGui::BeginDisabled();
    if (ImGui::SmallButton("Add blocker") && can_add) {
        budget.blockers.push_back({1e6, -20.0});
        markChanged();
    }
    recordRect(m_item_rects.add_blocker);
    if (!can_add)
        ImGui::EndDisabled();
}

void RfBudgetWidget::drawCascade(const RfBudget &budget,
                                 const ReceiverRequirementsSet &requirements,
                                 const RfBudgetEvaluation &evaluation) {
    rf_view_ui::sectionHeader("Cascade");
    m_cascade_conditions.clear();
    if (requirements.modes.empty()) {
        rf_view_ui::hint("No requirement modes.");
        return;
    }
    // Both cascade selectors share one line only when they fit: a narrower dock wraps the output
    // selector onto its own row instead of overflowing the line and growing a window scrollbar.
    // A combo's label is drawn past its frame, so each selector's width is its combo, the inner
    // spacing, and the measured label; the line is both selectors plus the item spacing between.
    const ImGuiStyle &style = ImGui::GetStyle();
    if (m_cascade_mode >= requirements.modes.size()) {
        m_cascade_mode = 0;
        m_restore_context = true;
        m_jump_failure.reset();
    }
    const float mode_selector_width =
        kCascadeModeComboWidth + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Cascade mode").x;
    const float output_selector_width =
        kCascadeOutputComboWidth + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Output").x;
    const float one_line_width = mode_selector_width + style.ItemSpacing.x + output_selector_width;
    const bool selectors_one_line = ImGui::GetContentRegionAvail().x >= one_line_width;
    ImGui::SetNextItemWidth(kCascadeModeComboWidth);
    const std::string cascade_preview = modeLabel(requirements, budget, m_cascade_mode);
    if (ImGui::BeginCombo("Cascade mode##cascade_mode", cascade_preview.c_str())) {
        for (std::size_t index = 0; index < requirements.modes.size(); ++index) {
            ImGui::PushID(static_cast<int>(index));
            const bool selected = index == m_cascade_mode;
            const std::string label = modeLabel(requirements, budget, index);
            if (ImGui::Selectable(label.c_str(), selected) && !selected) {
                m_cascade_mode = index;
                m_restore_context = true;
                m_jump_failure.reset();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    recordRect(m_item_rects.cascade_mode_combo);

    const RfBudgetModeResult *mode =
        findRfBudgetModeResult(evaluation, requirements.modes[m_cascade_mode].id);
    if (m_restore_context &&
        (!mode || mode->status != RfBudgetModeStatus::Budgeted || mode->cascades.empty())) {
        m_context_output.clear();
        m_context_frequency.reset();
        m_frequency_notice.clear();
        m_context_notice = "Previous output and frequency are unavailable in this mode.";
        m_restore_context = false;
        m_cascade_output = 0;
        m_cascade_point = 0;
    }
    if (!m_context_notice.empty() &&
        (!mode || mode->status != RfBudgetModeStatus::Budgeted || mode->cascades.empty())) {
        m_item_rects.cascade_context_notice = m_context_notice;
        rf_view_ui::hint(m_context_notice.c_str());
    }
    if (!mode) {
        rf_view_ui::hint("This mode has not been evaluated.");
        return;
    }
    if (mode->status == RfBudgetModeStatus::NotConfigured) {
        rf_view_ui::hint("The mode has no requirements. Set them in Receiver Requirements.");
        return;
    }
    if (mode->status == RfBudgetModeStatus::NotBudgeted) {
        const std::string hint =
            std::string(rf_view_ui::kNotBudgetedLead) + " Add a record in Mode overrides above.";
        rf_view_ui::hint(hint.c_str());
        return;
    }
    if (mode->cascades.empty()) {
        rf_view_ui::hint("No output is reached by this mode.");
    }

    for (const RfBudgetUnreachedOutput &unreached : mode->unreached) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s: %s", unreached.output.c_str(), unreached.reason.c_str());
        ImGui::PopStyleColor();
    }

    if (mode->cascades.empty())
        return;
    if (m_restore_context) {
        const auto found =
            std::find_if(mode->cascades.begin(), mode->cascades.end(),
                         [&](const RfBudgetCascade &c) { return c.output == m_context_output; });
        const bool output_found = !m_context_output.empty() && found != mode->cascades.end();
        m_cascade_output =
            output_found ? static_cast<std::size_t>(found - mode->cascades.begin()) : 0;
        m_context_notice =
            output_found ? "" : "Previous output unavailable; showing the first reached output.";
        const auto &frequencies = mode->cascades[m_cascade_output].frequencies_Hz;
        std::optional<std::size_t> nearest;
        double distance = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            if (!std::isfinite(frequencies[i]))
                continue;
            const double d =
                m_context_frequency ? std::abs(frequencies[i] - *m_context_frequency) : 0.0;
            if (!nearest || d < distance) {
                nearest = i;
                distance = d;
            }
        }
        m_cascade_point = nearest ? static_cast<int>(*nearest) : 0;
        m_frequency_notice = !nearest ? "No valid frequency is available."
                             : !m_context_frequency
                                 ? "Previous frequency unavailable; showing the first point."
                                 : "";
        m_restore_context = false;
    }
    m_cascade_output = std::min(m_cascade_output, mode->cascades.size() - 1);
    // One row for both cascade selectors when they fit; its own row otherwise.
    if (selectors_one_line)
        ImGui::SameLine();
    ImGui::SetNextItemWidth(kCascadeOutputComboWidth);
    if (ImGui::BeginCombo("Output##cascade_output",
                          mode->cascades[m_cascade_output].output.c_str())) {
        for (std::size_t index = 0; index < mode->cascades.size(); ++index) {
            const bool selected = index == m_cascade_output;
            if (ImGui::Selectable(mode->cascades[index].output.c_str(), selected) && !selected) {
                m_cascade_output = index;
                m_context_notice.clear();
                m_frequency_notice.clear();
                m_cascade_point = 0;
                m_jump_failure.reset();
            }
        }
        ImGui::EndCombo();
    }
    recordRect(m_item_rects.cascade_output_combo);
    m_item_rects.cascade_output = mode->cascades[m_cascade_output].output;
    m_item_rects.cascade_context_notice = m_context_notice;
    if (!m_frequency_notice.empty()) {
        if (!m_item_rects.cascade_context_notice.empty())
            m_item_rects.cascade_context_notice += " ";
        m_item_rects.cascade_context_notice += m_frequency_notice;
    }
    if (!m_item_rects.cascade_context_notice.empty())
        rf_view_ui::hint(m_item_rects.cascade_context_notice.c_str());

    // The input level and SNR bandwidth the cascade is predicted at. Without an input level the
    // output power and SNR have no value, so the line reads amber.
    if (requirements.modes[m_cascade_mode].config) {
        const ReceiverRequirementsConfig &conditions = *requirements.modes[m_cascade_mode].config;
        m_cascade_conditions = rfBudgetConditionsText(conditions);
        const bool level_set = conditions.measurement_conditions.input_level_dBm.has_value();
        ImGui::PushStyleColor(ImGuiCol_Text, level_set ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                       : rf_view_ui::warnColor());
        ImGui::TextWrapped("%s", m_cascade_conditions.c_str());
        ImGui::PopStyleColor();
    }

    const RfBudgetCascade &cascade = mode->cascades[m_cascade_output];
    for (const auto &warning : cascade.warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::warnColor());
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
    const std::size_t count = cascade.frequencies_Hz.size();
    m_context_output = cascade.output;
    m_context_frequency.reset();
    if (count == 0 || cascade.stages.empty()) {
        rf_view_ui::hint("No cascade points.");
        return;
    }
    m_cascade_point = std::clamp(m_cascade_point, 0, static_cast<int>(count) - 1);
    const auto &session_config = requirements.modes[m_cascade_mode].config;
    const ReceiverRequirementsConfig *config = session_config ? &*session_config : nullptr;
    if (m_jump_failure) {
        const auto &jump = *m_jump_failure;
        const bool still_present = std::any_of(
            cascade.failures.begin(), cascade.failures.end(), [&](const RfBudgetFailure &f) {
                return f.metric == jump.metric && f.side == jump.side && f.limit == jump.limit &&
                       f.worst_frequency_Hz == jump.worst_frequency_Hz && f.stage == jump.stage &&
                       f.worst_value == jump.worst_value && f.stage_value == jump.stage_value;
            });
        const auto point = failurePoint(cascade, jump, config);
        if (m_jump_mode != mode->mode_id || m_jump_output != cascade.output || !still_present ||
            !point || static_cast<int>(*point) != m_jump_point || m_cascade_point != m_jump_point)
            m_jump_failure.reset();
    }
    bool jump_to_detail = false;

    // The requirement verdicts and the aggregate, side by side, so the outcome is readable
    // before the numbers.
    if (ImGui::BeginTable("budget_verdict", 8,
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit |
                              ImGuiTableFlags_ScrollX | ImGuiTableFlags_NoSavedSettings,
                          ImVec2(0.0f, scrollTableHeight(1)))) {
        constexpr rf_view_ui::HeaderColumn columns[] = {
            {"Overall", "Overall"}, {"Gain", "Gain"},
            {"NF", "Noise figure"}, {"Output power", "Output power"},
            {"IIP3", "IIP3"},       {"P1dB", "Input P1dB"},
            {"SNR", "SNR"},         {"OOB", "Out-of-band suppression"},
        };
        rf_view_ui::tableHeaders(columns);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        rf_view_ui::statusBadge(cascade.verdict.overall);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.gain);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.noise_figure);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.output_power);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.iip3);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.p1db);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.snr);
        ImGui::TableNextColumn();
        rf_view_ui::metricStatus(cascade.verdict.oob_suppression);
        m_item_rects.verdict_scroll_max_x = ImGui::GetScrollMaxX();
        ImGui::EndTable();
    }

    // Each limit the verdict fails: its worst value, and the stage that breaks it first. Wrapped,
    // so a narrow dock keeps the whole sentence.
    m_item_rects.verdict_failure_lines = static_cast<int>(cascade.failures.size());
    for (std::size_t i = 0; i < cascade.failures.size(); ++i) {
        const RfBudgetFailure &failure = cascade.failures[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s", rfBudgetFailureText(failure).c_str());
        ImGui::PopStyleColor();
        const auto point = failurePoint(cascade, failure, config);
        ImGui::BeginDisabled(!point.has_value());
        if (ImGui::Button("Show point detail")) {
            m_frequency_notice.clear();
            m_cascade_point = static_cast<int>(*point);
            m_jump_point = m_cascade_point;
            m_jump_mode = mode->mode_id;
            m_jump_output = cascade.output;
            m_jump_failure = failure;
            jump_to_detail = true;
        }
        std::array<float, 4> rect{};
        recordRect(rect.data());
        m_item_rects.failure_jumps.push_back(rect);
        ImGui::EndDisabled();
        if (!point && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("No matching sampled frequency is available for this failure.");
        ImGui::PopID();
    }

    // --- Worst case over the band ---------------------------------------------------------------
    // The stage table is the evidence a user reads after the verdict, so it sits above the sweep
    // plots and inside the default panel height. The sweep's own height is reserved before the
    // table is drawn (below), so the plots stay on screen whatever the table's row count.
    std::optional<double> gain_min;
    std::optional<double> gain_max;
    std::optional<double> nf_max;
    if (session_config) {
        if (session_config->gain) {
            gain_min = session_config->gain->minimum_dB;
            gain_max = session_config->gain->maximum_dB;
        }
        nf_max = session_config->nf_max_dB;
    }
    const double band_start_Hz = session_config ? session_config->band_start_Hz : 0.0;
    const double band_stop_Hz =
        session_config ? session_config->band_stop_Hz : std::numeric_limits<double>::infinity();
    // Collapsible: the verdict and this table are the answer; the sweep and the per-frequency
    // detail support it.
    ImGui::PushID(cascade.output.c_str());
    const bool band_open =
        ImGui::CollapsingHeader("Worst case over the band", ImGuiTreeNodeFlags_DefaultOpen);

    // Width, not remaining height, determines whether plots are readable side by side.
    // A taller stacked sweep may extend below the viewport; the parent window scrolls it.
    const float table_avail = ImGui::GetContentRegionAvail().y;
    const bool sweep_side_by_side =
        ImGui::GetContentRegionAvail().x >= kSweepSideBySideWidth * ImGui::GetFontSize() / 13.0f;
    m_item_rects.sweep_stacked = !sweep_side_by_side;
    if (band_open) {
        const float band_height =
            std::min(scrollTableHeight(static_cast<int>(cascade.stages.size())),
                     std::max(table_avail - sweepReserveHeight(!sweep_side_by_side),
                              scrollTableHeight(kBandSummaryMinRows)));
        drawBandSummary(cascade, evaluation, band_start_Hz, band_stop_Hz, band_height);
    }

    // --- Sweep ----------------------------------------------------------------------------------
    m_item_rects.sweep_top_y = ImGui::GetCursorScreenPos().y;
    ImGui::SeparatorText("Sweep");
    const float plot_height = std::clamp(ImGui::GetContentRegionAvail().y * 0.4f,
                                         kSweepPlotMinHeight, kSweepPlotMaxHeight);
    if (sweep_side_by_side) {
        // Keep both plots on one row only when each has a readable width.
        if (ImGui::BeginTable("budget_sweep_plots", 2,
                              ImGuiTableFlags_SizingStretchSame |
                                  ImGuiTableFlags_NoSavedSettings)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            drawSeriesPlot("Total gain over the band", "Gain (dB)", cascade.frequencies_Hz,
                           cascade.stages.back().cumulative_gain_dB, gain_min, gain_max,
                           band_start_Hz, band_stop_Hz, plot_height);
            ImGui::TableNextColumn();
            drawSeriesPlot("Total noise figure over the band", "Noise figure (dB)",
                           cascade.frequencies_Hz, cascade.stages.back().cumulative_nf_dB,
                           std::nullopt, nf_max, band_start_Hz, band_stop_Hz, plot_height);
            ImGui::EndTable();
        }
    } else {
        drawSeriesPlot("Total gain over the band", "Gain (dB)", cascade.frequencies_Hz,
                       cascade.stages.back().cumulative_gain_dB, gain_min, gain_max, band_start_Hz,
                       band_stop_Hz, plot_height);
        drawSeriesPlot("Total noise figure over the band", "Noise figure (dB)",
                       cascade.frequencies_Hz, cascade.stages.back().cumulative_nf_dB, std::nullopt,
                       nf_max, band_start_Hz, band_stop_Hz, plot_height);
    }
    // The cursor sits one item spacing below the last plot's bottom edge.
    m_item_rects.sweep_bottom_y = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
    // Collapsible per-frequency detail, below the sweep.
    if (jump_to_detail)
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    const bool point_open = ImGui::CollapsingHeader("At one frequency");
    if (jump_to_detail)
        ImGui::SetScrollHereY(0.0f);
    if (point_open)
        drawPointDetail(cascade, evaluation, config);
    const double selected_frequency =
        cascade.frequencies_Hz[static_cast<std::size_t>(m_cascade_point)];
    if (std::isfinite(selected_frequency))
        m_context_frequency = selected_frequency;
    ImGui::PopID();
}

void RfBudgetWidget::drawMismatchAnalysis(const RfBudget &budget,
                                          const ReceiverRequirementsSet &requirements,
                                          const ComponentLibrary &library,
                                          const RfBudgetEvaluation &evaluation) {
    rf_view_ui::sectionHeader("Mismatch analysis");
    rf_view_ui::hint("Cascades each stage's 2-port S-parameters with 50-ohm power waves. "
                     "Separate from the power budget; points are flagged when S11/S22, noise "
                     "parameters, or Touchstone band coverage are missing.");
    if (requirements.modes.empty()) {
        rf_view_ui::hint("No requirement modes.");
        return;
    }
    if (m_cascade_mode >= requirements.modes.size())
        m_cascade_mode = 0;
    const ImGuiStyle &style = ImGui::GetStyle();
    const float mode_selector_width =
        kCascadeModeComboWidth + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Mismatch mode").x;
    const float output_selector_width =
        kCascadeOutputComboWidth + style.ItemInnerSpacing.x + ImGui::CalcTextSize("Output").x;
    const bool selectors_one_line = ImGui::GetContentRegionAvail().x >= mode_selector_width +
                                                                            style.ItemSpacing.x +
                                                                            output_selector_width;
    ImGui::SetNextItemWidth(kCascadeModeComboWidth);
    const std::string mode_preview = modeLabel(requirements, budget, m_cascade_mode);
    if (ImGui::BeginCombo("Mismatch mode##mismatch_mode", mode_preview.c_str())) {
        for (std::size_t index = 0; index < requirements.modes.size(); ++index) {
            ImGui::PushID(static_cast<int>(index));
            const bool selected = index == m_cascade_mode;
            const std::string label = modeLabel(requirements, budget, index);
            if (ImGui::Selectable(label.c_str(), selected) && !selected) {
                m_cascade_mode = index;
                m_cascade_output = 0;
                m_mismatch_point = 0;
                m_mismatch_dirty = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const RfBudgetModeResult *mode =
        findRfBudgetModeResult(evaluation, requirements.modes[m_cascade_mode].id);
    if (!mode) {
        rf_view_ui::hint("This mode has not been evaluated.");
        return;
    }
    if (mode->status == RfBudgetModeStatus::NotConfigured) {
        rf_view_ui::hint("The mode has no requirements. Set them in Receiver Requirements.");
        return;
    }
    if (mode->status == RfBudgetModeStatus::NotBudgeted) {
        const std::string hint =
            std::string(rf_view_ui::kNotBudgetedLead) + " Add a record in Mode overrides above.";
        rf_view_ui::hint(hint.c_str());
        return;
    }
    if (mode->cascades.empty()) {
        rf_view_ui::hint("No output is reached by this mode.");
        return;
    }
    if (m_cascade_output >= mode->cascades.size()) {
        m_cascade_output = 0;
        m_mismatch_point = 0;
    }
    if (selectors_one_line)
        ImGui::SameLine();
    ImGui::SetNextItemWidth(kCascadeOutputComboWidth);
    const std::string output_preview = mode->cascades[m_cascade_output].output;
    if (ImGui::BeginCombo("Output##mismatch_output", output_preview.c_str())) {
        for (std::size_t index = 0; index < mode->cascades.size(); ++index) {
            const bool selected = index == m_cascade_output;
            if (ImGui::Selectable(mode->cascades[index].output.c_str(), selected) && !selected) {
                m_cascade_output = index;
                m_mismatch_point = 0;
                m_mismatch_dirty = true;
            }
        }
        ImGui::EndCombo();
    }
    const RfBudgetCascade &cascade = mode->cascades[m_cascade_output];

    const float source_field_width =
        150.0f + style.ItemInnerSpacing.x +
        std::max(ImGui::CalcTextSize("Source R (ohm)").x, ImGui::CalcTextSize("Source X (ohm)").x);
    const bool source_one_line =
        ImGui::GetContentRegionAvail().x >= source_field_width * 2.0f + style.ItemSpacing.x;
    double source_r = m_mismatch_options.source_resistance_ohm;
    ImGui::SetNextItemWidth(150.0f);
    if (utils::inputDouble("Source R (ohm)", source_r, 1.0, 10.0, "%.2f", 0.1, 1.0e6)) {
        m_mismatch_options.source_resistance_ohm = source_r;
        m_mismatch_dirty = true;
    }
    recordRect(m_item_rects.mismatch_source_r);
    if (source_one_line)
        ImGui::SameLine();
    double source_x = m_mismatch_options.source_reactance_ohm;
    ImGui::SetNextItemWidth(150.0f);
    if (utils::inputDouble("Source X (ohm)", source_x, 1.0, 10.0, "%.2f", -1.0e6, 1.0e6)) {
        m_mismatch_options.source_reactance_ohm = source_x;
        m_mismatch_dirty = true;
    }
    recordRect(m_item_rects.mismatch_source_x);

    // Cheap content hash: recompute only when the selected path, evaluation gains, library
    // content revision, or source impedance changed, never every frame. The revision changes on
    // any library construction, rescan, or indexed-definition edit, covering complex S-parameter
    // and noise-table changes that leave the evaluated gains unchanged.
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix64 = [&hash](std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    const auto mixDouble = [&mix64](double value) { mix64(std::bit_cast<std::uint64_t>(value)); };
    const auto mixString = [&mix64](const std::string &value) {
        for (const unsigned char c : value)
            mix64(c);
        mix64(0x100u);
    };
    mix64(mode->mode_id);
    mixString(cascade.output);
    mixDouble(m_mismatch_options.source_resistance_ohm);
    mixDouble(m_mismatch_options.source_reactance_ohm);
    mix64(library.revision());
    for (double frequency : cascade.frequencies_Hz)
        mixDouble(frequency);
    for (const RfBudgetStageResult &stage_result : cascade.stages) {
        mixString(stage_result.stage);
        mix64(static_cast<std::uint64_t>(stage_result.plane));
        mix64(stage_result.is_mixer ? 1u : 0u);
        for (double value : stage_result.gain_dB.values)
            mixDouble(value);
        for (std::uint16_t reason : stage_result.gain_dB.reasons)
            mix64(reason);
        const auto found = std::find_if(
            budget.stages.begin(), budget.stages.end(),
            [&](const RfBudgetStage &stage) { return stage.name == stage_result.stage; });
        if (found == budget.stages.end()) {
            mix64(0u);
            continue;
        }
        mixString(found->type);
        mixString(found->part_number);
        mixString(found->params.dump());
        mix64(static_cast<std::uint64_t>(found->source));
        if (found->source == RfBudgetStageSource::Library) {
            const auto matches = library.highestRankedMatches(found->type, found->part_number);
            mix64(matches.size());
            for (const auto *match : matches)
                mixString(match ? match->source_path : std::string{});
        }
    }
    const std::string output_key = std::to_string(mode->mode_id) + ":" + cascade.output;
    if (m_mismatch_dirty || hash != m_mismatch_signature) {
        if (output_key != m_mismatch_output_key) {
            m_mismatch_output_key = output_key;
            m_mismatch_point = 0;
        }
        m_mismatch_result = analyzeRfBudgetMismatch(budget, cascade, evaluation.reasons, library,
                                                    m_mismatch_options);
        m_mismatch_signature = hash;
        m_mismatch_dirty = false;
    }
    const RfBudgetMismatchResult &result = m_mismatch_result;
    if (!result.available) {
        rf_view_ui::hint(result.unavailable_reason.c_str());
        return;
    }
    for (const std::string &warning : result.warnings) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::warnColor());
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
    const mismatch_analysis::Result &cascade_result = result.cascade;
    int out_of_band_points = 0;
    int missing_reflection_points = 0;
    int missing_noise_points = 0;
    int unstable_points = 0;
    int singular_points = 0;
    for (const mismatch_analysis::PointResult &point : cascade_result.points) {
        out_of_band_points += point.flags.out_of_band ? 1 : 0;
        missing_reflection_points += (point.flags.missing_s11 || point.flags.missing_s22) ? 1 : 0;
        missing_noise_points += point.flags.noise_parameters_missing ? 1 : 0;
        unstable_points += point.flags.unstable ? 1 : 0;
        singular_points += point.flags.cascade_singular ? 1 : 0;
    }
    ImGui::TextDisabled("%zu stage(s), %zu point(s); %d out-of-band, %d missing S11/S22, "
                        "%d missing noise parameters, %d unstable, %d singular.",
                        result.stages.size(), cascade_result.points.size(), out_of_band_points,
                        missing_reflection_points, missing_noise_points, unstable_points,
                        singular_points);

    if (ImGui::BeginTable("budget_mismatch_stages", 6,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
                              ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("Stage");
        ImGui::TableSetupColumn("Source");
        ImGui::TableSetupColumn("Reflection");
        ImGui::TableSetupColumn("Noise parameters");
        ImGui::TableSetupColumn("Band");
        ImGui::TableSetupColumn("Status");
        ImGui::TableHeadersRow();
        for (const RfBudgetMismatchStage &stage : result.stages) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(stage.stage.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(stage.source.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(
                stage.has_s11 && stage.has_s22
                    ? "S11/S22"
                    : (stage.has_s11 || stage.has_s22 ? "Partial" : "Missing S11/S22"));
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(stage.has_noise ? "Fmin/Gamma_opt/Rn" : "Missing");
            ImGui::TableSetColumnIndex(4);
            if (stage.frequency_max_Hz > 0.0)
                ImGui::TextUnformatted((formatFrequencyShort(stage.frequency_min_Hz) + " to " +
                                        formatFrequencyShort(stage.frequency_max_Hz))
                                           .c_str());
            else
                ImGui::TextUnformatted("-");
            ImGui::TableSetColumnIndex(5);
            ImGui::TextUnformatted(stage.status.c_str());
        }
        ImGui::EndTable();
    }

    const int point_count = static_cast<int>(cascade_result.points.size());
    if (point_count <= 0)
        return;
    m_mismatch_point = std::clamp(m_mismatch_point, 0, point_count - 1);
    if (point_count > 1) {
        ImGui::SetNextItemWidth(280.0f);
        ImGui::SliderInt("Point##mismatch_point", &m_mismatch_point, 0, point_count - 1);
    }
    m_item_rects.mismatch_point = m_mismatch_point;
    const std::size_t selected = static_cast<std::size_t>(m_mismatch_point);
    const mismatch_analysis::PointResult &point = cascade_result.points[selected];
    ImGui::Text("Frequency: %s",
                formatFrequencyShort(cascade_result.frequencies_Hz[selected]).c_str());
    const auto valueText = [](double value) {
        if (std::isnan(value))
            return std::string("N/A");
        if (std::isinf(value))
            return value > 0.0 ? std::string("+inf") : std::string("-inf");
        return rf_view_ui::formatDb(value, 2);
    };
    if (ImGui::BeginTable("budget_mismatch_readout", 4,
                          ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
        const auto row = [&](const char *left_label, double left_value, const char *right_label,
                             double right_value) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(left_label);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(valueText(left_value).c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextUnformatted(right_label);
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(valueText(right_value).c_str());
        };
        row("Transducer gain (dB)", point.transducer_gain_dB, "Available gain (dB)",
            point.available_gain_dB);
        row("Mismatch loss (dB)", point.mismatch_loss_dB, "Interstage mismatch (dB)",
            point.interstage_mismatch_dB);
        row("Input return loss (dB)", point.input_return_loss_dB, "Output return loss (dB)",
            point.output_return_loss_dB);
        row("Input VSWR", point.input_vswr, "Output VSWR", point.output_vswr);
        row("Noise figure (dB)", point.noise_figure_dB, "Forward gain sum (dB)",
            point.forward_gain_sum_dB);
        std::string flags;
        const auto addFlag = [&flags](const char *text) {
            if (!flags.empty())
                flags += ", ";
            flags += text;
        };
        if (point.flags.missing_s11)
            addFlag("missing S11");
        if (point.flags.missing_s22)
            addFlag("missing S22");
        if (point.flags.out_of_band)
            addFlag("out of band");
        if (point.flags.noise_parameters_missing)
            addFlag("noise parameters missing");
        if (point.flags.noise_out_of_band)
            addFlag("noise out of band");
        if (point.flags.noise_unavailable)
            addFlag("noise unavailable");
        if (point.flags.unstable)
            addFlag("unstable");
        if (point.flags.cascade_singular)
            addFlag("singular cascade");
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Flags");
        ImGui::TableSetColumnIndex(1);
        ImGui::TextWrapped("%s", flags.empty() ? "none" : flags.c_str());
        ImGui::EndTable();
    }

    std::vector<double> transducer_gain;
    std::vector<double> available_gain;
    std::vector<double> mismatch_loss;
    std::vector<double> input_return_loss;
    std::vector<double> output_return_loss;
    std::vector<double> noise_figure;
    for (const mismatch_analysis::PointResult &entry : cascade_result.points) {
        transducer_gain.push_back(entry.transducer_gain_dB);
        available_gain.push_back(entry.available_gain_dB);
        mismatch_loss.push_back(entry.mismatch_loss_dB);
        input_return_loss.push_back(entry.input_return_loss_dB);
        output_return_loss.push_back(entry.output_return_loss_dB);
        noise_figure.push_back(entry.noise_figure_dB);
    }
    const auto drawPlot = [&](const char *label, const char *y_label,
                              const std::vector<double> &values, float height) {
        bool any_finite = false;
        for (double value : values)
            any_finite = any_finite || std::isfinite(value);
        if (!any_finite || cascade_result.frequencies_Hz.size() < 2) {
            ImGui::TextDisabled("%s: no finite sweep values.", label);
            return;
        }
        const double magnitude = std::max(std::abs(cascade_result.frequencies_Hz.front()),
                                          std::abs(cascade_result.frequencies_Hz.back()));
        double scale = magnitude >= 1.0e9   ? 1.0e9
                       : magnitude >= 1.0e6 ? 1.0e6
                       : magnitude >= 1.0e3 ? 1.0e3
                                            : 1.0;
        const char *axis_label = scale == 1.0e9   ? "Frequency (GHz)"
                                 : scale == 1.0e6 ? "Frequency (MHz)"
                                 : scale == 1.0e3 ? "Frequency (kHz)"
                                                  : "Frequency (Hz)";
        if (!ImPlot::BeginPlot(label, ImVec2(-1.0f, height))) {
            return;
        }
        ImPlot::SetupAxes(axis_label, y_label, ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisFormat(ImAxis_X1, frequencyAxisLabel, &scale);
        ImPlot::GetCurrentPlot()->Axes[ImAxis_X1].Locator = frequencyTickLocator;
        ImPlot::PlotLine("Cascade", cascade_result.frequencies_Hz.data(), values.data(),
                         static_cast<int>(values.size()));
        ImPlot::EndPlot();
    };
    if (ImGui::BeginTable("budget_mismatch_plots", 2,
                          ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        drawPlot("Mismatch transducer gain", "Gain (dB)", transducer_gain, 110.0f);
        ImGui::TableNextColumn();
        drawPlot("Mismatch available gain", "Gain (dB)", available_gain, 110.0f);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        drawPlot("Mismatch loss", "Loss (dB)", mismatch_loss, 110.0f);
        ImGui::TableNextColumn();
        drawPlot("Mismatch noise figure", "Noise figure (dB)", noise_figure, 110.0f);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        drawPlot("Mismatch input return loss", "Return loss (dB)", input_return_loss, 110.0f);
        ImGui::TableNextColumn();
        drawPlot("Mismatch output return loss", "Return loss (dB)", output_return_loss, 110.0f);
        ImGui::EndTable();
    }
}

void RfBudgetWidget::drawBandSummary(const RfBudgetCascade &cascade,
                                     const RfBudgetEvaluation &evaluation, double band_start_Hz,
                                     double band_stop_Hz, float height) {
    m_item_rects.band_summary_top_y = ImGui::GetCursorScreenPos().y;
    // ScrollY pairs with the height drawCascade() passes: a stage count that would push the
    // sweep off the panel scrolls the extra rows inside the table instead of clipping them
    // (ScrollX alone forces the scroll child's content height flat, which would hide them).
    if (ImGui::BeginTable("budget_band_summary", 18,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
                              ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoSavedSettings,
                          ImVec2(0.0f, height))) {
        ImGui::TableSetupColumn("Stage");
        ImGui::TableSetupColumn("Plane");
        ImGui::TableSetupColumn("ADC zone");
        ImGui::TableSetupColumn("Gain (dB)");
        ImGui::TableSetupColumn("Noise figure (dB)");
        ImGui::TableSetupColumn("Image noise (dB)");
        ImGui::TableSetupColumn("Fold noise (dB)");
        ImGui::TableSetupColumn("Cum gain (dB)");
        ImGui::TableSetupColumn("Cum noise figure (dB)");
        ImGui::TableSetupColumn("Level (dBm)");
        ImGui::TableSetupColumn("P1dB head (dB)");
        ImGui::TableSetupColumn("MDS (dBm)");
        ImGui::TableSetupColumn("SFDR (dB)");
        ImGui::TableSetupColumn("DR3 (dB)");
        ImGui::TableSetupColumn("P1dB out (dBm)");
        ImGui::TableSetupColumn("EIRP (dBm)");
        ImGui::TableSetupColumn("PN SNR (dB)");
        ImGui::TableSetupColumn("RM floor (dBm)");
        ImGui::TableHeadersRow();
        for (const RfBudgetStageResult &stage : cascade.stages) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%s (%d/%d)", stage.stage.c_str(), stage.input_port, stage.output_port);
            ImGui::TableNextColumn();
            if (stage.is_mixer)
                ImGui::Text("%s -> %s", planeName(stage.plane).c_str(),
                            planeName(stage.plane + 1).c_str());
            else
                ImGui::TextUnformatted(planeName(stage.plane).c_str());
            ImGui::TableNextColumn();
            if (stage.is_adc)
                drawZoneRangeCell(stage.nyquist_zone, evaluation.reasons, cascade.frequencies_Hz,
                                  band_start_Hz, band_stop_Hz);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.gain_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.nf_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            if (stage.is_mixer)
                drawSeriesRangeCell(stage.image_noise_dB, evaluation.reasons,
                                    cascade.frequencies_Hz, band_start_Hz, band_stop_Hz);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            if (stage.is_adc)
                drawSeriesRangeCell(stage.fold_noise_dB, evaluation.reasons, cascade.frequencies_Hz,
                                    band_start_Hz, band_stop_Hz);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.cumulative_gain_dB, evaluation.reasons,
                                cascade.frequencies_Hz, band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.cumulative_nf_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.level_dBm, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.p1db_headroom_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.mds_dBm, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.sfdr_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.dr3_dB, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.p1db_out_dBm, evaluation.reasons, cascade.frequencies_Hz,
                                band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            if (stage.is_antenna)
                drawSeriesRangeCell(stage.eirp_dBm, evaluation.reasons, cascade.frequencies_Hz,
                                    band_start_Hz, band_stop_Hz);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.phase_noise_snr_dB, evaluation.reasons,
                                cascade.frequencies_Hz, band_start_Hz, band_stop_Hz);
            ImGui::TableNextColumn();
            drawSeriesRangeCell(stage.reciprocal_mixing_floor_dBm, evaluation.reasons,
                                cascade.frequencies_Hz, band_start_Hz, band_stop_Hz);
        }
        ImGui::EndTable();
        // Flatness is the output's cumulative-gain peak-to-peak over the mode's band.
        if (!cascade.stages.empty()) {
            const double ripple =
                rf_dsp::bandRippleDb(cascade.stages.back().cumulative_gain_dB.values,
                                     cascade.frequencies_Hz, band_start_Hz, band_stop_Hz);
            if (std::isfinite(ripple))
                ImGui::Text("Gain ripple over the band: %.2f dB", ripple);
            else
                ImGui::TextDisabled("Gain ripple over the band: no data");
        }
        // The cursor sits one item spacing below the table's bottom edge.
        m_item_rects.band_summary_bottom_y =
            ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
    }
}

void RfBudgetWidget::drawPointDetail(const RfBudgetCascade &cascade,
                                     const RfBudgetEvaluation &evaluation,
                                     const ReceiverRequirementsConfig *config) {
    const std::size_t count = cascade.frequencies_Hz.size();
    m_cascade_point = std::clamp(m_cascade_point, 0, static_cast<int>(count) - 1);
    const float detail_right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::SliderInt("Point", &m_cascade_point, 0, static_cast<int>(count) - 1)) {
        m_jump_failure.reset();
        m_frequency_notice.clear();
    }
    recordRect(m_item_rects.detail_slider);
    const std::string frequency =
        formatFrequencyShort(cascade.frequencies_Hz[static_cast<std::size_t>(m_cascade_point)]);
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x +
            ImGui::CalcTextSize(frequency.c_str()).x <=
        detail_right)
        ImGui::SameLine();
    ImGui::TextUnformatted(frequency.c_str());

    const std::size_t point = static_cast<std::size_t>(m_cascade_point);
    m_item_rects.detail_point = m_cascade_point;
    if (m_jump_failure) {
        const auto &name = m_jump_failure->stage;
        const bool found =
            !name.empty() &&
            std::any_of(cascade.stages.begin(), cascade.stages.end(),
                        [&](const RfBudgetStageResult &stage) { return stage.stage == name; });
        if (found) {
            m_item_rects.crossing_stage = name;
            ImGui::TextWrapped("First cumulative crossing: %s. This is not necessarily the root "
                               "cause of the full shortfall.",
                               name.c_str());
        } else {
            ImGui::TextWrapped("First-crossing stage is unavailable for this point.");
        }
    }
    if (ImGui::CollapsingHeader("Plot by stage", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##stage_metric", kRfBudgetPlotMetrics[m_stage_metric].label)) {
            for (int i = 0; i < static_cast<int>(std::size(kRfBudgetPlotMetrics)); ++i) {
                if (ImGui::Selectable(kRfBudgetPlotMetrics[i].label, i == m_stage_metric))
                    m_stage_metric = i;
            }
            ImGui::EndCombo();
        }
        std::vector<double> x, y;
        std::vector<const char *> labels;
        x.reserve(cascade.stages.size());
        y.reserve(cascade.stages.size());
        labels.reserve(cascade.stages.size());
        float widest_label = 0.0f;
        const auto &metric = kRfBudgetPlotMetrics[m_stage_metric];
        for (const auto &stage : cascade.stages) {
            x.push_back(static_cast<double>(x.size()));
            widest_label = std::max(widest_label, ImGui::CalcTextSize(stage.stage.c_str()).x);
            labels.push_back(stage.stage.c_str());
            y.push_back(rfBudgetPlotValue(metric, stage, point, config));
        }
        // Give every category room for the widest name; scroll instead of overlapping labels.
        const float plot_width =
            std::max(ImGui::GetContentRegionAvail().x, (widest_label + 16.0f) * x.size() + 128.0f);
        const float child_height =
            240.0f + ImGui::GetStyle().ScrollbarSize + 2.0f * ImGui::GetStyle().WindowPadding.y;
        if (ImGui::BeginChild("stage_plot_scroll", ImVec2(0.0f, child_height), ImGuiChildFlags_None,
                              ImGuiWindowFlags_HorizontalScrollbar)) {
            if (ImPlot::BeginPlot("##stage_plot", ImVec2(plot_width, 240.0f))) {
                ImPlot::SetupAxes("Stage (signal path order)", nullptr, ImPlotAxisFlags_None,
                                  ImPlotAxisFlags_AutoFit);
                ImPlot::SetupAxisLimits(ImAxis_X1, -0.5, static_cast<double>(x.size()) - 0.5,
                                        ImGuiCond_Always);
                ImPlot::SetupAxisTicks(ImAxis_X1, x.data(), static_cast<int>(x.size()),
                                       labels.data());
                ImPlotSpec spec;
                spec.Marker = ImPlotMarker_Circle;
                ImPlot::PlotLine("Selected metric", x.data(), y.data(), static_cast<int>(x.size()),
                                 spec);
                ImPlot::EndPlot();
            }
        }
        ImGui::EndChild();
        m_item_rects.point_metric_guidance =
            metric.point_column ? std::string("Point table column: ") + metric.point_column
                                : "No dedicated point table column for this metric.";
        ImGui::TextWrapped("%s", m_item_rects.point_metric_guidance.c_str());
    }

    // Stage names may contain newlines. Each extra line grows its table row; reserve it in
    // the parent rather than hiding later stages in the horizontal-scroll child.
    float table_height = scrollTableHeight(static_cast<int>(cascade.stages.size()));
    for (const RfBudgetStageResult &stage : cascade.stages)
        table_height +=
            static_cast<float>(std::count(stage.stage.begin(), stage.stage.end(), '\n')) *
            ImGui::GetTextLineHeight();

    if (ImGui::BeginTable("budget_cascade", 21,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
                              ImGuiTableFlags_NoSavedSettings,
                          ImVec2(0.0f, table_height))) {
        ImGui::TableSetupColumn("Stage");
        ImGui::TableSetupColumn("Plane");
        ImGui::TableSetupColumn("ADC zone");
        ImGui::TableSetupColumn("Gain (dB)");
        ImGui::TableSetupColumn("Noise figure (dB)");
        ImGui::TableSetupColumn("Image noise (dB)");
        ImGui::TableSetupColumn("Fold noise (dB)");
        ImGui::TableSetupColumn("OIP3 (dBm)");
        ImGui::TableSetupColumn("Cum gain (dB)");
        ImGui::TableSetupColumn("Cum noise figure (dB)");
        ImGui::TableSetupColumn("Cum IIP3 (dBm)");
        ImGui::TableSetupColumn("Level (dBm)");
        ImGui::TableSetupColumn("Noise figure share (%)");
        ImGui::TableSetupColumn("P1dB head (dB)");
        ImGui::TableSetupColumn("MDS (dBm)");
        ImGui::TableSetupColumn("SFDR (dB)");
        ImGui::TableSetupColumn("DR3 (dB)");
        ImGui::TableSetupColumn("P1dB out (dBm)");
        ImGui::TableSetupColumn("EIRP (dBm)");
        ImGui::TableSetupColumn("PN SNR (dB)");
        ImGui::TableSetupColumn("RM floor (dBm)");
        ImGui::TableHeadersRow();
        for (const RfBudgetStageResult &stage : cascade.stages) {
            ImGui::TableNextRow();
            if (m_jump_failure && !m_item_rects.crossing_stage.empty() &&
                stage.stage == m_item_rects.crossing_stage)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                       ImGui::GetColorU32(ImGuiCol_Header));
            ImGui::TableNextColumn();
            ImGui::Text("%s%s (%d/%d)",
                        stage.stage == m_item_rects.crossing_stage && m_jump_failure
                            ? "First crossing: "
                            : "",
                        stage.stage.c_str(), stage.input_port, stage.output_port);
            ImGui::TableNextColumn();
            if (stage.is_mixer)
                ImGui::Text("%s -> %s", planeName(stage.plane).c_str(),
                            planeName(stage.plane + 1).c_str());
            else
                ImGui::TextUnformatted(planeName(stage.plane).c_str());
            ImGui::TableNextColumn();
            if (stage.is_adc)
                drawZoneCell(stage.nyquist_zone, point, evaluation.reasons);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesCell(stage.gain_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.nf_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            if (stage.is_mixer)
                drawSeriesCell(stage.image_noise_dB, point, evaluation.reasons);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            if (stage.is_adc)
                drawSeriesCell(stage.fold_noise_dB, point, evaluation.reasons);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesCell(stage.oip3_dBm, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.cumulative_gain_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.cumulative_nf_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.cumulative_iip3_dBm, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.level_dBm, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.nf_share_percent, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.p1db_headroom_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.mds_dBm, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.sfdr_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.dr3_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.p1db_out_dBm, point, evaluation.reasons);
            ImGui::TableNextColumn();
            if (stage.is_antenna)
                drawSeriesCell(stage.eirp_dBm, point, evaluation.reasons);
            else
                ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            drawSeriesCell(stage.phase_noise_snr_dB, point, evaluation.reasons);
            ImGui::TableNextColumn();
            drawSeriesCell(stage.reciprocal_mixing_floor_dBm, point, evaluation.reasons);
        }
        ImGui::EndTable();
    }

    // Mixer detail at the selected point: LO, side, input and image frequency, and the image
    // noise contribution referred to the budget input.
    for (const RfBudgetStageResult &stage : cascade.stages) {
        if (!stage.is_mixer || point >= stage.image_noise_dB.values.size())
            continue;
        const double image_noise = stage.image_noise_dB.values[point];
        char image_text[48];
        if (std::isfinite(image_noise))
            std::snprintf(image_text, sizeof(image_text), "%.2f dB above kT", image_noise);
        else if (std::isinf(image_noise) && image_noise < 0.0)
            std::snprintf(image_text, sizeof(image_text), "none");
        else
            std::snprintf(image_text, sizeof(image_text), "unavailable");
        ImGui::TextDisabled(
            "%s: LO %s, LO side: %s, input %s, image %s, IRR %.1f dB, image noise %s",
            stage.stage.c_str(), formatFrequencyShort(stage.lo_freq_Hz).c_str(),
            stage.sideband == 0 ? "low" : "high",
            formatFrequencyShort(stage.input_frequency_Hz.values[point]).c_str(),
            formatFrequencyShort(stage.image_frequency_Hz.values[point]).c_str(),
            stage.image_rejection_dB, image_text);
        if (!stage.spur_summary.empty())
            ImGui::TextDisabled("%s spurs (order %d): %s", stage.stage.c_str(),
                                stage.spur_order_limit, stage.spur_summary.c_str());
        if (stage.has_phase_noise_profile) {
            const auto format_value = [](const RfBudgetSeries &series, std::size_t index,
                                         const char *unit) {
                if (index >= series.values.size() || !std::isfinite(series.values[index]))
                    return std::string("unavailable");
                char buffer[48];
                std::snprintf(buffer, sizeof(buffer), "%.2f %s", series.values[index], unit);
                return std::string(buffer);
            };
            ImGui::TextDisabled(
                "%s LO phase noise (analytic floor): phase-noise-limited SNR %s, reciprocal "
                "mixing floor %s",
                stage.stage.c_str(), format_value(stage.phase_noise_snr_dB, point, "dB").c_str(),
                format_value(stage.reciprocal_mixing_floor_dBm, point, "dBm").c_str());
        }
    }

    // ADC detail at the selected point: Nyquist zone, folded output frequency, spectral
    // inversion, alias collision, and folded noise contribution.
    for (const RfBudgetStageResult &stage : cascade.stages) {
        if (!stage.is_adc || point >= stage.nyquist_zone.values.size())
            continue;
        const double zone = stage.nyquist_zone.values[point];
        const double output_frequency = point < stage.adc_output_frequency_Hz.values.size()
                                            ? stage.adc_output_frequency_Hz.values[point]
                                            : std::numeric_limits<double>::quiet_NaN();
        const double inverted = point < stage.spectral_inversion.values.size()
                                    ? stage.spectral_inversion.values[point]
                                    : 0.0;
        const bool collision = point < stage.alias_collision.values.size() &&
                               stage.alias_collision.values[point] > 0.5;
        const double fold_noise = point < stage.fold_noise_dB.values.size()
                                      ? stage.fold_noise_dB.values[point]
                                      : std::numeric_limits<double>::quiet_NaN();
        char fold_text[48];
        if (std::isfinite(fold_noise))
            std::snprintf(fold_text, sizeof(fold_text), "%.2f dB above kT", fold_noise);
        else if (std::isinf(fold_noise) && fold_noise < 0.0)
            std::snprintf(fold_text, sizeof(fold_text), "none");
        else
            std::snprintf(fold_text, sizeof(fold_text), "unavailable");
        std::string output_text = std::isfinite(output_frequency)
                                      ? formatFrequencyShort(output_frequency)
                                      : std::string("rejected by decimation filter");
        ImGui::TextDisabled("%s: zone %s, output %s, %s, %s, fold noise %s", stage.stage.c_str(),
                            zoneLabel(zone).c_str(), output_text.c_str(),
                            (std::isfinite(inverted) && inverted > 0.5) ? "spectrally inverted"
                                                                        : "not inverted",
                            collision ? "alias collision" : "no alias collision", fold_text);
    }
}

void RfBudgetWidget::drawSeriesPlot(const char *label, const char *y_label,
                                    const std::vector<double> &frequencies,
                                    const RfBudgetSeries &series, std::optional<double> low_limit,
                                    std::optional<double> high_limit, double band_start_Hz,
                                    double band_stop_Hz, float height) const {
    std::vector<double> band_frequencies;
    std::vector<double> values;
    bool any_finite = false;
    const std::size_t count = std::min(frequencies.size(), series.values.size());
    for (std::size_t index = 0; index < count; ++index) {
        const double frequency = frequencies[index];
        if (!std::isfinite(frequency) || frequency < band_start_Hz || frequency > band_stop_Hz)
            continue;
        band_frequencies.push_back(frequency);
        // NaN and infinities break the line: a stage that passes no signal has no curve there.
        if (std::isfinite(series.values[index])) {
            values.push_back(series.values[index]);
            any_finite = true;
        } else {
            values.push_back(std::numeric_limits<double>::quiet_NaN());
        }
    }
    if (band_frequencies.size() < 2 || !any_finite) {
        ImGui::TextDisabled("%s: no finite sweep values.", label);
        return;
    }
    const double magnitude =
        std::max(std::abs(band_frequencies.front()), std::abs(band_frequencies.back()));
    double frequency_scale = magnitude >= 1.0e9   ? 1.0e9
                             : magnitude >= 1.0e6 ? 1.0e6
                             : magnitude >= 1.0e3 ? 1.0e3
                                                  : 1.0;
    const char *axis_label = frequency_scale == 1.0e9   ? "Frequency (GHz)"
                             : frequency_scale == 1.0e6 ? "Frequency (MHz)"
                             : frequency_scale == 1.0e3 ? "Frequency (kHz)"
                                                        : "Frequency (Hz)";
    // ImPlot centres end ticks on the plot edge; leave room for their text inside the frame.
    const float end_label_width =
        std::max(ImGui::CalcTextSize(formatFrequencyShort(band_frequencies.front()).c_str()).x,
                 ImGui::CalcTextSize(formatFrequencyShort(band_frequencies.back()).c_str()).x);
    ImVec2 padding = ImPlot::GetStyle().PlotPadding;
    padding.x = std::max(padding.x, 0.5f * end_label_width + ImGui::GetFontSize());
    ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, padding);
    if (!ImPlot::BeginPlot(label, ImVec2(-1.0f, height))) {
        ImPlot::PopStyleVar();
        return;
    }
    ImPlot::SetupAxes(axis_label, y_label, ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
    ImPlot::SetupAxisFormat(ImAxis_X1, frequencyAxisLabel, &frequency_scale);
    ImPlot::GetCurrentPlot()->Axes[ImAxis_X1].Locator = frequencyTickLocator;
    ImPlotSpec limit_spec;
    limit_spec.Flags = ImPlotInfLinesFlags_Horizontal;
    limit_spec.LineColor = rf_view_ui::warnColor();
    if (low_limit) {
        const double limit = *low_limit;
        ImPlot::PlotInfLines("Requirement min", &limit, 1, limit_spec);
    }
    if (high_limit) {
        const double limit = *high_limit;
        ImPlot::PlotInfLines("Requirement max", &limit, 1, limit_spec);
    }
    ImPlot::PlotLine("Cumulative", band_frequencies.data(), values.data(),
                     static_cast<int>(band_frequencies.size()));
    ImPlot::EndPlot();
    ImPlot::PopStyleVar();
}

void RfBudgetWidget::drawModals(RfBudget &budget) {
    if (m_modal == Modal::RenameStage) {
        if (!ImGui::IsPopupOpen(kRenameStageTitle))
            ImGui::OpenPopup(kRenameStageTitle);
        if (ImGui::BeginPopupModal(kRenameStageTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputText("Name", m_name_buffer.data(), m_name_buffer.size());
            if (!m_error.empty())
                ImGui::TextColored(rf_view_ui::failColor(), "%s", m_error.c_str());
            if (ImGui::Button("OK", ImVec2(100.0f, 0.0f))) {
                std::string error;
                if (renameRfBudgetStage(budget, m_modal_stage, m_name_buffer.data(), error)) {
                    m_modal = Modal::None;
                    m_error.clear();
                    markChanged();
                    ImGui::CloseCurrentPopup();
                } else {
                    m_error = std::move(error);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
                m_modal = Modal::None;
                m_error.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    } else if (m_modal == Modal::RenameOutput) {
        if (!ImGui::IsPopupOpen(kRenameOutputTitle))
            ImGui::OpenPopup(kRenameOutputTitle);
        if (ImGui::BeginPopupModal(kRenameOutputTitle, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputText("Name", m_name_buffer.data(), m_name_buffer.size());
            if (!m_error.empty())
                ImGui::TextColored(rf_view_ui::failColor(), "%s", m_error.c_str());
            if (ImGui::Button("OK", ImVec2(100.0f, 0.0f))) {
                std::string error;
                if (renameRfBudgetOutput(budget, m_modal_output, m_name_buffer.data(), error)) {
                    m_modal = Modal::None;
                    m_error.clear();
                    markChanged();
                    ImGui::CloseCurrentPopup();
                } else {
                    m_error = std::move(error);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f))) {
                m_modal = Modal::None;
                m_error.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    } else if (m_modal == Modal::StageParams) {
        if (!ImGui::IsPopupOpen(kParamsTitle))
            ImGui::OpenPopup(kParamsTitle);
        if (ImGui::BeginPopupModal(kParamsTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (m_modal_stage >= budget.stages.size()) {
                m_modal = Modal::None;
                ImGui::CloseCurrentPopup();
            } else {
                RfBudgetStage &stage = budget.stages[m_modal_stage];
                ImGui::Text("%s (%s)", stage.name.c_str(), stageTypeLabel(stage.type).c_str());
                std::vector<const ParameterField *> fields;
                bool show_unknown = false;
                if (stage.source == RfBudgetStageSource::Library) {
                    if (stage.type == "mixer") {
                        ImGui::TextDisabled(
                            "A library mixer reads LO, conversion gain, and NF from the part.");
                        for (const ParameterField &field : rfBudgetMixerSettingFields())
                            fields.push_back(&field);
                    } else {
                        ImGui::TextDisabled(
                            "A library stage takes no params; edit the part instead.");
                    }
                } else {
                    fields = editableFields(stage.type);
                    show_unknown = true;
                    if (!stage.params.is_object())
                        stage.params = nlohmann::ordered_json::object();
                }
                for (const ParameterField *field : fields) {
                    ImGui::PushID(field->key.c_str());
                    const bool present = paramsHas(stage, field->key);
                    const std::string label = field->unit.empty()
                                                  ? field->label
                                                  : field->label + " (" + field->unit + ")";
                    if (field->kind == FieldKind::Bool) {
                        if (!present) {
                            ImGui::TextDisabled("%s: default", label.c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Override")) {
                                stage.params[field->key] = false;
                                markChanged();
                            }
                        } else {
                            const nlohmann::ordered_json &stored = stage.params[field->key];
                            bool value = stored.is_boolean()
                                             ? stored.get<bool>()
                                             : (stored.is_number() && stored.get<double>() != 0.0);
                            if (ImGui::Checkbox(label.c_str(), &value)) {
                                stage.params[field->key] = value;
                                markChanged();
                            }
                            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                            if (ui::dangerSmallButton("Clear")) {
                                stage.params.erase(field->key);
                                markChanged();
                            }
                        }
                    } else if (field->kind == FieldKind::Enum) {
                        if (!present) {
                            ImGui::TextDisabled("%s: default", label.c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Override")) {
                                stage.params[field->key] = 0;
                                markChanged();
                            }
                        } else {
                            int current =
                                stage.params[field->key].is_number()
                                    ? static_cast<int>(stage.params[field->key].get<double>())
                                    : 0;
                            const char *preview =
                                current >= 0 && static_cast<std::size_t>(current) <
                                                    field->enum_values.size()
                                    ? field->enum_values[static_cast<std::size_t>(current)].c_str()
                                    : "(index)";
                            ImGui::SetNextItemWidth(160.0f);
                            if (ImGui::BeginCombo(label.c_str(), preview)) {
                                for (std::size_t option = 0; option < field->enum_values.size();
                                     ++option) {
                                    const bool selected = static_cast<int>(option) == current;
                                    if (ImGui::Selectable(field->enum_values[option].c_str(),
                                                          selected) &&
                                        !selected) {
                                        stage.params[field->key] = static_cast<int>(option);
                                        markChanged();
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                            if (ui::dangerSmallButton("Clear")) {
                                stage.params.erase(field->key);
                                markChanged();
                            }
                        }
                    } else if (field->kind == FieldKind::Number) {
                        if (!present) {
                            ImGui::TextDisabled("%s: default", label.c_str());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Override")) {
                                stage.params[field->key] = std::clamp(0.0, field->min, field->max);
                                markChanged();
                            }
                        } else if (stage.params[field->key].is_number()) {
                            double value = stage.params[field->key].get<double>();
                            if (utils::inputDouble(label, value, 0.1, 1.0, "%.6g", field->min,
                                                   field->max)) {
                                stage.params[field->key] = value;
                                markChanged();
                            }
                            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                            if (ui::dangerSmallButton("Clear")) {
                                stage.params.erase(field->key);
                                markChanged();
                            }
                        }
                    }
                    ImGui::PopID();
                }
                if (show_unknown) {
                    const std::vector<ParamArrayGroup> array_groups =
                        editableArrayGroups(stage.type);
                    for (std::size_t group_index = 0; group_index < array_groups.size();
                         ++group_index) {
                        const ParamArrayGroup &group = array_groups[group_index];
                        ImGui::PushID(group.key.c_str());
                        ImGui::SeparatorText(group.label.c_str());
                        if (stage.params.contains(group.key) &&
                            stage.params[group.key].is_array()) {
                            auto &rows = stage.params[group.key];
                            std::optional<std::size_t> remove_row;
                            if (!rows.empty()) {
                                const int table_columns =
                                    2 + static_cast<int>(group.columns.size());
                                if (ImGui::BeginTable("##rows", table_columns,
                                                      ImGuiTableFlags_Borders |
                                                          ImGuiTableFlags_RowBg |
                                                          ImGuiTableFlags_SizingFixedFit)) {
                                    ImGui::TableSetupColumn("#");
                                    for (const ParamArrayColumn &column : group.columns) {
                                        const std::string column_label =
                                            column.field->unit.empty()
                                                ? column.field->label
                                                : column.field->label + " (" + column.field->unit +
                                                      ")";
                                        ImGui::TableSetupColumn(column_label.c_str());
                                    }
                                    ImGui::TableSetupColumn("Actions");
                                    ImGui::TableHeadersRow();
                                    for (std::size_t row = 0; row < rows.size(); ++row) {
                                        ImGui::PushID(static_cast<int>(row));
                                        ImGui::TableNextRow();
                                        ImGui::TableNextColumn();
                                        ImGui::Text("%zu", row + 1);
                                        if (!rows[row].is_object())
                                            rows[row] = nlohmann::ordered_json::object();
                                        auto &element = rows[row];
                                        for (const ParamArrayColumn &column : group.columns) {
                                            ImGui::TableNextColumn();
                                            const auto stored = element.find(column.member);
                                            double value =
                                                stored != element.end() && stored->is_number()
                                                    ? stored->get<double>()
                                                    : (column.field->default_value.is_number()
                                                           ? column.field->default_value
                                                                 .get<double>()
                                                           : 0.0);
                                            ImGui::SetNextItemWidth(160.0f);
                                            const std::string input_id = "##" + column.member;
                                            if (utils::inputDouble(input_id, value, 0.1, 1.0,
                                                                   "%.6g", column.field->min,
                                                                   column.field->max)) {
                                                element[column.member] = value;
                                                markChanged();
                                            }
                                        }
                                        ImGui::TableNextColumn();
                                        if (ui::dangerSmallButton("Remove"))
                                            remove_row = row;
                                        ImGui::PopID();
                                    }
                                    ImGui::EndTable();
                                }
                            } else {
                                ImGui::TextDisabled("No entries.");
                            }
                            if (remove_row && *remove_row < rows.size()) {
                                rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(*remove_row));
                                markChanged();
                            }
                        } else if (stage.params.contains(group.key) &&
                                   !stage.params[group.key].is_null()) {
                            ImGui::TextColored(rf_view_ui::failColor(),
                                               "Setting '%s' must be a list.", group.key.c_str());
                            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                            if (ui::dangerSmallButton("Remove")) {
                                stage.params.erase(group.key);
                                markChanged();
                            }
                        } else {
                            ImGui::TextDisabled("No entries.");
                        }
                        const std::string add_label =
                            group.key == "points" ? "Add point" : "Add row";
                        if (ImGui::SmallButton(add_label.c_str())) {
                            if (!stage.params.contains(group.key) ||
                                !stage.params[group.key].is_array())
                                stage.params[group.key] = nlohmann::ordered_json::array();
                            nlohmann::ordered_json element = nlohmann::ordered_json::object();
                            for (const ParamArrayColumn &column : group.columns) {
                                element[column.member] =
                                    column.field->default_value.is_number()
                                        ? column.field->default_value.get<double>()
                                        : 0.0;
                            }
                            stage.params[group.key].push_back(std::move(element));
                            markChanged();
                        }
                        if (m_item_rects.param_array_add.size() <= group_index)
                            m_item_rects.param_array_add.resize(group_index + 1);
                        recordRect(m_item_rects.param_array_add[group_index].data());
                        ImGui::PopID();
                    }
                    std::vector<std::string> unknown;
                    for (auto it = stage.params.begin(); it != stage.params.end(); ++it) {
                        if (!isKnownParamKey(stage.type, it.key()))
                            unknown.push_back(it.key());
                    }
                    for (const std::string &key : unknown) {
                        ImGui::TextColored(rf_view_ui::failColor(), "Unknown setting '%s'",
                                           key.c_str());
                        ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
                        ImGui::PushID(key.c_str());
                        if (ui::dangerSmallButton("Remove")) {
                            stage.params.erase(key);
                            markChanged();
                        }
                        ImGui::PopID();
                    }
                }
                if (ImGui::Button("Close", ImVec2(100.0f, 0.0f))) {
                    m_modal = Modal::None;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    } else if (m_modal == Modal::ChangeType) {
        if (m_type_open_request) {
            ImGui::OpenPopup(kChangeTypeTitle);
            m_type_open_request = false;
        }
        if (ImGui::BeginPopupModal(kChangeTypeTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Change %s to %s?", m_type_stage_name.c_str(),
                        stageTypeLabel(m_type_target).c_str());
            ImGui::TextUnformatted("The following will be discarded:");
            if (ImGui::BeginChild("type_losses", ImVec2(480.0f, 160.0f), ImGuiChildFlags_Borders)) {
                for (const auto &loss : m_type_losses)
                    ImGui::TextWrapped("- %s", loss.c_str());
            }
            ImGui::EndChild();
            m_item_rects.stage_type_losses = m_type_losses;
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f))) {
                m_modal = Modal::None;
                m_type_budget.reset();
                ImGui::CloseCurrentPopup();
            }
            recordRect(m_item_rects.stage_type_cancel);
            ImGui::SameLine();
            if (ui::dangerButton("Change type", ImVec2(120.0f, 0.0f))) {
                if (m_type_budget && budget == *m_type_budget) {
                    for (std::size_t index = 0; index < budget.stages.size(); ++index) {
                        if (budget.stages[index].name == m_type_stage_name) {
                            setRfBudgetStageType(budget, index, m_type_target);
                            m_error.clear();
                            markChanged();
                            break;
                        }
                    }
                } else {
                    m_error = "Budget changed; choose the stage type again.";
                }
                m_type_budget.reset();
                m_modal = Modal::None;
                ImGui::CloseCurrentPopup();
            }
            recordRect(m_item_rects.stage_type_confirm);
            ImGui::EndPopup();
        } else {
            m_type_budget.reset();
            m_modal = Modal::None;
        }
    } else if (m_modal == Modal::RemoveStage) {
        if (m_remove_stage_open_request) {
            ImGui::OpenPopup(kRemoveStageTitle);
            m_remove_stage_open_request = false;
        }
        if (ImGui::BeginPopupModal(kRemoveStageTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Remove stage \"%s\"?", m_remove_stage_name.c_str());
            ImGui::TextDisabled("Stages it feeds become unfed; its outputs and overrides go.");
            if (ImGui::Button("Keep stage", ImVec2(120.0f, 0.0f))) {
                m_modal = Modal::None;
                ImGui::CloseCurrentPopup();
            }
            recordRect(m_item_rects.stage_remove_keep);
            ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
            if (ui::dangerButton("Remove stage", ImVec2(120.0f, 0.0f))) {
                // Matched by name, so the stage removed is the one the popup named.
                for (std::size_t index = 0; index < budget.stages.size(); ++index) {
                    if (budget.stages[index].name != m_remove_stage_name)
                        continue;
                    if (removeRfBudgetStage(budget, index)) {
                        m_error.clear();
                        markChanged();
                    }
                    break;
                }
                m_modal = Modal::None;
                ImGui::CloseCurrentPopup();
            }
            recordRect(m_item_rects.stage_remove_confirm);
            ImGui::EndPopup();
        } else {
            // Escape or a click outside closes the popup; the stage stays.
            m_modal = Modal::None;
        }
    }
}

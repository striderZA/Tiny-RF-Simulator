#include "receiver_requirements_widget.h"

#include "git_status.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "implot.h"
#include "measurement_chain_runner.h"
#include "node_graph_engine.h"
#include "receiver_performance_measurement.h"
#include "rf_budget_cascade.h"
#include "rf_view_ui.h"
#include "ui_theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <string>

namespace {
using rf_view_ui::limitRange;

constexpr const char *kLabels[] = {
    "Band start (MHz)",       "Band stop (MHz)",        "Gain min (dB)",
    "Gain max (dB)",          "Noise figure max (dB)",  "Output power min (dBm)",
    "Output power max (dBm)", "IIP3 min (dBm)",         "IIP3 tone spacing (MHz)",
    "IIP3 input start (dBm)", "IIP3 input stop (dBm)",  "IIP3 input step (dB)",
    "Input level (dBm)",      "SNR minimum (dB)",       "SNR bandwidth (MHz)",
    "Input P1dB min (dBm)",   "P1dB input start (dBm)", "P1dB input stop (dBm)",
    "P1dB input step (dB)"};

constexpr const char *kRemoveModeTitle = "Remove mode?";
constexpr float kFieldWidth = 110.0f;
constexpr float kAnchorComboWidth = 100.0f;
constexpr float kMinFieldWidth = 80.0f;
// A flowing row narrows a control to the widest that fits, down to this floor;
// below it a dock too narrow for one field is pathological.
constexpr float kMinFlowFrameWidth = 60.0f;
// Samples a numeric field must fit at its floor width. A wider font widens the field past its floor
// instead of clipping the value; the default font keeps the floors.
constexpr const char *kNumericSample = "-00000000.000";
// Signed 17-digit MHz values can include a decimal point and a three-digit exponent.
constexpr const char *kFrequencySample = "-0.0000000000000000e-000";
constexpr const char *kShortNumericSample = "-000.00";
// Above this content width the view splits into a form pane and a results pane,
// the same side-by-side-over-a-threshold arrangement the RF Budget view uses for
// its sweep plots. The results pane keeps this much width so the measured and
// budget tables never clip.
constexpr float kSideBySideWidth = 980.0f;
constexpr float kResultsPaneWidth = 500.0f;
constexpr float kLeftPaneMinWidth = 460.0f;

const char *const kNoModesHint =
    "Type a name in Mode name, then choose Add mode to define the first mode.";

// The budget-state hint: the shared sentence, then the action that sets the budget.
const std::string kNotBudgetedHint =
    std::string(rf_view_ui::kNotBudgetedLead) + " Use View > RF Budget's Budget this mode button.";

// The frame width of a numeric field: its floor, or the sample's measured width plus the frame
// padding in the current font, whichever is wider.
float numericFieldWidth(float floor, const char *sample) {
    return std::max(floor, ImGui::CalcTextSize(sample).x + 2.0f * ImGui::GetStyle().FramePadding.x);
}

// The Mode combo label: the mode's name, with "(budgeted)" when the mode has a budget record.
std::string comboLabel(const ReceiverRequirementsSet &set, const RfBudget *records,
                       std::size_t index) {
    const bool budgeted =
        records != nullptr && findRfBudgetModeRecord(*records, set.modes[index].id) != nullptr;
    return rf_view_ui::modeLabel(set.modes[index].name, budgeted);
}

void setNumber(std::array<char, 128> &buffer, double value) {
    std::snprintf(buffer.data(), buffer.size(), "%.*g", std::numeric_limits<double>::max_digits10,
                  value);
}

// The shortest decimal text that reads back as `value` exactly, from 15 to 17 significant digits.
std::string shortestDecimal(double value) {
    char text[64];
    for (int digits = 15; digits <= 17; ++digits) {
        std::snprintf(text, sizeof(text), "%.*g", digits, value);
        if (std::strtod(text, nullptr) == value)
            break;
    }
    return text;
}

// The Hz text of a plain decimal MHz text, found by moving its decimal point six places in the text
// itself: the exponent gains 6 and the digits are kept, so no binary product is formed. Accepts
// leading white space (as strtod does), an optional sign, digits with an optional point, and an
// optional exponent. Anything else (trailing text, hex floats, "inf") returns nullopt, and the
// caller converts the parsed value instead.
std::optional<std::string> mhzTextToHzText(const std::string &text) {
    const std::size_t n = text.size();
    std::size_t i = 0;
    while (i < n && std::isspace(static_cast<unsigned char>(text[i])))
        ++i;
    std::string out;
    if (i < n && (text[i] == '+' || text[i] == '-'))
        out += text[i++];
    std::size_t digits = 0;
    while (i < n && std::isdigit(static_cast<unsigned char>(text[i]))) {
        out += text[i++];
        ++digits;
    }
    if (i < n && text[i] == '.') {
        out += text[i++];
        while (i < n && std::isdigit(static_cast<unsigned char>(text[i]))) {
            out += text[i++];
            ++digits;
        }
    }
    if (digits == 0)
        return std::nullopt;
    long long exponent = 0;
    if (i < n && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        bool negative = false;
        if (i < n && (text[i] == '+' || text[i] == '-'))
            negative = text[i++] == '-';
        std::size_t exp_digits = 0; // every digit, leading zeros included
        std::size_t significant = 0;
        for (; i < n && std::isdigit(static_cast<unsigned char>(text[i])); ++i, ++exp_digits) {
            const int digit = text[i] - '0';
            if (significant == 0 && digit == 0)
                continue; // leading zeros carry no magnitude and do not count toward the bound
            if (++significant > 15)
                return std::nullopt;
            exponent = exponent * 10 + digit;
        }
        if (exp_digits == 0)
            return std::nullopt;
        if (negative)
            exponent = -exponent;
    }
    if (i != n)
        return std::nullopt;
    return out + "e" + std::to_string(exponent + 6);
}

// The MHz text shown for a stored Hz value: the fewest significant digits whose text, moved to Hz
// by mhzTextToHzText and parsed, is exactly `hz`. Where no digit count round-trips, the 15 to 17
// digit text of shortestDecimal is used. The stored Hz text is never changed by this.
std::string shortestMhzText(double hz) {
    char text[64];
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(text, sizeof(text), "%.*g", digits, hz / 1e6);
        const auto hz_text = mhzTextToHzText(text);
        if (!hz_text)
            break;
        const auto back = parseReceiverRequirementsNumber(*hz_text);
        if (back && *back == hz)
            return text;
    }
    return shortestDecimal(hz / 1e6);
}

// The absolute frequency, in MHz, a draft out-of-band row names: the chosen band edge plus the
// typed offset, both as draft Hz text. "@ -" while either is not a number.
std::string oobRowFrequencyText(const std::string &band_start_hz, const std::string &band_stop_hz,
                                int anchor, const std::string &offset_hz) {
    const auto edge = parseReceiverRequirementsNumber(anchor == 0 ? band_start_hz : band_stop_hz);
    const auto offset_value = parseReceiverRequirementsNumber(offset_hz);
    if (!edge || !offset_value || !std::isfinite(*edge + *offset_value))
        return "@ -";
    return "@ " + shortestDecimal((*edge + *offset_value) / 1e6) + " MHz";
}

bool sameDraft(const ReceiverRequirementsDraft &a, const ReceiverRequirementsDraft &b) {
    if (a.oob_suppression.size() != b.oob_suppression.size())
        return false;
    for (std::size_t i = 0; i < a.oob_suppression.size(); ++i) {
        if (a.oob_suppression[i].anchor != b.oob_suppression[i].anchor ||
            a.oob_suppression[i].offset_Hz != b.oob_suppression[i].offset_Hz ||
            a.oob_suppression[i].min_dB != b.oob_suppression[i].min_dB)
            return false;
    }
    return a.band_start_Hz == b.band_start_Hz && a.band_stop_Hz == b.band_stop_Hz &&
           a.gain_min_dB == b.gain_min_dB && a.gain_max_dB == b.gain_max_dB &&
           a.nf_max_dB == b.nf_max_dB && a.output_power_min_dBm == b.output_power_min_dBm &&
           a.output_power_max_dBm == b.output_power_max_dBm && a.iip3_min_dBm == b.iip3_min_dBm &&
           a.iip3_tone_spacing_Hz == b.iip3_tone_spacing_Hz &&
           a.iip3_input_start_dBm == b.iip3_input_start_dBm &&
           a.iip3_input_stop_dBm == b.iip3_input_stop_dBm &&
           a.iip3_input_step_dB == b.iip3_input_step_dB && a.gain_enabled == b.gain_enabled &&
           a.noise_figure_enabled == b.noise_figure_enabled &&
           a.output_power_enabled == b.output_power_enabled && a.iip3_enabled == b.iip3_enabled &&
           a.input_p1db_min_dBm == b.input_p1db_min_dBm &&
           a.p1db_input_start_dBm == b.p1db_input_start_dBm &&
           a.p1db_input_stop_dBm == b.p1db_input_stop_dBm &&
           a.p1db_input_step_dB == b.p1db_input_step_dB && a.p1db_enabled == b.p1db_enabled &&
           a.input_level_dBm == b.input_level_dBm && a.snr_enabled == b.snr_enabled &&
           a.snr_min_dB == b.snr_min_dB && a.snr_bandwidth_Hz == b.snr_bandwidth_Hz;
}

void validationLine(const std::string &error, bool *reveal = nullptr) {
    if (error.empty())
        return;
    ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
    ImGui::TextWrapped("%s", error.c_str());
    ImGui::PopStyleColor();
    if (reveal && *reveal) {
        ImGui::SetScrollHereY(0.5f);
        *reveal = false;
    }
}

bool containsError(const std::string &error, const char *part) {
    return error.find(part) != std::string::npos;
}

// True when both sets select the same mode with the same name and config, so an unapplied draft
// of that mode still describes it. A retained invalid set matches only the same diagnostic.
bool sameSelectedMode(const ReceiverRequirementsSet &a, const ReceiverRequirementsSet &b) {
    if (a.invalid_reason != b.invalid_reason)
        return false;
    const bool has_mode = a.selected < a.modes.size();
    if (has_mode != (b.selected < b.modes.size()))
        return false;
    if (!has_mode)
        return true;
    const ReceiverRequirementsMode &mode_a = a.modes[a.selected];
    const ReceiverRequirementsMode &mode_b = b.modes[b.selected];
    return mode_a.name == mode_b.name && mode_a.config == mode_b.config;
}

// The width of the widest space-separated word in `text`. ImGui breaks lines only at spaces,
// so a word wider than its cell is clipped whatever the wrap.
float widestWordWidth(const std::string &text) {
    float widest = 0.0f;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find(' ', start);
        if (end == std::string::npos)
            end = text.size();
        if (end > start) {
            const std::string word = text.substr(start, end - start);
            widest = std::max(widest, ImGui::CalcTextSize(word.c_str()).x);
        }
        start = end + 1;
    }
    return widest;
}

// Adds to overhang_px how far the widest Limit or Observed word exceeds its cell.
void drawMetricRow(const char *label, const std::string &limit,
                   const ReceiverMetricEvaluation &metric, const char *unit, float &overhang_px,
                   bool measured = true, bool neutral = false) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    // Wrap, don't clip: a narrow dock grows the row instead of cutting the range.
    overhang_px = std::max(overhang_px, widestWordWidth(limit) - ImGui::GetContentRegionAvail().x);
    ImGui::PushTextWrapPos(0.0f);
    if (limit == "-")
        ImGui::TextDisabled("-");
    else
        ImGui::TextUnformatted(limit.c_str());
    ImGui::PopTextWrapPos();
    ImGui::TableNextColumn();
    const std::string observed =
        measured ? rf_view_ui::observedString(metric, unit) : std::string("-");
    overhang_px =
        std::max(overhang_px, widestWordWidth(observed) - ImGui::GetContentRegionAvail().x);
    ImGui::PushTextWrapPos(0.0f);
    if (measured)
        rf_view_ui::observedText(metric, unit);
    else
        ImGui::TextDisabled("-");
    ImGui::PopTextWrapPos();
    ImGui::TableNextColumn();
    if (measured)
        rf_view_ui::metricStatus(metric, neutral);
    else
        ImGui::TextDisabled("Budget prediction");
}

// One control of an aligned form. `frame` is its font-measured width and `draw` draws the control
// at the width the form gives it. A fixed cell keeps `frame` even in a stacked form, so a button
// is never shrunk under its label.
struct FormCell {
    const char *label; // beside the control; "" for none
    float frame;
    bool fixed;
    std::function<void(float, bool)> draw; // frame width and whether the label is drawn above
    // The narrowest frame a compact tier may give the control; 0 for none. A numeric field's
    // sample width, so a compact tier never clips its value.
    float min_frame = 0.0f;
};

// Submits a widget under the ID its visible label gives it, with an empty label. A label drawn
// elsewhere (wrapped above the control) then keeps the same ID and focus.
template <typename Submit> void submitUnderLabelId(const char *label, Submit submit) {
    ImGui::PushOverrideID(ImGui::GetID(label));
    submit();
    ImGui::PopID();
}

FormCell numberCell(const char *label, std::array<char, 128> *text, float frame, float min_frame) {
    return FormCell{label, frame, false,
                    [label, text](float width, bool hidden) {
                        ImGui::SetNextItemWidth(width);
                        if (hidden)
                            submitUnderLabelId(
                                label, [&] { ImGui::InputText("", text->data(), text->size()); });
                        else
                            ImGui::InputText(label, text->data(), text->size());
                    },
                    min_frame};
}

// Rejects a line break typed, pasted, or entered with Shift+Enter, so a frequency field stays one
// number however it is edited.
int rejectLineBreak(ImGuiInputTextCallbackData *data) {
    return data->EventChar == '\n' || data->EventChar == '\r' ? 1 : 0;
}

// A frequency field that cannot hold its full text at this width becomes a word-wrapped,
// editable multiline box whose height is the sample's wrapped height, so the value is never
// clipped and the row keeps the same height whatever it holds. Wider fields keep numberCell's
// single line. Enter validates as in a single-line field; Ctrl+Enter is refused with the other
// line breaks; Tab still moves focus.
FormCell frequencyNumberCell(const char *label, std::array<char, 128> *text, float frame,
                             float min_frame) {
    FormCell single = numberCell(label, text, frame, min_frame);
    return FormCell{label, frame, false,
                    [label, text, min_frame, single](float width, bool hidden) {
                        if (width >= min_frame) {
                            single.draw(width, hidden);
                            return;
                        }
                        const ImGuiStyle &style = ImGui::GetStyle();
                        const float text_height =
                            ImGui::CalcTextSize(kFrequencySample, nullptr, false,
                                                width - 2.0f * style.FramePadding.x)
                                .y;
                        const ImVec2 size(width, text_height + 2.0f * style.FramePadding.y);
                        const ImGuiInputTextFlags flags = ImGuiInputTextFlags_WordWrap |
                                                          ImGuiInputTextFlags_CtrlEnterForNewLine |
                                                          ImGuiInputTextFlags_CallbackCharFilter;
                        ImGui::SetNextItemWidth(width);
                        if (hidden)
                            submitUnderLabelId(label, [&] {
                                ImGui::InputTextMultiline("", text->data(), text->size(), size,
                                                          flags, rejectLineBreak);
                            });
                        else
                            ImGui::InputTextMultiline(label, text->data(), text->size(), size,
                                                      flags, rejectLineBreak);
                    },
                    min_frame};
}

// One form row: an optional enable checkbox leads it, its cells follow, then the note and the
// validation line beneath. An id >= 0 scopes the row's IDs, for rows that repeat their labels.
struct FormRow {
    const char *leader; // enable checkbox label; nullptr leaves the leader column empty
    bool *checked;
    bool enabled; // the cells are disabled while false
    std::vector<FormCell> cells;
    const char *note; // disabled text beneath the row; nullptr for none
    bool error;       // shows the validation line beneath the row
    int id = -1;
    bool note_own_line = false; // the note always takes its own line beneath the row
};

// Pack rows into font-measured columns with shared frame and label positions. Stack and wrap
// labels when a column cannot fit at the current width.
void drawAlignedForm(const std::vector<FormRow> &rows, const std::string &error, bool *reveal) {
    const ImGuiStyle &style = ImGui::GetStyle();
    // Reserve space for the longest possible formatted double, independent of the current preview.
    float preview_height = 0.0f;
    const float gap = style.ItemSpacing.x;
    const float inner = style.ItemInnerSpacing.x;
    const float avail = ImGui::GetContentRegionAvail().x;
    // Compact numeric frame: the narrowest a field may be while columns are still tried.
    const float compact_frame =
        std::max(kMinFlowFrameWidth,
                 ImGui::CalcTextSize(kShortNumericSample).x + 2.0f * style.FramePadding.x);
    const auto labelWidth = [inner](const char *label) {
        return ImGui::CalcTextSize(label).x + inner;
    };
    // A row's checkbox is its first item and a peer of the field cells: it takes a column like any
    // other item, so the leader needs no column of its own.
    const auto offsetOf = [](const FormRow &row) -> std::size_t { return row.leader ? 1 : 0; };
    const auto itemsOf = [&offsetOf](const FormRow &row) {
        return row.cells.size() + offsetOf(row);
    };
    std::size_t max_items = 0;
    for (const FormRow &row : rows)
        max_items = std::max(max_items, itemsOf(row));

    // What one column needs: its widest checkbox, and for its fields the widest frame and the
    // widest label. Every field in a column shares that frame width, so input boxes share a left
    // edge and their labels share a start, whatever each label's own length.
    struct ColumnMeasure {
        float checkbox = 0.0f;
        float frame = 0.0f;
        float label = 0.0f;
    };
    const auto measure = [&](std::size_t count, bool compact) {
        std::vector<ColumnMeasure> cols(count);
        for (const FormRow &row : rows) {
            for (std::size_t k = 0; k < itemsOf(row); ++k) {
                ColumnMeasure &col = cols[k % count];
                if (k < offsetOf(row)) {
                    col.checkbox = std::max(col.checkbox, ImGui::GetFrameHeight() + inner +
                                                              ImGui::CalcTextSize(row.leader).x);
                    continue;
                }
                const FormCell &cell = row.cells[k - offsetOf(row)];
                const float frame =
                    compact && !cell.fixed
                        ? std::max(cell.min_frame, std::min(cell.frame, compact_frame))
                        : cell.frame;
                col.frame = std::max(col.frame, frame);
                col.label = std::max(col.label, labelWidth(cell.label));
            }
        }
        return cols;
    };

    // The most columns that fit, widest first. Full frames are tried first, then compact frames,
    // so a dock short of width keeps aligned columns before it stacks.
    std::vector<ColumnMeasure> chosen;
    std::vector<float> column_width;
    bool fits = false;
    for (const bool compact : {false, true}) {
        for (std::size_t count = max_items; count >= 1 && !fits; --count) {
            const std::vector<ColumnMeasure> cols = measure(count, compact);
            std::vector<float> widths(count);
            float total = gap * static_cast<float>(count - 1);
            for (std::size_t k = 0; k < count; ++k) {
                widths[k] = std::max(cols[k].checkbox, cols[k].frame + cols[k].label);
                total += widths[k];
            }
            if (total <= avail) {
                fits = true;
                chosen = cols;
                column_width = widths;
            }
        }
        if (fits)
            break;
    }
    const bool stacked = !fits;
    const std::size_t columns = stacked ? 1 : column_width.size();
    std::vector<float> column_x(columns, 0.0f);
    for (std::size_t k = 1; k < columns; ++k)
        column_x[k] = column_x[k - 1] + column_width[k - 1] + gap;

    const float left = ImGui::GetCursorPosX();
    for (const FormRow &row : rows) {
        if (row.id >= 0)
            ImGui::PushID(row.id);
        const std::size_t offset = offsetOf(row);
        const std::size_t items = itemsOf(row);
        float row_end = 0.0f; // right edge of the row's last item, from the form's left
        bool disabled = false;
        for (std::size_t k = 0; k < items; ++k) {
            const std::size_t slot = stacked ? 0 : k % columns;
            if (!stacked && slot != 0)
                ImGui::SameLine();
            ImGui::SetCursorPosX(left + (stacked ? 0.0f : column_x[slot]));
            if (k < offset) {
                // A checkbox label too wide for the line is shown wrapped above, its ID hidden.
                const bool wrap =
                    stacked &&
                    ImGui::GetFrameHeight() + inner + ImGui::CalcTextSize(row.leader).x > avail;
                if (wrap) {
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextUnformatted(row.leader);
                    ImGui::PopTextWrapPos();
                    ImGui::SetCursorPosX(left);
                }
                if (wrap)
                    submitUnderLabelId(row.leader, [&] { ImGui::Checkbox("", row.checked); });
                else
                    ImGui::Checkbox(row.leader, row.checked);
            } else {
                // The fields of an unchecked row stay disabled; the checkbox itself never is.
                if (!disabled) {
                    ImGui::BeginDisabled(!row.enabled);
                    disabled = true;
                }
                const FormCell &cell = row.cells[k - offset];
                // Stacked: a label too wide for its frame is shown wrapped above the field, and the
                // field's ID is hidden so the label is not drawn twice. A stacked field keeps its
                // own frame, shrunk beside its label; a column shares one frame. A numeric field
                // whose sample cannot fit beside its label takes the full width on its own line.
                const float label = labelWidth(cell.label);
                const bool wrap = stacked && !cell.fixed &&
                                  avail - label < std::max(kMinFlowFrameWidth, cell.min_frame);
                if (wrap) {
                    ImGui::SetCursorPosX(left);
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextUnformatted(cell.label);
                    ImGui::PopTextWrapPos();
                    ImGui::SetCursorPosX(left);
                }
                const float frame = stacked ? (cell.fixed ? cell.frame
                                               : wrap     ? avail
                                                          : std::min(cell.frame, avail - label))
                                            : chosen[slot].frame;
                cell.draw(frame, wrap);
            }
            row_end = stacked ? 0.0f : column_x[slot] + column_width[slot];
        }
        if (disabled)
            ImGui::EndDisabled();
        if (row.id >= 0)
            ImGui::PopID();
        if (row.note) {
            // A note joins the row's last line when its width remains; otherwise it takes its own.
            const bool beside = !stacked && !row.note_own_line && items > 0 &&
                                avail - row_end - gap >= ImGui::CalcTextSize(row.note).x;
            if (beside)
                ImGui::SameLine();
            else
                ImGui::SetCursorPosX(left);
            const float note_top = ImGui::GetCursorPosY();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", row.note);
            ImGui::PopTextWrapPos();
            if (row.note_own_line) {
                if (preview_height == 0.0f)
                    preview_height =
                        ImGui::CalcTextSize("@ -8.8888888888888888e-888 MHz", nullptr, false, avail)
                            .y;
                ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(),
                                              note_top + preview_height + style.ItemSpacing.y));
            }
        }
        if (row.error)
            validationLine(error, reveal);
    }
}

// The gain-vs-input-power curve at the worst in-band P1dB frequency (lowest input P1dB), with
// the 1 dB compression point marked. Drawn only when P1dB is configured and a measured sweep
// curve is supplied; a sweep that never reaches 1 dB compression leaves the curve out.
void drawP1dBPlot(const ReceiverRequirementsConfig &config,
                  const ReceiverPerformanceMeasurements *performance) {
    if (!config.input_p1db_min_dBm || !performance)
        return;
    const auto &levels = performance->p1db_input_levels_dBm;
    const auto &frequencies = performance->frequencies_Hz;
    const auto &input_p1db = performance->input_p1db_dBm;
    const auto &curves = performance->p1db_gain_dB;
    if (levels.size() < 2 || curves.size() < input_p1db.size() ||
        frequencies.size() < input_p1db.size())
        return;
    std::optional<std::size_t> worst;
    for (std::size_t i = 0; i < input_p1db.size(); ++i) {
        const double frequency = frequencies[i];
        if (!std::isfinite(frequency) || frequency < config.band_start_Hz ||
            frequency > config.band_stop_Hz || !std::isfinite(input_p1db[i]))
            continue;
        if (!worst || input_p1db[i] < input_p1db[*worst])
            worst = i;
    }
    if (!worst)
        return;
    const std::size_t index = *worst;
    const auto &curve = curves[index];
    const std::size_t count = std::min(levels.size(), curve.size());
    double x_lo = 0.0;
    double x_hi = 0.0;
    double y_lo = 0.0;
    double y_hi = 0.0;
    bool have_x = false;
    bool have_y = false;
    for (std::size_t k = 0; k < count; ++k) {
        if (!std::isfinite(levels[k]) || !std::isfinite(curve[k]))
            continue;
        if (!have_x) {
            x_lo = x_hi = levels[k];
            have_x = true;
        } else {
            x_lo = std::min(x_lo, levels[k]);
            x_hi = std::max(x_hi, levels[k]);
        }
        if (!have_y) {
            y_lo = y_hi = curve[k];
            have_y = true;
        } else {
            y_lo = std::min(y_lo, curve[k]);
            y_hi = std::max(y_hi, curve[k]);
        }
    }
    if (!have_x || !have_y)
        return;
    const double input_value = input_p1db[index];
    const double output_value = index < performance->output_p1db_dBm.size()
                                    ? performance->output_p1db_dBm[index]
                                    : std::numeric_limits<double>::quiet_NaN();
    const double x_pad = std::max(0.5, 0.05 * (x_hi - x_lo));
    const double y_pad = std::max(1.0, 0.1 * (y_hi - y_lo));
    ImGui::Spacing();
    rf_view_ui::sectionHeader("Gain vs input power");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextWrapped("Worst in-band point at %s MHz: input P1dB %s dBm, output P1dB %s dBm.",
                       shortestDecimal(frequencies[index] / 1e6).c_str(),
                       rf_view_ui::formatDb(input_value).c_str(),
                       std::isfinite(output_value) ? rf_view_ui::formatDb(output_value).c_str()
                                                   : "unavailable");
    ImGui::PopTextWrapPos();
    ImPlot::SetNextAxesLimits(x_lo - x_pad, x_hi + x_pad, y_lo - y_pad, y_hi + y_pad,
                              ImPlotCond_Always);
    if (ImPlot::BeginPlot("##p1db_gain_curve", ImVec2(-1.0f, 150.0f))) {
        ImPlot::SetupAxes("Input power (dBm)", "Gain (dB)");
        ImPlot::PlotLine("Gain (dB)", levels.data(), curve.data(), static_cast<int>(count));
        ImPlotSpec marker;
        ImPlot::PlotInfLines("Input P1dB", &input_value, 1, marker);
        ImPlot::EndPlot();
    }
}

float drawEvaluation(const ReceiverRequirementsState &state,
                     const ReceiverRequirementsEvaluation &result, float &word_overhang_px,
                     bool neutral, const ReceiverMeasurementContext *measurement,
                     const ReceiverPerformanceMeasurements *performance,
                     const std::function<void()> &open_analyzer,
                     const std::function<void(double, const char *)> &show_failure) {
    if (!state.invalid_reason.empty()) {
        rf_view_ui::hint(state.invalid_reason.c_str());
        return 0.0f;
    }
    if (!state.config) {
        rf_view_ui::hint("Not configured. Fill the limits and choose Apply requirements.");
        return 0.0f;
    }
    const ReceiverRequirementsConfig &config = *state.config;

    rf_view_ui::sectionHeader("Measured result");
    const float top = ImGui::GetCursorPosY();
    float height = 0.0f;
    if (ImGui::BeginTable("requirements_evaluation", 4,
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingStretchProp |
                              ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthFixed, 100.0f);
        ImGui::TableSetupColumn("Limit", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Observed", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 140.0f);
        ImGui::TableHeadersRow();
        drawMetricRow(
            "Gain",
            limitRange(config.gain ? std::optional<double>(config.gain->minimum_dB) : std::nullopt,
                       config.gain ? std::optional<double>(config.gain->maximum_dB) : std::nullopt,
                       "dB"),
            result.gain, "dB", word_overhang_px, true, neutral);
        drawMetricRow("Noise figure", limitRange(std::nullopt, config.nf_max_dB, "dB"),
                      result.noise_figure, "dB", word_overhang_px, true, neutral);
        drawMetricRow(
            "Output power",
            limitRange(config.output_power ? std::optional<double>(config.output_power->minimum_dBm)
                                           : std::nullopt,
                       config.output_power ? std::optional<double>(config.output_power->maximum_dBm)
                                           : std::nullopt,
                       "dBm"),
            result.output_power, "dBm", word_overhang_px, true, neutral);
        drawMetricRow("IIP3", limitRange(config.iip3_min_dBm, std::nullopt, "dBm"), result.iip3,
                      "dBm", word_overhang_px, true, neutral);
        drawMetricRow("Input P1dB", limitRange(config.input_p1db_min_dBm, std::nullopt, "dBm"),
                      result.p1db, "dBm", word_overhang_px, true, neutral);
        drawMetricRow(
            "SNR",
            limitRange(config.snr ? std::optional<double>(config.snr->minimum_dB) : std::nullopt,
                       std::nullopt, "dB"),
            result.snr, "dB", word_overhang_px, true, neutral);
        if (!config.oob_suppression.empty()) {
            std::string limit = "min " +
                                rf_view_ui::formatDb(config.oob_suppression.front().min_dB) +
                                " dB below gain";
            if (config.oob_suppression.size() > 1)
                limit += " (" + std::to_string(config.oob_suppression.size()) + " points)";
            drawMetricRow("Out-of-band", limit, result.oob_suppression, "dB", word_overhang_px,
                          true, neutral);
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Overall");
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        rf_view_ui::statusBadge(result.overall, nullptr, neutral);
        ImGui::EndTable();
        height = ImGui::GetCursorPosY() - top;
    }
    const auto drawFailure = [&](const char *name, const ReceiverMetricEvaluation &metric,
                                 const char *unit) {
        if (metric.status != ReceiverRequirementStatus::Fail)
            return;
        ImGui::PushID(name);
        const auto side = [&](const char *label, std::optional<double> frequency,
                              std::optional<double> value) {
            if (!frequency)
                return;
            ImGui::TextWrapped("Measured %s %s: %s %s at %s MHz", name, label,
                               value ? rf_view_ui::formatDb(*value).c_str() : "unavailable", unit,
                               shortestDecimal(*frequency / 1e6).c_str());
            ImGui::PushID(label);
            if (ImGui::Button("Show in Network Analyzer") && show_failure)
                show_failure(*frequency, name);
            ImGui::PopID();
        };
        side("below minimum", metric.minimum_failure_frequency_Hz, metric.observed_min);
        side("above maximum", metric.maximum_failure_frequency_Hz, metric.observed_max);
        if (!metric.minimum_failure_frequency_Hz && !metric.maximum_failure_frequency_Hz)
            ImGui::TextWrapped("Measured %s failure: frequency unavailable", name);
        ImGui::PopID();
    };
    drawFailure("Gain", result.gain, "dB");
    drawFailure("Noise figure", result.noise_figure, "dB");
    drawFailure("Output power", result.output_power, "dBm");
    drawFailure("IIP3", result.iip3, "dBm");
    drawFailure("Input P1dB", result.p1db, "dBm");
    for (std::size_t i = 0; i < result.oob_points.size(); ++i) {
        const ReceiverOOBSuppressionEvaluation &point = result.oob_points[i];
        if (point.status != ReceiverRequirementStatus::Fail)
            continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::TextWrapped("Measured out-of-band suppression at %s MHz: %s dB (minimum %s dB)",
                           shortestDecimal(point.frequency_Hz / 1e6).c_str(),
                           point.suppression_dB
                               ? rf_view_ui::formatDb(*point.suppression_dB).c_str()
                               : "unavailable",
                           rf_view_ui::formatDb(point.min_dB).c_str());
        ImGui::PopID();
    }
    if (measurement) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextWrapped("Point A: %s", measurement->point_a.c_str());
        ImGui::TextWrapped("Point B: %s", measurement->point_b.c_str());
        if (measurement->sweep_start_Hz && measurement->sweep_stop_Hz)
            ImGui::TextWrapped("Sweep: %s to %s MHz (%zu points)",
                               shortestDecimal(*measurement->sweep_start_Hz / 1e6).c_str(),
                               shortestDecimal(*measurement->sweep_stop_Hz / 1e6).c_str(),
                               measurement->sweep_points);
        else
            ImGui::TextUnformatted("Sweep: unavailable");
        if (!measurement->reason.empty())
            ImGui::TextWrapped("Incomplete: %s", measurement->reason.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Open Network Analyzer") && open_analyzer)
            open_analyzer();
    }
    if (config.output_power && !config.measurement_conditions.input_level_dBm)
        rf_view_ui::hint("Output power is measured only with an input level set in the form.");
    if (config.snr && !config.measurement_conditions.input_level_dBm)
        rf_view_ui::hint("SNR is measured only with an input level set in the form.");
    drawP1dBPlot(config, performance);
    return height;
}

float drawBudgetPrediction(const RfBudgetEvaluation &evaluation, const RfBudgetModeResult *budget,
                           const ReceiverRequirementsConfig *config, bool neutral,
                           int &scroll_direction, int &scroll_wait) {
    if (!evaluation.not_evaluated_reason.empty() ||
        (budget && budget->status == RfBudgetModeStatus::NotConfigured)) {
        rf_view_ui::sectionHeader("Budget prediction");
        // An invalid or unevaluated budget returns no mode results at all. Saying "not budgeted"
        // there would hide the real reason.
        if (!evaluation.not_evaluated_reason.empty()) {
            rf_view_ui::hint(evaluation.not_evaluated_reason.c_str());
            return 0.0f;
        }
        rf_view_ui::hint("The mode has no requirements.");
        return 0.0f;
    }
    rf_view_ui::sectionHeader("Budget prediction");
    if (!budget) {
        rf_view_ui::hint(kNotBudgetedHint.c_str());
        return 0.0f;
    }
    if (budget->status == RfBudgetModeStatus::NotBudgeted) {
        rf_view_ui::hint(kNotBudgetedHint.c_str());
        return 0.0f;
    }
    if (budget->cascades.empty())
        ImGui::TextDisabled("No output is reached by this mode.");
    float scroll_max_x = 0.0f;
    const ImGuiStyle &style = ImGui::GetStyle();
    if (!budget->cascades.empty()) {
        if (ImGui::Button("Previous verdicts")) {
            scroll_direction = -1;
            scroll_wait = 2;
            ImGui::SetScrollHereY(0.1f);
        }
        const float next_width = ImGui::CalcTextSize("Next verdicts").x +
                                 2.0f * style.FramePadding.x + style.ItemSpacing.x;
        if (ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x -
                ImGui::GetItemRectMax().x >=
            next_width)
            ImGui::SameLine();
        if (ImGui::Button("Next verdicts")) {
            scroll_direction = 1;
            scroll_wait = 2;
            ImGui::SetScrollHereY(0.1f);
        }
    }
    const float header_height = ImGui::GetTextLineHeight() + 2.0f * style.CellPadding.y;
    // Status badges add 2 px above and below their text (rf_view_ui::tag).
    const float row_height = header_height + 4.0f;
    const float table_height = header_height +
                               row_height * static_cast<float>(budget->cascades.size()) +
                               style.ScrollbarSize;
    if (!budget->cascades.empty() &&
        ImGui::BeginTable("budget_prediction", 9,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX |
                              ImGuiTableFlags_NoSavedSettings,
                          ImVec2(0.0f, table_height))) {
        ImGui::TableSetupScrollFreeze(1, 0);
        constexpr rf_view_ui::HeaderColumn columns[] = {
            {"Output", "Output"},
            {"Overall", "Overall"},
            {"Gain", "Gain"},
            {"NF", "Noise figure"},
            {"Output power", "Output power"},
            {"IIP3", "IIP3"},
            {"P1dB", "Input P1dB"},
            {"SNR", "SNR"},
            {"OOB", "Out-of-band suppression"},
        };
        float output_width = ImGui::CalcTextSize("Output").x;
        const float max_output_width = ImGui::CalcTextSize("Receiver output...").x;
        for (const RfBudgetCascade &cascade : budget->cascades)
            output_width = std::max(output_width, ImGui::CalcTextSize(cascade.output.c_str()).x);
        output_width = std::min(output_width, max_output_width);
        // Leave room for a complete status beside the frozen output at large fonts.
        const float status_width =
            ImGui::CalcTextSize("Invalid configuration").x + 4.0f * style.CellPadding.x + 8.0f;
        output_width =
            std::min(output_width, std::max(0.0f, ImGui::GetWindowWidth() - status_width));
        ImGui::TableSetupColumn(columns[0].header, ImGuiTableColumnFlags_WidthFixed, output_width);
        for (std::size_t i = 1; i < std::size(columns); ++i)
            ImGui::TableSetupColumn(columns[i].header);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        if (scroll_direction != 0 && scroll_wait > 0)
            --scroll_wait;
        else if (scroll_direction != 0 && ImGui::GetScrollMaxX() > 0.0f) {
            const ImGuiTable *table = ImGui::GetCurrentTable();
            const float frozen_right = table->Columns[0].MaxX;
            const float right = table->InnerClipRect.Max.x;
            float delta = 0.0f;
            if (scroll_direction > 0) {
                for (int i = 1; i < table->ColumnsCount; ++i) {
                    const auto &column = table->Columns[i];
                    if (column.MaxX > right + 1.0f && column.MinX > frozen_right + 1.0f) {
                        delta = column.MinX - frozen_right;
                        break;
                    }
                }
                if (delta == 0.0f)
                    delta = right - frozen_right;
            } else {
                for (int i = table->ColumnsCount - 1; i >= 1; --i) {
                    const auto &column = table->Columns[i];
                    if (column.MinX < frozen_right - 1.0f) {
                        delta = column.MinX - frozen_right;
                        break;
                    }
                }
            }
            ImGui::SetScrollX(ImGui::GetScrollX() + delta);
            scroll_direction = 0;
        } else if (scroll_direction != 0)
            scroll_direction = 0;
        for (std::size_t i = 0; i < std::size(columns); ++i) {
            ImGui::TableSetColumnIndex(static_cast<int>(i));
            ImGui::TableHeader(columns[i].header);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", columns[i].name);
        }
        for (const RfBudgetCascade &cascade : budget->cascades) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto measure = [](std::string_view text) {
                return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
            };
            std::string name = cascade.output;
            std::replace(name.begin(), name.end(), '\n', ' ');
            std::replace(name.begin(), name.end(), '\r', ' ');
            const std::string shown = fitTextToWidth(name, output_width, measure);
            ImGui::TextUnformatted(shown.c_str());
            if (shown != cascade.output && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", cascade.output.c_str());
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(
                ReceiverMetricEvaluation{cascade.verdict.overall, std::nullopt, std::nullopt},
                neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.gain, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.noise_figure, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.output_power, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.iip3, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.p1db, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.snr, neutral);
            ImGui::TableNextColumn();
            rf_view_ui::metricStatus(cascade.verdict.oob_suppression, neutral);
        }
        scroll_max_x = ImGui::GetScrollMaxX();
        ImGui::EndTable();
    }
    for (const RfBudgetUnreachedOutput &unreached : budget->unreached)
        ImGui::TextColored(rf_view_ui::warnColor(), "%s: %s", unreached.output.c_str(),
                           unreached.reason.c_str());
    if (config && !budget->cascades.empty()) {
        const auto range_has_value = [](const RfBudgetFigureRange &range) {
            return range.minimum || range.maximum;
        };
        const auto range_text = [](const RfBudgetFigureRange &range, const char *unit) {
            if (!range.minimum || !range.maximum)
                return std::string("unavailable");
            return rf_view_ui::rangeText(*range.minimum, *range.maximum) + " " + unit;
        };
        bool any = false;
        for (const RfBudgetCascade &cascade : budget->cascades) {
            const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, *config);
            any = any || range_has_value(figures.phase_noise_snr_dB) ||
                  range_has_value(figures.reciprocal_mixing_floor_dBm);
        }
        if (any) {
            rf_view_ui::sectionHeader("Phase-noise prediction");
            rf_view_ui::hint("Analytic LO phase noise; add blockers in RF Budget for reciprocal "
                             "mixing.");
            for (const RfBudgetCascade &cascade : budget->cascades) {
                const RfBudgetOutputFigures figures = summarizeRfBudgetFigures(cascade, *config);
                ImGui::Text("%s: phase-noise-limited SNR %s, reciprocal mixing floor %s",
                            cascade.output.c_str(),
                            range_text(figures.phase_noise_snr_dB, "dB").c_str(),
                            range_text(figures.reciprocal_mixing_floor_dBm, "dBm").c_str());
            }
        }
    }
    return scroll_max_x;
}
} // namespace

ReceiverMeasurementContext
receiverMeasurementContext(const NodeGraphEngine &graph, const IMeasurementChainHost &host,
                           int point_a, int point_b, const std::vector<double> &frequencies,
                           const ReceiverRequirementsConfig &config,
                           const ReceiverRequirementsEvaluation &result, bool in_progress) {
    ReceiverMeasurementContext context;
    const auto label = [&graph](int pin) {
        if (pin < 0)
            return std::string("Not selected");
        for (const auto &node : graph.nodes()) {
            for (std::size_t i = 0; i < node.output_pin_ids.size(); ++i) {
                if (node.output_pin_ids[i] == pin)
                    return node.label + " OUT" + std::to_string(i + 1);
            }
        }
        return std::string("Unavailable (stale selection)");
    };
    context.point_a = label(point_a);
    context.point_b = label(point_b);
    context.supported_path =
        static_cast<bool>(findMeasurementChainPath(graph, host, point_a, point_b));
    for (double frequency : frequencies) {
        if (!std::isfinite(frequency))
            continue;
        if (!context.sweep_start_Hz)
            context.sweep_start_Hz = frequency;
        context.sweep_stop_Hz = frequency;
        ++context.sweep_points;
    }
    if (config.snr && !config.gain && !config.nf_max_dB && !config.output_power &&
        !config.iip3_min_dBm && !config.input_p1db_min_dBm && !result.snr_measured) {
        context.reason = "SNR has no measured samples for this sweep.";
    } else if (context.point_a == "Not selected" || context.point_b == "Not selected" ||
               context.point_a == "Unavailable (stale selection)" ||
               context.point_b == "Unavailable (stale selection)") {
        context.reason = "Select valid Point A and Point B.";
    } else if (!context.supported_path) {
        context.reason = "No supported measurement path connects Point A to Point B.";
    } else if (!context.sweep_start_Hz) {
        context.reason = "No analyzer sweep is available.";
    } else if (*context.sweep_start_Hz > *context.sweep_stop_Hz) {
        context.reason = "Analyzer sweep start is above its stop.";
    } else if (config.gain || config.nf_max_dB || config.output_power || config.iip3_min_dBm ||
               config.input_p1db_min_dBm || config.snr) {
        const bool in_band = std::any_of(frequencies.begin(), frequencies.end(), [&](double f) {
            return std::isfinite(f) && f >= config.band_start_Hz && f <= config.band_stop_Hz;
        });
        const auto unavailable = [](const ReceiverMetricEvaluation &metric) {
            return metric.missing_samples || metric.status == ReceiverRequirementStatus::Incomplete;
        };
        const bool other_unavailable =
            unavailable(result.gain) || unavailable(result.noise_figure) ||
            unavailable(result.output_power) || unavailable(result.iip3) ||
            unavailable(result.snr) || unavailable(result.oob_suppression);
        if (!in_band)
            context.reason = "No sweep sample lies in the requirements band.";
        else if (*context.sweep_start_Hz > config.band_start_Hz ||
                 *context.sweep_stop_Hz < config.band_stop_Hz)
            context.reason = "The sweep does not cover the requirements band.";
        else if (in_progress && (other_unavailable || unavailable(result.p1db)))
            context.reason = "Receiver measurement is in progress.";
        else if (other_unavailable)
            context.reason = "One or more enabled measurement samples are unavailable.";
        else if (unavailable(result.p1db))
            context.reason = config.input_p1db_min_dBm && !result.p1db.observed_min
                                 ? "No 1 dB compression point was reached within the P1dB "
                                   "input sweep."
                                 : "One or more enabled measurement samples are unavailable.";
    }
    return context;
}

ReceiverRequirementStatusTone receiverRequirementStatusTone(ReceiverRequirementStatus status) {
    switch (status) {
    case ReceiverRequirementStatus::Pass:
        return ReceiverRequirementStatusTone::PassGreen;
    case ReceiverRequirementStatus::Fail:
        return ReceiverRequirementStatusTone::FailRed;
    case ReceiverRequirementStatus::NotConfigured:
    case ReceiverRequirementStatus::InvalidConfiguration:
    case ReceiverRequirementStatus::Incomplete:
        return ReceiverRequirementStatusTone::Neutral;
    }
    return ReceiverRequirementStatusTone::Neutral;
}

void ReceiverRequirementsWidget::setFrequency(std::array<char, 128> &typed, HzText &text,
                                              double hz) {
    std::array<char, 128> exact{};
    setNumber(exact, hz);
    text.hz = exact.data();
    std::snprintf(typed.data(), typed.size(), "%s", shortestMhzText(hz).c_str());
    text.shown = typed;
}

std::string ReceiverRequirementsWidget::draftFrequency(const std::array<char, 128> &typed,
                                                       const HzText &text) {
    if (std::strcmp(typed.data(), text.shown.data()) == 0)
        return text.hz;
    // Malformed or non-finite text goes to the draft as typed, so the parser refuses it as usual.
    const auto mhz = parseReceiverRequirementsNumber(typed.data());
    if (!mhz)
        return typed.data();
    if (auto hz = mhzTextToHzText(typed.data()))
        return *hz;
    std::array<char, 128> hz{};
    setNumber(hz, *mhz * 1e6);
    return hz.data();
}

ReceiverRequirementsDraft ReceiverRequirementsWidget::makeDraft() const {
    ReceiverRequirementsDraft draft;
    draft.band_start_Hz = draftFrequency(m_buffers[0], m_band_start_hz);
    draft.band_stop_Hz = draftFrequency(m_buffers[1], m_band_stop_hz);
    draft.gain_min_dB = m_buffers[2].data();
    draft.gain_max_dB = m_buffers[3].data();
    draft.nf_max_dB = m_buffers[4].data();
    draft.output_power_min_dBm = m_buffers[5].data();
    draft.output_power_max_dBm = m_buffers[6].data();
    draft.iip3_min_dBm = m_buffers[7].data();
    draft.iip3_tone_spacing_Hz = draftFrequency(m_buffers[8], m_tone_spacing_hz);
    draft.iip3_input_start_dBm = m_buffers[9].data();
    draft.iip3_input_stop_dBm = m_buffers[10].data();
    draft.iip3_input_step_dB = m_buffers[11].data();
    draft.input_p1db_min_dBm = m_buffers[15].data();
    draft.p1db_input_start_dBm = m_buffers[16].data();
    draft.p1db_input_stop_dBm = m_buffers[17].data();
    draft.p1db_input_step_dB = m_buffers[18].data();
    draft.gain_enabled = m_gain_enabled;
    draft.noise_figure_enabled = m_nf_enabled;
    draft.output_power_enabled = m_output_power_enabled;
    draft.iip3_enabled = m_iip3_enabled;
    draft.p1db_enabled = m_p1db_enabled;
    draft.input_level_dBm = m_buffers[12].data();
    draft.snr_enabled = m_snr_enabled;
    draft.snr_min_dB = m_buffers[13].data();
    draft.snr_bandwidth_Hz = draftFrequency(m_buffers[14], m_snr_bandwidth_hz);
    draft.oob_suppression.reserve(m_oob_rows.size());
    for (const auto &row : m_oob_rows)
        draft.oob_suppression.push_back(
            {row.anchor, draftFrequency(row.offset, row.offset_hz), row.min.data()});
    return draft;
}

void ReceiverRequirementsWidget::fillModeName(const ReceiverRequirementsSet &set) {
    m_mode_name.fill('\0');
    m_name_selected = set.selected;
    if (set.selected < set.modes.size()) {
        const std::string &name = set.modes[set.selected].name;
        std::snprintf(m_mode_name.data(), m_mode_name.size(), "%s", name.c_str());
    }
}

void ReceiverRequirementsWidget::resetDraft(const ReceiverRequirementsSet &set) {
    for (auto &buffer : m_buffers)
        buffer.fill('\0');
    m_oob_rows.clear();
    m_band_start_hz = {};
    m_band_stop_hz = {};
    m_tone_spacing_hz = {};
    m_snr_bandwidth_hz = {};
    m_gain_enabled = m_nf_enabled = m_output_power_enabled = m_iip3_enabled = false;
    m_p1db_enabled = false;
    m_snr_enabled = false;
    const auto state = selectedReceiverRequirementsState(set);
    if (state.config && state.invalid_reason.empty()) {
        const auto &config = *state.config;
        setFrequency(m_buffers[0], m_band_start_hz, config.band_start_Hz);
        setFrequency(m_buffers[1], m_band_stop_hz, config.band_stop_Hz);
        if (config.gain) {
            m_gain_enabled = true;
            setNumber(m_buffers[2], config.gain->minimum_dB);
            setNumber(m_buffers[3], config.gain->maximum_dB);
        }
        if (config.nf_max_dB) {
            m_nf_enabled = true;
            setNumber(m_buffers[4], *config.nf_max_dB);
        }
        if (config.output_power) {
            m_output_power_enabled = true;
            setNumber(m_buffers[5], config.output_power->minimum_dBm);
            setNumber(m_buffers[6], config.output_power->maximum_dBm);
        }
        if (config.iip3_min_dBm) {
            m_iip3_enabled = true;
            setNumber(m_buffers[7], *config.iip3_min_dBm);
        }
        if (config.measurement_conditions.iip3) {
            const auto &settings = *config.measurement_conditions.iip3;
            setFrequency(m_buffers[8], m_tone_spacing_hz, settings.tone_spacing_Hz);
            setNumber(m_buffers[9], settings.input_start_dBm);
            setNumber(m_buffers[10], settings.input_stop_dBm);
            setNumber(m_buffers[11], settings.input_step_dB);
        }
        if (config.input_p1db_min_dBm) {
            m_p1db_enabled = true;
            setNumber(m_buffers[15], *config.input_p1db_min_dBm);
        }
        if (config.measurement_conditions.p1db) {
            const auto &settings = *config.measurement_conditions.p1db;
            setNumber(m_buffers[16], settings.input_start_dBm);
            setNumber(m_buffers[17], settings.input_stop_dBm);
            setNumber(m_buffers[18], settings.input_step_dB);
        }
        if (config.snr) {
            m_snr_enabled = true;
            setNumber(m_buffers[13], config.snr->minimum_dB);
            setFrequency(m_buffers[14], m_snr_bandwidth_hz, config.snr->bandwidth_Hz);
        }
        if (config.measurement_conditions.input_level_dBm)
            setNumber(m_buffers[12], *config.measurement_conditions.input_level_dBm);
        for (const auto &point : config.oob_suppression) {
            OobRow row;
            row.anchor = point.anchor == ReceiverOOBSuppressionAnchor::BandStart ? 0 : 1;
            setFrequency(row.offset, row.offset_hz, point.offset_Hz);
            setNumber(row.min, point.min_dB);
            m_oob_rows.push_back(row);
        }
    }
    m_baseline = makeDraft();
    m_snapshot = set;
    fillModeName(set);
    m_initialized = true;
    m_error.clear();
    m_reveal_error = false;
    m_mode_error.clear();
    m_notice.clear();
}

void ReceiverRequirementsWidget::drawModeBar(ReceiverRequirementsSet &set, bool has_modes,
                                             std::size_t selected_index, bool unapplied,
                                             const RfBudget *records) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const auto button_width = [](const char *label) {
        return ImGui::CalcTextSize(label).x + 2.0f * ImGui::GetStyle().FramePadding.x;
    };
    // A combo or text field draws its label after the frame, so a row must
    // reserve the label too, not just the frame width.
    const auto trailing_label = [](const char *label) {
        return ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemInnerSpacing.x;
    };

    rf_view_ui::sectionHeader("Mode");
    ImGui::BeginDisabled(unapplied);
    // Row 1: the selector, then the destructive Remove at the end of the row
    // behind the wider gap every destructive control keeps.
    const float remove_width = button_width("Remove mode");
    const float selector_label = trailing_label("Mode");
    const float selector_row_width = ImGui::GetContentRegionAvail().x;
    // A first frame of a small window can report less width than the 150 px
    // floor, so compose the bound instead of std::clamp (which asserts when
    // the upper bound falls below the lower one).
    const float selector_width =
        std::min(selector_row_width,
                 std::max(kMinFlowFrameWidth, selector_row_width - selector_label - remove_width -
                                                  3.0f * style.ItemSpacing.x));
    const ImVec2 selector_pos = ImGui::GetCursorScreenPos();
    const float content_right = selector_pos.x + selector_row_width;
    m_mode_labels.clear();
    for (std::size_t index = 0; index < set.modes.size(); ++index)
        m_mode_labels.push_back(comboLabel(set, records, index));
    m_mode_preview = has_modes ? m_mode_labels[selected_index] : "No modes";
    ImGui::SetNextItemWidth(selector_width);
    if (ImGui::BeginCombo("Mode", m_mode_preview.c_str())) {
        for (std::size_t index = 0; index < set.modes.size(); ++index) {
            ImGui::PushID(static_cast<int>(index));
            const bool selected = index == selected_index;
            // Choosing a mode changes the view, not the project, so nothing is marked dirty.
            const std::string label = m_mode_labels[index];
            if (ImGui::Selectable(label.c_str(), selected) && !selected &&
                selectReceiverRequirementsMode(set, index))
                resetDraft(set);
            if (selected)
                ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    // The Remove button joins only while the space it needs remains beside the
    // selector and its trailing label (the cursor has already moved below).
    if (content_right - selector_pos.x - selector_width - selector_label >=
        remove_width + 3.0f * style.ItemSpacing.x)
        ImGui::SameLine(0.0f, 3.0f * style.ItemSpacing.x);
    if (ui::dangerButton("Remove mode")) {
        if (has_modes) {
            m_remove_id = set.modes[selected_index].id;
            ImGui::OpenPopup(kRemoveModeTitle);
        } else {
            m_mode_error = "Add a mode before removing.";
        }
    }
    // Row 2: the name field carries the Add/Rename pair.
    const float add_width = button_width("Add mode");
    const float rename_width = button_width("Rename mode");
    const float name_label = trailing_label("Mode name");
    const ImVec2 name_pos = ImGui::GetCursorScreenPos();
    const float name_row_width = ImGui::GetContentRegionAvail().x;
    const float name_row_right = name_pos.x + name_row_width;
    const float name_width =
        std::min(name_row_width,
                 std::max(kMinFlowFrameWidth, name_row_width - name_label - add_width -
                                                  rename_width - 2.0f * style.ItemSpacing.x));
    ImGui::SetNextItemWidth(name_width);
    if (m_focus_mode_name) {
        ImGui::SetKeyboardFocusHere();
        m_focus_mode_name = false;
    }
    if (ImGui::InputText("Mode name", m_mode_name.data(), m_mode_name.size()))
        m_mode_error.clear();
    // The Add button joins only beside the name field and its trailing label.
    if (name_row_right - name_pos.x - name_width - name_label >= add_width + style.ItemSpacing.x)
        ImGui::SameLine();
    if (ImGui::Button("Add mode")) {
        std::string error;
        if (addReceiverRequirementsMode(set, m_mode_name.data(), error)) {
            resetDraft(set);
            if (onChange)
                onChange();
        } else {
            m_mode_error = std::move(error);
        }
    }
    if (name_row_right - ImGui::GetItemRectMax().x >= rename_width + style.ItemSpacing.x)
        ImGui::SameLine();
    if (ImGui::Button("Rename mode")) {
        if (!has_modes) {
            m_mode_error = "Add a mode before renaming.";
        } else {
            std::string error;
            if (renameReceiverRequirementsMode(set, set.selected, m_mode_name.data(), error)) {
                resetDraft(set);
                if (onChange)
                    onChange();
            } else {
                m_mode_error = std::move(error);
            }
        }
    }
    ImGui::EndDisabled();
    if (has_modes)
        rf_view_ui::hint("Add mode copies applied band, limits, input; edits independent; "
                         "RF Budget overrides not copied.");
    // Removing a mode deletes its limits, so it waits for confirmation. The mode is matched by its
    // id when confirmed, so a set changed meanwhile never removes a different mode.
    if (ImGui::BeginPopupModal(kRemoveModeTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const ReceiverRequirementsMode *pending = findReceiverRequirementsMode(set, m_remove_id);
        ImGui::Text("Remove mode \"%s\" and its requirement limits?",
                    pending ? pending->name.c_str() : "");
        if (ImGui::Button("Keep mode", ImVec2(120.0f, 0.0f)))
            ImGui::CloseCurrentPopup();
        ImGui::SameLine(0.0f, 3.0f * ImGui::GetStyle().ItemSpacing.x);
        if (ui::dangerButton("Remove", ImVec2(120.0f, 0.0f))) {
            for (std::size_t index = 0; index < set.modes.size(); ++index) {
                if (set.modes[index].id == m_remove_id &&
                    removeReceiverRequirementsMode(set, index)) {
                    resetDraft(set);
                    if (onChange)
                        onChange();
                    break;
                }
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // Mode feedback is shown only when needed; the copy guidance stays visible.
    if (!m_mode_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rf_view_ui::failColor());
        ImGui::TextWrapped("%s", m_mode_error.c_str());
        ImGui::PopStyleColor();
    } else if (!m_notice.empty()) {
        ImGui::TextDisabled("%s", m_notice.c_str());
    } else if (unapplied) {
        ImGui::TextDisabled("Apply or cancel edits to change modes");
    } else if (!has_modes) {
        rf_view_ui::hint(kNoModesHint);
    }
}

void ReceiverRequirementsWidget::drawLimitsForm() {
    // The band leads: every other limit, and each out-of-band point, is measured against it.
    const float numeric = numericFieldWidth(kFieldWidth, kNumericSample);
    const float numeric_min = numericFieldWidth(0.0f, kNumericSample);
    const float frequency = numericFieldWidth(kFieldWidth, kFrequencySample);
    const float frequency_min = numericFieldWidth(0.0f, kFrequencySample);
    const std::vector<FormRow> rows = {
        {nullptr,
         nullptr,
         true,
         {numberCell(kLabels[0], &m_buffers[0], frequency, frequency_min),
          numberCell(kLabels[1], &m_buffers[1], frequency, frequency_min)},
         nullptr,
         containsError(m_error, "Requirement band")},
        {"Enable gain",
         &m_gain_enabled,
         m_gain_enabled,
         {numberCell(kLabels[2], &m_buffers[2], numeric, numeric_min),
          numberCell(kLabels[3], &m_buffers[3], numeric, numeric_min)},
         nullptr,
         containsError(m_error, "gain") || containsError(m_error, "Gain")},
        {"Enable noise figure",
         &m_nf_enabled,
         m_nf_enabled,
         {numberCell(kLabels[4], &m_buffers[4], numeric, numeric_min)},
         nullptr,
         containsError(m_error, "Noise figure")},
        {"Enable output power",
         &m_output_power_enabled,
         m_output_power_enabled,
         {numberCell(kLabels[5], &m_buffers[5], numeric, numeric_min),
          numberCell(kLabels[6], &m_buffers[6], numeric, numeric_min)},
         nullptr,
         (containsError(m_error, "Output power") || containsError(m_error, "output power")) &&
             !containsError(m_error, "input level") && !containsError(m_error, "Input level")},
        // The shared input condition stays editable whether or not output power is enabled.
        {nullptr,
         nullptr,
         true,
         {numberCell(kLabels[12], &m_buffers[12], numeric, numeric_min)},
         "Power/SNR need input; Apply flags missing.",
         containsError(m_error, "input level") || containsError(m_error, "Input level")},
        {"Enable IIP3",
         &m_iip3_enabled,
         m_iip3_enabled,
         {numberCell(kLabels[7], &m_buffers[7], numeric, numeric_min),
          numberCell(kLabels[8], &m_buffers[8], frequency, frequency_min),
          numberCell(kLabels[9], &m_buffers[9], numeric, numeric_min),
          numberCell(kLabels[10], &m_buffers[10], numeric, numeric_min),
          numberCell(kLabels[11], &m_buffers[11], numeric, numeric_min)},
         nullptr,
         containsError(m_error, "IIP3")},
        {"Enable P1dB",
         &m_p1db_enabled,
         m_p1db_enabled,
         {numberCell(kLabels[15], &m_buffers[15], numeric, numeric_min),
          numberCell(kLabels[16], &m_buffers[16], numeric, numeric_min),
          numberCell(kLabels[17], &m_buffers[17], numeric, numeric_min),
          numberCell(kLabels[18], &m_buffers[18], numeric, numeric_min)},
         nullptr,
         containsError(m_error, "P1dB")},
        {"Enable SNR",
         &m_snr_enabled,
         m_snr_enabled,
         {numberCell(kLabels[13], &m_buffers[13], numeric, numeric_min),
          numberCell(kLabels[14], &m_buffers[14], frequency, frequency_min)},
         nullptr,
         containsError(m_error, "SNR") && !containsError(m_error, "input level")},
    };
    drawAlignedForm(rows, m_error, &m_reveal_error);
}

// The OOB heading. SeparatorText cannot wrap, so a heading wider than the content is drawn as
// wrapped text above a full-width separator; otherwise it is the usual section heading.
void oobHeading(const char *label) {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float needed = ImGui::CalcTextSize(label).x + 2.0f * style.SeparatorTextPadding.x;
    ImGui::Spacing();
    if (needed <= ImGui::GetContentRegionAvail().x) {
        ImGui::SeparatorText(label);
    } else {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(label);
        ImGui::PopTextWrapPos();
        ImGui::Separator();
    }
    ImGui::Spacing();
}

void ReceiverRequirementsWidget::drawOobPoints() {
    oobHeading("Out-of-band suppression");
    rf_view_ui::hint("Measured and budget Overall both include P1dB, SNR and OOB when "
                     "configured. OOB needs gain: point <= Gain min - Min; paths may differ.");
    ImGui::BeginDisabled(m_oob_rows.size() >= kMaxReceiverOOBSuppressionPoints);
    // "Add OOB point###Add out-of-band point": the visible label is short for a large font, and the
    // ID hashes from "###" onward, so it stays that of the full label and existing selectors match.
    const bool add_pressed = ImGui::Button("Add OOB point###Add out-of-band point");
    if (add_pressed)
        m_oob_rows.push_back(OobRow{});
    ImGui::EndDisabled();
    char counter[16];
    std::snprintf(counter, sizeof(counter), "%zu/%zu", m_oob_rows.size(),
                  kMaxReceiverOOBSuppressionPoints);
    // The counter joins the button's line only when its text fits beside the button.
    const float room =
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - ImGui::GetItemRectMax().x;
    if (room >= ImGui::CalcTextSize(counter).x + ImGui::GetStyle().ItemSpacing.x)
        ImGui::SameLine();
    ImGui::TextDisabled("%s", counter);
    std::size_t error_row = m_oob_rows.size();
    if (containsError(m_error, "Out-of-band") && !containsError(m_error, "gain limits")) {
        auto prefix = makeDraft();
        for (std::size_t i = 0; i < m_oob_rows.size(); ++i) {
            prefix.oob_suppression.resize(i + 1);
            std::string reason;
            parseReceiverRequirementsDraft(prefix, reason);
            if (reason == m_error) {
                error_row = i;
                break;
            }
            prefix = makeDraft();
        }
    }
    // The rows share one aligned grid: anchor, offset and min columns, then the remove action.
    const float numeric = numericFieldWidth(kFieldWidth, kFrequencySample);
    const float numeric_min = numericFieldWidth(0.0f, kFrequencySample);
    const float short_numeric = numericFieldWidth(kMinFieldWidth, kShortNumericSample);
    const float short_min = numericFieldWidth(0.0f, kShortNumericSample);
    const float remove_frame =
        ImGui::CalcTextSize("Remove point").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const char *anchors[] = {"Band start", "Band stop"};
    const std::string band_start_hz = draftFrequency(m_buffers[0], m_band_start_hz);
    const std::string band_stop_hz = draftFrequency(m_buffers[1], m_band_stop_hz);
    std::vector<std::string> previews;
    previews.reserve(m_oob_rows.size());
    std::vector<FormRow> rows;
    rows.reserve(m_oob_rows.size());
    std::size_t pressed = m_oob_rows.size();
    for (std::size_t row = 0; row < m_oob_rows.size(); ++row) {
        OobRow &oob = m_oob_rows[row];
        previews.push_back(oobRowFrequencyText(band_start_hz, band_stop_hz, oob.anchor,
                                               draftFrequency(oob.offset, oob.offset_hz)));
        FormCell anchor{"Anchor", kAnchorComboWidth, false,
                        [&oob, &anchors](float width, bool hidden) {
                            ImGui::SetNextItemWidth(width);
                            if (hidden)
                                submitUnderLabelId(
                                    "Anchor", [&] { ImGui::Combo("", &oob.anchor, anchors, 2); });
                            else
                                ImGui::Combo("Anchor", &oob.anchor, anchors, 2);
                        }};
        FormCell remove{"", remove_frame, true, [row, &pressed](float, bool) {
                            if (ui::dangerSmallButton("Remove point"))
                                pressed = row;
                        }};
        // The preview is not a grid cell: it is drawn on its own line beneath the row, so its text
        // never sets a column width. `previews` is reserved, so the note's pointer stays valid.
        rows.push_back(FormRow{
            nullptr,
            nullptr,
            true,
            {anchor, frequencyNumberCell("Offset (MHz)", &oob.offset, numeric, numeric_min),
             numberCell("Min (dB)", &oob.min, short_numeric, short_min), remove},
            previews.back().c_str(),
            row == error_row,
            static_cast<int>(row),
            true,
        });
    }
    drawAlignedForm(rows, m_error, &m_reveal_error);
    if (pressed < m_oob_rows.size())
        m_oob_rows.erase(m_oob_rows.begin() + static_cast<std::ptrdiff_t>(pressed));
}

void ReceiverRequirementsWidget::drawApplyBar(ReceiverRequirementsSet &set) {
    const auto draft = makeDraft();
    const bool pending_edits = !sameDraft(draft, m_baseline);
    if (pending_edits) {
        // The theme's hover/active shades make the primary action stand out while an edit is
        // pending, without introducing a colour outside the design system.
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_Header));
    }
    if (ImGui::Button("Apply requirements")) {
        std::string error;
        if (applyReceiverRequirementsDraftToSelectedMode(set, draft, error)) {
            const bool changed = !(set == m_snapshot);
            resetDraft(set);
            if (changed && onChange)
                onChange();
        } else {
            m_error = std::move(error);
            m_error_draft = draft;
            m_reveal_error = true;
        }
    }
    if (pending_edits)
        ImGui::PopStyleColor(3);
    // Applying resets the draft, so the pending state is re-read: the stacked
    // result table appears in the same frame the edit was accepted instead of
    // one frame later.
    const bool still_pending = !sameDraft(makeDraft(), m_baseline);
    // Cancel joins Apply's line only when its measured width fits beside Apply.
    const float cancel_width =
        ImGui::CalcTextSize("Cancel").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const float room =
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - ImGui::GetItemRectMax().x;
    if (room >= cancel_width + ImGui::GetStyle().ItemSpacing.x)
        ImGui::SameLine();
    ImGui::BeginDisabled(!still_pending && m_error.empty());
    if (ImGui::Button("Cancel")) {
        m_focus_mode_name = ImGui::IsItemFocused();
        resetDraft(set);
    }
    ImGui::EndDisabled();
    // The status joins the Cancel line only when its text fits; otherwise it wraps below rather
    // than extending the content width.
    const float status_room =
        ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x - ImGui::GetItemRectMax().x;
    const char *status = still_pending ? "Unapplied edits" : "";
    if (status_room >= ImGui::CalcTextSize(status).x + ImGui::GetStyle().ItemSpacing.x)
        ImGui::SameLine();
    rf_view_ui::reservedLine(status);
}

namespace {
bool isConverted(const RfBudgetCascade &cascade) {
    return std::any_of(cascade.stages.begin(), cascade.stages.end(),
                       [](const RfBudgetStageResult &stage) { return stage.is_mixer; });
}
} // namespace

std::string
ReceiverRequirementsWidget::correspondenceText(const ReceiverMeasurementContext *measurement,
                                               const RfBudgetModeResult *budget,
                                               std::uint32_t mode) const {
    const auto *identity =
        measurement && measurement->path_identity && measurement->path_identity->mode == mode
            ? &*measurement->path_identity
            : nullptr;
    const bool reached = budget && std::any_of(budget->cascades.begin(), budget->cascades.end(),
                                               [&](const RfBudgetCascade &cascade) {
                                                   return cascade.output == m_confirmed_output &&
                                                          !isConverted(cascade);
                                               });
    if (identity && m_confirmed_path == *identity && reached)
        return "User-confirmed A/B correspondence: " + m_confirmed_output;
    if (m_confirmed_path)
        return "Path correspondence stale; confirm again.";
    if (budget && !budget->cascades.empty() &&
        std::all_of(budget->cascades.begin(), budget->cascades.end(), isConverted))
        return "Path correspondence unavailable: converted budget outputs use IF frequencies.";
    return "Path correspondence unknown; mode alone does not match paths.";
}

void ReceiverRequirementsWidget::drawCorrespondence(const ReceiverMeasurementContext *measurement,
                                                    const RfBudgetModeResult *budget,
                                                    std::uint32_t mode) {
    const std::string text = correspondenceText(measurement, budget, mode);
    if (text.starts_with("User-confirmed"))
        rf_view_ui::hint(text.c_str());
    else
        validationLine(text.c_str());
    const auto *identity =
        measurement && measurement->path_identity && measurement->path_identity->mode == mode
            ? &*measurement->path_identity
            : nullptr;
    if (!identity || !budget || budget->cascades.empty())
        return;
    if (std::any_of(budget->cascades.begin(), budget->cascades.end(), isConverted))
        validationLine("Frequency-plane mismatch: converted budget outputs use IF frequencies; "
                       "Same Plane measurements cannot be confirmed against them.");
    ImGui::TextUnformatted("Confirm A/B output");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##Confirm A/B output", "Select budget output")) {
        for (std::size_t i = 0; i < budget->cascades.size(); ++i) {
            const auto &cascade = budget->cascades[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(isConverted(cascade));
            if (ImGui::Selectable(cascade.output.c_str())) {
                m_confirmed_path = *identity;
                m_confirmed_output = cascade.output;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    rf_view_ui::hint(
        "Confirm only if the A/B path and live switch throws match this output's "
        "budget route and mode overrides. Confirmation does not verify either verdict.");
}

void ReceiverRequirementsWidget::draw(const char *title, bool *p_open, ReceiverRequirementsSet &set,
                                      const ReceiverRequirementsEvaluation &result,
                                      const RfBudgetEvaluation &budget, const RfBudget *records,
                                      const ReceiverMeasurementContext *measurement,
                                      const ReceiverPerformanceMeasurements *performance) {
    // An external change reloads the draft only when it changes the selected mode.
    // Edits to other modes keep the unapplied draft, which still describes the selected mode.
    if (!m_initialized) {
        resetDraft(set);
    } else if (!(set == m_snapshot)) {
        if (sameSelectedMode(set, m_snapshot)) {
            m_snapshot = set;
        } else {
            const bool discarded_edits = !sameDraft(makeDraft(), m_baseline);
            resetDraft(set);
            if (discarded_edits)
                m_notice = "Selected mode changed elsewhere; unapplied edits were discarded.";
        }
    }
    if (!m_error.empty() && !sameDraft(makeDraft(), m_error_draft)) {
        m_error.clear();
        m_reveal_error = false;
    }

    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    const bool has_modes = !set.modes.empty();
    // validateReceiverRequirementsSet() keeps selected in range; clamp anyway so
    // a test seam writing the set directly cannot index past the modes.
    const std::size_t selected_index =
        has_modes && set.selected < set.modes.size() ? set.selected : 0;
    if (has_modes && set.selected != m_name_selected)
        fillModeName(set);
    bool unapplied = !sameDraft(makeDraft(), m_baseline);
    const auto evaluated_mode = has_modes ? set.modes[selected_index].id : 0;

    drawModeBar(set, has_modes, selected_index, unapplied, records);
    if (!has_modes && !set.invalid_reason.empty())
        validationLine("Invalid configuration: " + set.invalid_reason);

    if (!has_modes) {
        ImGui::End();
        return;
    }
    // Mode operations above may have reloaded the draft.
    unapplied = !sameDraft(makeDraft(), m_baseline);

    const ReceiverRequirementsState state = selectedReceiverRequirementsState(set);
    const auto current_mode = set.modes.empty() ? 0 : set.modes[set.selected].id;
    const RfBudgetModeResult *budget_mode =
        current_mode == evaluated_mode ? findRfBudgetModeResult(budget, current_mode) : nullptr;
    const auto drawCoverage = [&] {
        if (state.config && state.invalid_reason.empty()) {
            const auto &config = *state.config;
            const auto measured = receiverMeasuredCoverage(config);
            const auto predicted = measured;
            rf_view_ui::hint(
                ("Measured Overall covers: " + (measured.empty() ? "none" : measured)).c_str());
            rf_view_ui::hint(
                ("Predicted Overall covers: " + (predicted.empty() ? "none" : predicted)).c_str());
        }
        ImGui::BeginDisabled(!sameDraft(makeDraft(), m_baseline));
        drawCorrespondence(measurement, budget_mode, current_mode);
        ImGui::EndDisabled();
    };
    const float avail = ImGui::GetContentRegionAvail().x;
    m_budget_prediction_scroll_max_x = 0.0f;
    m_measured_result_height = 0.0f;
    m_measured_word_overhang_px = 0.0f;
    if (avail >= kSideBySideWidth) {
        // Wide docks: the form and the results share the row, so the verdict
        // stays visible while the limits are being edited.
        if (ImGui::BeginTable("requirements_panes", 2,
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
            const float left =
                std::min(avail * 0.6f, std::max(kLeftPaneMinWidth, avail - kResultsPaneWidth));
            ImGui::TableSetupColumn("limits", ImGuiTableColumnFlags_WidthFixed, left);
            ImGui::TableSetupColumn("results", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            drawLimitsForm();
            ImGui::TableNextColumn();
            // The results show the applied limits even while a draft is pending; the note says so.
            if (unapplied)
                rf_view_ui::hint("Results show the applied limits until you Apply or Cancel.");
            m_measured_result_height =
                drawEvaluation(state, result, m_measured_word_overhang_px, unapplied, measurement,
                               performance, onOpenNetworkAnalyzer, onShowMeasuredFailure);
            drawCoverage();
            m_budget_prediction_scroll_max_x =
                drawBudgetPrediction(budget, budget_mode, state.config ? &*state.config : nullptr,
                                     unapplied, m_budget_scroll_direction, m_budget_scroll_wait);
            ImGui::EndTable();
        }
        // The out-of-band rows and the actions they feed span the full width.
        drawOobPoints();
        drawApplyBar(set);
    } else {
        drawLimitsForm();
        drawOobPoints();
        drawApplyBar(set);
        // Applying commits the new config and resets the draft in this frame, so the pending
        // state is read after the apply bar. The results show the applied limits either way.
        const bool pending = !sameDraft(makeDraft(), m_baseline);
        if (pending)
            rf_view_ui::hint("Results show the applied limits until you Apply or Cancel.");
        m_measured_result_height = drawEvaluation(
            selectedReceiverRequirementsState(set), result, m_measured_word_overhang_px, pending,
            measurement, performance, onOpenNetworkAnalyzer, onShowMeasuredFailure);
        drawCoverage();
        m_budget_prediction_scroll_max_x =
            drawBudgetPrediction(budget, budget_mode, state.config ? &*state.config : nullptr,
                                 pending, m_budget_scroll_direction, m_budget_scroll_wait);
    }
    ImGui::End();
}

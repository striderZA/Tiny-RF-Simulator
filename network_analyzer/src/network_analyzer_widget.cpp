#include "network_analyzer_widget.h"
#include "imgui.h"
#include "implot.h"
#include "node_graph_engine.h"
#include "ui_tokens.h"
#include "utils.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

// Axis limits framed on the plotted sweep and its measured values.
struct PlotLimits {
    bool valid = false;
    double x_min = 0.0;
    double x_max = 1.0;
    double y_min = 0.0;
    double y_max = 1.0;
};

// Minimum dB span so a flat trace (constant gain, or a single-point sweep)
// still gets a readable axis instead of a near-zero window.
constexpr double kMinDbSpan = 10.0;
// Headroom kept above and below the measured values, as a fraction of the span.
constexpr double kDbMargin = 0.1;
// Frequency headroom beyond each sweep end, as a fraction of the sweep span, so a
// selected-measurement marker at an exact sweep endpoint sits inside the plot area instead of
// being half-clipped at the frame. Only the axis moves; the plotted data stays exact.
constexpr double kFreqMargin = 0.02;
// Pad for a sweep with no span (one point): a fraction of its magnitude, at least 1 Hz.
constexpr double kMinFreqPad = 1.0;

// ImPlot auto-fits a plot only on the frame it is first drawn and never
// again, so a panel opened before any probe point is selected -- or a sweep
// changed afterwards -- keeps the range that was current then and squeezes the
// traces into a corner. Frame the axes on the current data every frame
// instead, as SpectrumAnalyzerWidget does.
PlotLimits plotLimitsFor(const std::vector<double> &freqs, const std::vector<double> &gain,
                         const std::vector<double> &nf) {
    PlotLimits limits;
    if (freqs.empty() || freqs.size() != gain.size() || freqs.size() != nf.size())
        return limits; // nothing is plotted: leave ImPlot's own range alone

    const auto freq_ends = std::minmax_element(freqs.begin(), freqs.end());
    const double f_lo = *freq_ends.first;
    const double f_hi = *freq_ends.second;
    const double pad = f_hi > f_lo ? kFreqMargin * (f_hi - f_lo)
                                   : kFreqMargin * std::max(std::abs(f_lo), kMinFreqPad);
    limits.x_min = f_lo - pad;
    limits.x_max = f_hi + pad;

    double lo = 0.0;
    double hi = 0.0;
    bool have_sample = false;
    for (const auto *series : {&gain, &nf}) {
        for (double value : *series) {
            if (!std::isfinite(value))
                continue; // no path, or no matching tone, at that point
            if (!have_sample) {
                lo = hi = value;
                have_sample = true;
            } else {
                lo = std::min(lo, value);
                hi = std::max(hi, value);
            }
        }
    }
    if (!have_sample)
        return limits; // nothing measured to frame

    const double center = 0.5 * (lo + hi);
    const double half_span = std::max(0.5 * (hi - lo), 0.5 * kMinDbSpan) * (1.0 + kDbMargin);
    limits.y_min = center - half_span;
    limits.y_max = center + half_span;
    limits.valid = true;
    return limits;
}

// Frequency in the largest SI unit that keeps the value at or above 1, e.g. "2.45 GHz".
std::string formatFrequency(double hz) {
    const double magnitude = std::abs(hz);
    const double scale = magnitude >= 1.0e9   ? 1.0e9
                         : magnitude >= 1.0e6 ? 1.0e6
                         : magnitude >= 1.0e3 ? 1.0e3
                                              : 1.0;
    const char *unit = scale == 1.0e9   ? "GHz"
                       : scale == 1.0e6 ? "MHz"
                       : scale == 1.0e3 ? "kHz"
                                        : "Hz";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.6g %s", hz / scale, unit);
    return buffer;
}

// Shared status-warning token as an ImGui colour.
ImVec4 warnColor() {
    const uint32_t c = ui_tokens::kStatusWarn;
    return ImVec4(((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f,
                  1.0f);
}

} // namespace

NetworkAnalyzerWidget::NetworkAnalyzerWidget(NetworkAnalyzerEngine &engine,
                                             const NodeGraphEngine &graph)
    : m_engine(engine), m_graph(graph) {}

void NetworkAnalyzerWidget::showFailure(double frequency_Hz, const char *metric) {
    FailurePlot plot = FailurePlot::NotPlotted;
    if (std::strcmp(metric, "Gain") == 0)
        plot = FailurePlot::Gain;
    else if (std::strcmp(metric, "Noise figure") == 0)
        plot = FailurePlot::NoiseFigure;
    m_failure = FailureMarker{frequency_Hz, metric, plot, currentSnapshot()};
}

NetworkAnalyzerWidget::SweepSnapshot NetworkAnalyzerWidget::currentSnapshot() const {
    return SweepSnapshot{
        m_engine.startFrequency(), m_engine.stopFrequency(),   m_engine.points(),
        m_engine.stimulusPower(),  m_engine.noiseFigureMode(), m_engine.sourceEnrDb(),
        m_engine.pointAPin(),      m_engine.pointBPin(),       m_engine.measurementMode()};
}

void NetworkAnalyzerWidget::draw(const char *title, bool *p_open) {
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    m_param_edited = false;

    // Point pickers: every real output pin currently in the graph, rebuilt
    // each frame so add/remove/link edits show up immediately. Index 0 = unset.
    struct PinEntry {
        int pin_id;
        std::string label;
    };
    std::vector<PinEntry> pins;
    for (const auto &node : m_graph.nodes()) {
        for (size_t i = 0; i < node.output_pin_ids.size(); ++i) {
            pins.push_back({node.output_pin_ids[i], node.label + " OUT" + std::to_string(i + 1)});
        }
    }
    std::vector<const char *> items;
    items.reserve(pins.size() + 1);
    items.push_back("(none)");
    for (const auto &pin : pins)
        items.push_back(pin.label.c_str());

    int a_idx = 0;
    for (size_t i = 0; i < pins.size(); ++i) {
        if (pins[i].pin_id == m_engine.pointAPin()) {
            a_idx = static_cast<int>(i) + 1;
            break;
        }
    }
    if (ImGui::Combo("Point A (Reference)", &a_idx, items.data(), static_cast<int>(items.size()))) {
        m_engine.setPointA(a_idx == 0 ? -1 : pins[static_cast<size_t>(a_idx - 1)].pin_id);
        m_param_edited = true;
    }

    int b_idx = 0;
    for (size_t i = 0; i < pins.size(); ++i) {
        if (pins[i].pin_id == m_engine.pointBPin()) {
            b_idx = static_cast<int>(i) + 1;
            break;
        }
    }
    if (ImGui::Combo("Point B (Measured)", &b_idx, items.data(), static_cast<int>(items.size()))) {
        m_engine.setPointB(b_idx == 0 ? -1 : pins[static_cast<size_t>(b_idx - 1)].pin_id);
        m_param_edited = true;
    }

    // Sweep parameters — same widgets/ranges as the v1/v2 Inspector fields.
    double f0 = m_engine.startFrequency();
    if (utils::inputDouble("Start Freq (Hz)", f0, 1e6, 1e7, "%.0f", 0.0, 20e9)) {
        m_engine.setStartFrequency(f0);
        m_param_edited = true;
    }
    double f1 = m_engine.stopFrequency();
    if (utils::inputDouble("Stop Freq (Hz)", f1, 1e6, 1e7, "%.0f", 0.0, 20e9)) {
        m_engine.setStopFrequency(f1);
        m_param_edited = true;
    }
    int pts = m_engine.points();
    if (ImGui::InputInt("Points", &pts)) {
        m_engine.setPoints(pts);
        m_param_edited = true;
    }
    double power = m_engine.stimulusPower();
    if (utils::inputDouble("Stimulus Power (dBm)", power, 1, 10, "%.1f", -60.0, 10.0)) {
        m_engine.setStimulusPower(power);
        m_param_edited = true;
    }
    using Mode = NetworkAnalyzerEngine::MeasurementMode;
    using Product = NetworkAnalyzerEngine::ConversionProduct;
    int mode = m_engine.measurementMode() == Mode::SingleConversion ? 1 : 0;
    if (ImGui::Combo("Measurement mode", &mode, "Same Plane\0Single Conversion\0")) {
        m_engine.setMeasurementMode(mode ? Mode::SingleConversion : Mode::SamePlane);
        m_param_edited = true;
    }
    const bool conversion = mode == 1;
    if (conversion) {
        int product = m_engine.conversionProduct() == Product::Sum ? 1 : 0;
        if (ImGui::Combo("Conversion product", &product,
                         "Difference (|RF - LO|)\0Sum (RF + LO)\0")) {
            m_engine.setConversionProduct(product ? Product::Sum : Product::Difference);
            m_param_edited = true;
        }
    }
    int nf_mode =
        m_engine.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor ? 1 : 0;
    const char *nf_modes[] = {"kT (290 K source)", "Y-factor"};
    if (ImGui::Combo("Noise figure mode", &nf_mode, nf_modes, 2)) {
        m_engine.setNoiseFigureMode(nf_mode == 1 ? NetworkAnalyzerEngine::NoiseFigureMode::YFactor
                                                 : NetworkAnalyzerEngine::NoiseFigureMode::kT);
        m_param_edited = true;
    }
    if (!conversion &&
        m_engine.noiseFigureMode() == NetworkAnalyzerEngine::NoiseFigureMode::YFactor) {
        double enr = m_engine.sourceEnrDb();
        if (utils::inputDouble("Source ENR (dB)", enr, 0.5, 2.0, "%.1f", 0.0, 60.0)) {
            m_engine.setSourceEnrDb(enr);
            m_param_edited = true;
        }
    }
    // The controls and every later consumer in this frame must use the same sweep and path.
    if (m_param_edited)
        m_engine.update();

    ImGui::Separator();

    const auto &freqs = m_engine.sweepFrequencies();
    const auto &gain = m_engine.gainDb();
    const auto &nf = m_engine.noiseFigureDb();

    // Frame the axes on the current sweep and measurement (see plotLimitsFor).
    const PlotLimits limits = plotLimitsFor(freqs, gain, nf);
    if (limits.valid)
        ImPlot::SetNextAxesLimits(limits.x_min, limits.x_max, limits.y_min, limits.y_max,
                                  ImPlotCond_Always);

    if (ImPlot::BeginPlot("Gain / Noise Figure vs Frequency", ImVec2(-1, conversion ? 240 : -80))) {
        ImPlot::SetupAxes(conversion ? "Input RF (Hz)" : "Frequency (Hz)", "dB");
        if (!freqs.empty() && freqs.size() == gain.size() && freqs.size() == nf.size()) {
            ImPlotSpec spec;
            if (conversion) {
                // A single valid sample between unavailable bins has no line segment.
                spec.Marker = ImPlotMarker_Circle;
                spec.MarkerSize = 2.0f;
            }
            ImPlot::PlotLine("Gain (dB)", freqs.data(), gain.data(), static_cast<int>(freqs.size()),
                             spec);
            ImPlot::PlotLine("Noise Figure (dB)", freqs.data(), nf.data(),
                             static_cast<int>(freqs.size()), spec);
        }
        // Marker only while the analyzer still matches the settings it was selected under.
        if (m_failure && m_failure->plot != FailurePlot::NotPlotted &&
            m_failure->settings == currentSnapshot()) {
            const std::string label = "Selected measurement: " + m_failure->metric + " at " +
                                      formatFrequency(m_failure->frequency_Hz);
            ImPlotSpec marker_spec;
            marker_spec.LineColor = warnColor();
            ImPlot::PlotInfLines(label.c_str(), &m_failure->frequency_Hz, 1, marker_spec);
        }
        ImPlot::EndPlot();
    }

    double gain_sum = 0.0, nf_sum = 0.0;
    int gain_n = 0, nf_n = 0;
    for (double g : gain) {
        if (std::isfinite(g)) {
            gain_sum += g;
            ++gain_n;
        }
    }
    for (double n : nf) {
        if (std::isfinite(n)) {
            nf_sum += n;
            ++nf_n;
        }
    }

    if (gain_n > 0)
        ImGui::Text("Avg Gain: %.2f dB", gain_sum / gain_n);
    else
        ImGui::TextDisabled("Avg Gain: no data");

    if (nf_n > 0)
        ImGui::Text("Avg NF: %.2f dB", nf_sum / nf_n);
    else
        ImGui::TextDisabled("Avg NF: no data");
    if (!m_engine.sweepIssue().empty())
        ImGui::TextWrapped("%s", m_engine.sweepIssue().c_str());
    if (conversion) {
        ImGui::TextWrapped("kT-referred NF includes modeled mixer image noise. Group delay is not "
                           "measured in Single Conversion mode.");
        if (nf_mode == 1)
            ImGui::TextWrapped("Converted Y-factor NF is unavailable: the hot source also heats "
                               "the mixer image.");
        const auto &converted = m_engine.convertedFrequencies();
        if (converted.empty()) {
            const auto reason = m_engine.conversionGainIssue(0);
            if (!reason.empty())
                ImGui::TextWrapped("%.*s", static_cast<int>(reason.size()), reason.data());
        } else if (ImGui::BeginTable("Conversion results", 4,
                                     ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV,
                                     ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 9), 760)) {
            ImGui::TableSetupColumn("Input RF (Hz)", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("Converted (Hz)", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("Gain (dB)");
            ImGui::TableSetupColumn("NF (dB)");
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            const auto metric = [](double value, std::string_view reason) {
                if (std::isfinite(value))
                    ImGui::Text("%.2f", value);
                else {
                    ImGui::TextDisabled("Unavailable");
                    ImGui::SetItemTooltip("%.*s", static_cast<int>(reason.size()), reason.data());
                }
            };
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(converted.size()));
            while (clipper.Step()) {
                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                    const auto i = static_cast<std::size_t>(row);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%.10g", freqs[i]);
                    ImGui::TableSetColumnIndex(1);
                    if (std::isfinite(converted[i]))
                        ImGui::Text("%.10g", converted[i]);
                    else
                        ImGui::TextDisabled("Unavailable");
                    ImGui::TableSetColumnIndex(2);
                    metric(gain[i], m_engine.conversionGainIssue(i));
                    ImGui::TableSetColumnIndex(3);
                    metric(nf[i], m_engine.conversionNoiseIssue(i));
                }
            }
            ImGui::EndTable();
        }
    }

    if (m_failure) {
        const FailureMarker &failure = *m_failure;
        const std::string where = failure.metric + " at " + formatFrequency(failure.frequency_Hz);
        if (failure.settings != currentSnapshot()) {
            ImGui::TextColored(warnColor(),
                               "Selected measurement, %s: analyzer settings changed since it was "
                               "selected; marker hidden.",
                               where.c_str());
        } else if (failure.plot == FailurePlot::NotPlotted) {
            ImGui::TextDisabled("Selected measurement, %s: not plotted here (this view plots Gain "
                                "and Noise figure).",
                                where.c_str());
        } else if (!freqs.empty() &&
                   (failure.frequency_Hz < *std::min_element(freqs.begin(), freqs.end()) ||
                    failure.frequency_Hz > *std::max_element(freqs.begin(), freqs.end()))) {
            ImGui::Text("Selected measurement, %s: outside the swept range, not on the plot.",
                        where.c_str());
        } else {
            ImGui::Text("Selected measurement, %s", where.c_str());
        }
        if (ImGui::SmallButton("Clear"))
            m_failure.reset();
    }

    // Group delay is the derivative of the response phase, so it has its own scale and plot.
    const auto &group_delay = m_engine.groupDelayS();
    if (!conversion)
        ImGui::SeparatorText("Group delay");
    if (!conversion && ImPlot::BeginPlot("Group Delay vs Frequency", ImVec2(-1, 140))) {
        ImPlot::SetupAxes("Frequency (Hz)", "Group delay (s)", ImPlotAxisFlags_AutoFit,
                          ImPlotAxisFlags_AutoFit);
        if (!freqs.empty() && freqs.size() == group_delay.size()) {
            ImPlot::PlotLine("Group delay (s)", freqs.data(), group_delay.data(),
                             static_cast<int>(freqs.size()));
        }
        ImPlot::EndPlot();
    }

    if (m_param_edited && onParamChange)
        onParamChange();

    ImGui::End();
}

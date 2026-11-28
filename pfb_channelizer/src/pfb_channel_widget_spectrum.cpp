#include "imgui.h"
#include "pfb_channel_widget.h"
#include "pfb_channel_widget_draw.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace pfb_widget_draw;
using pfb_view::ChannelSummary;
using pfb_view::TracePoint;

void PFBChannelWidget::draw(const char *title, bool *p_open) {
    ImGui::SetNextWindowSize(ImVec2(800, 700), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, p_open)) {
        ImGui::End();
        return;
    }

    const Spectrum *in = m_engine.node().inputs[0];
    if (!in || m_engine.channels().empty()) {
        ImGui::TextDisabled("No PFB data available");
        ImGui::End();
        return;
    }
    m_view.refresh(m_engine, in);
    if (!m_view.selected().valid) {
        ImGui::TextDisabled("No PFB data available");
        ImGui::End();
        return;
    }

    ImGui::TextDisabled("Channel power, dBm. Green: occupied. Orange: selected. Click a bar to "
                        "select it.");
    drawOverview(kOverviewHeight);

    // A click in the overview changed the active channel this frame; refresh before the spectrum
    // is drawn so the change shows in the same frame.
    m_view.refresh(m_engine, in);
    drawSpectrum();

    ImGui::End();
}

void PFBChannelWidget::drawSpectrum() {
    const pfb_view::SelectedChannel &sel = m_view.selected();
    const ChannelSummary &s = sel.summary;

    char power[32], noise[32], strongest[32], snr[32];
    formatValue(power, sizeof(power), s.power_dBm);
    formatValue(noise, sizeof(noise), s.noise_dBm);
    formatValue(strongest, sizeof(strongest), s.strongest_passband_tone_dBm);
    formatValue(snr, sizeof(snr), s.snr_dB);
    ImGui::Text("Channel %d  centre %.4f MHz  integrated power %s dBm  noise %s dBm", s.index,
                s.center_Hz / 1e6, power, noise);
    ImGui::Text("Strongest passband tone %s dBm  SNR %s dB  ENBW %.4f MHz", strongest, snr,
                s.enbw_Hz / 1e6);
    if (std::isnan(s.noise_dBm))
        ImGui::TextDisabled("Noise unavailable on this input grid: power is the tones only.");
    ImGui::TextDisabled("dBm/Hz vs offset from centre (MHz). Shaded: passband. Dashed: |H|^2. "
                        "Stems: tones.");

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    if (size.y < kMinPlotHeight || size.x < kMinPlotWidth) {
        ImGui::TextDisabled("Resize the window to see the selected channel");
        return;
    }
    ImGui::InvisibleButton("##pfb_spectrum", size);

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float left = origin.x + kPlotLeft;
    const float right = origin.x + size.x - kPlotRight;
    const float top = origin.y + kPlotTop;
    const float bottom = origin.y + size.y - kPlotBottom;
    const float text_h = ImGui::GetTextLineHeightWithSpacing();
    dl->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), kBackgroundColor);

    // Nominal passband, shaded behind everything else.
    dl->AddRectFilled(ImVec2(pixelOf(sel.x, -sel.passband_half_Hz, left, right), top),
                      ImVec2(pixelOf(sel.x, sel.passband_half_Hz, left, right), bottom),
                      kPassbandColor);

    for (double v : pfb_view::evenTicks(sel.y.axis, kSpectrumTicks)) {
        const float y = pixelOf(sel.y.axis, v, bottom, top);
        dl->AddLine(ImVec2(left, y), ImVec2(right, y), kGridColor);
        char label[32];
        std::snprintf(label, sizeof(label), "%.0f", v);
        dl->AddText(ImVec2(origin.x + 4.0f, y - 0.5f * text_h), kLabelColor, label);
    }
    for (double offset : pfb_view::evenTicks(sel.x, kSpectrumTicks)) {
        const float x = pixelOf(sel.x, offset, left, right);
        dl->AddLine(ImVec2(x, top), ImVec2(x, bottom), kGridColor);
        char label[32];
        std::snprintf(label, sizeof(label), "%.2f", offset / 1e6);
        // Edge labels stay inside the plot frame.
        const float w = ImGui::CalcTextSize(label).x;
        const float label_x = std::clamp(x - 0.5f * w, left, std::max(left, right - w));
        dl->AddText(ImVec2(label_x, bottom + 3.0f), kLabelColor, label);
    }

    // Polylines break at unavailable points. Dashed series are stroked in runs of kDashPoints.
    auto strokeRun = [dl](std::vector<ImVec2> &run, ImU32 color) {
        if (run.size() >= 2)
            dl->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None,
                            1.5f);
        run.clear();
    };
    std::vector<ImVec2> run;
    run.reserve(sel.reference.size());
    for (std::size_t i = 0; i < sel.reference.size(); ++i) {
        const TracePoint &p = sel.reference[i];
        const bool on = (i / kDashPoints) % 2 == 0;
        if (!std::isfinite(p.level) || !on) {
            strokeRun(run, kReferenceColor);
            continue;
        }
        run.push_back(ImVec2(pixelOf(sel.x, p.offset_Hz, left, right),
                             pixelOf(sel.y.axis, p.level, bottom, top)));
    }
    strokeRun(run, kReferenceColor);

    run.reserve(sel.trace.size());
    for (const TracePoint &p : sel.trace) {
        if (!std::isfinite(p.level)) {
            strokeRun(run, kTraceColor);
            continue;
        }
        run.push_back(ImVec2(pixelOf(sel.x, p.offset_Hz, left, right),
                             pixelOf(sel.y.axis, p.level, bottom, top)));
    }
    strokeRun(run, kTraceColor);

    // Tone stems, from the floor to their level.
    for (const pfb_view::ToneStem &stem : sel.stems) {
        if (!std::isfinite(stem.level))
            continue;
        const float x = pixelOf(sel.x, stem.offset_Hz, left, right);
        const float y = pixelOf(sel.y.axis, stem.level, bottom, top);
        const ImU32 color = stem.passband ? kToneColor : kOffPassbandToneColor;
        dl->AddLine(ImVec2(x, bottom), ImVec2(x, y), color, 1.0f);
        dl->AddCircleFilled(ImVec2(x, y), 3.0f, color);
    }

    dl->AddRect(ImVec2(left, top), ImVec2(right, bottom), kFrameColor);
}

#include "imgui.h"
#include "pfb_channel_widget.h"
#include "pfb_channel_widget_draw.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace pfb_widget_draw;
using pfb_view::Axis;
using pfb_view::ChannelSummary;
using pfb_view::OverviewLayout;

namespace {

void drawBarTooltip(const ChannelSummary &s, double output_fs_Hz) {
    char noise[32], strongest[32], snr[32];
    formatValue(noise, sizeof(noise), s.noise_dBm);
    formatValue(strongest, sizeof(strongest), s.strongest_passband_tone_dBm);
    formatValue(snr, sizeof(snr), s.snr_dB);
    ImGui::BeginTooltip();
    ImGui::Text("Channel %d", s.index);
    ImGui::Text("Centre: %.4f MHz", s.center_Hz / 1e6);
    ImGui::Text("Nominal bandwidth (Fs/M): %.4f MHz", s.nominal_bw_Hz / 1e6);
    ImGui::Text("Output rate: %.4f MHz", output_fs_Hz / 1e6);
    ImGui::Text("ENBW: %.4f MHz", s.enbw_Hz / 1e6);
    ImGui::Text("Integrated noise: %s dBm", noise);
    ImGui::Text("Strongest passband tone: %s dBm", strongest);
    ImGui::Text("SNR (passband): %s dB", snr);
    ImGui::EndTooltip();
}

} // namespace

PFBChannelWidget::PFBChannelWidget(PFBChannelizerEngine &engine)
    : m_engine(engine), m_view(pfb_view::kDefaultOccupancyThresholdDb, pfb_view::YUnit::DbmPerHz) {}

void PFBChannelWidget::drawOverview(float height) {
    const std::vector<ChannelSummary> &bars = m_view.overview();
    const int M = static_cast<int>(bars.size());
    const float text_h = ImGui::GetTextLineHeightWithSpacing();
    const float bar_h = height - text_h;
    if (M == 0 || bar_h < 10.0f)
        return;

    const Axis yaxis = m_view.overviewRange().axis;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

    // Fixed y axis: its labels stay put while the bars scroll.
    ImGui::BeginChild("##pfb_overview_axis", ImVec2(kAxisGutter, height), false,
                      ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        for (double v : pfb_view::evenTicks(yaxis, kOverviewTicks)) {
            const float y = pixelOf(yaxis, v, origin.y + bar_h, origin.y);
            char label[32];
            std::snprintf(label, sizeof(label), "%.0f dBm", v);
            // Labels at the ends of the axis stay inside the bar area.
            const float label_y =
                std::clamp(y - 0.5f * text_h, origin.y, origin.y + bar_h - text_h);
            dl->AddText(ImVec2(origin.x + 2.0f, label_y), kLabelColor, label);
        }
    }
    ImGui::EndChild();

    // Bars: every channel, laid out by the model. Narrow channel counts fit the width; wide ones
    // keep the minimum pitch and scroll, and a new active channel is scrolled into view.
    ImGui::SameLine(0.0f, 0.0f);
    const float bars_w = ImGui::GetContentRegionAvail().x;
    const OverviewLayout layout =
        pfb_view::layoutOverview(M, bars_w, pfb_view::kOverviewMinPitchPx);
    const int active = m_engine.activeChannel();
    const bool reveal = M != m_revealed_count || active != m_revealed_channel;
    ImGui::SetNextWindowContentSize(ImVec2(layout.total_px, 0.0f));
    if (reveal) {
        const double scroll = pfb_view::revealScrollPx(active, layout, bars_w,
                                                       static_cast<double>(m_overview_scroll));
        ImGui::SetNextWindowScroll(ImVec2(static_cast<float>(scroll), -1.0f));
    }
    ImGui::BeginChild("##pfb_overview_bars", ImVec2(0.0f, height), false,
                      ImGuiWindowFlags_HorizontalScrollbar);
    m_overview_scroll = ImGui::GetScrollX();
    if (reveal) {
        m_revealed_count = M;
        m_revealed_channel = active;
    }

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##pfb_overview_hit", ImVec2(layout.total_px, bar_h));
    const bool hovered = ImGui::IsItemHovered();
    const int hovered_k =
        hovered ? pfb_view::channelAtPixel(ImGui::GetMousePos().x - origin.x, layout) : -1;
    if (hovered_k >= 0 && ImGui::IsItemClicked(ImGuiMouseButton_Left))
        m_engine.setActiveChannel(hovered_k);

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const float top = origin.y;
    const float bottom = origin.y + bar_h;
    dl->AddRectFilled(origin, ImVec2(origin.x + layout.total_px, bottom), kBackgroundColor);
    for (int k = 0; k < M; ++k) {
        const ChannelSummary &s = bars[k];
        if (!std::isfinite(s.power_dBm))
            continue; // no noise estimate: the slot stays empty
        const ImU32 color = s.occupied ? kOccupiedColor : kBarColor;
        dl->AddRectFilled(
            ImVec2(origin.x + layout.barLeft(k), pixelOf(yaxis, s.power_dBm, bottom, top)),
            ImVec2(origin.x + layout.barRight(k), bottom), color);
    }
    // The selected channel is outlined over its full height, so it shows even with no bar.
    dl->AddRect(ImVec2(origin.x + layout.barLeft(active), top),
                ImVec2(origin.x + layout.barRight(active), bottom), kActiveColor, 0.0f, 0, 2.0f);

    // Centre frequencies of the first and last channel under the bars.
    char first[32], last[32];
    std::snprintf(first, sizeof(first), "%.3f MHz", bars.front().center_Hz / 1e6);
    std::snprintf(last, sizeof(last), "%.3f MHz", bars.back().center_Hz / 1e6);
    dl->AddText(ImVec2(origin.x + layout.barLeft(0), bottom + 2.0f), kLabelColor, first);
    const float last_w = ImGui::CalcTextSize(last).x;
    dl->AddText(ImVec2(origin.x + layout.barRight(M - 1) - last_w, bottom + 2.0f), kLabelColor,
                last);

    ImGui::EndChild();
    ImGui::PopStyleVar();

    if (hovered_k >= 0)
        drawBarTooltip(bars[hovered_k], m_view.outputFs_Hz());
}

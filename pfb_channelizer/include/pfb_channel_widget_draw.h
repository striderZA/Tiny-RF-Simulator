#pragma once

#include "imgui.h"
#include <cmath>
#include <cstddef>
#include <cstdio>

// Presentation constants and helpers shared by the overview and spectrum parts of PFBChannelWidget.
// They only place and format what pfb_view computed; no number is derived here.
namespace pfb_widget_draw {

inline constexpr float kOverviewHeight = 190.0f; // bars, their centre-frequency row, and the y axis
inline constexpr float kAxisGutter = 60.0f;      // the overview's fixed y-axis labels
inline constexpr float kPlotLeft = 60.0f;        // spectrum margins for its axis labels
inline constexpr float kPlotRight = 12.0f;
inline constexpr float kPlotTop = 8.0f;
inline constexpr float kPlotBottom = 22.0f;
inline constexpr float kMinPlotHeight = 80.0f;
inline constexpr float kMinPlotWidth = 120.0f;
inline constexpr int kOverviewTicks = 3;
inline constexpr int kSpectrumTicks = 5;
// The reference curve is drawn dashed: this many points on, then off.
inline constexpr std::size_t kDashPoints = 6;

inline constexpr ImU32 kBarColor = IM_COL32(90, 110, 140, 255);
inline constexpr ImU32 kOccupiedColor = IM_COL32(23, 200, 153, 255);
inline constexpr ImU32 kActiveColor = IM_COL32(255, 165, 0, 255);
inline constexpr ImU32 kLabelColor = IM_COL32(180, 180, 180, 255);
inline constexpr ImU32 kGridColor = IM_COL32(60, 60, 60, 255);
inline constexpr ImU32 kFrameColor = IM_COL32(80, 80, 80, 255);
inline constexpr ImU32 kBackgroundColor = IM_COL32(12, 12, 12, 255);
inline constexpr ImU32 kPassbandColor = IM_COL32(255, 255, 255, 22);
inline constexpr ImU32 kTraceColor = IM_COL32(23, 200, 153, 255);
inline constexpr ImU32 kReferenceColor = IM_COL32(210, 210, 210, 200);
inline constexpr ImU32 kToneColor = IM_COL32(255, 128, 0, 255);
inline constexpr ImU32 kOffPassbandToneColor = IM_COL32(150, 90, 40, 255);

// Pixel of value v on the axis, mapped linearly from px_from to px_to and clamped to the plot.
inline float pixelOf(const pfb_view::Axis &axis, double v, float px_from, float px_to) {
    return px_from + static_cast<float>(axis.clampedFraction(v)) * (px_to - px_from);
}

// One decimal place; "--" for an unavailable value (NaN) and "inf" for an unbounded one.
inline void formatValue(char *buf, std::size_t size, double value) {
    if (std::isnan(value))
        std::snprintf(buf, size, "--");
    else if (std::isinf(value))
        std::snprintf(buf, size, "%s", value > 0.0 ? "inf" : "-inf");
    else
        std::snprintf(buf, size, "%.1f", value);
}

} // namespace pfb_widget_draw

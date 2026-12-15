#pragma once

#include <array>
#include <cstdint>

namespace spectrum_probe_slots {

// Probe colors are shared by the canvas and plot, independent of the app theme.
inline constexpr std::array<uint32_t, 8> kColorsRgb = {
    0x16C79A, // Teal
    0xE69628, // Orange
    0x7832AA, // Purple
    0x3C8CDC, // Blue
    0xE66166, // Coral
    0xA8BA48, // Lime
    0xCC8DBA, // Mauve
    0x9BB2BB, // Slate
};
inline constexpr int kCapacity = static_cast<int>(kColorsRgb.size());

} // namespace spectrum_probe_slots

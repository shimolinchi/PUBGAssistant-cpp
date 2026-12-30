#pragma once

#include <algorithm>
#include <cmath>

namespace pubg {

struct StatusHudLayout {
    double font_size;
    double switch_stride;
    double marker_circle_offset;
    double switches_y;
    double weapons_y;
    double line_gap;
};

struct StatusHudPosition { double x; double y; };

// Offsets are percentages of the selected game's physical screen dimensions.
// Old configurations retain the original (35, height - 300) origin.
[[nodiscard]] inline StatusHudPosition statusHudPosition(
    double width, double height, double offset_x, double offset_y,
    const StatusHudLayout& layout) noexcept {
    const auto percent = [](double value) {
        return std::clamp(std::isfinite(value) ? value : 0.0, -100.0, 100.0) / 100.0;
    };
    const double reserved_width = 600.0 * layout.font_size / 13.0;
    const double reserved_height = layout.weapons_y + 2.0 * layout.line_gap + 2.0 * layout.font_size;
    return {std::clamp(35.0 + width * percent(offset_x), 0.0, std::max(0.0, width - reserved_width)),
            std::clamp(height - 300.0 + height * percent(offset_y), 0.0, std::max(0.0, height - reserved_height))};
}

// Preserve fractional sizes through the GDI+ renderer and grow label spacing
// with the font. The legacy 13px/25px layout remains unchanged.
[[nodiscard]] inline StatusHudLayout statusHudLayout(double font_size, double line_gap) noexcept {
    font_size = std::clamp(std::isfinite(font_size) ? font_size : 13.0, 10.0, 22.0);
    line_gap = std::clamp(std::isfinite(line_gap) ? line_gap : 25.0, 18.0, 40.0);
    const double growth = std::max(0.0, font_size - 13.0);
    return {font_size,
            2.0 * font_size + 9.0,
            118.0 * font_size / 13.0,
            33.0 + growth,
            58.0 + 2.0 * growth,
            std::max(line_gap, font_size + 6.0)};
}

} // namespace pubg

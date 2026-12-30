#pragma once

#include "Geometry.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace pubg {

struct AssistHudLayout {
    double x = 0.0;
    double large_y = 0.0;
    double mortar_y = 0.0;
    double box_w = 90.0;
    double box_h = 25.0;
    double spacing = 10.0;
    double total_w = 390.0;
};

[[nodiscard]] inline AssistHudLayout distancePanelLayout(std::optional<Rect> minimap, const Rect& desktop,
                                                         double scale) noexcept {
    AssistHudLayout layout;
    scale = std::clamp(std::isfinite(scale) ? scale : 1.0, 0.8, 1.4);
    if (minimap) {
        minimap->left -= desktop.left;
        minimap->top -= desktop.top;
        layout.box_h = 25.0 * scale;
        layout.spacing = 10.0 * scale;
        const double panel_w = std::floor(minimap->width * 0.82 * scale);
        layout.box_w = std::floor((panel_w - 3.0 * layout.spacing) / 4.0);
        layout.total_w = 4.0 * layout.box_w + 3.0 * layout.spacing;
        layout.x = minimap->left + minimap->width - layout.total_w;
        const double original_box_h = 25.0;
        const double original_spacing = 10.0;
        const double original_large_y =
            std::max(0.0, minimap->top - original_box_h - original_spacing - original_box_h - 30.0);
        const double anchor_bottom = original_large_y + original_box_h + original_spacing + original_box_h;
        layout.large_y = std::max(0.0, anchor_bottom - layout.box_h - layout.spacing - layout.box_h);
        layout.mortar_y = layout.large_y + layout.box_h + layout.spacing;
    } else {
        layout.box_w = 90.0 * scale;
        layout.box_h = 25.0 * scale;
        layout.spacing = 15.0 * scale;
        layout.total_w = 4.0 * layout.box_w + 3.0 * layout.spacing;
        const double anchor_right = desktop.width - 25.0;
        const double anchor_bottom = desktop.height * 0.465 + 25.0 + 15.0 + 25.0;
        layout.x = std::max(0.0, anchor_right - layout.total_w);
        layout.large_y = std::max(0.0, anchor_bottom - layout.box_h - layout.spacing - layout.box_h);
        layout.mortar_y = layout.large_y + layout.box_h + layout.spacing;
    }
    return layout;
}

} // namespace pubg

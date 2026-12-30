#pragma once

#include <opencv2/core/types.hpp>
#include <cmath>
#include <string>

namespace pubg {

// All positions are local physical pixels relative to the overlay's origin.
struct OverlayCommand {
    enum class Type { Line, Rect, RoundedRect, Circle, Text, TextCenter, Clear } type = Type::Clear;
    double x1 = 0;
    double y1 = 0;
    double x2 = 0;
    double y2 = 0;
    double radius = 0;
    std::string text;
    cv::Scalar bgr{255, 255, 255};
    int width = 2;
    double font_size = 18.0;
    int alpha = 255;

    bool operator==(const OverlayCommand& o) const noexcept {
        return type == o.type && x1 == o.x1 && y1 == o.y1 && x2 == o.x2 && y2 == o.y2 &&
               radius == o.radius && width == o.width && font_size == o.font_size &&
               alpha == o.alpha && bgr == o.bgr && text == o.text;
    }
};

[[nodiscard]] inline bool validOverlayCommand(const OverlayCommand& c) noexcept {
    const auto coordinate = [](double v) { return std::isfinite(v) && std::abs(v) <= 1e7; };
    return coordinate(c.x1) && coordinate(c.y1) && coordinate(c.x2) && coordinate(c.y2) && coordinate(c.radius) &&
           c.radius >= 0 && std::isfinite(c.font_size) && c.font_size > 0 && c.font_size <= 1e4 &&
           std::isfinite(c.bgr[0]) && std::isfinite(c.bgr[1]) && std::isfinite(c.bgr[2]);
}

} // namespace pubg

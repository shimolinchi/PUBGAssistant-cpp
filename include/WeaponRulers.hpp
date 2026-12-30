#pragma once
#include <algorithm>
#include <cmath>
#include <optional>

namespace pubg {
struct RulerMark {
    double x = 0, y = 0, distance = 0;
};
// Ruler coordinates are local to the overlay, whose window owns the monitor origin.
inline std::optional<RulerMark> rocketRulerMark(int width, int height, double distance, double ratio) {
    if (width <= 0 || height <= 10 || !std::isfinite(distance) || !std::isfinite(ratio) || distance <= 0 ||
        distance > 175 || ratio <= 0)
        return {};
    const double y = std::min(height / 2.0 + ratio * (height * .42), height - 10.0);
    if (!std::isfinite(y))
        return {};
    return RulerMark{width / 2.0, y, distance};
}
inline std::optional<RulerMark> vssRulerMark(int height, double center_x, double center_y, double distance,
                                             std::optional<double> ratio) {
    if (height <= 0 || !std::isfinite(center_x) || !std::isfinite(center_y) || !std::isfinite(distance) ||
        distance < 100 || distance > 420 || !ratio || !std::isfinite(*ratio))
        return {};
    const double y = center_y + *ratio * height;
    if (!std::isfinite(y))
        return {};
    return RulerMark{center_x, y, distance};
}
inline std::optional<RulerMark> crossbowRulerMark(int height, double center_x, double center_y, double distance,
                                                  std::optional<double> ratio) {
    if (height <= 0 || !std::isfinite(center_x) || !std::isfinite(center_y) || !std::isfinite(distance) ||
        distance <= 30 || distance > 350 || !ratio || !std::isfinite(*ratio))
        return {};
    const double y = center_y + *ratio * height;
    if (!std::isfinite(y))
        return {};
    return RulerMark{center_x, y, distance};
}
} // namespace pubg

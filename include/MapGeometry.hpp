#pragma once
#include "Geometry.hpp"
#include <cmath>
#include <optional>
#include <utility>
namespace pubg {
inline double mapDistance(double x1, double y1, double x2, double y2, double pixels_per_km) noexcept {
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2) ||
        !std::isfinite(pixels_per_km) || pixels_per_km <= 0) return 0;
    const double result = std::hypot(x2 - x1, y2 - y1) / pixels_per_km * 1000.0;
    return std::isfinite(result) ? result : 0;
}
inline double minimapDistance(double x, double y, const Rect& region) noexcept {
    return region.valid() && std::isfinite(x) && std::isfinite(y) ?
        std::hypot(x - region.width / 2.0, y - region.height / 2.0) / region.width * 700.0 : 0;
}
inline std::optional<std::pair<double, double>> mapNormalizedPoint(double nx, double ny, const Rect& region) noexcept {
    if (!region.valid() || !std::isfinite(nx) || !std::isfinite(ny) || std::abs(nx) > 1 || std::abs(ny) > 1) return {};
    return std::pair{region.left + region.width * (0.5 + nx / 2), region.top + region.height * (0.5 - ny / 2)};
}
} // namespace pubg

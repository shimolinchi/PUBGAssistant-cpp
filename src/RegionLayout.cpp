#include "RegionLayout.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace pubg {

std::optional<Rect> RegionLayout::region(const std::string& name) const {
    const auto found = regions.find(name);
    return error.empty() && !invalid_regions.contains(name) && found != regions.end()
        ? std::optional(found->second) : std::nullopt;
}
RegionSize RegionLayout::targetSize(const std::string& name, RegionSize fallback) const {
    if (!error.empty() || invalid_regions.contains(name)) return {};
    if (const auto found = target_sizes.find(name); found != target_sizes.end()) {
        if (found->second.width > 0) fallback.width = found->second.width;
        if (found->second.height > 0) fallback.height = found->second.height;
    }
    return fallback;
}
bool validRegion(const Rect& rect, const RegionGeometry& geometry) noexcept {
    const auto& screen = geometry.desktop;
    return rect.valid() && screen.valid() && rect.left >= screen.left && rect.top >= screen.top &&
        static_cast<std::int64_t>(rect.left) + rect.width <= static_cast<std::int64_t>(screen.left) + screen.width &&
        static_cast<std::int64_t>(rect.top) + rect.height <= static_cast<std::int64_t>(screen.top) + screen.height;
}
std::optional<Rect> regionOverlayRectangle(const Rect& rect, const RegionGeometry& geometry) noexcept {
    if (!validRegion(rect, geometry)) return {};
    return Rect{static_cast<int>(static_cast<std::int64_t>(rect.left) - geometry.desktop.left),
                static_cast<int>(static_cast<std::int64_t>(rect.top) - geometry.desktop.top),
                rect.width, rect.height};
}
bool validateLayout(const RegionLayout& layout, const RegionGeometry& geometry, std::string& error) {
    error = layout.error;
    if (!error.empty()) return false;
    for (const auto& [name, rect] : layout.regions) {
        if (!validRegion(rect, geometry)) { error = "Invalid or out-of-screen region: " + name; return false; }
    }
    for (const auto& [name, size] : layout.target_sizes) {
        if (size.width < 0 || size.height < 0 || size.width > 16384 || size.height > 16384) {
            error = "Invalid template dimensions: " + name; return false;
        }
    }
    for (const auto& [name, scale] : layout.scales) {
        if (!std::isfinite(scale) || scale <= 0) { error = "Invalid calibration scale: " + name; return false; }
    }
    return true;
}
RegionLayout legacyLayoutDefaults(const RegionLayout& saved, const RegionGeometry& geometry) {
    RegionLayout result = saved;
    const auto& screen = geometry.desktop;
    const int side = std::max(1, std::min({screen.width, screen.height,
        static_cast<int>(std::round(screen.height / 1.5))}));
    result.regions.try_emplace("crosshair_region", Rect{screen.left + static_cast<int>(std::round((screen.width - side) / 2.0)),
        screen.top + static_cast<int>(std::round((screen.height - side) / 2.0)), side, side});
    const int width = std::max(300, static_cast<int>(std::round(screen.width * 0.42)));
    result.regions.try_emplace("compass_region", Rect{screen.left + static_cast<int>(std::round((screen.width - width) / 2.0)), screen.top,
        width, std::max(50, static_cast<int>(std::round(screen.height * 0.07)))});
    return result;
}
RegionPoint regionPhysicalPoint(RegionPoint local, const RegionGeometry& geometry) {
    auto axis = [](int origin, int value, double scale) {
        const double point = static_cast<double>(origin) + value * scale;
        if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(point) ||
            point < std::numeric_limits<int>::min() || point > std::numeric_limits<int>::max())
            throw std::invalid_argument("Invalid calibration coordinate");
        return static_cast<int>(std::round(point));
    };
    return {axis(geometry.desktop.left, local.x, geometry.logical_scale_x),
            axis(geometry.desktop.top, local.y, geometry.logical_scale_y)};
}
Rect regionCalibrationRectangle(RegionPoint start, RegionPoint end, bool square, const RegionGeometry& geometry) {
    if (square) {
        const auto side = std::max(std::abs(static_cast<std::int64_t>(end.x) - start.x),
            std::abs(static_cast<std::int64_t>(end.y) - start.y));
        const auto x = start.x + (end.x >= start.x ? side : -side);
        const auto y = start.y + (end.y >= start.y ? side : -side);
        if (x < std::numeric_limits<int>::min() || x > std::numeric_limits<int>::max() ||
            y < std::numeric_limits<int>::min() || y > std::numeric_limits<int>::max())
            throw std::invalid_argument("Calibration drag overflow");
        end = {static_cast<int>(x), static_cast<int>(y)};
    }
    const auto a = regionPhysicalPoint(start, geometry);
    const auto b = regionPhysicalPoint(end, geometry);
    const auto width = std::abs(static_cast<std::int64_t>(b.x) - a.x) + 1;
    const auto height = std::abs(static_cast<std::int64_t>(b.y) - a.y) + 1;
    if (width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max())
        throw std::invalid_argument("Calibration rectangle overflow");
    return {std::min(a.x, b.x), std::min(a.y, b.y), static_cast<int>(width), static_cast<int>(height)};
}

} // namespace pubg

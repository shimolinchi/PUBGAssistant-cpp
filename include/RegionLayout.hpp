#pragma once

#include "Geometry.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace pubg {

struct RegionStringHash {
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
};

struct RegionSize {
    int width = 0;
    int height = 0;
    bool operator==(const RegionSize&) const = default;
};
struct RegionPoint { int x = 0; int y = 0; };
struct RegionGeometry {
    Rect desktop;
    double logical_scale_x = 1.0;
    double logical_scale_y = 1.0;
};

// All coordinates are physical desktop pixels. Keep one immutable snapshot for
// a whole detection pass so ROI and template dimensions cannot come from different edits.
struct RegionLayout {
    std::uint64_t revision = 0;
    std::uint64_t config_revision = 0;
    std::unordered_map<std::string, Rect, RegionStringHash, std::equal_to<>> regions;
    std::unordered_map<std::string, double, RegionStringHash, std::equal_to<>> scales;
    std::unordered_map<std::string, RegionSize, RegionStringHash, std::equal_to<>> target_sizes;
    std::unordered_set<std::string, RegionStringHash, std::equal_to<>> invalid_regions;
    std::string error;

    [[nodiscard]] std::optional<Rect> region(std::string_view name) const;
    [[nodiscard]] RegionSize targetSize(std::string_view name, RegionSize fallback) const;
};

class IRegionLayoutSource {
public:
    virtual ~IRegionLayoutSource() = default;
    [[nodiscard]] virtual std::shared_ptr<const RegionLayout> layoutSnapshot() const = 0;
};

// Algorithms receive data, not Config, Qt widgets or capture backends. A future
// automatic algorithm can capture its own image provider in the callable.
using RegionLayoutGenerator = std::function<RegionLayout(const RegionLayout&, const RegionGeometry&)>;
using RegionCalibrator = std::function<RegionLayout(const RegionLayout&, const RegionGeometry&)>;

[[nodiscard]] bool validRegion(const Rect& region, const RegionGeometry& geometry) noexcept;
// Overlay commands use local physical pixels, without logical-DPI scaling.
[[nodiscard]] std::optional<Rect> regionOverlayRectangle(const Rect& region, const RegionGeometry& geometry) noexcept;
[[nodiscard]] bool validateLayout(const RegionLayout& layout, const RegionGeometry& geometry, std::string& error);
[[nodiscard]] RegionLayout legacyLayoutDefaults(const RegionLayout& saved, const RegionGeometry& geometry);
[[nodiscard]] RegionPoint regionPhysicalPoint(RegionPoint local, const RegionGeometry& geometry);
[[nodiscard]] Rect regionCalibrationRectangle(RegionPoint start, RegionPoint end, bool square,
                                             const RegionGeometry& geometry);

} // namespace pubg

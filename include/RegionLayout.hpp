#pragma once

#include "Geometry.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace pubg {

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
    std::unordered_map<std::string, Rect> regions;
    std::unordered_map<std::string, double> scales;
    std::unordered_map<std::string, RegionSize> target_sizes;
    std::unordered_set<std::string> invalid_regions;
    std::string error;

    [[nodiscard]] std::optional<Rect> region(const std::string& name) const;
    [[nodiscard]] RegionSize targetSize(const std::string& name, RegionSize fallback) const;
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

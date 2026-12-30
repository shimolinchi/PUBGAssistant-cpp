#include "AutomaticRegionLayout.hpp"
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace pubg {
namespace {
int pixel(double value) {
    if (!std::isfinite(value) || value < std::numeric_limits<int>::min() + 1.0 ||
        value > std::numeric_limits<int>::max() - 1.0) throw std::invalid_argument("Automatic layout coordinate overflow");
    return static_cast<int>(std::round(value));
}
struct Anchor { double x = .5; double y = 0; };
Anchor anchorFor(std::string_view name) {
    if (name == "minimap_region") return {1, 1};
    if (name == "weapon_region" || name == "stance_region") return {.5, 1};
    if (name == "largemap_region" || name == "crosshair_region" || name == "elevation_region" ||
        name.starts_with("scope_top_edge_")) return {.5, .5};
    return {.5, 0};
}
Rect transform(Rect region, const RegionGeometry& from, const RegionGeometry& to, Anchor anchor) {
    const double scale = static_cast<double>(to.desktop.height) / from.desktop.height;
    return {pixel(to.desktop.left + anchor.x * to.desktop.width +
                (static_cast<double>(region.left) - from.desktop.left - anchor.x * from.desktop.width) * scale),
            pixel(to.desktop.top + anchor.y * to.desktop.height +
                (static_cast<double>(region.top) - from.desktop.top - anchor.y * from.desktop.height) * scale),
            pixel(region.width * scale), pixel(region.height * scale)};
}
void checked(const RegionLayout& layout, const RegionGeometry& geometry) {
    std::string error;
    if (!validateLayout(layout, geometry, error)) throw std::invalid_argument(error);
    if (!layout.invalid_regions.empty()) throw std::invalid_argument("Invalid automatic reference regions");
}
}

RegionLayout referenceEquipmentLayout(const RegionGeometry& target) {
    // Source data (not third-party implementation): CalvinXu17/PUBG-Logitech,
    // b2593c9df09f2721e5e6cfa710f56089e2cb4196, resolution/3840_2160.json.
    // Initial 4K paired-panel gap = 452. Header offset fitted on 4K = -320;
    // adjusted using 2560x1440 = +0.5. No 1080p values are used here.
    struct Field { const char* key; double x, y, width, height; };
    static constexpr std::array<Field, 6> first{{
        {"number", 2666,188,62,62}, {"name",2728,188,162,62},
        {"scope",3212,230,96,96}, {"muzzle",2668,474,96,96},
        {"grip",2872,474,96,96}, {"stock",3516,474,96,96}}};
    if (!target.desktop.valid()) throw std::invalid_argument("Invalid automatic layout target geometry");
    RegionLayout result;
    const double scale = target.desktop.height / 2160.0;
    for (int slot = 1; slot <= 2; ++slot) {
        for (const auto& f : first) {
            const bool header = std::string_view(f.key) == "number" || std::string_view(f.key) == "name";
            const double y = f.y + (slot == 2 ? 452.0 + (header ? .5 : 0) : 0);
            const auto key = "weapon" + std::to_string(slot) + "_" + f.key + "_region";
            result.regions[key] = {pixel(target.desktop.left + target.desktop.width / 2.0 + (f.x - 1920) * scale),
                pixel(target.desktop.top + y * scale), pixel(f.width * scale), pixel(f.height * scale)};
        }
    }
    result.regions["stance_region"] = {pixel(target.desktop.left + target.desktop.width/2.0 + (1400-1920)*scale),
        pixel(target.desktop.top + target.desktop.height - (2160-1940)*scale), pixel(100*scale), pixel(110*scale)};
    checked(result, target);
    return result;
}

RegionLayout automaticRegionLayout(const AutomaticRegionLayoutOptions& options, const RegionGeometry& target) {
    if (!options.reference_geometry.desktop.valid() || !target.desktop.valid())
        throw std::invalid_argument("Invalid automatic layout geometry");
    checked(options.user_reference, options.reference_geometry);
    RegionLayout result;
    // Each generation starts from the fixed reference, never the previously scaled result.
    for (const auto& [name, region] : options.user_reference.regions)
        result.regions[name] = transform(region, options.reference_geometry, target, anchorFor(name));
    const auto standard = referenceEquipmentLayout(target);
    for (const auto& [name, region] : standard.regions) {
        // A saved user's crop is an explicit correction to the reference model.
        // In particular, keep the larger name crops required by existing templates.
        if (!options.preserve_user_corrections || !result.regions.contains(name)) result.regions[name] = region;
    }
    result.target_sizes = options.user_reference.target_sizes; // Template pixel sizes are NOT screen-scaled.
    result.scales = options.user_reference.scales;
    if (auto found = result.scales.find("largemap_1km_px"); found != result.scales.end())
        found->second *= static_cast<double>(target.desktop.height) / options.reference_geometry.desktop.height;
    // Geometry only: map zoom/UI redesigns still need validation, not silent guessing.
    result = legacyLayoutDefaults(result, target);
    checked(result, target);
    return result;
}
}

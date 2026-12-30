#pragma once
#include "RegionLayout.hpp"

namespace pubg {
// Pure layout policy: no Config, disk, UI, capture or manual-calibration dependency.
struct AutomaticRegionLayoutOptions {
    RegionGeometry reference_geometry;
    RegionLayout user_reference;
    bool preserve_user_corrections = true;
};

// 4K fit, 1440p parameter adjustment, 1080p holdout-tested equipment model.
// This predicts geometry; it does not claim to have visually found anchors.
[[nodiscard]] RegionLayout referenceEquipmentLayout(const RegionGeometry& target);
[[nodiscard]] RegionLayout automaticRegionLayout(const AutomaticRegionLayoutOptions& options,
                                                const RegionGeometry& target);
}

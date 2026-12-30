#pragma once
#include "RegionManager.hpp"

namespace pubg {
// Resolves Qt/native screen geometry and the saved calibration profile. The
// selection UI remains unchanged; App only consumes the resulting geometry.
[[nodiscard]] RegionManager::DisplayInfo resolveGameDisplay(Config& config, const ResourcePaths& paths);
} // namespace pubg

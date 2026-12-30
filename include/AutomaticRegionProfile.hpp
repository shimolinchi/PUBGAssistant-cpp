#pragma once
#include <filesystem>
#include <string>
namespace pubg {
class RegionManager;
// Optional, separate automatic-mode document. Missing document retains manual mode.
[[nodiscard]] bool installAutomaticRegionProfile(RegionManager& regions,
    const std::filesystem::path& path, std::string& error);
}

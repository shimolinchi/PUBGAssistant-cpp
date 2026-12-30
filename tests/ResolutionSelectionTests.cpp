#include "Config.hpp"
#include "ScopeExit.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
int main() {
    try {
        auto parent = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (parent.filename().empty())
            parent = parent.parent_path();
        const auto root =
            parent / ("pubg-resolution-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "config/regions");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        for (int width : {100, 101}) {
            const pubg::Json profile{{"real_regions", {{"tag", width}}},
                                     {"real_scales", pubg::Json::object()},
                                     {"region_scaling_settings", pubg::Json::object()}};
            std::ofstream(root / "config/regions" / (std::to_string(width) + "_100.json")) << profile.dump();
        }
        pubg::ResourcePaths paths(root);
        if (paths.normalizeRegionResolution(102, 100) != std::pair{101, 100})
            throw std::runtime_error("wrong adjacent profile");
        pubg::Config config(paths);
        if (!config.load() || !config.loadRegionProfile(102, 100) ||
            config.activeRegionResolution() != std::pair{101, 100})
            throw std::runtime_error("adjacent profile did not load");
        if (config.regionProfileSnapshot().document["real_regions"]["tag"] != 101)
            throw std::runtime_error("repeated normalization loaded 100px data under the 101px identity");
        auto before = config.regionProfileSnapshot();
        auto changed = before.document;
        changed["user_tag"] = "saved-selected";
        std::string error;
        if (!config.commitRegionProfile(changed, before, error))
            throw std::runtime_error("selected profile save failed");
        pubg::Json low, selected;
        std::ifstream(root / "config/regions/100_100.json") >> low;
        std::ifstream(root / "config/regions/101_100.json") >> selected;
        if (low.contains("user_tag") || selected.value("user_tag", "") != "saved-selected")
            throw std::runtime_error("saving selected profile overwrote its adjacent calibration");
        std::cout << "Adjacent profile selected once, matching data/identity and exact save destination passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

#include "MapPointAssistant.hpp"
#include "MapGeometry.hpp"
#include <array>

namespace pubg {

namespace {

struct PointCategoryStyle {
    const char* name;
    cv::Scalar color;
};

PointCategoryStyle styleForCategory(std::string_view key) {
    if (key == "vehicles") return {"载具", cv::Scalar(255, 229, 0)};
    if (key == "planes") return {"飞机", cv::Scalar(0, 176, 255)};
    if (key == "rooms") return {"密室", cv::Scalar(64, 255, 0)};
    if (key == "bear_caves") return {"熊洞", cv::Scalar(255, 0, 170)};
    if (key == "crowbar_rooms") return {"撬棍房", cv::Scalar(230, 0, 255)};
    if (key == "lab_camps") return {"实验营地", cv::Scalar(179, 255, 0)};
    if (key == "safty_doors") return {"安全门", cv::Scalar(26, 26, 255)};
    return {"其他", cv::Scalar(0, 255, 255)};
}

int groupIndexForKey(std::string_view group) noexcept {
    if (group == "vehicles") return 0;
    if (group == "planes") return 1;
    if (group == "rooms") return 2;
    if (group == "other") return 3;
    return -1;
}

} // namespace

MapPointAssistant::MapPointAssistant(Config& config, RegionManager& regions)
    : config_(config), regions_(regions) {
    regions_.createOverlay(overlay_, L"PUBGAssistant MapPoints", true);
    overlay_.show(false);
}

void MapPointAssistant::setEnabled(bool enabled) {
    {
        std::lock_guard lock(mutex_);
        if (enabled_ == enabled) return;
        enabled_ = enabled;
    }
    overlay_.show(enabled);
    render();
}

void MapPointAssistant::setMap(const std::string& map_name) {
    bool should_render = false;
    {
        std::lock_guard lock(mutex_);
        if (current_map_ == map_name) return;
        current_map_ = map_name;
        should_render = enabled_;
    }
    if (should_render) render();
}

void MapPointAssistant::setMarkerSize(const std::string& size) {
    bool should_render = false;
    {
        std::lock_guard lock(mutex_);
        if (marker_size_ == size) return;
        marker_size_ = size;
        should_render = enabled_;
    }
    if (should_render) render();
}

void MapPointAssistant::setCategoryEnabled(const std::string& group_key, bool enabled) {
    const int idx = groupIndexForKey(group_key);
    if (idx < 0) return;
    bool should_render = false;
    {
        std::lock_guard lock(mutex_);
        if (group_enabled_[static_cast<std::size_t>(idx)] == enabled) return;
        group_enabled_[static_cast<std::size_t>(idx)] = enabled;
        should_render = enabled_;
    }
    if (should_render) render();
}

void MapPointAssistant::render() {
    const auto ticket = render_publication_.issue();
    auto clear = [&] { render_publication_.publishIfLatest(ticket, [this] { overlay_.clear(); }); };
    bool enabled = false;
    std::string current_map;
    std::string marker_size;
    std::array<bool, 4> groups{};
    {
        std::lock_guard lock(mutex_);
        enabled = enabled_;
        if (enabled) {
            current_map = current_map_;
            marker_size = marker_size_;
            groups = group_enabled_;
        }
    }
    if (!enabled) {
        clear();
        return;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto layout = regions_.layoutSnapshot();
        const auto rect = layout->region("largemap_region");
        if (!rect) {
            clear();
            return;
        }

        Rect local_rect = *rect;
        local_rect.left -= regions_.screenLeft();
        local_rect.top -= regions_.screenTop();
        const int radius = marker_size == "small" ? 2 : (marker_size == "large" ? 4 : 3);
        const int line_width = marker_size == "large" ? 3 : 1;
        const std::uint64_t config_rev = config_.revision();
        std::vector<CachedCategory> categories;
        bool has_map_object = false;
        bool cache_hit = false;
        {
            std::lock_guard lock(mutex_);
            if (cache_valid_ && cached_config_revision_ == config_rev && cached_map_name_ == current_map) {
                has_map_object = cached_has_map_;
                categories = cached_categories_;
                cache_hit = true;
            }
        }
        if (!cache_hit) {
            bool parsed_has_map = false;
            std::vector<CachedCategory> parsed_categories;
            config_.read([&](const Json& root) {
                const auto map_it = root.find("map_data");
                if (map_it == root.end() || !map_it->is_object()) {
                    return;
                }
                const auto& maps = *map_it;
                const Json* data_ptr = nullptr;
                if (auto found = maps.find(current_map); found != maps.end()) {
                    data_ptr = &*found;
                } else {
                    std::string normalized = current_map;
                    const auto paren = normalized.find('(');
                    if (paren != std::string::npos && paren > 0 && normalized[paren - 1] != ' ') {
                        normalized.insert(paren, " ");
                    }
                    if (auto norm_found = maps.find(normalized); norm_found != maps.end()) {
                        data_ptr = &*norm_found;
                    }
                }
                if (!data_ptr || !data_ptr->is_object()) {
                    return;
                }
                parsed_has_map = true;
                const Json& data = *data_ptr;
                struct CategoryMapping {
                    std::uint8_t group_index;
                    const char* key;
                };
                static constexpr std::array<CategoryMapping, 8> kMappings{{
                    {0, "vehicles"},
                    {1, "planes"},
                    {2, "rooms"},
                    {3, "bear_caves"},
                    {3, "crowbar_rooms"},
                    {3, "lab_camps"},
                    {3, "safty_doors"},
                    {3, "other"},
                }};
                for (const auto& mapping : kMappings) {
                    const auto cat_it = data.find(mapping.key);
                    if (cat_it == data.end() || !cat_it->is_array()) {
                        continue;
                    }
                    CachedCategory entry{mapping.group_index, mapping.key, {}};
                    entry.points.reserve(cat_it->size());
                    for (const auto& pt : *cat_it) {
                        if (!pt.is_array() || pt.size() < 2 || !pt[0].is_number() || !pt[1].is_number()) {
                            continue;
                        }
                        entry.points.emplace_back(pt[0].get<double>(), pt[1].get<double>());
                    }
                    if (!entry.points.empty()) {
                        parsed_categories.push_back(std::move(entry));
                    }
                }
            });
            {
                std::lock_guard lock(mutex_);
                cache_valid_ = true;
                cached_config_revision_ = config_rev;
                cached_map_name_ = current_map;
                cached_has_map_ = parsed_has_map;
                cached_categories_ = parsed_categories;
            }
            has_map_object = parsed_has_map;
            categories = std::move(parsed_categories);
        }
        if (!has_map_object) {
            clear();
            return;
        }

        std::size_t total_points = 0;
        for (const auto& cat : categories) {
            if (cat.group_index < groups.size() && groups[cat.group_index]) {
                total_points += cat.points.size();
            }
        }
        std::vector<OverlayCommand> cmds;
        cmds.reserve(total_points + 16);
        std::vector<std::pair<const char*, cv::Scalar>> legend;
        legend.reserve(8);
        for (const auto& cat : categories) {
            if (cat.group_index >= groups.size() || !groups[cat.group_index]) {
                continue;
            }
            const auto style = styleForCategory(cat.key);
            bool has_any = false;
            for (const auto& [nx, ny] : cat.points) {
                const auto point = mapNormalizedPoint(nx, ny, local_rect);
                if (!point) continue;
                cmds.push_back({OverlayCommand::Type::Circle, point->first, point->second, 0, 0,
                                static_cast<double>(radius), "", style.color, line_width});
                has_any = true;
            }
            if (has_any) {
                legend.emplace_back(style.name, style.color);
            }
        }

        double legend_y = 42.0;
        for (const auto& [name, color] : legend) {
            cmds.push_back({OverlayCommand::Type::Circle, 40.0, legend_y, 0, 0, 5.0, "", color, 1});
            cmds.push_back({OverlayCommand::Type::Text, 53.0, legend_y - 8.0, 0, 0, 0, name, color, 1, 13});
            legend_y += 22.0;
        }
        if (layout != regions_.layoutSnapshot()) {
            if (attempt == 0) continue;
            clear();
            return;
        }
        render_publication_.publishIfLatest(ticket, [&] { overlay_.setCommands(std::move(cmds)); });
        overlay_.pumpMessages();
        return;
    }
}

} // namespace pubg

#include "MapPointAssistant.hpp"
#include "MapGeometry.hpp"
#include <array>

namespace pubg {

namespace {

struct PointCategoryStyle {
    const char* name;
    cv::Scalar color;
};

PointCategoryStyle styleForCategory(const std::string& key) {
    if (key == "vehicles") return {"载具", cv::Scalar(255, 229, 0)};
    if (key == "planes") return {"飞机", cv::Scalar(0, 176, 255)};
    if (key == "rooms") return {"密室", cv::Scalar(64, 255, 0)};
    if (key == "bear_caves") return {"熊洞", cv::Scalar(255, 0, 170)};
    if (key == "crowbar_rooms") return {"撬棍房", cv::Scalar(230, 0, 255)};
    if (key == "lab_camps") return {"实验营地", cv::Scalar(179, 255, 0)};
    if (key == "safty_doors") return {"安全门", cv::Scalar(26, 26, 255)};
    return {"其他", cv::Scalar(0, 255, 255)};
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
    bool should_render = false;
    {
        std::lock_guard lock(mutex_);
        auto it = groups_.find(group_key);
        if (it != groups_.end() && it->second == enabled) return;
        groups_[group_key] = enabled;
        should_render = enabled_;
    }
    if (should_render) render();
}

std::vector<std::string> MapPointAssistant::categoryKeysForGroup(const std::string& group) const {
    if (group == "vehicles") return {"vehicles"};
    if (group == "planes") return {"planes"};
    if (group == "rooms") return {"rooms"};
    return {"bear_caves", "crowbar_rooms", "lab_camps", "safty_doors", "other"};
}

void MapPointAssistant::render() {
    const auto ticket = render_publication_.issue();
    auto clear = [&] { render_publication_.publishIfLatest(ticket, [this] { overlay_.clear(); }); };
    bool enabled = false;
    std::string current_map;
    std::string marker_size;
    std::unordered_map<std::string, bool> groups;
    {
        std::lock_guard lock(mutex_);
        enabled = enabled_;
        current_map = current_map_;
        marker_size = marker_size_;
        groups = groups_;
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
                static constexpr std::array<const char*, 4> group_order{"vehicles", "planes", "rooms", "other"};
                for (const char* group_name : group_order) {
                    const std::string group(group_name);
                    for (const auto& key : categoryKeysForGroup(group)) {
                        const auto cat_it = data.find(key);
                        if (cat_it == data.end() || !cat_it->is_array()) {
                            continue;
                        }
                        CachedCategory entry{group, key, {}};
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

        std::vector<OverlayCommand> cmds;
        std::vector<std::pair<std::string, cv::Scalar>> legend;
        for (const auto& cat : categories) {
            const auto enabled_it = groups.find(cat.group);
            if (enabled_it == groups.end() || !enabled_it->second) {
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

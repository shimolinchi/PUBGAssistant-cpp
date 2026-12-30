#include "SpecialAssistants.hpp"
#include "WeaponRulers.hpp"
#include "CrosshairTracker.hpp"
#include "Config.hpp"
#include "DisplayStyle.hpp"
#include "DistancePanelLayout.hpp"
#include "RegionManager.hpp"
#include "MinimapRadar.hpp"
#include "ElevationRadar.hpp"
#include "LargeMapRadar.hpp"
#include "ScreenCapture.hpp"

#include <algorithm>
#include <array>
#include <numbers>

namespace pubg {

namespace {
AssistHudLayout assistHudLayout(const RegionManager& regions, double scale) {
    return distancePanelLayout(regions.getRealRegion("minimap_region"), regions.geometry().desktop, scale);
}

} // namespace

SpecialAssistants::SpecialAssistants(Config& config, RegionManager& regions, MinimapRadar& minimap,
                                     ElevationRadar& elevation, LargeMapRadar& large_map)
    : SpecialAssistants(config, regions,
                        {[&] { return minimap.measuredDistance(); },
                         [&] { return large_map.measuredDistance(); },
                         [&] { return elevation.measuredElevations(); },
                         [&] { return large_map.isBusy(); },
                         [&] { return large_map.isManualMeasureActive(); },
                         {}}) {}
SpecialAssistants::SpecialAssistants(Config& config, RegionManager& regions, SpecialAssistantServices services)
    : config_(config), regions_(regions), services_(std::move(services)), ballistics_(config),
      hex_(config.markerHex()) {
    if (!services_.distances)
        services_.distances = [] { return DistanceMap{}; };
    if (!services_.large_distances)
        services_.large_distances = [] { return DistanceMap{}; };
    if (!services_.elevations)
        services_.elevations = [] { return ElevationMap{}; };
    if (!services_.large_busy)
        services_.large_busy = [] { return false; };
    if (!services_.manual_measure)
        services_.manual_measure = [] { return false; };
    if (!services_.capture)
        services_.capture = [] { return std::make_unique<ScreenCapture>(); };
    regions_.createOverlay(overlay_, L"PUBGAssistant Special", true);
    overlay_.show(false);
    worker_.setEnabled(true, [this] { run(); }, [] {});
}
SpecialAssistants::~SpecialAssistants() {
    shutdown();
}
void SpecialAssistants::shutdown() {
    std::lock_guard shutting(shutdown_mutex_);
    {
        std::lock_guard lock(mutex_);
        stopped_ = true;
        display_enabled_ = false;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
    worker_.stop();
    const auto ticket = publication_.issue();
    publication_.publishIfLatest(ticket, [&] {
        overlay_.clear();
        overlay_.pumpMessages();
        overlay_.close();
    });
}
void SpecialAssistants::setDisplayEnabled(bool enabled) {
    LatestRenderPublication::Revision ticket;
    {
        std::lock_guard lock(mutex_);
        if (stopped_ || display_enabled_ == enabled)
            return;
        display_enabled_ = enabled;
        ++crosshair_epoch_;
        overlay_.show(enabled);
        ticket = publication_.issue();
    }
    if (!enabled)
        publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
    wake_cv_.notify_all();
}
void SpecialAssistants::setManualEnabled(const std::string& key, bool enabled) {
    {
        std::lock_guard lock(mutex_);
        if (stopped_ || manual_[key] == enabled)
            return;
        manual_[key] = enabled;
        if (key == "vss" || key == "crossbow")
            ++crosshair_epoch_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
void SpecialAssistants::setMarkerHex(std::unordered_map<std::string, std::string> hex) {
    {
        std::lock_guard lock(mutex_);
        hex_ = std::move(hex);
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
bool SpecialAssistants::isManualEnabledLocked(const char* key) const noexcept {
    const auto it = manual_.find(key);
    return it != manual_.end() && it->second;
}
bool SpecialAssistants::hasActiveManualLocked() const noexcept {
    return isManualEnabledLocked("mortar") || isManualEnabledLocked("rocket") ||
           isManualEnabledLocked("vss") || isManualEnabledLocked("crossbow");
}
void SpecialAssistants::drawRocket(const DistanceMap& dists, const std::unordered_map<std::string, std::string>& hex,
                                   std::vector<OverlayCommand>& cmds) {
    const int width = regions_.screenWidth(), height = regions_.screenHeight();
    const double cx = width / 2., cy = height / 2.;
    cmds.push_back({OverlayCommand::Type::Line, cx, cy, cx, height * .9, 0, "", hexToBgr("#FFFFFF"), 1, 18, 255});
    const double font = assistTextSize(config_, 18);
    const int alpha = assistTextAlpha(config_);
    for (const auto& [color, distance] : dists) {
        const auto mark = rocketRulerMark(width, height, distance, ballistics_.rocketRatio(distance));
        if (!mark)
            continue;
        const auto bgr = hexToBgr(hex.count(color) ? hex.at(color) : "#FFFFFF");
        cmds.push_back({OverlayCommand::Type::Line, mark->x - 28, mark->y, mark->x + 28, mark->y, 0, "", bgr, 2});
        cmds.push_back({OverlayCommand::Type::Text, mark->x + 36, mark->y - 10, 0, 0, 0,
                        std::to_string(static_cast<int>(std::round(distance))) + "m", bgr, 1, font, alpha});
    }
}

void SpecialAssistants::drawScopedRuler(ScopedWeapon weapon, CrosshairTracker& tracker, const DistanceMap& dists,
                                        const std::unordered_map<std::string, std::string>& hex,
                                        std::vector<OverlayCommand>& cmds) {
    const bool crossbow = weapon == ScopedWeapon::Crossbow;
    const auto tracked = tracker.sample(crosshair_epoch_.load());
    if (!tracked) {
        drawCenterNotice(crossbow ? "未找到十字弩准星" : "未找到VSS准星", "#E74C3C", cmds);
        return;
    }
    const double cx = tracked->x - regions_.screenLeft(), cy = tracked->y - regions_.screenTop();
    if (crossbow) {
        const auto black = hexToBgr("#000000");
        cmds.push_back({OverlayCommand::Type::Line, cx - 7, cy - 7, cx + 7, cy + 7, 0, "", black, 2});
        cmds.push_back({OverlayCommand::Type::Line, cx - 7, cy + 7, cx + 7, cy - 7, 0, "", black, 2});
    }
    const double font = assistTextSize(config_, 16);
    const int alpha = assistTextAlpha(config_);
    const double length = crossbow ? 28 : 22;
    for (const auto& [color, distance] : dists) {
        const auto mark =
            crossbow ? crossbowRulerMark(regions_.screenHeight(), cx, cy, distance, ballistics_.crossbowDrop(distance))
                     : vssRulerMark(regions_.screenHeight(), cx, cy, distance, ballistics_.vssDrop(distance));
        if (!mark)
            continue;
        const auto bgr = hexToBgr(hex.count(color) ? hex.at(color) : "#FFFFFF");
        cmds.push_back({OverlayCommand::Type::Line, cx - length, mark->y, cx + length, mark->y, 0, "", bgr, 2});
        cmds.push_back({OverlayCommand::Type::Text, cx + length + 8, mark->y - (crossbow ? 10 : 9), 0, 0, 0,
                        std::to_string(static_cast<int>(std::round(distance))) + "m", bgr, 1, font, alpha});
    }
}

void SpecialAssistants::drawCenterNotice(const std::string& text, const std::string& color_hex,
                                         std::vector<OverlayCommand>& cmds) const {
    const double box_w = 300.0;
    const double box_h = 42.0;
    const double box_x = regions_.screenWidth() / 2.0 - box_w / 2.0;
    const double box_y = regions_.screenHeight() * 0.8 - box_h;
    const auto bgr = hexToBgr(color_hex);
    cmds.push_back(
        {OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h, 10, "", bgr, 0, 18, 89});
    cmds.push_back(
        {OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h, 10, "", bgr, 2, 18, 204});
    cmds.push_back({OverlayCommand::Type::TextCenter, box_x, box_y, box_x + box_w, box_y + box_h, 0, text,
                    hexToBgr("#FFFFFF"), 1, 18, 255});
}

void SpecialAssistants::drawMortar(const DistanceMap& dists, const ElevationMap& elevs,
                                   const std::unordered_map<std::string, std::string>& hex,
                                   std::vector<OverlayCommand>& cmds) {
    const auto layout = assistHudLayout(regions_, displayValue(config_, "distance_panel_scale", 1.0));
    drawDistancePanelRow(dists, elevs, hex, cmds, layout.mortar_y, true);
}

void SpecialAssistants::drawLargeMapDistances(const DistanceMap& dists, const ElevationMap& elevs,
                                              const std::unordered_map<std::string, std::string>& hex,
                                              std::vector<OverlayCommand>& cmds) {
    const auto layout = assistHudLayout(regions_, displayValue(config_, "distance_panel_scale", 1.0));
    drawDistancePanelRow(dists, elevs, hex, cmds, layout.large_y, true);
}

void SpecialAssistants::drawDistancePanelRow(const DistanceMap& dists, const ElevationMap& elevs,
                                             const std::unordered_map<std::string, std::string>& hex,
                                             std::vector<OverlayCommand>& cmds, double y, bool apply_elevation) const {
    const auto layout = assistHudLayout(regions_, displayValue(config_, "distance_panel_scale", 1.0));
    static constexpr std::array<const char*, 4> color_order{"Yellow", "Orange", "Blue", "Green"};
    const int active_font_size = assistTextSize(config_, 14);
    const int active_text_alpha = assistTextAlpha(config_);
    int i = 0;
    for (const char* color_name : color_order) {
        const std::string color(color_name);
        const auto dist_it = dists.find(color);
        const double dist = dist_it != dists.end() ? dist_it->second : 0.0;
        const auto hex_it = hex.find(color);
        const auto bgr = hexToBgr(hex_it != hex.end() ? hex_it->second : "#FFFFFF");
        const auto elev_it = elevs.find(color);
        const bool has_elevation = apply_elevation && elev_it != elevs.end() && elev_it->second > 0.0;
        const double elev = has_elevation ? elev_it->second : 0.0;
        const double true_dist = dist > 0.0 && has_elevation ? ballistics_.mortarTrueDistance(dist, elev) : 0.0;
        std::string text = "---";
        int fill_alpha = 51;
        int font_size = 13;
        if (dist > 0.0 && dist < 121.0) {
            text = "距离过近";
            fill_alpha = 51;
        } else if (dist > 0.0 && !has_elevation) {
            text = std::to_string(static_cast<int>(std::round(dist))) + "m";
            fill_alpha = 128;
            font_size = active_font_size;
        } else if (true_dist > 0.0) {
            text = std::to_string(static_cast<int>(std::round(true_dist))) + "m";
            fill_alpha = 179;
            font_size = active_font_size;
        }
        const double bx = layout.x + i * (layout.box_w + layout.spacing);
        const double by = y;
        cmds.push_back({OverlayCommand::Type::RoundedRect, bx, by, bx + layout.box_w, by + layout.box_h, 10, "", bgr, 0,
                        18, fill_alpha});
        cmds.push_back(
            {OverlayCommand::Type::RoundedRect, bx, by, bx + layout.box_w, by + layout.box_h, 10, "", bgr, 2, 18, 204});
        cmds.push_back({OverlayCommand::Type::TextCenter, bx, by, bx + layout.box_w, by + layout.box_h, 0, text,
                        hexToBgr("#FFFFFF"), 1, static_cast<double>(font_size), active_text_alpha});
        ++i;
    }
}

void SpecialAssistants::run() {
    CrosshairTracker tracker(regions_, services_.capture);
    bool idle_cleared = true;
    while (!stopped_.load() && !worker_.stopRequested()) {
        {
            std::unique_lock lock(mutex_);
            wake_cv_.wait(lock, [&] {
                if (stopped_.load() || worker_.stopRequested())
                    return true;
                if (!display_enabled_.load())
                    return false;
                return hasActiveManualLocked() || !idle_cleared;
            });
            if (stopped_.load() || worker_.stopRequested())
                break;
        }
        LatestRenderPublication::Revision ticket = 0;
        worker_.guardedStep(
            [&] {
                bool mortar = false, rocket = false, vss = false, crossbow = false;
                std::unordered_map<std::string, std::string> hex;
                {
                    std::lock_guard lock(mutex_);
                    if (!display_enabled_ || stopped_) {
                        tracker.clear();
                        idle_cleared = true;
                        return;
                    }
                    mortar = isManualEnabledLocked("mortar");
                    rocket = isManualEnabledLocked("rocket");
                    vss = isManualEnabledLocked("vss");
                    crossbow = isManualEnabledLocked("crossbow");
                    ticket = publication_.issue();
                    if (mortar || rocket || vss || crossbow) {
                        idle_cleared = false;
                        hex = hex_;
                    }
                }
                const bool needs_distances = mortar || rocket || vss || crossbow;
                if (!needs_distances) {
                    tracker.clear();
                    bool cleared = false;
                    publication_.publishIfLatest(ticket, [&] {
                        overlay_.clear();
                        overlay_.pumpMessages();
                        cleared = true;
                    });
                    if (cleared) {
                        std::lock_guard lock(mutex_);
                        if (!hasActiveManualLocked())
                            idle_cleared = true;
                    }
                    return;
                }
                const auto dists = services_.distances();
                std::vector<OverlayCommand> cmds;
                if (mortar) {
                    const auto elevs = services_.elevations();
                    drawMortar(dists, elevs, hex, cmds);
                    if (!services_.large_busy() && !services_.manual_measure())
                        drawLargeMapDistances(services_.large_distances(), elevs, hex, cmds);
                }
                if (rocket)
                    drawRocket(dists, hex, cmds);
                if (vss)
                    drawScopedRuler(ScopedWeapon::Vss, tracker, dists, hex, cmds);
                if (crossbow)
                    drawScopedRuler(ScopedWeapon::Crossbow, tracker, dists, hex, cmds);
                publication_.publishIfLatest(ticket, [&] {
                    overlay_.setCommands(std::move(cmds));
                    overlay_.pumpMessages();
                });
            },
            [&] {
                tracker.clear();
                if (ticket)
                    publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
            });
        std::unique_lock lock(mutex_);
        if (stopped_.load() || worker_.stopRequested())
            break;
        if (!display_enabled_.load()) {
            tracker.clear();
            idle_cleared = true;
            continue;
        }
        if (!hasActiveManualLocked() && idle_cleared)
            continue;
        wake_cv_.wait_for(lock, std::chrono::milliseconds(33), [&] {
            return stopped_.load() || worker_.stopRequested();
        });
    }
}
} // namespace pubg

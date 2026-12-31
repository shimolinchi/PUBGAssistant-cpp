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
#include <charconv>
#include <numbers>

namespace pubg {

namespace {
const cv::Scalar kWhiteBgr(255, 255, 255);
const cv::Scalar kBlackBgr(0, 0, 0);
const cv::Scalar kNoticeRedBgr(0x3C, 0x4C, 0xE7);

std::string metersLabel(double dist) {
    std::array<char, 24> buf{};
    const int meters = static_cast<int>(std::round(dist));
    const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size() - 1, meters);
    if (ec != std::errc{}) return std::to_string(meters) + "m";
    *end = 'm';
    return std::string(buf.data(), static_cast<std::size_t>((end + 1) - buf.data()));
}

AssistHudLayout assistHudLayout(const RegionManager& regions, double scale) {
    return distancePanelLayout(regions.getRealRegion("minimap_region"), regions.geometry().desktop, scale);
}

const std::array<std::string, 4>& panelColorNames() {
    static const std::array<std::string, 4> names{"Yellow", "Orange", "Blue", "Green"};
    return names;
}

std::unordered_map<std::string, cv::Scalar> resolveMarkerBgrMap(
    const std::unordered_map<std::string, std::string>& hex) {
    std::unordered_map<std::string, cv::Scalar> out;
    out.reserve(hex.size());
    for (const auto& [name, code] : hex) {
        out.emplace(name, hexToBgr(code));
    }
    return out;
}

std::array<cv::Scalar, 4> resolvePanelBgr(const std::unordered_map<std::string, cv::Scalar>& bgr_map) {
    std::array<cv::Scalar, 4> out{};
    const auto& names = panelColorNames();
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto it = bgr_map.find(names[i]);
        out[i] = it != bgr_map.end() ? it->second : kWhiteBgr;
    }
    return out;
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
        if (stopped_)
            return;
        bool* target = nullptr;
        bool resets_crosshair = false;
        if (key == "mortar") {
            target = &mortar_enabled_;
        } else if (key == "rocket") {
            target = &rocket_enabled_;
        } else if (key == "vss") {
            target = &vss_enabled_;
            resets_crosshair = true;
        } else if (key == "crossbow") {
            target = &crossbow_enabled_;
            resets_crosshair = true;
        } else {
            return;
        }
        if (*target == enabled)
            return;
        *target = enabled;
        if (resets_crosshair)
            ++crosshair_epoch_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
void SpecialAssistants::setMarkerHex(std::unordered_map<std::string, std::string> hex) {
    {
        std::lock_guard lock(mutex_);
        hex_ = std::move(hex);
        ++hex_revision_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
AssistDisplayStyle SpecialAssistants::resolveDisplayStyle(CachedDisplayConfig& cache, int fallback_text_size) const {
    const auto rev = config_.revision();
    if (!cache.valid || cache.revision != rev) {
        cache = config_.read([&](const Json& root) {
            CachedDisplayConfig loaded;
            loaded.revision = config_.revision();
            loaded.valid = true;
            const auto ui = root.find("ui_state");
            if (ui == root.end() || !ui->is_object())
                return loaded;
            const auto d = ui->find("display");
            if (d == ui->end() || !d->is_object())
                return loaded;
            loaded.panel_scale = displayNumber(*d, "distance_panel_scale", 1.0);
            const auto ts = d->find("assist_text_size");
            if (ts != d->end() && ts->is_number() && std::isfinite(ts->get<double>())) {
                loaded.has_text_size = true;
                loaded.raw_text_size = ts->get<double>();
            }
            loaded.text_alpha = static_cast<int>(
                std::round(std::clamp(displayNumber(*d, "assist_text_alpha", 1.0), 0.0, 1.0) * 255.0));
            return loaded;
        });
    }
    const double raw_size = cache.has_text_size ? cache.raw_text_size : static_cast<double>(fallback_text_size);
    return {cache.panel_scale, static_cast<int>(std::round(std::clamp(raw_size, 12.0, 28.0))), cache.text_alpha};
}
void SpecialAssistants::drawRocket(const DistanceMap& dists,
                                   const std::unordered_map<std::string, cv::Scalar>& bgr_map,
                                   const AssistDisplayStyle& style, std::vector<OverlayCommand>& cmds) {
    const int width = regions_.screenWidth(), height = regions_.screenHeight();
    const double cx = width / 2., cy = height / 2.;
    cmds.push_back({OverlayCommand::Type::Line, cx, cy, cx, height * .9, 0, "", kWhiteBgr, 1, 18, 255});
    const double font = style.text_size;
    const int alpha = style.text_alpha;
    for (const auto& [color, distance] : dists) {
        const auto mark = rocketRulerMark(width, height, distance, ballistics_.rocketRatio(distance));
        if (!mark)
            continue;
        const auto bgr_it = bgr_map.find(color);
        const auto& bgr = bgr_it != bgr_map.end() ? bgr_it->second : kWhiteBgr;
        cmds.push_back({OverlayCommand::Type::Line, mark->x - 28, mark->y, mark->x + 28, mark->y, 0, "", bgr, 2});
        cmds.push_back({OverlayCommand::Type::Text, mark->x + 36, mark->y - 10, 0, 0, 0,
                        metersLabel(distance), bgr, 1, font, alpha});
    }
}

void SpecialAssistants::drawScopedRuler(ScopedWeapon weapon, CrosshairTracker& tracker, const DistanceMap& dists,
                                        const std::unordered_map<std::string, cv::Scalar>& bgr_map,
                                        const AssistDisplayStyle& style, std::vector<OverlayCommand>& cmds) {
    const bool crossbow = weapon == ScopedWeapon::Crossbow;
    const auto tracked = tracker.sample(crosshair_epoch_.load());
    if (!tracked) {
        drawCenterNotice(crossbow ? "未找到十字弩准星" : "未找到VSS准星", kNoticeRedBgr, cmds);
        return;
    }
    const double cx = tracked->x - regions_.screenLeft(), cy = tracked->y - regions_.screenTop();
    if (crossbow) {
        cmds.push_back({OverlayCommand::Type::Line, cx - 7, cy - 7, cx + 7, cy + 7, 0, "", kBlackBgr, 2});
        cmds.push_back({OverlayCommand::Type::Line, cx - 7, cy + 7, cx + 7, cy - 7, 0, "", kBlackBgr, 2});
    }
    const double font = style.text_size;
    const int alpha = style.text_alpha;
    const double length = crossbow ? 28 : 22;
    for (const auto& [color, distance] : dists) {
        const auto mark =
            crossbow ? crossbowRulerMark(regions_.screenHeight(), cx, cy, distance, ballistics_.crossbowDrop(distance))
                     : vssRulerMark(regions_.screenHeight(), cx, cy, distance, ballistics_.vssDrop(distance));
        if (!mark)
            continue;
        const auto bgr_it = bgr_map.find(color);
        const auto& bgr = bgr_it != bgr_map.end() ? bgr_it->second : kWhiteBgr;
        cmds.push_back({OverlayCommand::Type::Line, cx - length, mark->y, cx + length, mark->y, 0, "", bgr, 2});
        cmds.push_back({OverlayCommand::Type::Text, cx + length + 8, mark->y - (crossbow ? 10 : 9), 0, 0, 0,
                        metersLabel(distance), bgr, 1, font, alpha});
    }
}

void SpecialAssistants::drawCenterNotice(const std::string& text, const cv::Scalar& bgr,
                                         std::vector<OverlayCommand>& cmds) const {
    const double box_w = 300.0;
    const double box_h = 42.0;
    const double box_x = regions_.screenWidth() / 2.0 - box_w / 2.0;
    const double box_y = regions_.screenHeight() * 0.8 - box_h;
    cmds.push_back(
        {OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h, 10, "", bgr, 0, 18, 89});
    cmds.push_back(
        {OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h, 10, "", bgr, 2, 18, 204});
    cmds.push_back({OverlayCommand::Type::TextCenter, box_x, box_y, box_x + box_w, box_y + box_h, 0, text,
                    kWhiteBgr, 1, 18, 255});
}

void SpecialAssistants::drawDistancePanelRow(const DistanceMap& dists, const ElevationMap& elevs,
                                             const std::array<cv::Scalar, 4>& panel_bgr,
                                             const AssistDisplayStyle& style, double x, double y, double box_w,
                                             double box_h, double spacing, std::vector<OverlayCommand>& cmds,
                                             bool apply_elevation) const {
    const auto& color_names = panelColorNames();
    const int active_font_size = style.text_size;
    const int active_text_alpha = style.text_alpha;
    const auto white = cv::Scalar(255, 255, 255);
    for (std::size_t i = 0; i < color_names.size(); ++i) {
        const auto& color = color_names[i];
        const auto dist_it = dists.find(color);
        const double dist = dist_it != dists.end() ? dist_it->second : 0.0;
        const auto& bgr = panel_bgr[i];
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
            text = metersLabel(dist);
            fill_alpha = 128;
            font_size = active_font_size;
        } else if (true_dist > 0.0) {
            text = metersLabel(true_dist);
            fill_alpha = 179;
            font_size = active_font_size;
        }
        const double bx = x + static_cast<double>(i) * (box_w + spacing);
        const double by = y;
        cmds.push_back(
            {OverlayCommand::Type::RoundedRect, bx, by, bx + box_w, by + box_h, 10, "", bgr, 0, 18, fill_alpha});
        cmds.push_back({OverlayCommand::Type::RoundedRect, bx, by, bx + box_w, by + box_h, 10, "", bgr, 2, 18, 204});
        cmds.push_back({OverlayCommand::Type::TextCenter, bx, by, bx + box_w, by + box_h, 0, std::move(text), white, 1,
                        static_cast<double>(font_size), active_text_alpha});
    }
}

void SpecialAssistants::run() {
    CrosshairTracker tracker(regions_, services_.capture);
    bool idle_cleared = true;
    std::unordered_map<std::string, std::string> hex;
    std::unordered_map<std::string, cv::Scalar> bgr_map = resolveMarkerBgrMap(hex);
    std::array<cv::Scalar, 4> panel_bgr = resolvePanelBgr(bgr_map);
    std::uint64_t local_hex_revision = 0;
    CachedDisplayConfig display_cache;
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
                bool hex_updated = false;
                {
                    std::lock_guard lock(mutex_);
                    if (!display_enabled_ || stopped_) {
                        tracker.clear();
                        idle_cleared = true;
                        return;
                    }
                    mortar = mortar_enabled_;
                    rocket = rocket_enabled_;
                    vss = vss_enabled_;
                    crossbow = crossbow_enabled_;
                    ticket = publication_.issue();
                    if (mortar || rocket || vss || crossbow) {
                        idle_cleared = false;
                        if (local_hex_revision != hex_revision_) {
                            hex = hex_;
                            local_hex_revision = hex_revision_;
                            hex_updated = true;
                        }
                    }
                }
                if (hex_updated) {
                    bgr_map = resolveMarkerBgrMap(hex);
                    panel_bgr = resolvePanelBgr(bgr_map);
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
                cmds.reserve(32);
                if (mortar) {
                    const auto elevs = services_.elevations();
                    const auto style = resolveDisplayStyle(display_cache, 14);
                    const auto layout = assistHudLayout(regions_, style.panel_scale);
                    drawDistancePanelRow(dists, elevs, panel_bgr, style, layout.x, layout.mortar_y, layout.box_w,
                                         layout.box_h, layout.spacing, cmds, true);
                    if (!services_.large_busy() && !services_.manual_measure())
                        drawDistancePanelRow(services_.large_distances(), elevs, panel_bgr, style, layout.x,
                                             layout.large_y, layout.box_w, layout.box_h, layout.spacing, cmds, true);
                }
                if (rocket)
                    drawRocket(dists, bgr_map, resolveDisplayStyle(display_cache, 18), cmds);
                if (vss)
                    drawScopedRuler(ScopedWeapon::Vss, tracker, dists, bgr_map, resolveDisplayStyle(display_cache, 16),
                                    cmds);
                if (crossbow)
                    drawScopedRuler(ScopedWeapon::Crossbow, tracker, dists, bgr_map, resolveDisplayStyle(display_cache, 16),
                                    cmds);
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

#include "RegionManager.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace pubg {
namespace {
int coordinate(const Json& item, const char* key, int fallback = 0, bool rounded = true) {
    if (!item.is_object() || !item.contains(key)) return fallback;
    const double value = item.at(key).get<double>();
    if (!std::isfinite(value) || value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        throw std::invalid_argument("invalid region number");
    return static_cast<int>(rounded ? std::round(value) : value);
}
RegionLayout decodeLayout(const RegionProfileSnapshot& profile, const RegionGeometry& geometry) {
    RegionLayout layout;
    layout.config_revision = profile.revision;
    const auto& doc = profile.document;
    if (doc.contains("region_layout_schema_version") && doc["region_layout_schema_version"] != 1) {
        layout.error = "Unsupported region layout schema; saved calibration has not been modified";
        return layout;
    }
    for (const auto* key : {"real_regions", "real_scales", "region_scaling_settings"}) {
        if (!doc.contains(key) || !doc[key].is_object()) {
            layout.error = std::string("Invalid region configuration section: ") + key;
            return layout;
        }
    }
    for (const auto& [name, item] : doc["real_regions"].items()) {
        try {
            const Rect rect{coordinate(item, "left"), coordinate(item, "top"),
                coordinate(item, "width"), coordinate(item, "height")};
            if (!validRegion(rect, geometry)) throw std::invalid_argument("out of screen");
            layout.regions.emplace(name, rect);
        } catch (...) { layout.invalid_regions.insert(name); }
    }
    for (const auto& [name, value] : doc["real_scales"].items()) {
        if (value.is_number()) {
            const double scale = value.get<double>();
            if (std::isfinite(scale) && scale > 0) layout.scales.emplace(name, scale);
        }
    }
    for (const auto& [name, item] : doc["region_scaling_settings"].items()) {
        try {
            if (!item.is_object()) throw std::invalid_argument("invalid target size");
            const RegionSize size{coordinate(item, "width", 0, false), coordinate(item, "height", 0, false)};
            if ((item.contains("width") && size.width <= 0) || (item.contains("height") && size.height <= 0) ||
                size.width > 16384 || size.height > 16384) throw std::invalid_argument("invalid target size");
            layout.target_sizes.emplace(name, size);
        } catch (...) { layout.invalid_regions.insert(name); }
    }
    return layout;
}
bool sameLayoutSemantics(const RegionLayout& a, const RegionLayout& b) {
    return a.regions == b.regions &&
           a.scales == b.scales &&
           a.target_sizes == b.target_sizes &&
           a.invalid_regions == b.invalid_regions &&
           a.error == b.error;
}
}

RegionManager::RegionManager(Config& config, DisplayInfo display, RegionLayoutGenerator generator)
    : config_(config), generator_(std::move(generator)),
      screen_left_(display.left), screen_top_(display.top),
      screen_w_(std::max(1, display.width)), screen_h_(std::max(1, display.height)),
      qt_screen_left_(display.qt_left), qt_screen_top_(display.qt_top),
      qt_screen_w_(std::max(1, display.qt_width)), qt_screen_h_(std::max(1, display.qt_height)),
      device_pixel_ratio_(std::isfinite(display.device_pixel_ratio) && display.device_pixel_ratio > 0
          ? display.device_pixel_ratio : 1.0) {
    if (!config_.hasActiveRegionProfile()) {
        config_.loadRegionProfile(screen_w_, screen_h_);
        if (!config_.hasActiveRegionProfile()) throw std::runtime_error("Cannot load calibration profile");
    }
}

RegionGeometry RegionManager::geometry() const noexcept {
    return {{screen_left_, screen_top_, screen_w_, screen_h_}, device_pixel_ratio_, device_pixel_ratio_};
}
void RegionManager::setLayoutGenerator(RegionLayoutGenerator generator) {
    std::unique_lock lock(layout_mutex_);
    generator_ = std::move(generator);
    layout_.reset();
    checked_config_revision_ = 0;
}
void RegionManager::configureAutomaticLayout(RegionLayoutGenerator generator,
    std::function<bool(bool, std::string&)> save_mode, bool enabled) {
    std::unique_lock lock(layout_mutex_);
    automatic_generator_ = std::move(generator);
    save_automatic_mode_ = std::move(save_mode);
    automatic_enabled_ = enabled;
    layout_.reset();
    checked_config_revision_ = 0;
}
bool RegionManager::automaticLayoutAvailable() const {
    std::shared_lock lock(layout_mutex_); return static_cast<bool>(automatic_generator_);
}
bool RegionManager::automaticLayoutEnabled() const {
    std::shared_lock lock(layout_mutex_); return automatic_enabled_;
}
bool RegionManager::setAutomaticLayoutEnabled(bool enabled, std::string& error) {
    std::unique_lock lock(layout_mutex_);
    error.clear();
    if (enabled == automatic_enabled_) return true;
    if (!automatic_generator_) { error = "Automatic layout is not configured"; return false; }
    try {
        if (enabled) {
            const auto candidate = automatic_generator_({}, geometry());
            if (!validateLayout(candidate, geometry(), error)) return false;
        }
        if (save_automatic_mode_ && !save_automatic_mode_(enabled, error)) return false;
        automatic_enabled_ = enabled;
        layout_.reset();
        checked_config_revision_ = 0;
        return true;
    } catch (const std::exception& failure) { error = failure.what(); return false; }
}
std::shared_ptr<const RegionLayout> RegionManager::layoutSnapshot() const {
    const std::uint64_t current_cfg_rev = config_.revision();
    {
        std::shared_lock lock(layout_mutex_);
        if (layout_ && checked_config_revision_ == current_cfg_rev) return layout_;
    }
    std::unique_lock lock(layout_mutex_);
    if (layout_ && checked_config_revision_ == config_.revision()) return layout_;
    const auto profile = config_.regionProfileSnapshot();
    auto saved = decodeLayout(profile, geometry());
    auto next = saved;
    if (automatic_enabled_) {
        try {
            next = automatic_generator_(saved, geometry());
            if (!validateLayout(next, geometry(), next.error)) next.regions.clear();
        } catch (const std::exception& error) { next = {}; next.error = error.what(); }
    } else if (saved.error.empty()) {
        try {
            if (generator_) next = generator_(saved, geometry());
            // Explicit legacy/manual calibration wins over generated values.
            for (const auto& [name, rect] : saved.regions) next.regions[name] = rect;
            for (const auto& [name, scale] : saved.scales) next.scales[name] = scale;
            for (const auto& [name, size] : saved.target_sizes) next.target_sizes[name] = size;
            next.invalid_regions.insert(saved.invalid_regions.begin(), saved.invalid_regions.end());
            if (!validateLayout(next, geometry(), next.error)) next.regions.clear();
        } catch (const std::exception& error) { next = saved; next.error = error.what(); }
    }
    if (layout_ && sameLayoutSemantics(*layout_, next)) {
        checked_config_revision_ = profile.revision;
        return layout_;
    }
    next.config_revision = profile.revision;
    next.revision = ++layout_revision_;
    if (!next.error.empty()) std::cerr << "[regions] " << next.error << '\n';
    layout_ = std::make_shared<const RegionLayout>(std::move(next));
    checked_config_revision_ = profile.revision;
    return layout_;
}

std::optional<Rect> RegionManager::getRealRegion(const std::string& name) const {
    return layoutSnapshot()->region(name);
}
double RegionManager::getRealScale(const std::string& name, double fallback) const {
    const auto layout = layoutSnapshot();
    const auto found = layout->scales.find(name);
    return layout->error.empty() && found != layout->scales.end() ? found->second : fallback;
}

bool RegionManager::calibrate(const RegionCalibrator& algorithm, std::string& error) {
    if (automaticLayoutEnabled()) {
        error = "当前使用自动布局，请先关闭自动布局再进行手动标定";
        return false;
    }
    try {
        const auto current = layoutSnapshot();
        std::uint64_t expected_config_rev = 0;
        {
            std::shared_lock lock(layout_mutex_);
            if (layout_ != current) { error = "Layout changed; retry calibration"; return false; }
            expected_config_rev = checked_config_revision_;
        }
        if (!current->error.empty()) { error = current->error; return false; }
        auto proposal = algorithm(*current, geometry());
        if (!validateLayout(proposal, geometry(), error)) return false;
        const auto profile = config_.regionProfileSnapshot();
        if (profile.revision != expected_config_rev) { error = "Layout changed; retry calibration"; return false; }
        Json document = profile.document;
        for (const auto& [name, rect] : proposal.regions) {
            const auto old = current->regions.find(name);
            if (old != current->regions.end() && old->second == rect) continue;
            auto& value = document["real_regions"][name];
            value["left"] = rect.left; value["top"] = rect.top;
            value["width"] = rect.width; value["height"] = rect.height;
        }
        for (const auto& [name, scale] : proposal.scales) {
            const auto old = current->scales.find(name);
            if (old == current->scales.end() || old->second != scale) document["real_scales"][name] = scale;
        }
        for (const auto& [name, size] : proposal.target_sizes) {
            const auto old = current->target_sizes.find(name);
            if (old != current->target_sizes.end() && old->second == size) continue;
            auto& value = document["region_scaling_settings"][name];
            if (size.width > 0) value["width"] = size.width;
            if (size.height > 0) value["height"] = size.height;
        }
        std::unique_lock mode_lock(layout_mutex_);
        if (automatic_enabled_ || !layout_ || layout_->revision != current->revision ||
            checked_config_revision_ != expected_config_rev) {
            error = "Layout mode changed; retry manual calibration"; return false;
        }
        return config_.commitRegionProfile(document, profile, error);
    } catch (const std::exception& failure) { error = failure.what(); return false; }
}
bool RegionManager::setRealRegion(const std::string& name, Rect rect, std::string* failure) {
    std::string error;
    const bool result = calibrate([&](auto layout, const auto&) {
        layout.regions[name] = rect; layout.invalid_regions.erase(name); return layout;
    }, error);
    if (failure) *failure = error;
    return result;
}
bool RegionManager::setRealScale(const std::string& name, double value, std::string* failure) {
    std::string error;
    const bool result = calibrate([&](auto layout, const auto&) { layout.scales[name] = value; return layout; }, error);
    if (failure) *failure = error;
    return result;
}
bool RegionManager::setTargetSize(const std::string& name, RegionSize size, std::string* failure) {
    if (size.width <= 0 || size.height <= 0) { if (failure) *failure = "Invalid template dimensions"; return false; }
    std::string error;
    const bool result = calibrate([&](auto layout, const auto&) {
        layout.target_sizes[name] = size; layout.invalid_regions.erase(name); return layout;
    }, error);
    if (failure) *failure = error;
    return result;
}
bool RegionManager::createOverlay(OverlayWindow& overlay, const std::wstring& title, bool click_through,
                                  bool exclude_from_capture) const {
    return overlay.createAt(title, screen_left_, screen_top_, screen_w_, screen_h_, click_through, exclude_from_capture);
}

} // namespace pubg

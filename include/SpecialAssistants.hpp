#pragma once

#include "Ballistics.hpp"
#include "MarkerTypes.hpp"
#include "OverlayWindow.hpp"
#include "FrameCapture.hpp"
#include "RecognitionThread.hpp"
#include "LatestRenderPublication.hpp"
#include <array>
#include <condition_variable>
#include <optional>
#include <functional>
#include <utility>

namespace pubg {
struct AssistDisplayStyle;
class CrosshairTracker;
class Config;
class RegionManager;
class MinimapRadar;
class ElevationRadar;
class LargeMapRadar;
struct SpecialAssistantServices {
    std::function<DistanceMap()> distances, large_distances;
    std::function<ElevationMap()> elevations;
    std::function<bool()> large_busy, manual_measure;
    FrameCaptureFactory capture;
};

class SpecialAssistants {
  public:
    SpecialAssistants(Config& config, RegionManager& regions, MinimapRadar& minimap, ElevationRadar& elevation,
                      LargeMapRadar& large_map);
    SpecialAssistants(Config& config, RegionManager& regions, SpecialAssistantServices services);
    ~SpecialAssistants();

    void setDisplayEnabled(bool enabled);
    void setManualEnabled(const std::string& key, bool enabled);
    void setMarkerHex(std::unordered_map<std::string, std::string> hex);
    void shutdown();
    [[nodiscard]] RecognitionHealth health() const {
        return worker_.health();
    }

  private:
    struct CachedDisplayConfig {
        std::uint64_t revision = 0;
        bool valid = false;
        double panel_scale = 1.0;
        bool has_text_size = false;
        double raw_text_size = 16.0;
        int text_alpha = 255;
    };

    void run();
    AssistDisplayStyle resolveDisplayStyle(CachedDisplayConfig& cache, int fallback_text_size) const;
    void drawRocket(const DistanceMap& dists, const std::unordered_map<std::string, std::string>& hex,
                    const AssistDisplayStyle& style, std::vector<OverlayCommand>& cmds);
    enum class ScopedWeapon { Vss, Crossbow };
    void drawScopedRuler(ScopedWeapon weapon, CrosshairTracker& tracker, const DistanceMap& dists,
                         const std::unordered_map<std::string, std::string>& hex, const AssistDisplayStyle& style,
                         std::vector<OverlayCommand>& cmds);
    void drawCenterNotice(const std::string& text, const std::string& color_hex,
                          std::vector<OverlayCommand>& cmds) const;
    void drawDistancePanelRow(const DistanceMap& dists, const ElevationMap& elevs,
                              const std::array<cv::Scalar, 4>& panel_bgr, const AssistDisplayStyle& style,
                              double x, double y, double box_w, double box_h, double spacing,
                              std::vector<OverlayCommand>& cmds, bool apply_elevation) const;

    Config& config_;
    RegionManager& regions_;
    SpecialAssistantServices services_;

    Ballistics ballistics_;
    std::unordered_map<std::string, std::string> hex_;
    std::uint64_t hex_revision_ = 1;

    std::atomic_uint64_t crosshair_epoch_{0};
    std::atomic_bool stopped_{false};
    std::atomic_bool display_enabled_{false};
    std::mutex shutdown_mutex_;
    RecognitionThread worker_{"special-assistants"};
    LatestRenderPublication publication_;

    [[nodiscard]] bool hasActiveManualLocked() const noexcept {
        return mortar_enabled_ || rocket_enabled_ || vss_enabled_ || crossbow_enabled_;
    }

    std::mutex mutex_;
    std::condition_variable wake_cv_;
    bool mortar_enabled_ = false;
    bool rocket_enabled_ = false;
    bool vss_enabled_ = false;
    bool crossbow_enabled_ = false;

    OverlayWindow overlay_;
};

} // namespace pubg

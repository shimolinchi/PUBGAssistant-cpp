#pragma once

#include "Ballistics.hpp"
#include "MarkerTypes.hpp"
#include "OverlayWindow.hpp"
#include "FrameCapture.hpp"
#include "RecognitionThread.hpp"
#include "LatestRenderPublication.hpp"
#include <condition_variable>
#include <optional>
#include <functional>
#include <utility>

namespace pubg {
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
    void run();
    void drawRocket(const DistanceMap& dists, const std::unordered_map<std::string, std::string>& hex,
                    std::vector<OverlayCommand>& cmds);
    enum class ScopedWeapon { Vss, Crossbow };
    void drawScopedRuler(ScopedWeapon weapon, CrosshairTracker& tracker, const DistanceMap& dists,
                         const std::unordered_map<std::string, std::string>& hex, std::vector<OverlayCommand>& cmds);
    void drawCenterNotice(const std::string& text, const std::string& color_hex,
                          std::vector<OverlayCommand>& cmds) const;
    void drawMortar(const DistanceMap& dists, const ElevationMap& elevs,
                    const std::unordered_map<std::string, std::string>& hex, std::vector<OverlayCommand>& cmds);
    void drawLargeMapDistances(const DistanceMap& dists, const ElevationMap& elevs,
                               const std::unordered_map<std::string, std::string>& hex,
                               std::vector<OverlayCommand>& cmds);
    void drawDistancePanelRow(const DistanceMap& dists, const ElevationMap& elevs,
                              const std::unordered_map<std::string, std::string>& hex,
                              std::vector<OverlayCommand>& cmds, double y, bool apply_elevation) const;

    Config& config_;
    RegionManager& regions_;
    SpecialAssistantServices services_;

    Ballistics ballistics_;
    std::unordered_map<std::string, std::string> hex_;

    std::atomic_uint64_t crosshair_epoch_{0};
    std::atomic_bool stopped_{false};
    std::atomic_bool display_enabled_{false};
    std::mutex shutdown_mutex_;
    RecognitionThread worker_{"special-assistants"};
    LatestRenderPublication publication_;

    bool isManualEnabledLocked(const char* key) const noexcept;
    bool hasActiveManualLocked() const noexcept;

    std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::unordered_map<std::string, bool> manual_;

    OverlayWindow overlay_;
};

} // namespace pubg

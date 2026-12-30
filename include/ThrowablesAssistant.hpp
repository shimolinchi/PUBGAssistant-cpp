#pragma once
#include "Ballistics.hpp"
#include "InputSequence.hpp"
#include "PhysicalKeyQuery.hpp"
#include "OverlayWindow.hpp"
#include "MarkerTypes.hpp"
#include "RecognitionThread.hpp"
#include "LatestRenderPublication.hpp"
#include "ThrowableControl.hpp"
#include <array>
#include <condition_variable>
namespace pubg {
class Config;
class RegionManager;
class MinimapRadar;
struct ThrowableServices {
    std::function<DistanceMap()> distances;
    KeyActions keys;
    std::function<bool()> allowed;
};
class ThrowablesAssistant {
  public:
    ThrowablesAssistant(Config&, RegionManager&, MinimapRadar&, std::function<bool()> allowed = {});
    ThrowablesAssistant(Config&, RegionManager&, ThrowableServices);
    ~ThrowablesAssistant();
    void shutdown();
    void setEnabled(bool);
    void setSelectedColor(const std::string&);
    void setMarkerHex(std::unordered_map<std::string, std::string>);
    void setPhysicalKeyQuery(std::function<bool(int)>);
    void onThrowKey(bool);
    void render();
    [[nodiscard]] bool active() const noexcept {
        return sequence_.active();
    }

  private:
    struct CachedRenderConfig {
        ThrowableSettings settings;
        double total_time = 5.0;
        double arc_radius_ratio = 0.097;
        double text_size = 16.0;
        int text_alpha = 255;
    };

    void workerLoop();
    void showWarning(const std::string&);
    void drawWarningBox(const std::string&);
    CachedRenderConfig loadRenderConfig() const;
    Config& config_;
    RegionManager& regions_;
    Ballistics ballistics_;
    PhysicalKeyQuery physical_keys_;
    ThrowableServices services_;
    InputSequence sequence_;
    std::atomic_bool enabled_{false}, stopped_{false};
    std::atomic_uint64_t sequence_revision_{0};
    std::atomic_uint64_t action_generation_{0};
    std::mutex control_, shutdown_mutex_, mutex_;
    mutable std::mutex render_cache_mutex_;
    mutable CachedRenderConfig cached_render_cfg_{};
    mutable std::uint64_t cached_render_revision_ = 0;
    mutable bool render_cache_valid_ = false;
    std::condition_variable wake_cv_;
    std::string selected_color_ = "Yellow", warning_text_;
    std::array<cv::Scalar, 4> color_bgr_{};
    double warning_until_ = 0;
    OverlayWindow overlay_;
    LatestRenderPublication publication_;
    RecognitionThread worker_{"throwables"};
};
} // namespace pubg

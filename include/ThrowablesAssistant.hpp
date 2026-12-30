#pragma once
#include "Ballistics.hpp"
#include "InputSequence.hpp"
#include "PhysicalKeyQuery.hpp"
#include "OverlayWindow.hpp"
#include "MarkerTypes.hpp"
#include "RecognitionThread.hpp"
#include "LatestRenderPublication.hpp"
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
    void workerLoop();
    void showWarning(const std::string&);
    void drawWarningBox(const std::string&);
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
    std::condition_variable wake_cv_;
    std::string selected_color_ = "Yellow", warning_text_;
    std::unordered_map<std::string, std::string> hex_;
    double warning_until_ = 0;
    OverlayWindow overlay_;
    LatestRenderPublication publication_;
    RecognitionThread worker_{"throwables"};
};
} // namespace pubg

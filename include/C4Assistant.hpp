#pragma once
#include "C4Timer.hpp"
#include "MarkerTypes.hpp"
#include "OverlayWindow.hpp"
#include "RecognitionThread.hpp"
#include "LatestRenderPublication.hpp"
#include <condition_variable>
namespace pubg {
class Config;
class RegionManager;
class MinimapRadar;
struct C4Services {
    std::function<DistanceMap()> distances;
    std::function<double()> now;
    std::function<bool()> allowed;
};
class C4Assistant {
  public:
    C4Assistant(Config&, RegionManager&, MinimapRadar&, std::function<bool()> allowed = {});
    C4Assistant(Config&, RegionManager&, C4Services);
    ~C4Assistant();
    void setEnabled(bool);
    void setSelectedColor(const std::string&);
    void setMarkerHex(std::unordered_map<std::string, std::string>);
    void onWeaponDetected(const std::string&, double);
    void onMouseLeftPress();
    void onMouseRightClick(bool);
    void shutdown();
    [[nodiscard]] bool active() const;

  private:
    void updateLoop();
    bool updateFrame(std::uint64_t* idle_generation = nullptr);
    std::vector<OverlayCommand> commands(double, double, bool, bool, const std::string&,
                                         const std::unordered_map<std::string, std::string>&);
    Config& config_;
    RegionManager& regions_;
    C4Services services_;
    mutable std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::mutex shutdown_mutex_;
    C4Timer timer_;
    bool enabled_ = false, stopped_ = false;
    std::uint64_t generation_ = 0, settings_revision_ = 0;
    std::string selected_color_ = "Yellow";
    std::unordered_map<std::string, std::string> hex_;
    OverlayWindow overlay_;
    LatestRenderPublication publication_;
    RecognitionThread worker_{"c4"};
};
} // namespace pubg

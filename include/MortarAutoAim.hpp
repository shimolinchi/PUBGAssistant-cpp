#pragma once
#include "FrameCapture.hpp"
#include "MarkerTypes.hpp"
#include "InputSequence.hpp"
#include "PhysicalKeyQuery.hpp"
#include "MortarControl.hpp"
#include "MouseMotionDispatcher.hpp"
#include <functional>
#include <optional>
#include <thread>

namespace pubg {
class Config; class RegionManager; class MinimapRadar; class LargeMapRadar; class ElevationRadar;
struct MortarHeading { double pixels = 0; MotionClock::time_point captured_at = MotionClock::now(); };
struct MortarAimServices {
    std::function<std::optional<double>(const std::string&)> distance;
    std::function<std::optional<MortarHeading>(IFrameCapture&, const MarkerColor&)> heading;
    KeyActions keys;
    std::function<bool(int)> wheel;
    FrameCaptureFactory capture;
    std::function<bool()> allowed;
};
class MortarAutoAim {
public:
    using MessageCallback = std::function<void(const std::string&, const std::string&)>;
    MortarAutoAim(Config& config, RegionManager& regions, MinimapRadar& minimap, LargeMapRadar& large_map,
                  ElevationRadar& elevation, MessageCallback callback = {}, std::function<bool()> allowed = {});
    MortarAutoAim(Config& config, RegionManager& regions, MinimapRadar& minimap, LargeMapRadar& large_map,
                  ElevationRadar& elevation, std::shared_ptr<MouseMotionDispatcher> dispatcher,
                  MessageCallback callback = {}, std::function<bool()> allowed = {},
                  KeyActions keys = {}, std::function<bool(int)> wheel = {});
    MortarAutoAim(Config& config, MortarAimServices services, std::shared_ptr<MouseMotionDispatcher> dispatcher,
                  MessageCallback callback = {});
    ~MortarAutoAim();
    void trigger(const std::string& color);
    void setPhysicalKeyQuery(std::function<bool(int)> query) { physical_keys_.set(std::move(query)); }
    void shutdown();
    [[nodiscard]] bool isRunning() const noexcept { return active_.load(); }
private:
    void run(std::stop_token stop, const std::string& color);
    void message(const std::string& text, const std::string& color) noexcept;
    Config& config_;
    MortarAimServices services_;
    PhysicalKeyQuery physical_keys_;
    InputSequence key_sequence_;
    MessageCallback callback_;
    std::shared_ptr<MouseMotionDispatcher> dispatcher_;
    std::shared_ptr<MouseMotionChannel> channel_;
    std::atomic_uint64_t sequence_{0};
    std::atomic_bool active_{false}, stopped_{false};
    std::mutex control_;
    std::jthread worker_;
    inline static thread_local MortarAutoAim* current_ = nullptr;
};
} // namespace pubg

#pragma once
#include "ScopeMotionTracker.hpp"

namespace pubg {
// Pure control state, region/frame interfaces and numeric settings. The host
// owns synchronization and dispatches the optional movement through its channel.
class SniperBreathControl final {
public:
    explicit SniperBreathControl(IRegionLayoutSource* regions) : regions_(regions) {}
    void configure(SniperBreathSettings settings) { stop(); settings_ = settings; }
    void toggle(const std::string& scope, double now);
    void stop();
    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] double interval() const noexcept { return settings_.track_interval; }
    [[nodiscard]] std::optional<double> track(IFrameCapture& capture, const std::string& scope, double now, bool moving);
private:
    ScopeMotionTracker* trackerFor(const std::string& scope);
    IRegionLayoutSource* regions_;
    SniperBreathSettings settings_;
    std::unique_ptr<ScopeMotionTracker> tracker_;
    std::string region_;
    bool active_ = false, scope_active_ = false, resume_after_movement_ = false;
    double ready_ = 0, probe_until_ = 0, confirmed_at_ = 0, tracked_at_ = 0;
    int edge_streak_ = 0;
};
} // namespace pubg

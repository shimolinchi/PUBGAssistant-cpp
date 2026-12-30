#include "SniperBreathControl.hpp"

namespace pubg {
void SniperBreathControl::stop() {
    active_ = scope_active_ = resume_after_movement_ = false;
    ready_ = probe_until_ = confirmed_at_ = tracked_at_ = 0;
    edge_streak_ = 0;
    tracker_.reset(); region_.clear();
}
ScopeMotionTracker* SniperBreathControl::trackerFor(const std::string& scope) {
    if (!regions_) return nullptr;
    const char* region = scope == "6" || scope == "6x" || scope == "x6" ? "scope_top_edge_6x_region" :
        scope == "8" || scope == "8x" || scope == "x8" ? "scope_top_edge_8x_region" : "scope_top_edge_4x_region";
    if (!tracker_) {
        tracker_ = std::make_unique<ScopeMotionTracker>(*regions_, region, settings_.edge);
        region_ = region;
    } else if (region_ != region) {
        tracker_->setRegionName(region);
        region_ = region;
    }
    return tracker_.get();
}
void SniperBreathControl::toggle(const std::string& scope, double now) {
    if (active_) { stop(); return; }
    auto* tracker = trackerFor(scope);
    if (!tracker) return;
    active_ = true;
    ready_ = now + std::max(0.0, settings_.scope_delay);
    probe_until_ = ready_ + std::max(0.1, settings_.probe_seconds);
    edge_streak_ = 0;
    scope_active_ = resume_after_movement_ = false;
    confirmed_at_ = tracked_at_ = 0;
    tracker->reset();
}
std::optional<double> SniperBreathControl::track(IFrameCapture& capture, const std::string& scope, double now, bool moving) {
    // Allow 0.5 ms OS timer wakeup tolerance so 60 Hz pacing does not drop every other tick to 30 Hz.
    const double min_gap = std::max(0.0, settings_.track_interval - 0.0005);
    if (!active_ || now < ready_ || (tracked_at_ > 0.0 && now - tracked_at_ < min_gap)) return {};
    tracked_at_ = now;
    auto* tracker = trackerFor(scope);
    if (!tracker) { stop(); return {}; }
    if (moving) {
        tracker->reset();
        if (scope_active_) { confirmed_at_ = now; resume_after_movement_ = true; }
        return {};
    }
    const auto [dy, confidence, found] = tracker->detectMotion(capture);
    if (!found || confidence < settings_.min_confidence) {
        edge_streak_ = 0;
        if ((!scope_active_ && now > probe_until_) || (scope_active_ && confirmed_at_ > 0 &&
            now - confirmed_at_ >= std::max(0.1, settings_.scope_lost_seconds))) stop();
        return {};
    }
    if (scope_active_ && resume_after_movement_) {
        resume_after_movement_ = false; confirmed_at_ = now; return {};
    }
    if (edge_streak_ < std::max(1, settings_.confirm_frames)) ++edge_streak_;
    if (edge_streak_ >= std::max(1, settings_.confirm_frames)) {
        if (!scope_active_) {
            tracker->reset(); edge_streak_ = 0; scope_active_ = true; confirmed_at_ = now; return {};
        }
        confirmed_at_ = now;
    } else if (scope_active_) return {};
    if (!scope_active_) { if (now > probe_until_) stop(); return {}; }
    if (std::abs(dy) > std::max(1.0, settings_.max_edge_delta)) {
        edge_streak_ = 0; confirmed_at_ = now; return {};
    }
    const double limit = static_cast<double>(std::max(1, settings_.max_step));
    const double movement = std::clamp((settings_.invert_y ? -dy : dy) * settings_.move_scale, -limit, limit);
    return std::abs(movement) >= 0.001 ? std::optional(movement) : std::nullopt;
}
} // namespace pubg

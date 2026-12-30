#pragma once

#include <optional>

namespace pubg {

// Preserve both edges across worker iterations. A down/up pair separated by
// only 1 ms can disappear between game input polls, especially at lower FPS.
class AutoFirePulse {
public:
    [[nodiscard]] std::optional<bool> update(bool active, double now) {
        if (!active) {
            active_ = false;
            if (down_) {
                down_ = false;
                return false;
            }
            return std::nullopt;
        }
        if (!active_) {
            active_ = true;
            down_ = true;
            next_edge_ = now + phase_seconds;
            return true;
        }
        if (now >= next_edge_) {
            down_ = !down_;
            // Do not replay missed edges after a stalled iteration.
            next_edge_ = now + phase_seconds;
            return down_;
        }
        return std::nullopt;
    }

private:
    static constexpr double phase_seconds = 0.03;
    bool active_ = false;
    bool down_ = false;
    double next_edge_ = 0.0;
};

} // namespace pubg

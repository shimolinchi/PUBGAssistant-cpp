#pragma once
#include <cmath>
#include <optional>
#include <stdexcept>

namespace pubg {
enum class C4Phase { Idle, Installing, Installed };
struct C4Settings {
    double target_speed = 60, jump_distance = 20;
};
struct C4View {
    C4Phase phase = C4Phase::Idle;
    double countdown = 0, speed = 0, distance = 0;
    bool start_prompt = false, jump_prompt = false;
};
inline bool c4Enabled(bool display, bool assistant, bool weapon, bool active) {
    return display && assistant && (weapon || active);
}
class C4Timer {
  public:
    void settings(C4Settings value) {
        if (!std::isfinite(value.target_speed) || !std::isfinite(value.jump_distance) || value.target_speed < 0 ||
            value.jump_distance < 0)
            throw std::invalid_argument("Invalid C4 parameters");
        settings_ = value;
    }
    bool observeWeapon(bool has_c4) noexcept {
        if (has_c4_ == has_c4)
            return false;
        has_c4_ = has_c4;
        return true;
    }
    [[nodiscard]] bool canBegin() const noexcept {
        return !active() && has_c4_;
    }
    [[nodiscard]] bool active() const noexcept {
        return phase_ != C4Phase::Idle;
    }
    [[nodiscard]] C4Phase phase() const noexcept {
        return phase_;
    }
    bool begin(double now) noexcept {
        if (active() || !has_c4_ || !std::isfinite(now))
            return false;
        reset();
        phase_ = C4Phase::Installing;
        started_ = now;
        return true;
    }
    bool rightButton(bool pressed, double now) noexcept {
        if (phase_ != C4Phase::Installing || !std::isfinite(now) || pressed == right_down_)
            return false;
        if (pressed)
            right_since_ = now;
        right_down_ = pressed;
        return true;
    }
    void reset() noexcept {
        phase_ = C4Phase::Idle;
        started_ = right_since_ = 0;
        right_down_ = start_shown_ = jump_shown_ = false;
    }
    C4View tick(double now, std::optional<double> distance) noexcept {
        if (!std::isfinite(now))
            return {};
        if (phase_ == C4Phase::Installing) {
            if (now < started_ || (right_down_ && now - right_since_ >= .35)) {
                reset();
                return {};
            }
            if (now - started_ < 4)
                return {C4Phase::Installing};
            phase_ = C4Phase::Installed;
        }
        if (phase_ != C4Phase::Installed)
            return {};
        const double remaining = started_ + 4 + 16 - 2 - now;
        if (remaining <= 0) {
            reset();
            return {};
        }
        C4View view{C4Phase::Installed, remaining};
        if (distance && std::isfinite(*distance) && *distance > 0) {
            view.distance = *distance;
            if (remaining > .1)
                view.speed = *distance / remaining * 3.6;
            if (!std::isfinite(view.speed))
                view.speed = 0;
            if (!start_shown_ && remaining > .1 && view.speed > 0 && view.speed <= settings_.target_speed)
                view.start_prompt = start_shown_ = true;
            if (!jump_shown_ && view.distance <= settings_.jump_distance)
                view.jump_prompt = jump_shown_ = true;
        }
        return view;
    }

  private:
    C4Settings settings_;
    C4Phase phase_ = C4Phase::Idle;
    bool has_c4_ = false, right_down_ = false, start_shown_ = false, jump_shown_ = false;
    double started_ = 0, right_since_ = 0;
};
} // namespace pubg

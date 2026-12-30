#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace pubg {
struct MortarStep { int presses = 0; double distance = 121; };
struct MortarDirectionSettings {
    int max_ms = 1800, step_delay_ms = 2;
    double tolerance = 4, kp = 0.045, ki = 0, kd = 0.012, max_step = 80;
};
struct MortarSettings {
    std::vector<MortarStep> steps;
    int reset_hold_ms = 1500, key_delay_ms = 3;
    MortarDirectionSettings direction;
};
enum class MortarRange { Ready, Missing, TooClose, TooFar };
struct MortarPlan { MortarRange status = MortarRange::Missing; MortarStep step; };
inline MortarPlan planMortar(std::span<const MortarStep> steps, std::optional<double> distance) {
    if (!distance || !std::isfinite(*distance) || *distance <= 0 || steps.empty()) return {};
    for (const auto& step : steps) if (step.presses < 0 || !std::isfinite(step.distance) || step.distance <= 0) return {};
    const auto [first, last] = std::minmax_element(steps.begin(), steps.end(), [](auto a, auto b) { return a.distance < b.distance; });
    if (*distance < first->distance) return {MortarRange::TooClose, {}};
    if (*distance > last->distance) return {MortarRange::TooFar, {}};
    return {MortarRange::Ready, *std::min_element(steps.begin(), steps.end(), [&](auto a, auto b) {
        return std::abs(a.distance - *distance) < std::abs(b.distance - *distance);
    })};
}
class MortarDirectionControl {
public:
    MortarDirectionControl(MortarDirectionSettings settings, double now) : settings_(settings), last_time_(now) {}
    double update(double error, double now) {
        if (!std::isfinite(error) || !std::isfinite(now) || std::abs(error) <= settings_.tolerance) return 0;
        const double dt = std::max(0.001, now - last_time_); last_time_ = now;
        integral_ = std::clamp(integral_ + error * dt, -200.0, 200.0);
        const double derivative = have_previous_ ? (error - previous_) / dt : 0;
        previous_ = error; have_previous_ = true;
        const double limit = std::clamp(settings_.max_step, 1.0, 500.0);
        const double output = settings_.kp * error + settings_.ki * integral_ + settings_.kd * derivative;
        if (!std::isfinite(output) || !std::isfinite(limit)) return 0;
        double dx = std::clamp(output, -limit, limit);
        if (std::abs(dx) < 1) dx = error > 0 ? 1 : -1;
        return dx;
    }
private:
    MortarDirectionSettings settings_;
    double integral_ = 0, previous_ = 0, last_time_ = 0;
    bool have_previous_ = false;
};
} // namespace pubg

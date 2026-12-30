#pragma once
#include "InputSequence.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace pubg {
struct ThrowableSettings {
    double normal_min = 20, normal_max = 50, jump_min = 50, jump_max = 65, run_min = 65, run_max = 90;
    double run_seconds = 2, jump_delay = .3;
};
inline int throwableMode(double distance, const ThrowableSettings& settings) {
    if (distance >= settings.run_min && distance <= settings.run_max)
        return 2;
    if (distance >= settings.jump_min && distance <= settings.jump_max)
        return 1;
    if (distance >= settings.normal_min && distance <= settings.normal_max)
        return 0;
    return distance > settings.jump_max ? 2 : 0;
}
// Absolute event times preserve cook/run overlap; execution owns only its keys.
inline std::vector<InputStep> throwableSequence(int mode, double cook, const ThrowableSettings& settings,
                                                int sprint_key) {
    if (mode < 0 || mode > 2 || !std::isfinite(cook) || cook <= 0 || !std::isfinite(settings.run_seconds) ||
        !std::isfinite(settings.jump_delay) || settings.run_seconds < 0 || settings.jump_delay < 0)
        throw std::invalid_argument("Invalid throwable timing");
    const double pull = mode == 2 ? std::max(0.0, settings.run_seconds - cook) : 0;
    const double run = mode == 2 ? std::max(0.0, cook - settings.run_seconds) : 0;
    const double nominal_release = mode == 2 ? std::max(cook, settings.run_seconds) : cook;
    const double release = std::max(nominal_release, pull + .010);
    const double jump = std::max(release, nominal_release + settings.jump_delay);
    struct Event {
        double at;
        InputStep step;
    };
    std::vector<Event> events{
        {pull, {'R', true}}, {pull + .010, {'R', false}}, {pull + .010, {1, true}}, {release, {1, false, {}, true}}};
    if (mode == 2) {
        events.push_back({run, {'W', true}});
        if (sprint_key)
            events.push_back({run, {sprint_key, true}});
    }
    if (mode) {
        events.push_back({jump, {0x20, true}});
        events.push_back({jump + .055, {0x20, false}});
        if (mode == 2) {
            if (sprint_key)
                events.push_back({jump + .055, {sprint_key, false}});
            events.push_back({jump + .055, {'W', false}});
        }
    }
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.at < b.at; });
    const auto milliseconds = [](double seconds) {
        if (!std::isfinite(seconds) || seconds < 0 ||
            seconds >= static_cast<double>(std::numeric_limits<long long>::max()) / 1000)
            throw std::invalid_argument("Throwable duration out of range");
        return std::chrono::milliseconds(static_cast<long long>(std::llround(seconds * 1000)));
    };
    std::vector<InputStep> result;
    if (events.front().at > 0)
        result.push_back({0, false, milliseconds(events.front().at)});
    for (std::size_t i = 0; i < events.size(); ++i) {
        auto step = events[i].step;
        if (i + 1 < events.size())
            step.wait_after = milliseconds(events[i + 1].at - events[i].at);
        result.push_back(step);
    }
    return result;
}
} // namespace pubg

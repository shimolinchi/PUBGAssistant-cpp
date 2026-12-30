#include "MortarAutoAim.hpp"
#include "MortarConfig.hpp"
#include "CompassMarker.hpp"
#include "Ballistics.hpp"
#include "MinimapRadar.hpp"
#include "ElevationRadar.hpp"
#include "LargeMapRadar.hpp"
#include "NativeKeyDevice.hpp"
#include "ScopeExit.hpp"
#include "StopWait.hpp"
#include "Config.hpp"
#include "ScreenCapture.hpp"
#include <condition_variable>
#include <iostream>
#include <stdexcept>

namespace pubg {
namespace {
MortarAimServices complete(MortarAimServices services) {
    if (!services.wheel) services.wheel = [](int notches) { return InputController::tryMouseWheel(notches); };
    if (!services.capture) services.capture = [] { return std::make_unique<ScreenCapture>(); };
    if (!services.allowed) services.allowed = [] { return true; };
    return services;
}
MortarAimServices defaults(Config& config, RegionManager& regions, MinimapRadar& minimap,
                            LargeMapRadar& large_map, ElevationRadar& elevation, std::function<bool()> allowed,
                            KeyActions keys, std::function<bool(int)> wheel) {
    MortarAimServices services;
    auto ballistics = std::make_shared<Ballistics>(config);
    services.distance = [&minimap, &large_map, &elevation, ballistics](const std::string& color) -> std::optional<double> {
        auto resolveFrom = [&](const DistanceMap& distances, const ElevationMap& elevations) -> std::optional<double> {
            const auto found = distances.find(color);
            if (found == distances.end() || !std::isfinite(found->second) || found->second <= 0) return {};
            const auto height = elevations.find(color);
            return height != elevations.end() && height->second > 0
                ? ballistics->mortarTrueDistance(found->second, height->second)
                : found->second;
        };
        const auto elevations = elevation.measuredElevations();
        if (const auto from_minimap = resolveFrom(minimap.measuredDistance(), elevations)) {
            return from_minimap;
        }
        return resolveFrom(large_map.measuredDistance(), elevations);
    };
    services.heading = [&regions](IFrameCapture& capture, const MarkerColor& color) -> std::optional<MortarHeading> {
        const auto layout = regions.layoutSnapshot();
        const auto rect = layout->region("compass_region");
        if (!rect) return {};
        const auto captured_at = MotionClock::now();
        const auto frame = capture.grabBgr(*rect);
        const auto offset = compassMarkerOffset(frame, *rect, regions.geometry().desktop, color);
        if (!offset || layout != regions.layoutSnapshot()) return {};
        return MortarHeading{*offset, captured_at};
    };
    services.allowed = std::move(allowed);
    services.keys = std::move(keys);
    services.wheel = std::move(wheel);
    return services;
}

}
MortarAutoAim::MortarAutoAim(Config& config, RegionManager& regions, MinimapRadar& minimap, LargeMapRadar& large_map,
    ElevationRadar& elevation, MessageCallback callback, std::function<bool()> allowed)
    : MortarAutoAim(config, regions, minimap, large_map, elevation, sharedDefaultMouseMotionDispatcher(), std::move(callback), std::move(allowed)) {}
MortarAutoAim::MortarAutoAim(Config& config, RegionManager& regions, MinimapRadar& minimap, LargeMapRadar& large_map,
    ElevationRadar& elevation, std::shared_ptr<MouseMotionDispatcher> dispatcher, MessageCallback callback, std::function<bool()> allowed,
    KeyActions keys, std::function<bool(int)> wheel)
    : MortarAutoAim(config, defaults(config, regions, minimap, large_map, elevation, std::move(allowed), std::move(keys), std::move(wheel)), std::move(dispatcher), std::move(callback)) {}
MortarAutoAim::MortarAutoAim(Config& config, MortarAimServices services, std::shared_ptr<MouseMotionDispatcher> dispatcher, MessageCallback callback)
    : config_(config), services_(complete(std::move(services))), physical_keys_(services_.keys.physical_down),
      key_sequence_(sequenceKeys(services_.keys, physical_keys_, KeySource::Mortar)), callback_(std::move(callback)),
      dispatcher_(dispatcher ? std::move(dispatcher) : sharedDefaultMouseMotionDispatcher()),
      channel_(dispatcher_->createChannel(MotionSource::Mortar, MotionPolicy::Latest)) {}
MortarAutoAim::~MortarAutoAim() { shutdown(); }
void MortarAutoAim::message(const std::string& text, const std::string& color) noexcept {
    try { if (callback_) callback_(text, color); } catch (...) { std::cerr << "[mortar-auto] Message callback failed\n"; }
}
void MortarAutoAim::trigger(const std::string& color) {
    if (current_ == this) return;
    std::lock_guard lock(control_);
    if (stopped_ || active_) return;
    if (worker_.joinable()) worker_.join();
    active_ = true;
    try {
        worker_ = std::jthread([this, color](std::stop_token stop) {
            current_ = this;
            const ScopeExit finish([&]() noexcept {
                key_sequence_.stop(); channel_->closeAndFence(); active_ = false; current_ = nullptr;
            });
            try { run(stop, color); }
            catch (const std::exception& error) { std::cerr << "[mortar-auto] " << error.what() << '\n'; message("迫击炮自动瞄准失败", color); }
            catch (...) { std::cerr << "[mortar-auto] Unknown action failure\n"; message("迫击炮自动瞄准失败", color); }
        });
    } catch (...) { active_ = false; throw; }
}
void MortarAutoAim::shutdown() {
    if (current_ == this) { stopped_ = true; worker_.request_stop(); key_sequence_.cancel(); return; }
    std::lock_guard lock(control_);
    stopped_ = true; worker_.request_stop(); key_sequence_.cancel(); channel_->closeAndFence();
    if (worker_.joinable()) worker_.join();
    key_sequence_.stop();
}
void MortarAutoAim::run(std::stop_token stop, const std::string& color) {
    const auto revision = config_.revision();
    const auto settings = config_.read([](const Json& root) { return parseMortarSettings(root); });
    const auto colors = config_.markerColors();
    const auto marker = std::find_if(colors.begin(), colors.end(), [&](const MarkerColor& value) { return value.name == color; });
    const auto allowed = [&] { return !stop.stop_requested() && config_.revision() == revision && services_.allowed(); };
    if (!allowed()) return;
    const auto distance = services_.distance ? services_.distance(color) : std::nullopt;
    const auto plan = planMortar(settings.steps, distance);
    if (plan.status != MortarRange::Ready) {
        message(plan.status == MortarRange::TooClose ? "此颜色标点太近，无法瞄准" :
                plan.status == MortarRange::TooFar ? "此颜色标点太远，无法瞄准" : "未找到此颜色标点，无法瞄准", color);
        return;
    }
    auto lease = dispatcher_->acquireExclusive(MotionSource::Mortar);
    if (!lease || !allowed()) return;
    const ScopeExit close_output([&]() noexcept { channel_->closeAndFence(); });
    channel_->open();
    std::atomic_bool direction_failed{false}, direction_done{false}; std::exception_ptr direction_error;
    std::jthread direction([&](std::stop_token child_stop) {
        const ScopeExit done([&]() noexcept { direction_done = true; });
        try {
            if (!services_.heading || marker == colors.end()) return;
            auto capture = services_.capture();
            if (!capture) throw std::runtime_error("Mortar capture factory returned null");
            const double start = nowSeconds();
            MortarDirectionControl control(settings.direction, start);
            while (allowed() && !child_stop.stop_requested() && nowSeconds() - start < settings.direction.max_ms / 1000.0) {
                if (const auto observation = services_.heading(*capture, *marker)) {
                    if (!std::isfinite(observation->pixels)) throw std::runtime_error("Invalid compass marker offset");
                    const double dx = control.update(observation->pixels, nowSeconds());
                    if (dx == 0) break;
                    if (allowed() && !channel_->submit(dx, 0, ++sequence_, observation->captured_at, std::chrono::milliseconds(25))) {
                        if (allowed()) throw std::runtime_error("Mortar direction output rejected");
                    }
                }
                if (!stopWait(child_stop, std::chrono::milliseconds(settings.direction.step_delay_ms))) break;
            }
        } catch (...) { direction_error = std::current_exception(); direction_failed = true; }
    });
    const ScopeExit join_direction([&]() noexcept { direction.request_stop(); if (direction.joinable()) direction.join(); });
    const auto action_allowed = [&] { return allowed() && !direction_failed.load(); };
    const ScopeExit cancel_keys([&]() noexcept { key_sequence_.stop(); });
    const auto input_failures = key_sequence_.failures();
    key_sequence_.start({{'W', true, std::chrono::milliseconds(settings.reset_hold_ms)}, {'W', false, std::chrono::milliseconds(settings.key_delay_ms)}}, action_allowed);
    while (key_sequence_.active() && allowed() && !direction_failed) stopWait(stop, std::chrono::milliseconds(5));
    key_sequence_.stop();
    if (key_sequence_.failures() != input_failures) throw std::runtime_error("Mortar key input failed");
    const auto wait_allowed = [&](int milliseconds) {
        const auto until = MotionClock::now() + std::chrono::milliseconds(milliseconds);
        while (allowed() && !direction_failed && MotionClock::now() < until)
            stopWait(stop, std::max(std::chrono::milliseconds(1), std::min(std::chrono::milliseconds(5),
                std::chrono::duration_cast<std::chrono::milliseconds>(until - MotionClock::now()))));
        return allowed() && !direction_failed;
    };
    for (int i = 0; i < plan.step.presses && allowed() && !direction_failed; ++i) {
        if (!services_.wheel(-1)) throw std::runtime_error("Mortar wheel input failed");
        if (!wait_allowed(settings.key_delay_ms)) break;
    }
    while (!direction_done && allowed() && !direction_failed) stopWait(stop, std::chrono::milliseconds(5));
    direction.request_stop(); direction.join();
    if (direction_error) std::rethrow_exception(direction_error);
    if (key_sequence_.failures() != input_failures) throw std::runtime_error("Mortar key input failed");
}
} // namespace pubg

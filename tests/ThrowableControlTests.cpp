#include "ThrowableControl.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Throwable timing must not depend on platform, JSON or UI
#endif
#include "ThrowablesAssistant.hpp"
#include "Config.hpp"
#include "RegionManager.hpp"
#include "MouseMotionTestSupport.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <limits>
using namespace std::chrono_literals;
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) {
    return false;
}
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand>) {}
void OverlayWindow::clear() {}
void OverlayWindow::close() {}
void OverlayWindow::pumpMessages() {}
} // namespace pubg
namespace {
using pubg::test::require;
using pubg::test::waitUntil;
void algorithms() {
    pubg::ThrowableSettings settings;
    require(pubg::throwableMode(49, settings) == 0 && pubg::throwableMode(50, settings) == 1 &&
                pubg::throwableMode(65, settings) == 2,
            "mode boundary precedence changed");
    for (int mode = 0; mode < 3; ++mode)
        for (double cook : {.5, 2., 3.5}) {
            const auto steps = pubg::throwableSequence(mode, cook, settings, 0x10);
            double time = 0, pull = -1, run = -1, release = -1, jump = -1;
            for (const auto& step : steps) {
                if (step.key == 'R' && step.down)
                    pull = time;
                if (step.key == 'W' && step.down)
                    run = time;
                if (step.key == 1 && !step.down) {
                    require(step.release_existing, "intentional grenade release lost");
                    release = time;
                }
                if (step.key == 0x20 && step.down)
                    jump = time;
                time += step.wait_after.count() / 1000.;
            }
            require(std::abs(pull - (mode == 2 ? std::max(0., 2. - cook) : 0.)) < 1e-9,
                    "pull scheduling differs from original");
            require(std::abs(release - (mode == 2 ? std::max(2., cook) : cook)) < 1e-9,
                    "cook release differs from original");
            if (mode)
                require(std::abs(jump - release - .3) < 1e-9, "jump delay changed");
            if (mode == 2)
                require(std::abs(run - std::max(0., cook - 2.)) < 1e-9, "run/cook overlap changed");
        }
    bool rejected = false;
    try {
        pubg::throwableSequence(0, std::numeric_limits<double>::quiet_NaN(), settings, 0);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    require(rejected, "NaN cook accepted");
}
struct Device {
    std::array<std::atomic_bool, 256> held{}, physical{};
    std::atomic_bool allowed{true}, fail_distance{false}, release_mouse_at_pull{false};
    std::atomic_bool block_failure{false}, failure_entered{false}, resume_failure{false};
    std::atomic_int fail_key{0}, calls{0}, pulls{0}, jumps{0}, mouse_presses{0};
    std::atomic<double> distance{40};
    pubg::ThrowableServices services() {
        return {[&] {
                    if (block_failure.exchange(false)) {
                        failure_entered = true;
                        const auto deadline = pubg::MotionClock::now() + 2s;
                        while (!resume_failure && pubg::MotionClock::now() < deadline)
                            std::this_thread::sleep_for(1ms);
                        throw std::runtime_error("delayed old distance failure");
                    }
                    if (fail_distance)
                        throw std::runtime_error("distance injection");
                    return pubg::DistanceMap{{"Yellow", distance}};
                },
                {[&](int key) { return held.at(key).load(); },
                 [&](int key, bool down) {
                     ++calls;
                     if (down && fail_key == key)
                         return false;
                     if (key == 'R' && !down && release_mouse_at_pull)
                         held[1] = false;
                     if (key == 1 && down)
                         ++mouse_presses;
                     held.at(key) = down;
                     if (down && key == 'R')
                         ++pulls;
                     if (down && key == 0x20)
                         ++jumps;
                     return true;
                 }},
                [&] { return allowed.load(); }};
    }
};
} // namespace
int main() {
    try {
        algorithms();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty())
            temporary = temporary.parent_path();
        const auto root =
            temporary / ("pubg-throwables-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid fixture directory");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "fixture config load failed");
        auto configure = [&](double cook) {
            config.write([&](pubg::Json& data) {
                data["throwables_config"] = {{"calib_dists", {20, 90}},
                                             {"calib_times", {cook, cook}},
                                             {"calib_elevations_ratio", {.4, .5}},
                                             {"jump_calib_dists", {20, 90}},
                                             {"jump_calib_times", {cook, cook}},
                                             {"jump_calib_elevations_ratio", {.4, .5}},
                                             {"run_jump_calib_dists", {20, 90}},
                                             {"run_jump_calib_times", {cook, cook}},
                                             {"run_jump_calib_elevations_ratio", {.4, .5}},
                                             {"run_jump_run_seconds", .02},
                                             {"jump_delay_after_release", .02}};
            });
        };
        configure(.08);
        pubg::RegionManager regions(config, {});
        Device device;
        pubg::ThrowablesAssistant assistant(config, regions, device.services());
        assistant.setPhysicalKeyQuery([&](int key) { return device.physical.at(key).load(); });
        device.held[1] = true;
        assistant.setEnabled(true);
        assistant.onThrowKey(true);
        assistant.onThrowKey(true);
        require(waitUntil([&] { return !assistant.active(); }) && device.pulls == 1 && !device.held[1],
                "normal/repeated trigger release failed");
        device.distance = 55;
        device.held[1] = true;
        assistant.onThrowKey(true);
        require(waitUntil([&] { return !assistant.active(); }) && device.jumps == 1 && !device.held[0x20],
                "jump sequence leaked Space");
        device.distance = 75;
        device.held[1] = true;
        device.held['W'] = true;
        device.held[0x10] = true;
        assistant.onThrowKey(true);
        require(waitUntil([&] { return !assistant.active(); }) && device.held['W'] && device.held[0x10],
                "run-jump released preheld player keys");
        device.held['W'] = false;
        device.held[0x10] = false;
        configure(2);
        device.held[1] = true;
        assistant.onThrowKey(true);
        const auto before = pubg::MotionClock::now();
        assistant.setEnabled(false);
        require(pubg::MotionClock::now() - before < 250ms && !assistant.active() && !device.held['W'] &&
                    !device.held['R'],
                "disable failed to cancel future input");
        const int idle_calls = device.calls;
        assistant.setEnabled(false);
        require(device.calls == idle_calls && device.held[1], "idle disable released player's mouse");
        configure(.08);
        device.held[1] = true;
        assistant.setEnabled(true);
        assistant.onThrowKey(true);
        require(waitUntil([&] { return device.held['W'].load(); }), "run ownership fixture did not start");
        device.physical['W'] = true;
        assistant.setEnabled(false);
        require(device.held['W'] && !device.held[0x10], "cancel failed to transfer key back to player");
        device.physical['W'] = false;
        device.held['W'] = false;
        configure(2);
        device.distance = 40;
        device.held[1] = true;
        assistant.setEnabled(true);
        const int foreground_pulls = device.pulls;
        assistant.onThrowKey(true);
        require(waitUntil([&] { return device.pulls > foreground_pulls; }), "foreground fixture not started");
        device.allowed = false;
        require(waitUntil([&] { return !assistant.active(); }) && !device.held['R'], "focus loss leaked owned R");
        device.allowed = true;
        device.held[1] = true;
        assistant.onThrowKey(true);
        configure(.08);
        require(waitUntil([&] { return !assistant.active(); }) && !device.held['R'],
                "config change failed to cancel old cook");
        configure(2);
        device.release_mouse_at_pull = true;
        device.held[1] = true;
        const int previous_mouse_presses = device.mouse_presses;
        assistant.onThrowKey(true);
        require(waitUntil([&] { return device.mouse_presses > previous_mouse_presses; }),
                "owned mouse fixture did not pull");
        assistant.setEnabled(false);
        require(!device.held[1], "cancel leaked program-owned mouse hold");
        device.release_mouse_at_pull = false;
        configure(.08);
        assistant.setEnabled(true);
        device.held[1] = true;
        device.distance = std::numeric_limits<double>::quiet_NaN();
        const int invalid_calls = device.calls;
        assistant.onThrowKey(true);
        require(device.calls == invalid_calls && !assistant.active(), "invalid marker generated input");
        device.distance = 40;
        device.fail_key = 'R';
        device.held[1] = true;
        assistant.onThrowKey(true);
        require(waitUntil([&] { return !assistant.active(); }) && !device.held['R'] && device.held[1],
                "failed pull continued action");
        device.fail_key = 0;
        device.block_failure = true;
        require(waitUntil([&] { return device.failure_entered.load(); }), "old frame failure not entered");
        device.held[1] = true;
        assistant.onThrowKey(true);
        device.resume_failure = true;
        require(waitUntil([&] { return !assistant.active(); }) && !device.held[1],
                "worker did not recover after distance failure");
        assistant.setEnabled(false);
        const int shutdown_calls = device.calls;
        std::thread first([&] { assistant.shutdown(); });
        std::thread second([&] { assistant.shutdown(); });
        first.join();
        second.join();
        require(device.calls == shutdown_calls, "shutdown emitted unowned input");
        std::cout << "Three throw modes, absolute timing, repeated trigger, ownership, focus/config cancellation, "
                     "failures and shutdown passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

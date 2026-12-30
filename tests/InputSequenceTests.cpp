#include "InputSequence.hpp"
#include "KeyOutput.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Timed input actions must be independent of platform/config/UI
#endif
#include <array>
#include <iostream>
#include <stdexcept>
using namespace std::chrono_literals;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class Predicate> bool wait(Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + 2s;
    while (!predicate() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(1ms);
    return predicate();
}
struct Device {
    std::array<std::atomic_bool, 256> held{};
    std::atomic_int fail_key{0}, calls{0};
    pubg::KeyActions actions() { return {
        [&](int key) { return held.at(key).load(); },
        [&](int key, bool down) { ++calls; if (down && key == fail_key) return false; held.at(key) = down; return true; }}; }
};
}
int main() {
    try {
        Device device;
        std::array<bool, 256> physical{};
        auto native = device.actions();
        native.physical_down = [&](int key) { return physical[key]; };
        bool fail_release = false;
        native.send = [&](int key, bool down) {
            if (!down && fail_release) return false;
            return device.actions().send(key, down);
        };
        using enum pubg::KeySource;
        using enum pubg::KeyResult;
        pubg::KeyOutput keys(native);
        require(keys.hold(Map, 'X') == Ok && keys.hold(Mortar, 'X') == Ok, "shared hold failed");
        require(keys.repeat(Recoil, 'X', 0) == Busy, "pulse displaced shared owners");
        require(keys.release(Map, 'X') == Ok && device.held['X'], "one owner cleared another");
        require(keys.release(Mortar, 'X') == Ok && !device.held['X'], "last owner did not release");
        require(keys.repeat(Recoil, 'X', 0) == Ok && device.held['X'], "missing first edge");
        require(keys.repeat(Recoil, 'X', .04) == Ok && !device.held['X'], "missing pulse gap");
        require(keys.hold(Map, 'X') == Busy && keys.hold(Map, 'Y') == Ok, "pulse reservation broken");
        keys.release(Recoil, 'X');
        fail_release = true;
        require(keys.release(Map, 'Y') == Failed && device.held['Y'], "release failure hidden");
        fail_release = false;
        keys.retryReleases();
        require(!device.held['Y'], "release failure not retried");
        keys.hold(Map, 'X'); physical['X'] = true;
        keys.release(Map, 'X');
        require(device.held['X'], "cleanup released player's key");
        keys.release(Throwable, 'X', true);
        require(!device.held['X'], "explicit player release missing");
        pubg::InputSequence action(device.actions());
        require(action.start({{'A', true, 2s}, {'B', true}, {'B', false}, {'A', false}}), "action did not start");
        require(wait([&] { return device.held['A'].load(); }), "first key was not pressed");
        const auto before = std::chrono::steady_clock::now();
        action.stop();
        require(std::chrono::steady_clock::now() - before < 250ms, "stop waited for the old full delay");
        require(!device.held['A'] && !device.held['B'] && !action.active(), "cancel leaked a key or executed future input");
        device.held['Q'] = true;
        action.start({{'Q', true}, {'A', true, 1ms}, {'Q', false}, {'A', false}});
        require(wait([&] { return !action.active(); }), "normal sequence did not complete");
        require(device.held['Q'] && !device.held['A'], "action released a key it did not own");
        device.fail_key = 'B';
        action.start({{'A', true}, {'B', true}, {'C', true}});
        require(wait([&] { return !action.active(); }), "failed send did not finish");
        require(action.failures() == 1 && !device.held['A'] && !device.held['B'] && !device.held['C'], "failed press leaked earlier keys");
        device.fail_key = 0;
        const int before_blocked = device.calls;
        action.start({{'A', true}}, [] { return false; });
        require(wait([&] { return !action.active(); }) && device.calls == before_blocked, "closed activation gate sent input");
        for (int i = 0; i < 30; ++i) {
            action.start({{'D', true, 2s}, {'E', true}});
            require(wait([&] { return device.held['D'].load(); }), "repeated action did not start");
            require(!action.start({{'F', true}}), "overlapping action was accepted");
            action.stop();
            require(!device.held['D'] && !device.held['E'] && !device.held['F'], "repeated stop leaked an owned key");
        }
        std::cout << "Timed input cancellation, ownership, send failure, overlap and 30 restarts passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace pubg {
struct InputStep {
    int key = 0;
    bool down = false;
    std::chrono::milliseconds wait_after{0};
    // Explicit user-requested release (e.g. throwing a held grenade).
    bool release_existing = false;
};
struct KeyActions {
    std::function<bool(int)> is_down;
    std::function<bool(int, bool)> send;
    // Optional physical-only query: transfer a held key back to the player.
    std::function<bool(int)> physical_down;
    // Managed backends own arbitration and cleanup, including player takeover.
    std::function<bool(int)> release_existing;

};
// A cancellable action owns only successfully pressed keys that were not already
// held. All exits release those keys, including backend failure and cancellation.
// An explicit release_existing step may release a player-held key as requested;
// ordinary cleanup respects physical_down when the player takes over a key.
class InputSequence final {
public:
    explicit InputSequence(KeyActions actions) : actions_(std::move(actions)) {}
    ~InputSequence() { stop(); }
    bool start(std::vector<InputStep> steps, std::function<bool()> allowed = {});
    void cancel();
    void stop();
    [[nodiscard]] bool active() const noexcept { return active_.load(); }
    [[nodiscard]] unsigned failures() const noexcept { return failures_.load(); }
private:
    void run(std::stop_token token, const std::vector<InputStep>& steps, const std::function<bool()>& allowed) noexcept;
    KeyActions actions_;
    std::mutex control_;
    std::jthread thread_;
    std::atomic_bool active_{false};
    std::atomic_uint failures_{0};
};
} // namespace pubg

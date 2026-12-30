#include "InputSequence.hpp"
#include "ScopeExit.hpp"
#include <algorithm>
#include <condition_variable>
#include <iostream>

namespace pubg {
bool InputSequence::start(std::vector<InputStep> steps, std::function<bool()> allowed) {
    std::lock_guard lock(control_);
    if (active_) return false;
    if (thread_.joinable()) thread_.join();
    active_ = true;
    try { thread_ = std::jthread([this, steps = std::move(steps), allowed = std::move(allowed)](std::stop_token token) { run(token, steps, allowed); }); }
    catch (...) { active_ = false; throw; }
    return true;
}
void InputSequence::cancel() {
    std::lock_guard lock(control_);
    thread_.request_stop();
}
void InputSequence::stop() {
    std::lock_guard lock(control_);
    thread_.request_stop();
    if (thread_.joinable()) thread_.join();
}
void InputSequence::run(std::stop_token token, const std::vector<InputStep>& steps, const std::function<bool()>& allowed) noexcept {
    std::vector<int> owned;
    const auto send = [&](int key, bool down) {
        try { if (actions_.send && actions_.send(key, down)) return true; }
        catch (...) {}
        ++failures_;
        std::cerr << "[input-sequence] Input backend failed for key " << key << '\n';
        return false;
    };
    const ScopeExit cleanup([&]() noexcept {
        for (auto it = owned.rbegin(); it != owned.rend(); ++it) {
            bool physical = false;
            try { physical = actions_.physical_down && actions_.physical_down(*it); } catch (...) {}
            if (actions_.release_existing || !physical) (void)send(*it, false);
        }
        active_ = false;
    });
    try {
        std::mutex wait_mutex;
        std::unique_lock lock(wait_mutex);
        std::condition_variable_any condition;
        for (const auto& step : steps) {
            if (token.stop_requested() || (allowed && !allowed())) break;
            auto found = std::find(owned.begin(), owned.end(), step.key);
            if (step.down) {
                if (found == owned.end() && (actions_.release_existing || !actions_.is_down(step.key))) {
                    // Allocate before pressing, so an allocation failure cannot
                    // leave an untracked key held.
                    owned.push_back(step.key);
                    if (!send(step.key, true)) { owned.pop_back(); break; }
                }
            } else if (found != owned.end() || step.release_existing) {
                const bool physical = !step.release_existing && actions_.physical_down && actions_.physical_down(step.key);
                if (step.release_existing && actions_.release_existing) {
                    if (!actions_.release_existing(step.key)) { ++failures_; break; }
                } else if ((actions_.release_existing || !physical) && !send(step.key, false)) break;
                if (found != owned.end()) owned.erase(found);
            }
            if (step.wait_after.count() > 0)
                condition.wait_for(lock, token, step.wait_after, [] { return false; });
        }
    } catch (...) { ++failures_; }
}
} // namespace pubg

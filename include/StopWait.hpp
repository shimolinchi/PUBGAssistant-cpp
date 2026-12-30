#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>

namespace pubg {
// Returns false when cancellation interrupted the wait. No polling or detached
// helper threads, including for arbitrarily long configured hold durations.
template <class Rep, class Period> bool stopWait(std::stop_token stop, std::chrono::duration<Rep, Period> duration) {
    if (stop.stop_requested()) return false;
    if (duration <= decltype(duration)::zero()) return true;
    std::mutex mutex;
    std::unique_lock lock(mutex);
    std::condition_variable_any condition;
    condition.wait_for(lock, stop, duration, [] { return false; });
    return !stop.stop_requested();
}
} // namespace pubg

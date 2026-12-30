#include "FrameDeadline.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
namespace pubg::ai_aim::detail {
class FrameDeadline::Impl {
public:
    std::mutex mutex;
    std::condition_variable_any condition;
    std::atomic_uint64_t revision{0};
#ifdef _WIN32
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    ~Impl() {
        if (timer)
            CloseHandle(timer);
        if (event)
            CloseHandle(event);
    }
#endif
};
FrameDeadline::FrameDeadline(bool enabled) : impl_(enabled ? std::make_unique<Impl>() : nullptr) {}
FrameDeadline::~FrameDeadline() = default;
std::uint64_t FrameDeadline::revision() const noexcept {
    return impl_ ? impl_->revision.load(std::memory_order_acquire) : 0;
}
void FrameDeadline::notify() noexcept {
    if (!impl_)
        return;
#ifdef _WIN32
    if (impl_->timer && impl_->event) {
        impl_->revision.fetch_add(1, std::memory_order_acq_rel);
        SetEvent(impl_->event);
        return;
    }
#endif
    {
        std::lock_guard lock(impl_->mutex);
        impl_->revision.fetch_add(1, std::memory_order_acq_rel);
    }
    impl_->condition.notify_all();
}
void FrameDeadline::waitUntil(std::stop_token stop, Clock::time_point deadline, std::uint64_t expected) {
    if (!impl_ || stop.stop_requested() || revision() != expected || deadline <= Clock::now())
        return;
#ifdef _WIN32
    if (impl_->timer && impl_->event) {
        // SetWaitableTimer relative due times use negative 100ns units.
        using Tick = std::chrono::duration<long long, std::ratio<1, 10'000'000>>;
        const auto remaining = std::chrono::ceil<Tick>(deadline - Clock::now()).count();
        if (remaining <= 0)
            return;
        LARGE_INTEGER due;
        due.QuadPart = -remaining;
        if (!SetWaitableTimer(impl_->timer, &due, 0, nullptr, nullptr, FALSE))
            throw std::runtime_error("Cannot arm AI frame timer");
        std::stop_callback cancelled(stop, [this] { notify(); });
        const HANDLE handles[]{impl_->event, impl_->timer};
        const auto result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        CancelWaitableTimer(impl_->timer);
        if (result == WAIT_FAILED)
            throw std::runtime_error("AI frame timer wait failed");
        return;
    }
#endif
    std::unique_lock lock(impl_->mutex);
    impl_->condition.wait_until(lock, stop, deadline, [&] { return revision() != expected; });
}
} // namespace pubg::ai_aim::detail

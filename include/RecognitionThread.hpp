#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace pubg {

struct RecognitionHealth {
    bool enabled = false;
    std::uint64_t failures = 0;
    std::string last_failure;
};

// Lifecycle calls are serialized across host threads. A callback may request
// stop, but restarting/destruction belongs to the host after that callback returns.
class RecognitionThread final {
public:
    explicit RecognitionThread(const char* name) : name_(name) {}
    ~RecognitionThread() noexcept { stop(); }
    RecognitionThread(const RecognitionThread&) = delete;
    RecognitionThread& operator=(const RecognitionThread&) = delete;

    [[nodiscard]] bool enabled() const noexcept { return enabled_.load(); }
    [[nodiscard]] bool stopRequested() const noexcept { return stop_.load(); }
    [[nodiscard]] RecognitionHealth health() const {
        std::lock_guard lock(error_mutex_);
        return {enabled(), failures_, last_failure_};
    }

    template<class Run, class Reset>
    bool setEnabled(bool enabled, Run&& run, Reset&& reset) {
        if (current_ == this) {
            if (enabled) return this->enabled();
            stop_ = true;
            enabled_ = false;
            wakeSleepers();
            reset();
            return true;
        }
        std::lock_guard lock(control_mutex_);
        if (enabled && this->enabled()) return true;
        stop_ = true;
        enabled_ = false;
        if (thread_.joinable()) {
            wakeSleepers();
            thread_.join();
        }
        reset();
        if (!enabled) return true;
        stop_ = false;
        enabled_ = true;
        try {
            thread_ = std::thread([this, operation = std::forward<Run>(run)]() mutable {
                current_ = this;
                try { operation(); }
                catch (const std::exception& error) { report(error.what()); }
                catch (...) { report("Unknown recognition thread failure"); }
                enabled_ = false;
                current_ = nullptr;
            });
            return true;
        } catch (const std::exception& error) {
            enabled_ = false;
            stop_ = true;
            report(error.what());
            return false;
        }
    }
    void stop() noexcept {
        setEnabled(false, [] {}, [] {});
    }
    template <typename Rep, typename Period>
    bool waitFor(std::chrono::duration<Rep, Period> duration) {
        if (stop_.load(std::memory_order_acquire)) return false;
        if (duration <= std::chrono::duration<Rep, Period>::zero()) return !stop_.load(std::memory_order_acquire);
        std::unique_lock lock(sleep_mutex_);
        return !sleep_cv_.wait_for(lock, duration, [this] {
            return stop_.load(std::memory_order_acquire);
        });
    }
    template<class Step, class Recover>
    void guardedStep(Step&& step, Recover&& recover) noexcept {
        try { step(); return; }
        catch (const std::exception& error) { report(error.what()); }
        catch (...) { report("Unknown recognition frame failure"); }
        try { recover(); }
        catch (const std::exception& error) { report(error.what()); }
        catch (...) { report("Unknown recognition recovery failure"); }
    }
private:
    void wakeSleepers() noexcept {
        std::lock_guard lock(sleep_mutex_);
        sleep_cv_.notify_all();
    }
    void report(const std::string& error) {
        std::lock_guard lock(error_mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (failures_ == 0 || error != last_failure_ || now - last_report_ >= std::chrono::seconds(1)) {
            std::cerr << '[' << name_ << "] " << error << '\n';
            last_report_ = now;
        }
        ++failures_;
        last_failure_ = error;
    }
    inline static thread_local const RecognitionThread* current_ = nullptr;
    const char* name_;
    std::mutex control_mutex_;
    std::thread thread_;
    std::atomic_bool enabled_{false};
    std::atomic_bool stop_{true};
    std::mutex sleep_mutex_;
    std::condition_variable sleep_cv_;
    mutable std::mutex error_mutex_;
    std::string last_failure_;
    std::uint64_t failures_ = 0;
    std::chrono::steady_clock::time_point last_report_{};
};

} // namespace pubg

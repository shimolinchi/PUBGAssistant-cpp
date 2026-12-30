#pragma once
#include "pubg_ai_aim/AimTypes.hpp"
#include <memory>
#include <stop_token>
namespace pubg::ai_aim::detail {
// One waiting worker; notifications may come from any host thread. Platform
// handles stay private and no process/global timer-resolution setting changes.
class FrameDeadline {
public:
    explicit FrameDeadline(bool enabled);
    ~FrameDeadline();
    void notify() noexcept;
    [[nodiscard]] std::uint64_t revision() const noexcept;
    void waitUntil(std::stop_token stop, Clock::time_point deadline, std::uint64_t revision);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace pubg::ai_aim::detail

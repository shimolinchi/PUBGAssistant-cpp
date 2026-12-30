#include "../modules/pubg_ai_aim/src/FrameDeadline.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Frame deadline interface must be platform-independent
#endif
#include "MouseMotionTestSupport.hpp"
#include <atomic>
#include <future>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
using namespace std::chrono_literals;
using pubg::ai_aim::Clock;
using pubg::ai_aim::detail::FrameDeadline;
using pubg::test::require;
int main() {
    try {
        {
            FrameDeadline deadline(true);
            const auto revision = deadline.revision();
            deadline.notify();
            const auto begin = Clock::now();
            deadline.waitUntil({}, begin + 2s, revision);
            require(Clock::now() - begin < 250ms, "notification preceding wait was lost");
        }
        {
            FrameDeadline deadline(true);
            std::atomic_bool entered{false};
            std::jthread worker([&](std::stop_token stop) {
                const auto revision = deadline.revision();
                entered = true;
                deadline.waitUntil(stop, Clock::now() + 2s, revision);
            });
            require(pubg::test::waitUntil([&] { return entered.load(); }), "timer worker never entered");
            std::this_thread::sleep_for(10ms);
            const auto begin = Clock::now();
            worker.request_stop();
            worker.join();
            require(Clock::now() - begin < 250ms, "stop failed to interrupt frame timer");
        }
        {
            FrameDeadline deadline(true);
            std::atomic_bool entered{false};
            auto waiter = std::async(std::launch::async, [&] {
                const auto revision = deadline.revision();
                entered = true;
                deadline.waitUntil({}, Clock::now() + 2s, revision);
            });
            require(pubg::test::waitUntil([&] { return entered.load(); }), "reload worker never entered");
            deadline.notify();
            require(waiter.wait_for(250ms) == std::future_status::ready,
                    "host reload notification failed to interrupt timer");
            waiter.get();
        }
#ifdef _WIN32
        DWORD before = 0, after = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &before), "cannot inspect native timer handles");
#endif
        for (int i = 0; i < 100; ++i) {
            FrameDeadline deadline(true);
            const auto revision = deadline.revision();
            deadline.notify();
            deadline.waitUntil({}, Clock::now() + 2s, revision);
        }
#ifdef _WIN32
        require(GetProcessHandleCount(GetCurrentProcess(), &after), "cannot inspect final timer handles");
        require(after <= before + 1, "frame timer/event handles leaked");
        std::cout << "100 native timer lifecycles; handles=" << before << "->" << after << '\n';
#endif
        FrameDeadline external(false);
        const auto begin = Clock::now();
        external.notify();
        external.waitUntil({}, begin + 2s, 0);
        require(Clock::now() - begin < 250ms && external.revision() == 0,
                "external mode allocated/activated a frame timer");
        std::cout << "Frame deadline notification ordering, stop/reload interruption and lifetime passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

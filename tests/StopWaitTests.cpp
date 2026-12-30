#include "StopWait.hpp"
#include "PhysicalKeyQuery.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Task waits/physical query publication must not depend on platform/config/UI
#endif
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
int main() {
    using namespace std::chrono_literals;
    for (int i = 0; i < 100; ++i) {
        std::promise<void> entered;
        std::jthread task([&](std::stop_token stop) {
            entered.set_value();
            pubg::stopWait(stop, 24h);
        });
        entered.get_future().wait();
        const auto start = std::chrono::steady_clock::now();
        task.request_stop();
        task.join();
        if (std::chrono::steady_clock::now() - start > 250ms)
            return 1;
    }
    pubg::PhysicalKeyQuery query;
    if (query.down(1) || query.state(1).has_value())
        return 1;
    query.set([](int key) { return key == 3; });
    if (!query.down(3) || query.down(2) || query.state(2) != std::optional<bool>(false))
        return 1;
    std::atomic_bool running{true};
    std::jthread reader([&] {
        while (running)
            (void)query.down(3);
    });
    for (int i = 0; i < 1000; ++i)
        query.set([i](int key) { return key == i; });
    query.set({});
    running = false;
    reader.join();
    if (query.down(3))
        return 1;
    std::cout << "100 cancelled 24-hour waits and concurrent physical-query replacement passed\n";
}

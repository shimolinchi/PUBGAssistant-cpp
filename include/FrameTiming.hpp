#pragma once
#include <chrono>

namespace pubg {
inline double nowSeconds() {
    using clock = std::chrono::steady_clock;
    static const auto start = clock::now();
    return std::chrono::duration<double>(clock::now() - start).count();
}
inline int sleepMsForFps(int fps, double elapsed_seconds) {
    if (fps <= 0) return 1;
    const double remain = 1.0 / static_cast<double>(fps) - elapsed_seconds;
    return remain > 0.0 ? static_cast<int>(remain * 1000.0) : 1;
}
} // namespace pubg

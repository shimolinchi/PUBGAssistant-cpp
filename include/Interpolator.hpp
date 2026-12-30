#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace pubg {
class Interpolator {
public:
    static bool validCurve(const std::vector<double>& xs, const std::vector<double>& ys) noexcept {
        if (xs.empty() || xs.size() != ys.size()) return false;
        for (std::size_t i = 0; i < xs.size(); ++i) {
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]) || (i && xs[i] <= xs[i - 1])) {
                return false;
            }
        }
        return true;
    }

    static double sampleValidated(const std::vector<double>& xs, const std::vector<double>& ys, double x, double fallback = 0) noexcept {
        if (!std::isfinite(x) || xs.empty()) return fallback;
        if (x <= xs.front()) return ys.front();
        if (x >= xs.back()) return ys.back();
        const auto upper = std::lower_bound(xs.begin() + 1, xs.end(), x);
        if (upper == xs.end()) return ys.back();
        const std::size_t i = static_cast<std::size_t>(upper - xs.begin());
        const double t = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
        return ys[i - 1] + (ys[i] - ys[i - 1]) * t;
    }

    static double sample(const std::vector<double>& xs, const std::vector<double>& ys, double x, double fallback = 0) {
        if (!validCurve(xs, ys)) return fallback;
        return sampleValidated(xs, ys, x, fallback);
    }
};
} // namespace pubg

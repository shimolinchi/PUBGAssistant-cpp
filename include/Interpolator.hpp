#pragma once
#include <cmath>
#include <vector>

namespace pubg {
class Interpolator {
public:
    static double sample(const std::vector<double>& xs, const std::vector<double>& ys, double x, double fallback = 0) {
        if (!std::isfinite(x) || xs.empty() || xs.size() != ys.size()) return fallback;
        for (std::size_t i = 0; i < xs.size(); ++i)
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]) || (i && xs[i] <= xs[i - 1])) return fallback;
        if (x <= xs.front()) return ys.front();
        if (x >= xs.back()) return ys.back();
        for (std::size_t i = 1; i < xs.size(); ++i) if (x <= xs[i]) {
            const double t = (x - xs[i - 1]) / (xs[i] - xs[i - 1]);
            return ys[i - 1] + (ys[i] - ys[i - 1]) * t;
        }
        return fallback;
    }
};
} // namespace pubg

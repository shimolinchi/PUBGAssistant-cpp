#include "Ballistics.hpp"
#include "Config.hpp"
#include <cmath>
#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
double legacyCurve(const pubg::Json& section, const char* x_key, const char* y_key, double distance) {
    const auto xs = section.value(x_key, std::vector<double>{});
    const auto ys = section.value(y_key, std::vector<double>{});
    if (xs.empty() || xs.size() != ys.size()) return 0;
    if (distance <= xs.front()) return ys.front();
    if (distance >= xs.back()) return ys.back();
    for (std::size_t i = 1; i < xs.size(); ++i) if (distance <= xs[i]) {
        const double t = (distance - xs[i - 1]) / (xs[i] - xs[i - 1]);
        return ys[i - 1] + (ys[i] - ys[i - 1]) * t;
    }
    return ys.back();
}
}
int main(int argc, char** argv) {
    try {
        using pubg::Interpolator;
        require(argc == 2, "source root required");
        require(Interpolator::sample({0, 100}, {0, 20}, std::numeric_limits<double>::quiet_NaN(), -1) == -1,
                "non-finite interpolation input returned a valid endpoint");
        require(Interpolator::sample({0, 100, 50}, {0, 20, 30}, 25, -1) == -1, "unsorted calibration was treated as a valid curve");
        require(Interpolator::sample({0, 0, 100}, {0, 1, 20}, 25, -1) == -1, "duplicate calibration coordinates were accepted");
        require(Interpolator::sample({0, 100}, {0, 20}, 25) == 5 &&
                Interpolator::sample({0, 100}, {0, 20}, -10) == 0 && Interpolator::sample({0, 100}, {0, 20}, 110) == 20,
                "normal interpolation/clamping changed");
        pubg::Config config{pubg::ResourcePaths(argv[1])};
        require(config.load(), "configuration failed to load");
        pubg::Ballistics ballistics(config);
        const auto original = config.read([](const pubg::Json& root) { return root; });
        for (int i = 0; i < 201; ++i) {
            const double distance = i * 7.5;
            require(ballistics.rocketRatio(distance) == legacyCurve(original.at("rocket_config"), "calib_dists", "calib_ratios", distance), "rocket curve differs from legacy");
            require(ballistics.vssDropRatio(distance) == legacyCurve(original.at("vss_config"), "calib_dists", "calib_drops_ratio", distance), "VSS curve differs from legacy");
            require(ballistics.crossbowDropRatio(distance) == legacyCurve(original.at("crossbow_config"), "calib_dists", "calib_drops_ratio", distance), "crossbow curve differs from legacy");
            for (int mode = 0; mode < 3; ++mode) {
                const char* x[] = {"calib_dists", "jump_calib_dists", "run_jump_calib_dists"};
                const char* y[] = {"calib_elevations_ratio", "jump_calib_elevations_ratio", "run_jump_calib_elevations_ratio"};
                const char* times[] = {"calib_times", "jump_calib_times", "run_jump_calib_times"};
                require(ballistics.throwableElevationRatio(distance, mode) == legacyCurve(original.at("throwables_config"), x[mode], y[mode], distance), "throw elevation differs from legacy");
                require(ballistics.throwableCookTime(distance, mode) == legacyCurve(original.at("throwables_config"), x[mode], times[mode], distance), "throw timing differs from legacy");
            }
        }
        std::vector<double> old_times, new_times;
        for (int round = 0; round < 7; ++round) {
            auto measure = [&](auto sample, auto& times) {
                const auto begin = std::chrono::steady_clock::now(); double total = 0;
                for (int i = 0; i < 2000; ++i) total += sample((i % 500) * 0.37);
                if (round > 0) times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
                return total;
            };
            const double old_total = measure([&](double distance) {
                const auto section = config.read([](const pubg::Json& root) { return root.value("rocket_config", pubg::Json::object()); });
                return legacyCurve(section, "calib_dists", "calib_ratios", distance);
            }, old_times);
            const double new_total = measure([&](double distance) { return ballistics.rocketRatio(distance); }, new_times);
            require(old_total == new_total, "cached ballistic benchmark changed results");
        }
        std::sort(old_times.begin(), old_times.end()); std::sort(new_times.begin(), new_times.end());
        std::cout << "2000 ballistic lookups: legacy_p50_ms=" << old_times[3] << " cached_p50_ms=" << new_times[3] << '\n';
        config.write([](pubg::Json& root) { root["rocket_config"]["calib_dists"] = {0, 100}; root["rocket_config"]["calib_ratios"] = {0, 0.5}; });
        require(ballistics.rocketRatio(50) == 0.25, "live ballistic curve did not apply");
        config.write([](pubg::Json& root) { root["rocket_config"]["calib_ratios"] = {0, 1.0}; });
        require(ballistics.rocketRatio(50) == 0.5, "cached ballistic curve ignored revision update");
        config.write([](pubg::Json& root) { root["rocket_config"]["calib_ratios"] = {0, "bad"}; });
        require(ballistics.rocketRatio(50) == 0, "bad calibration threw or produced a valid mark");
        config.write([](pubg::Json& root) {
            root["mortar_config"]["fpp_dists"] = {200, 100};
            root["mortar_config"]["fpp_elevations"] = {0.2, 0.4};
            root["mortar_config"]["tpp_dists"] = {100, 200};
            root["mortar_config"]["tpp_elevations"] = {0.2, 0.4};
            root["mortar_config"]["a_param"] = 0.5;
            root["mortar_config"]["b_param"] = 0.5;
        });
        require(std::abs(ballistics.mortarTrueDistance(150.0, 0.5) - 135.0) < 1e-9,
                "invalid FPP mortar curve failed to fall back to valid TPP curve");
        std::cout << "Ballistic interpolation boundaries, invalid calibration and revision updates passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

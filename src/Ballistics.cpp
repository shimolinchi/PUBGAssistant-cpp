#include "Ballistics.hpp"
#include "Config.hpp"
#include <array>
#include <limits>

namespace pubg {
namespace {
struct Curve {
    std::vector<double> x, y;
    bool valid = false;
    double sample(double distance, double fallback = 0) const {
        return valid ? Interpolator::sampleValidated(x, y, distance, fallback) : fallback;
    }
};
Curve curve(const Json& section, const char* x, const char* y) {
    try {
        Curve result{section.value(x, std::vector<double>{}), section.value(y, std::vector<double>{}), false};
        result.valid = Interpolator::validCurve(result.x, result.y);
        return result;
    } catch (const Json::exception&) { return {}; }
}
int modeIndex(int mode) { return mode == 1 || mode == 2 ? mode : 0; }
}
struct BallisticsData {
    std::uint64_t revision = 0;
    Curve rocket, vss, crossbow, mortar;
    std::array<Curve, 3> elevations, times;
    double a = 0.2, b = 0.2;
    bool mortar_parameters_valid = true;
};
Ballistics::Ballistics(Config& config) : config_(config) {}
std::shared_ptr<const BallisticsData> Ballistics::snapshot() const {
    std::lock_guard lock(mutex_);
    if (cached_ && cached_->revision == config_.revision()) return cached_;
    cached_ = config_.read([&](const Json& document) {
        auto next = std::make_shared<BallisticsData>();
        next->revision = config_.revision();
        auto section = [&](const char* key) -> const Json& {
            static const Json empty = Json::object();
            const auto found = document.find(key);
            return found != document.end() && found->is_object() ? *found : empty;
        };
        next->rocket = curve(section("rocket_config"), "calib_dists", "calib_ratios");
        next->vss = curve(section("vss_config"), "calib_dists", "calib_drops_ratio");
        next->crossbow = curve(section("crossbow_config"), "calib_dists", "calib_drops_ratio");
        const auto& throwables = section("throwables_config");
        const char* distances[] = {"calib_dists", "jump_calib_dists", "run_jump_calib_dists"};
        const char* elevations[] = {"calib_elevations_ratio", "jump_calib_elevations_ratio", "run_jump_calib_elevations_ratio"};
        const char* times[] = {"calib_times", "jump_calib_times", "run_jump_calib_times"};
        for (int i = 0; i < 3; ++i) {
            next->elevations[i] = curve(throwables, distances[i], elevations[i]);
            next->times[i] = curve(throwables, distances[i], times[i]);
        }
        const auto& mortar = section("mortar_config");
        next->mortar = curve(mortar, "fpp_dists", "fpp_elevations");
        if (!next->mortar.valid || next->mortar.x.size() < 2)
            next->mortar = curve(mortar, "tpp_dists", "tpp_elevations");
        try {
            next->a = mortar.value("a_param", 0.2); next->b = mortar.value("b_param", 0.2);
            next->mortar_parameters_valid = std::isfinite(next->a) && std::isfinite(next->b);
        } catch (const Json::exception&) { next->mortar_parameters_valid = false; }
        return next;
    });
    return cached_;
}
double Ballistics::rocketRatio(double distance) const { return snapshot()->rocket.sample(distance); }
double Ballistics::vssDropRatio(double distance) const { return snapshot()->vss.sample(distance); }
std::optional<double> Ballistics::vssDrop(double distance) const {
    const double result = snapshot()->vss.sample(distance, std::numeric_limits<double>::quiet_NaN());
    return std::isfinite(result) ? std::optional(result) : std::nullopt;
}
double Ballistics::crossbowDropRatio(double distance) const { return snapshot()->crossbow.sample(distance); }
std::optional<double> Ballistics::crossbowDrop(double distance) const {
    const double result = snapshot()->crossbow.sample(distance, std::numeric_limits<double>::quiet_NaN());
    return std::isfinite(result) ? std::optional(result) : std::nullopt;
}
double Ballistics::throwableElevationRatio(double distance, int mode) const { return snapshot()->elevations[modeIndex(mode)].sample(distance); }
double Ballistics::throwableCookTime(double distance, int mode) const { return snapshot()->times[modeIndex(mode)].sample(distance); }
std::pair<double, double> Ballistics::throwableElevationAndCook(double distance, int mode) const {
    const auto data = snapshot();
    const int idx = modeIndex(mode);
    return {data->elevations[idx].sample(distance), data->times[idx].sample(distance)};
}
double Ballistics::mortarTrueDistance(double horizontal, double elevation) const {
    if (!std::isfinite(horizontal) || !std::isfinite(elevation)) return 0;
    if (horizontal <= 0) return horizontal;
    const auto data = snapshot();
    if (!data->mortar_parameters_valid || !data->mortar.valid || data->mortar.x.size() < 2) return horizontal;
    const double flat = data->mortar.sample(horizontal, elevation);
    const double delta = elevation - flat;
    const double result = horizontal - (delta > 0 ? data->a : data->b) * delta * horizontal;
    return std::isfinite(result) ? std::max(0.0, result) : horizontal;
}
} // namespace pubg

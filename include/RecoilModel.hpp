#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pubg {
struct RecoilStringHash {
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
    [[nodiscard]] std::size_t operator()(const std::string& value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
    [[nodiscard]] std::size_t operator()(const char* value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
};
using RecoilCurve = std::vector<double>;
using RecoilCurveMap = std::unordered_map<std::string, RecoilCurve, RecoilStringHash, std::equal_to<>>;
struct WeaponRecoil {
    std::string type = "ar";
    bool auto_fire = false;
    RecoilCurve curve;
};
struct ScopeTrackerSettings {
    int black_threshold = 70;
    double min_bright_ratio = 0.35, min_gradient = 0.12, max_edge_jump = 45.0;
    int min_points = 8;
};
struct SniperBreathSettings {
    double scope_delay = 0.6, track_interval = 1.0 / 60.0, move_scale = 1.0;
    int max_step = 12, miss_limit = 3;
    double max_edge_delta = 5.0, min_confidence = 0.25;
    bool invert_y = true;
    double probe_seconds = 2.0, scope_lost_seconds = 2.0;
    int confirm_frames = 3;
    ScopeTrackerSettings edge;
};
struct RecoilSettings {
    int fire_key = 0, hip_aim_key = 0;
    double delay = 0.02, curve_step = 0.4;
    std::unordered_map<std::string, WeaponRecoil, RecoilStringHash, std::equal_to<>> weapons;
    std::unordered_map<
        std::string,
        std::unordered_map<std::string, double, RecoilStringHash, std::equal_to<>>,
        RecoilStringHash,
        std::equal_to<>> stances;
    RecoilCurveMap scopes, grips, muzzles, stocks;
    SniperBreathSettings breath;
};
[[nodiscard]] constexpr std::string_view canonicalRecoilAttachmentView(std::string_view key) noexcept {
    return key == "angled" || key == "angle" || key == "斜向握把" || key == "斜握" || key == "直角握把"
        ? std::string_view{"tilted"}
        : key;
}
inline std::string canonicalRecoilAttachment(std::string_view key) {
    return std::string(canonicalRecoilAttachmentView(key));
}
inline double sampleRecoilCurve(const RecoilCurve& curve, double elapsed, double step) noexcept {
    if (curve.empty() || !std::isfinite(elapsed) || !std::isfinite(step)) return 0.0;
    const double position = std::max(0.0, elapsed) / std::max(0.001, step);
    if (position >= static_cast<double>(curve.size() - 1)) return curve.back();
    const auto left = static_cast<std::size_t>(position);
    return curve[left] + (curve[left + 1] - curve[left]) * (position - static_cast<double>(left));
}
inline double recoilMultiplier(const RecoilCurveMap& curves, std::string_view key, double elapsed, double step) noexcept {
    const auto found = curves.find(key);
    return found == curves.end() ? 1.0 : sampleRecoilCurve(found->second, elapsed, step);
}
} // namespace pubg

#include "RecoilConfig.hpp"
#include "InputController.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace pubg {
namespace {
double finite(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("Recoil settings contain a non-finite number");
    return value;
}
const nlohmann::json& findOrEmptyObject(const nlohmann::json& parent, const char* key) {
    static const nlohmann::json kEmpty = nlohmann::json::object();
    if (!parent.is_object()) return kEmpty;
    const auto it = parent.find(key);
    return it != parent.end() ? *it : kEmpty;
}
RecoilCurve curve(const nlohmann::json& value, double fallback) {
    RecoilCurve result;
    if (value.is_array()) {
        result.reserve(value.size());
        for (const auto& point : value) result.push_back(finite(point.get<double>()));
    } else if (value.is_number()) result.push_back(finite(value.get<double>()));
    else throw std::invalid_argument("Recoil curve must be a number or number array");
    if (result.empty()) result.push_back(fallback);
    return result;
}
RecoilCurveMap curves(const nlohmann::json& values, bool canonical = false) {
    if (!values.is_object()) throw std::invalid_argument("Recoil multipliers must be an object");
    RecoilCurveMap result;
    result.reserve(values.size());
    for (auto it = values.begin(); it != values.end(); ++it) {
        const auto name = canonical ? canonicalRecoilAttachment(it.key()) : it.key();
        if (!result.contains(name) || name == it.key()) result[name] = curve(it.value(), 1.0);
    }
    return result;
}
}
RecoilSettings parseRecoilSettings(const nlohmann::json& document) {
    using Json = nlohmann::json;
    static const Json kZeroJson(0.0);
    const auto& rc_raw = findOrEmptyObject(document, "recoil_settings");
    const auto& rc = rc_raw.is_object() ? rc_raw : findOrEmptyObject(Json::object(), "");
    const auto& hotkeys_raw = findOrEmptyObject(document, "hotkeys");
    const auto& hotkeys = hotkeys_raw.is_object() ? hotkeys_raw : findOrEmptyObject(Json::object(), "");
    RecoilSettings result;
    result.fire_key = InputController::parseVirtualKey(hotkeys.value("fire_key", rc.value("fire_key", "end")));
    if (!result.fire_key) result.fire_key = VK_END;
    result.hip_aim_key = InputController::parseVirtualKey(hotkeys.value("hip_aim_key", "mouse_right"));
    if (!result.hip_aim_key) result.hip_aim_key = VK_RBUTTON;
    result.delay = finite(rc.value("recoil_delay", result.delay));
    result.curve_step = finite(rc.value("recoil_curve_step", result.curve_step));
    if (result.delay <= 0 || result.curve_step <= 0) throw std::invalid_argument("Recoil timing must be positive");
    const auto& weapons = findOrEmptyObject(rc, "weapons");
    if (!weapons.is_object()) throw std::invalid_argument("Recoil weapons must be an object");
    result.weapons.reserve(weapons.size());
    for (auto it = weapons.begin(); it != weapons.end(); ++it) {
        WeaponRecoil weapon;
        weapon.type = it.value().value("type", "ar");
        weapon.auto_fire = it.value().value("auto_fire", false);
        if (weapon.type != "sr") {
            const auto curve_it = it.value().find("recoil_curve");
            const auto base_it = curve_it == it.value().end() ? it.value().find("base") : it.value().end();
            const Json& curve_node = curve_it != it.value().end() ? *curve_it
                                   : (base_it != it.value().end() ? *base_it : kZeroJson);
            weapon.curve = curve(curve_node, 0.0);
        }
        result.weapons[it.key()] = std::move(weapon);
    }
    const auto& stances = findOrEmptyObject(rc, "stance_multipliers");
    if (!stances.is_object()) throw std::invalid_argument("Recoil stance multipliers must be an object");
    for (auto it = stances.begin(); it != stances.end(); ++it) {
        if (!it.value().is_object()) throw std::invalid_argument("Recoil stance group must be an object");
        for (auto stance = it.value().begin(); stance != it.value().end(); ++stance)
            result.stances[it.key()][stance.key()] = finite(stance.value().get<double>());
    }
    if (result.stances.empty()) result.stances = {
        {"ar", {{"stand", 1.0}, {"squat", 0.8}, {"lie", 0.6}}},
        {"smg", {{"stand", 1.0}, {"squat", 0.8}, {"lie", 0.7}}},
        {"lmg", {{"stand", 1.0}, {"squat", 0.4}, {"lie", 0.2}}},
        {"dmr", {{"stand", 1.0}, {"squat", 0.8}, {"lie", 0.6}}}};
    result.scopes = curves(findOrEmptyObject(rc, "scope_multipliers"));
    result.grips = curves(findOrEmptyObject(rc, "grip_multipliers"), true);
    result.muzzles = curves(findOrEmptyObject(rc, "muzzle_multipliers"));
    result.stocks = curves(findOrEmptyObject(rc, "stock_multipliers"));
    auto& breath = result.breath;
    const auto& sr_raw = findOrEmptyObject(rc, "sr_breath_control");
    const auto& sr = sr_raw.is_object() ? sr_raw : findOrEmptyObject(Json::object(), "");
    breath.scope_delay = finite(sr.value("scope_delay", breath.scope_delay));
    breath.track_interval = std::max(1.0 / 60.0, finite(sr.value("track_interval", breath.track_interval)));
    breath.move_scale = finite(sr.value("move_scale", breath.move_scale));
    breath.max_step = sr.value("max_step", breath.max_step);
    breath.max_edge_delta = finite(sr.value("max_edge_delta", breath.max_edge_delta));
    breath.miss_limit = sr.value("miss_limit", breath.miss_limit);
    breath.min_confidence = finite(sr.value("min_confidence", breath.min_confidence));
    breath.invert_y = sr.value("invert_y", breath.invert_y);
    breath.probe_seconds = finite(sr.value("probe_seconds", breath.probe_seconds));
    breath.scope_lost_seconds = finite(sr.value("scope_lost_seconds", breath.scope_lost_seconds));
    breath.confirm_frames = sr.value("scope_confirm_frames", breath.confirm_frames);
    const auto& edge_raw = findOrEmptyObject(sr, "edge_tracker");
    const auto& edge = edge_raw.is_object() ? edge_raw : findOrEmptyObject(Json::object(), "");
    breath.edge.black_threshold = edge.value("black_threshold", breath.edge.black_threshold);
    breath.edge.min_bright_ratio = finite(edge.value("min_bright_ratio", breath.edge.min_bright_ratio));
    breath.edge.min_gradient = finite(edge.value("min_gradient", breath.edge.min_gradient));
    breath.edge.max_edge_jump = finite(edge.value("max_edge_jump", std::max(20.0, static_cast<double>(breath.max_step) * 4.0)));
    breath.edge.min_points = edge.value("min_points", breath.edge.min_points);
    if (breath.edge.min_points < 1) throw std::invalid_argument("Scope tracker needs at least one point");
    return result;
}
} // namespace pubg

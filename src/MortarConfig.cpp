#include "MortarConfig.hpp"
#include <nlohmann/json.hpp>
#include <stdexcept>
namespace pubg {
MortarSettings parseMortarSettings(const nlohmann::json& document) {
    static const nlohmann::json kEmpty = nlohmann::json::object();
    const auto config_it = document.is_object() ? document.find("mortar_config") : document.end();
    const nlohmann::json& config = (config_it != document.end() && config_it->is_object()) ? *config_it : kEmpty;
    MortarSettings result;
    if (config.contains("auto_aim_distances") && config["auto_aim_distances"].is_array()) {
        for (const auto& value : config["auto_aim_distances"]) if (value.is_number())
            result.steps.push_back({static_cast<int>(result.steps.size()), value.get<double>()});
    }
    if (result.steps.empty() && config.contains("auto_aim_steps") && config["auto_aim_steps"].is_array())
        for (const auto& value : config["auto_aim_steps"]) if (value.is_object())
            result.steps.push_back({value.value("presses", static_cast<int>(result.steps.size())), value.value("distance", 121.0)});
    if (result.steps.empty()) {
        constexpr double defaults[] = {121,123,127,134,140,150,160,170,180,190,200,210,220,230,240};
        for (double distance : defaults) result.steps.push_back({static_cast<int>(result.steps.size()), distance});
    }
    for (const auto& step : result.steps)
        if (step.presses < 0 || !std::isfinite(step.distance) || step.distance <= 0) throw std::invalid_argument("Invalid mortar distance step");
    std::sort(result.steps.begin(), result.steps.end(), [](auto a, auto b) { return a.distance == b.distance ? a.presses < b.presses : a.distance < b.distance; });
    result.reset_hold_ms = std::max(0, config.value("auto_aim_reset_w_hold_ms", 1500));
    result.key_delay_ms = std::max(0, config.value("auto_aim_key_delay_ms", 3));
    auto& direction = result.direction;
    direction.max_ms = std::max(0, config.value("direction_auto_aim_max_ms", 1800));
    direction.step_delay_ms = std::max(1, config.value("direction_auto_aim_step_delay_ms", 2));
    direction.tolerance = config.value("direction_auto_aim_tolerance_px", 4.0);
    direction.kp = config.value("direction_auto_aim_kp", 0.045);
    direction.ki = config.value("direction_auto_aim_ki", 0.0);
    direction.kd = config.value("direction_auto_aim_kd", 0.012);
    direction.max_step = config.value("direction_auto_aim_max_step_px", 80.0);
    for (double value : {direction.tolerance, direction.kp, direction.ki, direction.kd, direction.max_step})
        if (!std::isfinite(value)) throw std::invalid_argument("Invalid mortar direction parameter");
    if (direction.tolerance < 0) throw std::invalid_argument("Mortar direction tolerance must not be negative");
    return result;
}
} // namespace pubg

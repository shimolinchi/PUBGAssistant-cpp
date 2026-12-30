#pragma once

#include "Config.hpp"
#include <algorithm>
#include <cmath>

namespace pubg {

[[nodiscard]] inline Json displaySettings(const Config& config) {
    return config.read([](const Json& root) {
        const auto ui = root.find("ui_state");
        if (ui == root.end() || !ui->is_object())
            return Json::object();
        const auto display = ui->find("display");
        return display != ui->end() && display->is_object() ? *display : Json::object();
    });
}

[[nodiscard]] inline double displayNumber(const Json& display, const char* key, double fallback) {
    const auto value = display.find(key);
    if (value == display.end() || !value->is_number())
        return fallback;
    const double number = value->get<double>();
    return std::isfinite(number) ? number : fallback;
}

[[nodiscard]] inline double displayValue(const Config& config, const char* key, double fallback) {
    return config.read([key, fallback](const Json& root) {
        const auto ui = root.find("ui_state");
        if (ui == root.end() || !ui->is_object())
            return fallback;
        const auto display = ui->find("display");
        if (display == ui->end() || !display->is_object())
            return fallback;
        return displayNumber(*display, key, fallback);
    });
}

[[nodiscard]] inline int assistTextSize(const Config& config, int fallback) {
    return static_cast<int>(std::round(std::clamp(displayValue(config, "assist_text_size", fallback), 12.0, 28.0)));
}

[[nodiscard]] inline int assistTextAlpha(const Config& config) {
    return static_cast<int>(std::round(std::clamp(displayValue(config, "assist_text_alpha", 1.0), 0.0, 1.0) * 255.0));
}

struct AssistDisplayStyle {
    double panel_scale = 1.0;
    int text_size = 16;
    int text_alpha = 255;
};

[[nodiscard]] inline AssistDisplayStyle readAssistDisplayStyle(const Config& config, int fallback_text_size) {
    return config.read([fallback_text_size](const Json& root) {
        AssistDisplayStyle out{1.0, std::clamp(fallback_text_size, 12, 28), 255};
        const auto ui = root.find("ui_state");
        if (ui == root.end() || !ui->is_object())
            return out;
        const auto d = ui->find("display");
        if (d == ui->end() || !d->is_object())
            return out;
        out.panel_scale = displayNumber(*d, "distance_panel_scale", 1.0);
        out.text_size = static_cast<int>(std::round(std::clamp(
            displayNumber(*d, "assist_text_size", static_cast<double>(fallback_text_size)), 12.0, 28.0)));
        out.text_alpha = static_cast<int>(std::round(
            std::clamp(displayNumber(*d, "assist_text_alpha", 1.0), 0.0, 1.0) * 255.0));
        return out;
    });
}

} // namespace pubg

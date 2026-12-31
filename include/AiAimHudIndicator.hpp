#pragma once

#include <array>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

namespace pubg {

enum class AiAimHudState {
    Off,
    WaitingForWeapon,
    WeaponRecognized,
};

inline constexpr const char* kAiAimHudLabel = "自瞄";
inline constexpr std::string_view kAiAimDisabledFrequencyText = "fps: 0.0";

[[nodiscard]] inline std::string aiAimRecognitionFrequencyText(bool enabled, double hertz) {
    if (!enabled || !std::isfinite(hertz) || hertz <= 0.0) {
        return std::string(kAiAimDisabledFrequencyText);
    }
    std::array<char, 64> buffer{'f', 'p', 's', ':', ' '};
    const auto [end, ec] = std::to_chars(
        buffer.data() + 5, buffer.data() + buffer.size(), hertz, std::chars_format::fixed, 1);
    if (ec != std::errc{}) {
        return std::string(kAiAimDisabledFrequencyText);
    }
    return std::string(buffer.data(), static_cast<std::size_t>(end - buffer.data()));
}

// The existing weapon detector represents no recognized weapon with an empty
// name. This indicator describes the switch and recognition, not backend health
// or whether the current weapon is supported for automatic aiming.
[[nodiscard]] constexpr AiAimHudState aiAimHudState(
    bool enabled, std::string_view recognized_weapon) noexcept {
    if (!enabled) {
        return AiAimHudState::Off;
    }
    return recognized_weapon.empty() ? AiAimHudState::WaitingForWeapon
                                     : AiAimHudState::WeaponRecognized;
}

// Keep status colors independent of the configurable map-marker palette.
[[nodiscard]] constexpr const char* aiAimHudColorHex(AiAimHudState state) noexcept {
    switch (state) {
    case AiAimHudState::WeaponRecognized:
        return "#109166";
    case AiAimHudState::WaitingForWeapon:
        return "#E3D43C";
    case AiAimHudState::Off:
    default:
        return "#E74C3C";
    }
}

} // namespace pubg

#pragma once

#include <array>
#include <string_view>

namespace pubg {

struct SpecialWeaponCapability {
    std::string_view name;
    std::string_view assistant;
    std::string_view display_name;
    bool handheld_icon;
};

// Mortar is acquired through mount confirmation, not the handheld icon matcher.
inline constexpr std::array kSpecialWeapons{
    SpecialWeaponCapability{"Rocket", "rocket", "火箭筒", true},
    SpecialWeaponCapability{"Grenade", "throwables", "投掷物", true},
    SpecialWeaponCapability{"VSS", "vss", "VSS", true},
    SpecialWeaponCapability{"Crossbow", "crossbow", "十字弩", true},
    SpecialWeaponCapability{"C4", "c4", "C4", true},
    SpecialWeaponCapability{"Mortar", "mortar", "迫击炮", false},
};

[[nodiscard]] constexpr const SpecialWeaponCapability* specialWeapon(std::string_view name) noexcept {
    for (const auto& capability : kSpecialWeapons) {
        if (capability.name == name) return &capability;
    }
    return nullptr;
}

[[nodiscard]] constexpr bool hasMinimapAssistance(std::string_view name) noexcept {
    return specialWeapon(name) != nullptr;
}

[[nodiscard]] constexpr bool isSpecialWeaponIcon(std::string_view name) noexcept {
    const auto* capability = specialWeapon(name);
    return capability && capability->handheld_icon;
}

} // namespace pubg

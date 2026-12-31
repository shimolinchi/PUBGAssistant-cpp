#pragma once
#include "WeaponCapabilities.hpp"
#include "C4Timer.hpp"
#include <array>
#include <string>
#include <string_view>
#include <unordered_map>

namespace pubg {
struct AssistantFlagHash {
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
};
using AssistantFlags = std::unordered_map<std::string, bool, AssistantFlagHash, std::equal_to<>>;
inline bool assistantEnabled(const AssistantFlags& flags, std::string_view name) {
    const auto found = flags.find(name);
    return found != flags.end() && found->second;
}
inline bool assistantAllowsWeapon(const AssistantFlags& flags, std::string_view weapon, bool mortar_mounted) {
    const auto* capability = specialWeapon(weapon);
    return capability && assistantEnabled(flags, capability->assistant) && (weapon != "Mortar" || mortar_mounted);
}
inline constexpr std::array<const char*, 4> kScopedAssistants{"mortar", "rocket", "vss", "crossbow"};
struct AssistantRoute {
    std::array<bool, 4> scoped{};
    bool throwables = false, c4 = false, marker = false;
};
inline AssistantRoute routeAssistants(bool display, bool special_display, std::string_view weapon,
                                      const AssistantFlags& flags, bool mounted, bool c4_active) {
    AssistantRoute route;
    route.marker = display && special_display;
    route.scoped = {route.marker && assistantEnabled(flags, "mortar") && mounted,
                    route.marker && assistantEnabled(flags, "rocket") && weapon == "Rocket",
                    route.marker && assistantEnabled(flags, "vss") && weapon == "VSS",
                    route.marker && assistantEnabled(flags, "crossbow") && weapon == "Crossbow"};
    route.throwables = route.marker && assistantEnabled(flags, "throwables") && weapon == "Grenade";
    route.c4 = c4Enabled(display, assistantEnabled(flags, "c4"), weapon == "C4", c4_active);
    return route;
}
} // namespace pubg

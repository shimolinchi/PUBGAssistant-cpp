#include "AssistantRouting.hpp"
#include "RecoilObservation.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Assistant routing must not depend on native services, configuration or UI
#endif
#include <iostream>
int main() {
    pubg::AssistantFlags flags{{"mortar", true},   {"rocket", true},     {"vss", true},
                               {"crossbow", true}, {"throwables", true}, {"c4", true}};
    for (const char* weapon : {"Mortar", "Rocket", "VSS", "Crossbow", "Grenade", "C4", "M416", ""}) {
        const auto off = pubg::routeAssistants(false, true, weapon, flags, true, true);
        if (off.scoped != std::array<bool, 4>{} || off.throwables || off.c4 || off.marker)
            return 1;
    }
    const auto grenade = pubg::routeAssistants(true, true, "Grenade", flags, false, false);
    if (!grenade.throwables || !grenade.marker || grenade.c4 || grenade.scoped != std::array<bool, 4>{})
        return 1;
    const auto rocket = pubg::routeAssistants(true, true, "Rocket", flags, false, false);
    if (rocket.scoped != std::array<bool, 4>{false, true, false, false} || rocket.throwables)
        return 1;
    const auto active = pubg::routeAssistants(true, false, "M416", flags, false, true);
    if (!active.c4 || active.marker || active.throwables || active.scoped != std::array<bool, 4>{})
        return 1;
    flags["c4"] = false;
    if (pubg::routeAssistants(true, false, "C4", flags, false, true).c4)
        return 1;
    if (pubg::assistantAllowsWeapon(flags, "Mortar", false) || !pubg::assistantAllowsWeapon(flags, "Mortar", true) ||
        pubg::assistantAllowsWeapon(flags, "M416", true) || pubg::assistantAllowsWeapon({}, "VSS", true))
        return 1;
    flags["vss"] = false;
    if (pubg::routeAssistants(true, true, "VSS", flags, true, false).scoped[2])
        return 1;
    std::cout << "Disabled display, scoped exclusivity, grenade, mounted mortar, missing flags and active C4 routing "
                 "passed\n";
}

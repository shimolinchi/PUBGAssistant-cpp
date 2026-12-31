#pragma once

#include "WeaponSlotInfo.hpp"

#include <map>
#include <optional>
#include <string>

namespace pubg {

// Shared host rule for choosing attachments for the currently recognized
// weapon. When both slots contain the same weapon, preserve the established
// recoil convention of preferring slot 2.
[[nodiscard]] inline std::optional<WeaponSlotInfo> recognizedEquipmentForWeapon(
    const std::map<int, WeaponSlotInfo>& equipment,
    const std::string& weapon) {
    if (weapon.empty()) {
        return std::nullopt;
    }

    const auto slot1 = equipment.find(1);
    const auto slot2 = equipment.find(2);
    const bool match1 = slot1 != equipment.end() && slot1->second.name == weapon;
    const bool match2 = slot2 != equipment.end() && slot2->second.name == weapon;
    if (match1 && match2) {
        return slot2->second;
    }
    const std::size_t known_slots =
        static_cast<std::size_t>(slot1 != equipment.end()) +
        static_cast<std::size_t>(slot2 != equipment.end());
    if (equipment.size() == known_slots) {
        if (match1) return slot1->second;
        if (match2) return slot2->second;
        return std::nullopt;
    }
    for (const auto& [_, info] : equipment) {
        if (info.name == weapon) {
            return info;
        }
    }
    return std::nullopt;
}

} // namespace pubg

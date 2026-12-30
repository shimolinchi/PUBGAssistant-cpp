#pragma once
#include "WeaponSlotInfo.hpp"
#include <cstdint>
#include <optional>
#include <string>
namespace pubg {
// One host observation owns a weapon, stance and its matching attachments.
// A delayed publisher cannot combine an old slot with a newer weapon.
struct RecoilObservation {
    std::string weapon;
    std::string stance;
    std::optional<WeaponSlotInfo> attachments;
    std::uint64_t revision = 0;
};
} // namespace pubg

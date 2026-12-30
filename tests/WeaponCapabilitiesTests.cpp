#include "Geometry.hpp"
#include "ResourcePaths.hpp"
#include "WeaponCapabilities.hpp"

#include <iostream>
#include <stdexcept>

// These public declarations must remain usable without JSON, OpenCV or Win32.
#if defined(CV_VERSION) || defined(_WINDOWS_)
#error Lightweight domain headers pulled in a platform or image dependency
#endif

int main() {
    try {
        if (!pubg::Rect{0, 0, 1, 1}.valid() || pubg::Rect{0, 0, 0, 1}.valid())
            throw std::runtime_error("invalid geometry contract");
        for (const auto& entry : pubg::kSpecialWeapons) {
            if (entry.assistant.empty() || entry.display_name.empty() ||
                !pubg::hasMinimapAssistance(entry.name))
                throw std::runtime_error("special weapon lost routing metadata");
        }
        for (const auto name : {"Rocket", "Grenade", "VSS", "Crossbow", "C4"})
            if (!pubg::isSpecialWeaponIcon(name)) throw std::runtime_error("handheld special omitted");
        if (!pubg::hasMinimapAssistance("Mortar") || pubg::isSpecialWeaponIcon("Mortar"))
            throw std::runtime_error("mortar acquisition must remain mount-based");
        for (const auto name : {"", "M416", "O12", "MK47", "RPD", "unknown"})
            if (pubg::hasMinimapAssistance(name) || pubg::isSpecialWeaponIcon(name))
                throw std::runtime_error("ordinary or unknown weapon became special");
        if (pubg::specialWeapon("Grenade")->assistant != "throwables" ||
            pubg::specialWeapon("Mortar")->assistant != "mortar")
            throw std::runtime_error("assistant setting key changed");
        std::cout << "Public geometry, header isolation and special-weapon routing passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

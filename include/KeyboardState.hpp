#pragma once
#include <array>
#include <algorithm>
#include <span>

namespace pubg {
// Win32 virtual-key values only; no platform, UI or configuration dependency.
// The caller owns synchronization. Generic modifiers stay down while either
// physical side remains held.
class KeyboardState final {
public:
    static int normalized(int key) noexcept {
        switch (key) {
        case 0xA0: case 0xA1: return 0x10;
        case 0xA2: case 0xA3: return 0x11;
        case 0xA4: case 0xA5: return 0x12;
        default: return key;
        }
    }
    bool down(int key) const noexcept { return key > 0 && key < 256 && keys_[key]; }
    void update(int key, bool pressed) noexcept {
        if (key <= 0 || key >= 256) return;
        keys_[key] = pressed;
        const int generic = normalized(key);
        if (generic >= 0x10 && generic <= 0x12) {
            const auto index = static_cast<std::size_t>(generic - 0x10);
            if (key == generic) generic_[index] = pressed;
            keys_[generic] = generic_[index] || keys_[0xA0 + index * 2] || keys_[0xA1 + index * 2];
        }
    }
    bool comboDown(int key, std::span<const int> modifiers, bool exact) const noexcept {
        if (!down(key)) return false;
        for (int modifier : modifiers) if (!down(modifier)) return false;
        if (exact) for (int modifier : {0x10, 0x11, 0x12}) {
            const bool required = normalized(key) == modifier ||
                std::any_of(modifiers.begin(), modifiers.end(), [&](int value) { return normalized(value) == modifier; });
            if (!required && down(modifier)) return false;
        }
        return true;
    }
    void reset() noexcept { keys_.fill(false); generic_.fill(false); }
private:
    std::array<bool, 256> keys_{};
    std::array<bool, 3> generic_{};
};
} // namespace pubg

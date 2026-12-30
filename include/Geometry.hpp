#pragma once

namespace pubg {

// Windows physical pixels; this value type has no platform or image dependency.
struct Rect {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool valid() const noexcept { return width > 0 && height > 0; }
    bool operator==(const Rect&) const = default;
};

} // namespace pubg

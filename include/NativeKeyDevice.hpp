#pragma once
#include "InputController.hpp"
#include "KeyOutput.hpp"
#include "PhysicalKeyQuery.hpp"

namespace pubg {
inline KeyActions nativeKeyDevice(std::function<bool(int)> physical) {
    return {InputController::isKeyDown,
            [](int key, bool down) { return InputController::trySetVirtualKey(key, down); },
            std::move(physical), {}};
}

inline KeyActions sequenceKeys(KeyActions keys, const PhysicalKeyQuery& physical, KeySource source) {
    auto down = [&physical](int key) { return physical.down(key); };
    if (!keys.is_down && !keys.send)
        return KeyOutput::actions(std::make_shared<KeyOutput>(nativeKeyDevice(down)), source);
    keys.physical_down = down;
    return keys;
}
}

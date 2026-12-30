#pragma once
#include "HotkeyManager.hpp"
#include "KeyOutput.hpp"
#include "MouseMotionDispatcher.hpp"
#include "NativeKeyDevice.hpp"

namespace pubg {
// Lifetime is owned by App. Workers stop before these devices are destroyed.
struct InputService {
    HotkeyManager physical;
    std::shared_ptr<KeyOutput> keys = std::make_shared<KeyOutput>(
        nativeKeyDevice([this](int key) { return physical.physicalKeyDown(key); }));
    std::shared_ptr<MouseMotionDispatcher> motion;

    bool scroll(int notches) const { return InputController::tryMouseWheel(notches); }
};
}

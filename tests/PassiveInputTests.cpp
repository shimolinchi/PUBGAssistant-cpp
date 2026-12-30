#ifdef PUBG_ENABLE_INPUT_CONTROL
#undef PUBG_ENABLE_INPUT_CONTROL
#endif
#define PUBG_ENABLE_INPUT_CONTROL 0
#include "InputController.hpp"
#include <iostream>
#include <stdexcept>
namespace {
int native_calls = 0;
UINT WINAPI forbiddenSend(UINT, LPINPUT, int) {
    ++native_calls;
    return 0;
}
} // namespace
#define SendInput forbiddenSend
#include "../src/InputController.cpp"
#undef SendInput
int main() {
    using pubg::InputController;
    unsigned long error = 0;
    for (int key : {VK_LBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_CONTROL, int('W'), VK_END}) {
        if (InputController::trySetVirtualKey(key, true, &error) || error != ERROR_ACCESS_DENIED)
            return 1;
        InputController::keyDown(key);
        InputController::keyUp(key);
        InputController::pressVirtualKey(key);
        InputController::releaseVirtualKey(key);
    }
    InputController::mouseLeftDown();
    InputController::mouseLeftUp();
    InputController::mouseRightDown();
    InputController::mouseRightUp();
    InputController::moveMouseRelative(10, -10);
    InputController::mouseWheel(1);
    if (InputController::tryMoveMouseRelative(1, 1, &error) || error != ERROR_ACCESS_DENIED ||
        InputController::tryMouseWheel(1, &error) || error != ERROR_ACCESS_DENIED || native_calls != 0)
        return 1;
    std::cout << "Passive mode: all keyboard, mouse, wheel and motion entry points produced zero native calls\n";
    return 0;
}

#include "InputController.hpp"
#if defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(CV_VERSION) || defined(QT_VERSION)
#error Native input contract pulled in image/config/UI dependencies
#endif
#include <algorithm>
#include <cctype>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
std::vector<INPUT> sent;
bool fail_send = false;
bool block_vk_key_scan = false;
SHORT WINAPI fakeVkKeyScanA(CHAR ch) {
    return block_vk_key_scan ? static_cast<SHORT>(-1) : ::VkKeyScanA(ch);
}
UINT WINAPI fakeSend(UINT count, LPINPUT inputs, int size) {
    if (size != sizeof(INPUT)) throw std::runtime_error("incorrect native INPUT size");
    if (fail_send) { SetLastError(ERROR_ACCESS_DENIED); return 0; }
    sent.insert(sent.end(), inputs, inputs + count);
    return count;
}
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
}
// Inspect actual Win32 event construction, without sending any system input.
#define SendInput fakeSend
#define VkKeyScanA fakeVkKeyScanA
#ifndef PUBG_INPUT_SOURCE
#define PUBG_INPUT_SOURCE "../src/InputController.cpp"
#endif
#include PUBG_INPUT_SOURCE
#undef VkKeyScanA
#undef SendInput

int main() {
    try {
        using pubg::InputController;
        InputController::pressVirtualKey(VK_MBUTTON);
        require(sent.back().type == INPUT_MOUSE && sent.back().mi.dwFlags == MOUSEEVENTF_MIDDLEDOWN,
                "middle mouse binding was emitted as a keyboard event");
        InputController::releaseVirtualKey(VK_MBUTTON);
        require(sent.back().mi.dwFlags == MOUSEEVENTF_MIDDLEUP, "middle mouse release was lost");
        InputController::pressVirtualKey(VK_XBUTTON2);
        require(sent.back().mi.dwFlags == MOUSEEVENTF_XDOWN && sent.back().mi.mouseData == XBUTTON2,
                "side mouse binding was not emitted as XBUTTON2");
        InputController::keyDown(VK_END);
        require(sent.back().type == INPUT_KEYBOARD && sent.back().ki.wVk == VK_END &&
                (sent.back().ki.dwFlags & KEYEVENTF_EXTENDEDKEY), "END did not include extended-key flag");
        InputController::keyUp(VK_END);
        require(sent.back().ki.dwFlags == (KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY), "END release flags changed");
        InputController::keyDown(VK_F8);
        require(sent.back().ki.wVk == VK_F8 && sent.back().ki.dwFlags == 0, "F8 press changed");
        InputController::moveMouseRelative(-4, 8);
        require(sent.back().type == INPUT_MOUSE && sent.back().mi.dwFlags == MOUSEEVENTF_MOVE &&
                sent.back().mi.dx == -4 && sent.back().mi.dy == 8, "relative motion changed");
        InputController::keyDown(VK_INSERT);
        require(sent.back().type == INPUT_KEYBOARD && sent.back().ki.wVk == VK_INSERT &&
                (sent.back().ki.dwFlags & KEYEVENTF_EXTENDEDKEY), "INSERT did not include extended-key flag");
        InputController::keyDown(VK_DELETE);
        require(sent.back().ki.wVk == VK_DELETE && (sent.back().ki.dwFlags & KEYEVENTF_EXTENDEDKEY),
                "DELETE did not include extended-key flag");
        InputController::keyDown(VK_PRIOR);
        require(sent.back().ki.wVk == VK_PRIOR && (sent.back().ki.dwFlags & KEYEVENTF_EXTENDEDKEY),
                "PAGEUP did not include extended-key flag");
        InputController::keyDown(VK_NEXT);
        require(sent.back().ki.wVk == VK_NEXT && (sent.back().ki.dwFlags & KEYEVENTF_EXTENDEDKEY),
                "PAGEDOWN did not include extended-key flag");
        require(InputController::parseVirtualKey("  <F8> ") == VK_F8 &&
                InputController::parseVirtualKey("Escape") == VK_ESCAPE &&
                InputController::parseVirtualKey("<backspace>") == VK_BACK &&
                InputController::parseVirtualKey("<insert>") == VK_INSERT &&
                InputController::parseVirtualKey("<delete>") == VK_DELETE &&
                InputController::parseVirtualKey("<pageup>") == VK_PRIOR &&
                InputController::parseVirtualKey("<pagedown>") == VK_NEXT &&
                InputController::parseVirtualKey("<home>") == VK_HOME &&
                InputController::parseVirtualKey("mouse_x1") == VK_XBUTTON1 &&
                InputController::parseVirtualKey("mouse_x2") == VK_XBUTTON2 &&
                InputController::parseVirtualKey("<ctrl>") == VK_CONTROL &&
                InputController::parseVirtualKey("nonsense") == 0, "key parsing/aliases changed");
#ifndef PUBG_LEGACY_INPUT
        block_vk_key_scan = true;
        require(InputController::parseVirtualKey("f") == 'F' &&
                InputController::parseVirtualKey("Q") == 'Q' &&
                InputController::parseVirtualKey("5") == '5' &&
                InputController::parseVirtualKey("<f13>") == VK_F13 &&
                InputController::parseVirtualKey("F24") == VK_F24 &&
                InputController::parseVirtualKey("F25") == 0,
                "alphanumeric or extended function-key parsing depended on active keyboard layout");
        block_vk_key_scan = false;
        unsigned long error = 0;
        fail_send = true;
        require(!InputController::trySetVirtualKey(VK_F8, true, &error) && error == ERROR_ACCESS_DENIED,
                "native key failure was hidden");
        require(!InputController::tryMoveMouseRelative(1, 1, &error) && error == ERROR_ACCESS_DENIED,
                "native motion failure was hidden");
        require(!InputController::tryMouseWheel(1, &error) && error == ERROR_ACCESS_DENIED,
                "native wheel failure was hidden");
        fail_send = false;
        const auto before = sent.size();
        require(!InputController::trySetVirtualKey(0, true, &error) && error == ERROR_INVALID_PARAMETER && sent.size() == before,
                "invalid key reached SendInput");
        InputController::mouseWheel(std::numeric_limits<int>::max());
        require(sent.back().mi.mouseData == static_cast<DWORD>(std::numeric_limits<LONG>::max()), "wheel arithmetic overflowed");
#endif
        std::cout << "Native keyboard/mouse construction, extended keys, parsing and failure reporting passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

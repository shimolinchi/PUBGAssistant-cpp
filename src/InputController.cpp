#include "InputController.hpp"
#include "BuildConfig.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <string_view>

namespace pubg {

void InputController::moveMouseRelative(int dx, int dy) {
    (void)tryMoveMouseRelative(dx, dy, nullptr);
}

bool InputController::tryMoveMouseRelative(int dx, int dy, unsigned long* error_code) noexcept {
#if !PUBG_ENABLE_INPUT_CONTROL
    (void)dx; (void)dy;
    if (error_code) *error_code = 5; // ERROR_ACCESS_DENIED
    return false;
#else
#ifdef _WIN32
    if (error_code) {
        *error_code = ERROR_SUCCESS;
    }
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SetLastError(ERROR_SUCCESS);
    if (SendInput(1, &input, sizeof(INPUT)) != 1) {
        unsigned long error = GetLastError();
        if (error == ERROR_SUCCESS) {
            error = ERROR_GEN_FAILURE;
        }
        if (error_code) {
            *error_code = error;
        }
        return false;
    }
    return true;
#else
    (void)dx;
    (void)dy;
    if (error_code) {
        *error_code = 0;
    }
    return true;
#endif
#endif
}

bool InputController::trySetVirtualKey(int vk, bool down, unsigned long* error_code) noexcept {
    if (error_code) *error_code = 0;
    if (vk <= 0 || vk > 255) {
        if (error_code) *error_code = 87; // ERROR_INVALID_PARAMETER
        return false;
    }
#if !PUBG_ENABLE_INPUT_CONTROL
    (void)down;
    if (error_code) *error_code = 5;
    return false;
#else
#ifdef _WIN32
    INPUT input{};
    switch (vk) {
    case VK_LBUTTON: input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    case VK_RBUTTON: input.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
    case VK_MBUTTON: input.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
    case VK_XBUTTON1: case VK_XBUTTON2:
        input.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        input.mi.mouseData = vk == VK_XBUTTON1 ? XBUTTON1 : XBUTTON2;
        break;
    default:
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = static_cast<WORD>(vk);
        input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
        switch (vk) {
        case VK_RCONTROL: case VK_RMENU: case VK_INSERT: case VK_DELETE:
        case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
        case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        case VK_DIVIDE: case VK_NUMLOCK:
            input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        }
    }
    // INPUT_MOUSE is zero, so the zero-initialized mouse events need no type change.
    SetLastError(ERROR_SUCCESS);
    if (SendInput(1, &input, sizeof(input)) == 1) return true;
    if (error_code) {
        *error_code = GetLastError();
        if (*error_code == ERROR_SUCCESS) *error_code = ERROR_GEN_FAILURE;
    }
    return false;
#else
    (void)down;
    return true;
#endif
#endif
}

void InputController::keyDown(int vk) { (void)trySetVirtualKey(vk, true); }
void InputController::keyUp(int vk) { (void)trySetVirtualKey(vk, false); }
void InputController::mouseLeftDown() { keyDown(VK_LBUTTON); }
void InputController::mouseLeftUp() { keyUp(VK_LBUTTON); }
void InputController::mouseRightDown() { keyDown(VK_RBUTTON); }
void InputController::mouseRightUp() { keyUp(VK_RBUTTON); }
void InputController::pressVirtualKey(int vk) { keyDown(vk); }
void InputController::releaseVirtualKey(int vk) { keyUp(vk); }

void InputController::mouseWheel(int notches) {
    (void)tryMouseWheel(notches);
}
bool InputController::tryMouseWheel(int notches, unsigned long* error_code) noexcept {
    if (error_code) *error_code = 0;
#if !PUBG_ENABLE_INPUT_CONTROL
    (void)notches;
    if (error_code) *error_code = 5;
    return false;
#else
#ifdef _WIN32
    if (notches == 0) {
        return true;
    }
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.mouseData = static_cast<DWORD>(static_cast<LONG>(std::clamp<long long>(static_cast<long long>(notches) * WHEEL_DELTA,
        std::numeric_limits<LONG>::min(), std::numeric_limits<LONG>::max())));
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    SetLastError(ERROR_SUCCESS);
    if (SendInput(1, &input, sizeof(INPUT)) == 1) return true;
    if (error_code) {
        *error_code = GetLastError();
        if (*error_code == ERROR_SUCCESS) *error_code = ERROR_GEN_FAILURE;
    }
    return false;
#else
    (void)notches;
    return true;
#endif
#endif
}

bool InputController::isKeyDown(int vk) {
#ifdef _WIN32
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    (void)vk;
    return false;
#endif
}

bool InputController::isLeftMouseDown() {
#ifdef _WIN32
    return isKeyDown(VK_LBUTTON);
#else
    return false;
#endif
}

std::pair<int, int> InputController::cursorPosition() {
#ifdef _WIN32
    POINT pt{};
    if (GetCursorPos(&pt)) {
        return {static_cast<int>(pt.x), static_cast<int>(pt.y)};
    }
#endif
    return {0, 0};
}

std::optional<bool> InputController::cursorVisibility() noexcept {
#ifdef _WIN32
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetCursorInfo(&info)) {
        return std::nullopt;
    }
    return (info.flags & CURSOR_SHOWING) != 0;
#else
    return std::nullopt;
#endif
}

int InputController::parseVirtualKey(const std::string& key) {
    std::array<char, 32> buf{};
    std::size_t len = 0;
    for (char c : key) {
        if (c != '<' && c != '>' && !std::isspace(static_cast<unsigned char>(c))) {
            if (len >= buf.size()) {
                return 0;
            }
            buf[len++] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    const std::string_view k(buf.data(), len);
    if (k.empty()) return 0;
    if (k.size() == 1) {
        if (k[0] >= 'a' && k[0] <= 'z') return static_cast<int>('A' + (k[0] - 'a'));
        if (k[0] >= '0' && k[0] <= '9') return static_cast<int>(k[0]);
    #ifdef _WIN32
        const SHORT vk = VkKeyScanA(k[0]);
        return vk == -1 ? 0 : (vk & 0xff);
    #else
        return 0;
    #endif
    }
    if (k[0] == 'f' && k.size() <= 3) {
        int fn = 0;
        bool all_digits = true;
        for (std::size_t i = 1; i < k.size(); ++i) {
            if (k[i] < '0' || k[i] > '9') {
                all_digits = false;
                break;
            }
            fn = fn * 10 + (k[i] - '0');
        }
        if (all_digits && fn >= 1 && fn <= 24) {
            return VK_F1 + (fn - 1);
        }
    }
    if (k == "esc" || k == "escape") return 0x1B;
    if (k == "backspace") return 0x08;
    if (k == "insert" || k == "ins") return 0x2D;
    if (k == "pageup" || k == "pgup") return 0x21;
    if (k == "pagedown" || k == "pgdn") return 0x22;
    if (k == "mouse_x1" || k == "xbutton1") return 0x05;
    if (k == "mouse_x2" || k == "xbutton2") return 0x06;
    if (k == "end") return VK_END;
    if (k == "delete" || k == "del") return VK_DELETE;
    if (k == "home") return VK_HOME;
    if (k == "tab") return VK_TAB;
    if (k == "enter" || k == "return") return VK_RETURN;
    if (k == "space") return VK_SPACE;
    if (k == "alt" || k == "alt_l" || k == "alt_r" || k == "menu") return VK_MENU;
    if (k == "ctrl" || k == "control" || k == "ctrl_l" || k == "ctrl_r") return VK_CONTROL;
    if (k == "shift" || k == "shift_l" || k == "shift_r") return VK_SHIFT;
    if (k == "left") return VK_LEFT;
    if (k == "up") return VK_UP;
    if (k == "right") return VK_RIGHT;
    if (k == "down") return VK_DOWN;
    if (k == "mouse_left" || k == "lbutton") return VK_LBUTTON;
    if (k == "mouse_right" || k == "rbutton") return VK_RBUTTON;
    if (k == "mouse_middle" || k == "mbutton") return VK_MBUTTON;
    return 0;
}

} // namespace pubg

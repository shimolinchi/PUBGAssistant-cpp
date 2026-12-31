#include "HotkeyManager.hpp"
#include <condition_variable>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {
std::atomic<HOOKPROC> installed_hook{nullptr};
std::atomic<HOOKPROC> installed_mouse_hook{nullptr};
std::atomic_bool simulated_foreground{false};
std::atomic_int process_queries{0};
HHOOK WINAPI fakeSetHook(int type, HOOKPROC callback, HINSTANCE, DWORD) {
    if (type == WH_MOUSE_LL) { installed_mouse_hook = callback; return reinterpret_cast<HHOOK>(2); }
    installed_hook = callback; return reinterpret_cast<HHOOK>(1);
}
BOOL WINAPI fakeUnhook(HHOOK hook) {
    if (hook == reinterpret_cast<HHOOK>(2)) installed_mouse_hook = nullptr;
    else installed_hook = nullptr;
    return TRUE;
}
HWND WINAPI fakeForeground() { return simulated_foreground ? reinterpret_cast<HWND>(99) : nullptr; }
DWORD WINAPI fakeWindowProcess(HWND, LPDWORD pid) { *pid = 99999; return 1; }
HANDLE WINAPI fakeOpenProcess(DWORD, BOOL, DWORD) { ++process_queries; return reinterpret_cast<HANDLE>(1234); }
BOOL WINAPI fakeClose(HANDLE) { return TRUE; }
BOOL WINAPI fakeProcessName(HANDLE, DWORD, LPWSTR output, PDWORD size) {
    const std::wstring path = L"C:\\Game\\TslGame.exe";
    if (*size <= path.size()) return FALSE;
    std::copy(path.begin(), path.end(), output); *size = static_cast<DWORD>(path.size());
    return TRUE;
}
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
template<class Predicate> bool wait(Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!predicate() && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return predicate();
}
void event(int key, bool down, bool injected = false) {
    auto hook = installed_hook.load();
    require(hook != nullptr, "hook not initialized");
    KBDLLHOOKSTRUCT input{};
    input.vkCode = key;
    if (injected) input.flags = LLKHF_INJECTED;
    hook(HC_ACTION, down ? WM_KEYDOWN : WM_KEYUP, reinterpret_cast<LPARAM>(&input));
}
void mouseEvent(UINT message, bool injected = false, int side = 0) {
    const auto hook = installed_mouse_hook.load();
    require(hook != nullptr, "mouse hook not initialized");
    MSLLHOOKSTRUCT event{};
    event.flags = injected ? LLMHF_INJECTED : 0;
    event.mouseData = static_cast<DWORD>(side) << 16;
    hook(HC_ACTION, message, reinterpret_cast<LPARAM>(&event));
}
}
namespace pubg {
bool InputController::isKeyDown(int) { return false; }
}
// Exercise the real event/queue/lifecycle implementation without installing a
// system hook, observing user keys or sending any input to Windows.
#define SetWindowsHookExW fakeSetHook
#define UnhookWindowsHookEx fakeUnhook
#define GetForegroundWindow fakeForeground
#define GetWindowThreadProcessId fakeWindowProcess
#define OpenProcess fakeOpenProcess
#define CloseHandle fakeClose
#define QueryFullProcessImageNameW fakeProcessName
#include "../src/HotkeyManager.cpp"
#undef SetWindowsHookExW
#undef UnhookWindowsHookEx
#undef GetForegroundWindow
#undef GetWindowThreadProcessId
#undef OpenProcess
#undef CloseHandle
#undef QueryFullProcessImageNameW

int main(int argc, char** argv) {
    try {
        pubg::HotkeyManager manager;
        std::atomic_int triggered{0};
        std::atomic<std::chrono::steady_clock::rep> callback_time{0};
        std::atomic_bool control{false};
        manager.addHotkey("combo", {{VK_CONTROL}, 'M'}, [&] {
            callback_time = std::chrono::steady_clock::now().time_since_epoch().count();
            ++triggered;
        });
        manager.addStateWatcher("ctrl", VK_CONTROL, [&](bool down) { control = down; });
        manager.start();
        require(wait([] { return installed_hook.load() != nullptr; }), "hook worker failed to start");
        if (argc == 2 && std::string(argv[1]) == "--benchmark") {
            std::vector<double> event_times, callback_times;
            for (int sample = 0; sample < 12; ++sample) {
                const auto begin = std::chrono::steady_clock::now();
                for (int i = 0; i < 5000; ++i) { event('V', true); event('V', false); }
                const double millis = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                if (sample >= 2) event_times.push_back(millis);
            }
            event(VK_LCONTROL, true);
            for (int sample = 0; sample < 24; ++sample) {
                const int before = triggered;
                const auto begin = std::chrono::steady_clock::now();
                event('M', true); event('M', false);
                require(wait([&] { return triggered > before; }), "benchmark callback was lost");
                if (sample >= 4) callback_times.push_back(std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::duration(callback_time.load()) - begin.time_since_epoch()).count());
            }
            std::sort(event_times.begin(), event_times.end());
            std::sort(callback_times.begin(), callback_times.end());
            std::cout << "10000_events_p50_ms=" << event_times[5] << " callback_p50_ms=" << callback_times[10]
                << " callback_p95_ms=" << callback_times[18] << '\n';
            manager.stop();
            return 0;
        }
        event(VK_LCONTROL, true);
        require(wait([&] { return control.load(); }), "control press was lost");
        event(VK_RCONTROL, true);
        event(VK_LCONTROL, false);
        require(manager.physicalKeyDown(VK_CONTROL), "releasing left Ctrl cleared still-held right Ctrl");
        event('M', true); event('M', true); event('M', false);
        require(wait([&] { return triggered == 1; }), "Ctrl+M was lost or repeated");
        event(VK_RCONTROL, false);
        require(wait([&] { return !control.load(); }), "last modifier release was lost");
        event('M', true, true);
        require(!manager.physicalKeyDown('M'), "injected input changed physical state");
        // Stop while a physical key is held, then re-press after restart.
        event(VK_LCONTROL, true); event('M', true);
        require(wait([&] { return triggered == 2; }), "second combination press was lost");
        manager.stop(); manager.start();
        require(wait([] { return installed_hook.load() != nullptr; }), "restart failed");
        event(VK_LCONTROL, true); event('M', true); event('M', false); event(VK_LCONTROL, false);
        require(wait([&] { return triggered == 3; }), "held hotkey cache survived restart");
        require(manager.physicalTrackingReady(), "installed physical hooks not ready");
        std::atomic_bool right_down{false};
        manager.addStateWatcher("physical-right", VK_RBUTTON, [&](bool down) { right_down = down; });
        require(wait([] { return installed_mouse_hook.load() != nullptr; }), "mouse hook was not installed");
        std::atomic_int rapid_edges{0};
        std::atomic_bool wrong_order{false};
        manager.addStateWatcher("short-click", VK_LBUTTON, [&](bool down) {
            if (down != (rapid_edges.load() % 2 == 0)) wrong_order = true;
            ++rapid_edges;
        });
        for (int i = 0; i < 20; ++i) {
            mouseEvent(WM_LBUTTONDOWN);
            mouseEvent(WM_LBUTTONUP);
        }
        require(wait([&] { return rapid_edges == 40; }) && !wrong_order, "short mouse edges lost or reordered");
        mouseEvent(WM_RBUTTONDOWN, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        require(!manager.physicalKeyDown(VK_RBUTTON) && !right_down, "injected mouse opened physical aim state");
        mouseEvent(WM_RBUTTONDOWN);
        require(wait([&] { return right_down.load(); }) && manager.physicalKeyDown(VK_RBUTTON), "physical right button lost");
        mouseEvent(WM_RBUTTONUP, true);
        require(manager.physicalKeyDown(VK_RBUTTON), "injected release cleared player's right button");
        mouseEvent(WM_RBUTTONUP);
        require(wait([&] { return !right_down.load(); }), "physical right release lost");
        for (int side : {XBUTTON1, XBUTTON2}) {
            mouseEvent(WM_XBUTTONDOWN, false, side);
            const int key = side == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
            require(manager.physicalKeyDown(key), "physical side mouse lost");
            mouseEvent(WM_XBUTTONUP, false, side);
            require(!manager.physicalKeyDown(key), "side mouse release stuck");
        }
        // High-rate WM_MOUSEMOVE / WM_MOUSEWHEEL fast path + concurrent lock-free physicalKeyDown reads.
        mouseEvent(WM_RBUTTONDOWN);
        for (int i = 0; i < 1000; ++i) {
            mouseEvent(WM_MOUSEMOVE);
            mouseEvent(WM_MOUSEWHEEL);
        }
        require(manager.physicalKeyDown(VK_RBUTTON), "mouse move/wheel perturbed held right button");
        std::atomic_bool stop_readers{false};
        std::thread reader([&] {
            while (!stop_readers.load(std::memory_order_relaxed)) {
                (void)manager.physicalKeyDown(VK_RBUTTON);
                (void)manager.physicalKeyDown(VK_CONTROL);
                (void)manager.physicalKeyDown(-1);
                (void)manager.physicalKeyDown(300);
            }
        });
        for (int i = 0; i < 200; ++i) {
            event(VK_LCONTROL, true);
            event(VK_LCONTROL, false);
        }
        stop_readers.store(true, std::memory_order_relaxed);
        reader.join();
        mouseEvent(WM_RBUTTONUP);
        require(wait([&] { return !right_down.load(); }) && !manager.physicalKeyDown(VK_RBUTTON),
                "post-stress right release lost");
        // Modifiers changing while M is held must never synthesize a new main-key edge.
        event('M', true); event(VK_LCONTROL, true); event('M', true); event(VK_LCONTROL, false); event('M', false);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        require(triggered == 3, "modifier/repeat event retriggered held main key");
        for (const auto pair : {std::pair{VK_LSHIFT, VK_RSHIFT}, std::pair{VK_LMENU, VK_RMENU}}) {
            event(pair.first, true); event(pair.second, true); event(pair.first, false);
            require(manager.physicalKeyDown(pubg::KeyboardState::normalized(pair.first)), "one modifier side cleared the other");
            event(pair.second, false);
            require(!manager.physicalKeyDown(pubg::KeyboardState::normalized(pair.first)), "last modifier release stuck");
        }
        std::atomic_int survived{0};
        manager.addHotkey("throws", 'Z', [] { throw std::runtime_error("injected hotkey callback failure"); });
        manager.addHotkey("after-error", 'Z', [&] { ++survived; });
        event('Z', true); event('Z', false);
        require(wait([&] { return survived == 1; }), "one callback exception killed later callbacks");
        mouseEvent(WM_RBUTTONDOWN);
        manager.stop();
        require(manager.physicalKeyDown(VK_RBUTTON), "stop erased the action cleanup ownership snapshot");
        require(!manager.physicalTrackingReady(), "stopped hooks still authorized active input");
        simulated_foreground = true;
        manager.setPassthroughProcess("TslGame.exe");
        require(manager.isGameForeground() && manager.isGameForeground() && process_queries == 1,
                "foreground identity cache missed or mismatched game");
        manager.start();
        require(wait([] { return installed_hook.load() != nullptr; }), "function-key passthrough setup failed");
        {
            KBDLLHOOKSTRUCT f8{};
            f8.vkCode = VK_F8;
            const auto hook = installed_hook.load();
            require(hook(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&f8)) == 0,
                    "F8 was swallowed while configured game was foreground");
            require(hook(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&f8)) == 0,
                    "F8 auto-repeat was swallowed while configured game was foreground");
            require(hook(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&f8)) == 0,
                    "F8 release was swallowed while configured game was foreground");
            require(process_queries == 1, "function-key event missed foreground process cache");
        }
        manager.setPassthroughProcess("AnotherGame.exe");
        require(!manager.isGameForeground() && process_queries == 2, "same-window cache ignored process configuration update");
        {
            KBDLLHOOKSTRUCT f8{};
            f8.vkCode = VK_F8;
            const auto hook = installed_hook.load();
            require(hook(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&f8)) == 1,
                    "F8 was not intercepted when another process was foreground");
            require(hook(HC_ACTION, WM_KEYDOWN, reinterpret_cast<LPARAM>(&f8)) == 1,
                    "F8 auto-repeat was not intercepted when another process was foreground");
            require(hook(HC_ACTION, WM_KEYUP, reinterpret_cast<LPARAM>(&f8)) == 1,
                    "F8 release was not intercepted when another process was foreground");
            require(process_queries == 2, "intercepted function-key repeat re-queried foreground process");
        }
        manager.stop();
        simulated_foreground = false;
        // A callback may request stop; a host subsequently joins and restarts.
        manager.addHotkey("stop", 'X', [&] { manager.stop(); });
        manager.start();
        require(wait([] { return installed_hook.load() != nullptr; }), "callback stop setup failed");
        event('X', true);
        require(wait([&] { return !manager.isRunning(); }), "callback could not request stop");
        manager.stop();
        for (int i = 0; i < 100; ++i) { manager.start(); manager.stop(); }
        std::thread one([&] { for (int i = 0; i < 20; ++i) { manager.start(); manager.stop(); } });
        std::thread two([&] { for (int i = 0; i < 20; ++i) { manager.start(); manager.stop(); } });
        one.join(); two.join(); manager.stop();
        std::cout << "Modifier ownership, restart caches, injection filtering, callback stop and 100 immediate stop cycles passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

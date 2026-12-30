#include "App.hpp"
#if defined(QT_VERSION)
#error App declarations must not pull Qt UI headers into host consumers
#endif
#include "ScopeExit.hpp"
#include <QApplication>
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
std::atomic_int down_events{0};
UINT WINAPI fakeSend(UINT count, LPINPUT events, int) {
    for (UINT i = 0; i < count; ++i)
        if (events[i].type == INPUT_KEYBOARD && !(events[i].ki.dwFlags & KEYEVENTF_KEYUP))
            ++down_events;
    return count;
}
SHORT WINAPI fakeKey(int) {
    return 0;
}
BOOL WINAPI fakeCursor(PCURSORINFO info) {
    info->flags = CURSOR_SHOWING;
    return TRUE;
}
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
} // namespace
// Override every native output entry through the real InputController code.
// No global hooks are started, no game/desktop frames are captured and no
// keyboard/mouse events are sent. Application wiring and native overlays are real.
#define SendInput fakeSend
#define GetAsyncKeyState fakeKey
#define GetCursorInfo fakeCursor
#include "../src/InputController.cpp"
#undef SendInput
#undef GetAsyncKeyState
#undef GetCursorInfo

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    try {
        auto parent = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (parent.filename().empty())
            parent = parent.parent_path();
        const auto root =
            parent / ("pubg-app-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(root.parent_path() == parent, "invalid application fixture root");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        auto seed = [&](bool fail_late) {
            pubg::Json doc = {{"ui_state", {{"switches", fail_late ? pubg::Json("bad") : pubg::Json::object()}}}};
            std::ofstream(root / "config/config.json") << doc.dump();
        };
        auto normal = [&] {
            seed(false);
            pubg::App app{pubg::ResourcePaths(root)};
            app.setWeaponDetectionEnabled(false);
            app.setDisplayEnabled(false);
            app.setRecoilEnabled(false);
            app.setAiAimEnabled(false);
            app.setAssistantEnabled("mortar", false);
            app.prepareForUiClose();
            app.shutdown();
            app.shutdown();
        };
        auto failing = [&] {
            seed(true);
            bool rejected = false;
            try {
                pubg::App app{pubg::ResourcePaths(root)};
            } catch (const std::exception&) {
                rejected = true;
            }
            require(rejected, "late invalid settings did not exercise constructor unwinding");
        };
        // Warm every measured path, including the first Qt event drain. The
        // initial one-constructor warmup left 28 first-drain handles unaccounted
        // for; the failure log showed them stable through all subsequent rounds.
        normal();
        failing();
        QApplication::processEvents();
        const DWORD gdi_before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        DWORD handles_before = 0;
        GetProcessHandleCount(GetCurrentProcess(), &handles_before);
        for (int round = 0; round < 10; ++round) {
            normal();
            failing();
            QApplication::processEvents();
            DWORD round_handles = 0;
            GetProcessHandleCount(GetCurrentProcess(), &round_handles);
            std::cout << "round=" << round << "; GDI=" << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)
                      << "; handles=" << round_handles << '\n';
        }
        DWORD handles_after = 0;
        GetProcessHandleCount(GetCurrentProcess(), &handles_after);
        const DWORD gdi_after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        std::cout << "resource baseline GDI=" << gdi_before << "; handles=" << handles_before
                  << "; final GDI=" << gdi_after << "; handles=" << handles_after << '\n';
        require(gdi_after <= gdi_before + 4 && handles_after <= handles_before + 8,
                "application normal/failing construction leaked native resources or worker handles");
        require(down_events == 0, "disabled/blocked application attempted a keyboard press");
        std::cout << "10 real App lifecycles + 10 late constructor failures; GDI=" << gdi_before << "->" << gdi_after
                  << "; handles=" << handles_before << "->" << handles_after << "; key-down=0\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

#include "OverlayCommand.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Overlay commands must not depend on the platform, configuration or UI
#endif
#include "OverlayWindow.hpp"
#include "ScopeExit.hpp"
#include "ScreenCapture.hpp"

#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
namespace {

constexpr UINT kForeignMessage = WM_APP + 0x651;
int foreign_message_count = 0;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

LRESULT CALLBACK foreignWindowProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    if (message == kForeignMessage) {
        ++foreign_message_count;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

void dispatchForeignMessage(HWND foreign) {
    MSG message{};
    require(PeekMessageW(&message, foreign, kForeignMessage, kForeignMessage, PM_REMOVE) != FALSE,
            "foreign message was unexpectedly removed from the owner-thread queue");
    DispatchMessageW(&message);
}

void testPumpIsRestrictedToOverlayWindow() {
    const wchar_t* class_name = L"PUBGAssistantOverlayMessageIsolationTest";
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = foreignWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = class_name;
    require(RegisterClassW(&window_class) != 0, "failed to register foreign test window class");
    auto unregister_class =
        pubg::ScopeExit([&]() noexcept { UnregisterClassW(class_name, GetModuleHandleW(nullptr)); });

    HWND foreign = CreateWindowExW(0, class_name, L"foreign", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
    require(foreign != nullptr, "failed to create foreign test window");
    auto destroy_foreign = pubg::ScopeExit([&]() noexcept {
        if (IsWindow(foreign)) {
            DestroyWindow(foreign);
        }
    });

    pubg::OverlayWindow overlay;
    require(overlay.createAt(L"overlay-message-test", 0, 0, 16, 16, true, false),
            "failed to create overlay test window");
    overlay.show(false);

    foreign_message_count = 0;
    require(PostMessageW(foreign, kForeignMessage, 0, 0) != FALSE, "failed to post foreign test message");
    overlay.pumpMessages();
    require(foreign_message_count == 0, "overlay pump dispatched another window's callback");
    dispatchForeignMessage(foreign);
    require(foreign_message_count == 1, "foreign message did not dispatch through its own pump");

    overlay.close();
    require(PostMessageW(foreign, kForeignMessage, 0, 0) != FALSE,
            "failed to post foreign message after overlay close");
    overlay.pumpMessages();
    require(foreign_message_count == 1, "closed overlay pump dispatched the owner thread queue");
    dispatchForeignMessage(foreign);
    require(foreign_message_count == 2, "foreign message after overlay close was not preserved");
}

void testLayeredDrawingAndWorkerPublication() {
    pubg::OverlayWindow overlay;
    require(!overlay.createAt(L"invalid-overlay", 0, 0, 0, 32), "zero width was accepted");
    require(overlay.createAt(L"overlay-native-fixture", 0, 0, 64, 64, true, false), "native fixture failed");
    overlay.pumpMessages();
    const HWND hwnd = FindWindowW(L"PUBGAssistant-cppOverlay", L"overlay-native-fixture");
    require(hwnd != nullptr, "fixture handle unavailable");
    require((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0,
            "overlay window must carry WS_EX_NOACTIVATE so HUD toggles never steal game focus");
    require(SendMessageW(hwnd, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE,
            "overlay window must reject mouse activation");
    std::thread visibility_worker([&] {
        overlay.show(false);
        overlay.show(false);
    });
    visibility_worker.join();
    overlay.pumpMessages();
    require(IsWindowVisible(hwnd) == FALSE, "worker show(false) did not hide overlay");
    std::thread restore_worker([&] {
        overlay.show(true);
        overlay.show(true);
    });
    restore_worker.join();
    overlay.pumpMessages();
    require(IsWindowVisible(hwnd) != FALSE, "worker show(true) did not restore overlay");
    pubg::OverlayCommand rectangle{pubg::OverlayCommand::Type::Rect, 0, 0, 64, 64, 0, "", {0, 0, 255}, 0};
    overlay.setCommands({rectangle});
    GdiFlush();
    pubg::ScreenCapture capture;
    auto image = capture.grabBgr({0, 0, 64, 64});
    require(!image.empty() && image.at<cv::Vec3b>(32, 32) == cv::Vec3b(0, 0, 255),
            "alpha renderer did not draw the fixture's red rectangle");

    std::thread producer([&] {
        for (int i = 0; i < 12000; ++i) {
            rectangle.bgr = {255, 0, 0};
            overlay.setCommands({rectangle});
        }
    });
    producer.join();
    MSG queued{};
    MSG render_message{};
    int pending = 0;
    while (PeekMessageW(&queued, hwnd, WM_APP + 0x431, WM_APP + 0x431, PM_REMOVE)) {
        render_message = queued;
        ++pending;
    }
    require(pending == 1, "worker publications flooded or lost the render message");
    // Dispatch the coalesced message, then capture only this fixture's pixels.
    DispatchMessageW(&render_message);
    overlay.pumpMessages();
    GdiFlush();
    image = capture.grabBgr({0, 0, 64, 64});
    require(image.at<cv::Vec3b>(32, 32) == cv::Vec3b(255, 0, 0), "latest worker frame was not drawn");
    overlay.show(false);
    overlay.close();
    overlay.setCommands({rectangle});
    require(!overlay.created(), "late publication recreated a closed overlay");
}

void testNativeResourceLifetime() {
    const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int round = 0; round < 100; ++round) {
        pubg::OverlayWindow overlay;
        require(overlay.createAt(L"overlay-resource-fixture", 0, 0, 32, 32, true, false), "resource fixture failed");
        overlay.show(false);
        std::vector<pubg::OverlayCommand> commands;
        for (const auto type : {pubg::OverlayCommand::Type::Line, pubg::OverlayCommand::Type::Rect,
                                pubg::OverlayCommand::Type::RoundedRect, pubg::OverlayCommand::Type::Circle,
                                pubg::OverlayCommand::Type::Text, pubg::OverlayCommand::Type::TextCenter})
            commands.push_back({type, 5, 5, 25, 25, 3, "A", {255, 255, 255}, 2, 13.25, 128});
        auto invalid = commands.front();
        invalid.bgr[0] = std::numeric_limits<double>::quiet_NaN();
        commands.push_back(invalid);
        const auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i)
            overlay.setCommands(commands);
        if (round == 0)
            std::cout << "20 cached surface renders ms="
                      << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count()
                      << '\n';
        overlay.pumpMessages();
        overlay.clear();
        overlay.close();
        require(!overlay.created(), "native close retained a handle");
    }
    const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    require(after <= before + 4, "overlay drawing or recreation leaked GDI resources");
    std::cout << "100 native lifetimes, 2000 renders: GDI " << before << " -> " << after << '\n';
}

} // namespace
#endif

int main() {
#ifdef _WIN32
    try {
        testPumpIsRestrictedToOverlayWindow();
        testLayeredDrawingAndWorkerPublication();
        testNativeResourceLifetime();
        std::cout << "OverlayWindow message tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "OverlayWindow message tests failed: " << error.what() << '\n';
        return 1;
    }
#else
    std::cout << "OverlayWindow message tests skipped outside Windows\n";
    return 0;
#endif
}

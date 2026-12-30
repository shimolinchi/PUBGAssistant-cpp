#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
namespace {
int contract_violations = 0;
int checkedGetDIBits(HDC dc, HBITMAP bitmap, UINT start, UINT lines, LPVOID bits,
                    LPBITMAPINFO info, UINT usage) {
    if (GetCurrentObject(dc, OBJ_BITMAP) == bitmap) {
        ++contract_violations;
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return GetDIBits(dc, bitmap, start, lines, bits, info, usage);
}
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
LRESULT CALLBACK paintFixture(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        const COLORREF colors[] = {RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255)};
        for (int i = 0; i < 3; ++i) {
            HBRUSH brush = CreateSolidBrush(colors[i]);
            RECT stripe{i * 32, 0, (i + 1) * 32, 48};
            FillRect(dc, &stripe, brush);
            DeleteObject(brush);
        }
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
}

// Instrument the actual implementation only at the Win32 API boundary, enforcing
// the documented bitmap-selection precondition before calling the real API.
#define GetDIBits checkedGetDIBits
#include "../src/ScreenCapture.cpp"
#undef GetDIBits

int main() {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW type{};
        type.lpfnWndProc = paintFixture;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"PubgCaptureRegressionFixture";
        require(RegisterClassW(&type) != 0, "native capture fixture registration failed");
        const int x = GetSystemMetrics(SM_XVIRTUALSCREEN) + 64;
        const int y = GetSystemMetrics(SM_YVIRTUALSCREEN) + 64;
        HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            type.lpszClassName, L"", WS_POPUP, x, y, 96, 48, nullptr, nullptr, type.hInstance, nullptr);
        require(window != nullptr, "native capture fixture creation failed");
        const pubg::ScopeExit close([&]() noexcept { DestroyWindow(window); });
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateWindow(window);
        GdiFlush();
        Sleep(80);
        pubg::ScreenCapture capture;
        pubg::IFrameCapture& source = capture;
        require(source.grabBgr({0, 0, 0, 1}).empty(), "invalid capture geometry was accepted");
        const pubg::Rect rect{x, y, 96, 48};
        const auto image = capture.grabBgr(rect);
        require(contract_violations == 0, "GetDIBits received a bitmap still selected in a DC");
        require(!image.empty() && image.cols == 96 && image.rows == 48 && image.type() == CV_8UC3,
            "native capture did not return the expected BGR image");
        require(image.at<cv::Vec3b>(20, 16) == cv::Vec3b(0, 0, 255) &&
                image.at<cv::Vec3b>(20, 48) == cv::Vec3b(0, 255, 0) &&
                image.at<cv::Vec3b>(20, 80) == cv::Vec3b(255, 0, 0),
            "native capture colors/coordinates are wrong or interactive desktop is unavailable");
        // Sub-ROI capture on a larger cached DIB must return exact dimensions & colors without reallocating GDI handles.
        const auto sub_image = capture.grabBgr({x + 32, y + 8, 32, 24});
        require(!sub_image.empty() && sub_image.cols == 32 && sub_image.rows == 24 &&
                sub_image.at<cv::Vec3b>(12, 16) == cv::Vec3b(0, 255, 0),
            "sub-ROI capture from monotonic DIB returned wrong dimensions or color");
        const DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        std::vector<double> milliseconds;
        for (int i = 0; i < 200; ++i) {
            const auto start = std::chrono::steady_clock::now();
            require(!capture.grabBgr(rect).empty(), "repeated native capture failed");
            milliseconds.push_back(std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count());
        }
        const DWORD after = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        require(after <= before + 1, "capture leaked GDI objects");
        std::sort(milliseconds.begin(), milliseconds.end());
        std::cout << "200 native BGR captures passed; GDI=" << before << "->" << after
                  << "; p50_ms=" << milliseconds[100] << "; p95_ms=" << milliseconds[190] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#else
int main() { return 0; }
#endif

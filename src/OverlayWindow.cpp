#include "OverlayWindow.hpp"
#include "TextEncoding.hpp"
#include "ScopeExit.hpp"
#include <algorithm>

#ifdef _WIN32
#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#endif

namespace pubg {

#ifdef _WIN32
namespace {
ULONG_PTR g_gdiplus_token = 0;
std::mutex g_gdiplus_mutex;
constexpr UINT kOverlayRenderMessage = WM_APP + 0x431;
constexpr UINT kOverlayShowMessage = WM_APP + 0x432;

void ensureGdiplus() {
    std::lock_guard lock(g_gdiplus_mutex);
    if (g_gdiplus_token) {
        return;
    }
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&g_gdiplus_token, &input, nullptr);
}

Gdiplus::Color gdipColor(const cv::Scalar& bgr, int alpha) {
    return Gdiplus::Color(std::clamp(alpha, 0, 255), static_cast<int>(std::round(std::clamp(bgr[2], 0.0, 255.0))),
                          static_cast<int>(std::round(std::clamp(bgr[1], 0.0, 255.0))),
                          static_cast<int>(std::round(std::clamp(bgr[0], 0.0, 255.0))));
}

void addRoundedRectPath(Gdiplus::GraphicsPath& path, float x1, float y1, float x2, float y2, float radius) {
    const float d = std::max(0.0f, radius * 2.0f);
    if (d <= 0.0f) {
        path.AddRectangle(Gdiplus::RectF(x1, y1, x2 - x1, y2 - y1));
        return;
    }
    path.AddArc(x1, y1, d, d, 180.0f, 90.0f);
    path.AddArc(x2 - d, y1, d, d, 270.0f, 90.0f);
    path.AddArc(x2 - d, y2 - d, d, d, 0.0f, 90.0f);
    path.AddArc(x1, y2 - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

const wchar_t* fontFamilyName() {
    return L"Microsoft YaHei";
}
} // namespace
#endif

#ifdef _WIN32
namespace {
struct OverlaySurface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    int width = 0, height = 0;
    ~OverlaySurface() {
        reset();
    }
    void reset() noexcept {
        if (dc && previous)
            SelectObject(dc, previous);
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        previous = nullptr;
        width = height = 0;
    }
    bool prepare(HDC screen, int w, int h) {
        if (dc && width == w && height == h)
            return true;
        reset();
        dc = CreateCompatibleDC(screen);
        if (!dc)
            return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap || !bits) {
            reset();
            return false;
        }
        previous = SelectObject(dc, bitmap);
        if (!previous || previous == HGDI_ERROR) {
            previous = nullptr;
            reset();
            return false;
        }
        width = w;
        height = h;
        return true;
    }
};
} // namespace
#endif

OverlayWindow::OverlayWindow() = default;

OverlayWindow::~OverlayWindow() {
    close();
}

void OverlayWindow::close() {
#ifdef _WIN32
    destroying_.store(true);
    {
        std::lock_guard lock(mutex_);
        commands_.clear();
    }
    HWND hwnd = hwnd_;
    if (hwnd) {
        if (isOwnerThread()) {
            DestroyWindow(hwnd);
        } else {
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        hwnd_ = nullptr;
        owner_thread_id_ = 0;
    }
#endif
}

bool OverlayWindow::create(const std::wstring& title, int width, int height, bool click_through) {
    return create(title, width, height, click_through, true);
}

bool OverlayWindow::create(const std::wstring& title, int width, int height, bool click_through,
                           bool exclude_from_capture) {
    return createAt(title, 0, 0, width, height, click_through, exclude_from_capture);
}

bool OverlayWindow::createAt(const std::wstring& title, int left, int top, int width, int height, bool click_through,
                             bool exclude_from_capture) {
    close();
    if (width <= 0 || height <= 0)
        return false;
#ifdef _WIN32
    destroying_.store(false);
    render_pending_.store(false);
#endif
    left_ = left;
    top_ = top;
    width_ = width;
    height_ = height;
#ifdef _WIN32
    ensureGdiplus();
    const wchar_t* cls = L"PUBGAssistant-cppOverlay";
    static std::once_flag register_once;
    std::call_once(register_once, [cls] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = OverlayWindow::wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
    });
    DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    if (click_through) {
        ex |= WS_EX_TRANSPARENT;
    }
    hwnd_ = CreateWindowExW(ex, cls, title.c_str(), WS_POPUP, left, top, width, height, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (!hwnd_) {
        return false;
    }
    owner_thread_id_ = GetCurrentThreadId();
    ShowWindow(hwnd_, SW_SHOW);
    if (exclude_from_capture) {
        constexpr DWORD kWdaExcludeFromCapture = 0x00000011;
        if (!SetWindowDisplayAffinity(hwnd_, kWdaExcludeFromCapture)) {
            SetWindowDisplayAffinity(hwnd_, WDA_MONITOR);
        }
    }
    renderLayered();
    return true;
#else
    (void)title;
    (void)left;
    (void)top;
    (void)click_through;
    (void)exclude_from_capture;
    return false;
#endif
}

void OverlayWindow::show(bool visible) {
#ifdef _WIN32
    if (hwnd_ && !destroying_.load()) {
        if (isOwnerThread()) {
            ShowWindow(hwnd_, visible ? SW_SHOW : SW_HIDE);
        } else {
            PostMessageW(hwnd_, kOverlayShowMessage, visible ? 1 : 0, 0);
        }
    }
#else
    (void)visible;
#endif
}

void OverlayWindow::setCommands(std::vector<OverlayCommand> commands) {
#ifdef _WIN32
    if (destroying_.load()) {
        return;
    }
#endif
    std::erase_if(commands, [](const auto& c) { return !validOverlayCommand(c); });
    {
        std::lock_guard lock(mutex_);
#ifdef _WIN32
        if (destroying_.load())
            return;
#endif
        commands_ = std::move(commands);
    }
#ifdef _WIN32
    if (hwnd_) {
        requestRender();
    }
#endif
}

void OverlayWindow::clear() {
    setCommands({OverlayCommand{OverlayCommand::Type::Clear}});
}

void OverlayWindow::pumpMessages() {
#ifdef _WIN32
    const HWND hwnd = hwnd_;
    if (!hwnd || !isOwnerThread()) {
        return;
    }
    MSG msg;
    // Only dispatch this overlay's messages. Pumping the entire owner-thread
    // queue here can re-enter Qt/App callbacks while their locks are held.
    while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
#endif
}

bool OverlayWindow::created() const noexcept {
#ifdef _WIN32
    return hwnd_ != nullptr;
#else
    return false;
#endif
}

#ifdef _WIN32
bool OverlayWindow::isOwnerThread() const {
    return owner_thread_id_ == 0 || GetCurrentThreadId() == owner_thread_id_;
}

void OverlayWindow::requestRender() {
    if (!hwnd_ || destroying_.load()) {
        return;
    }
    if (isOwnerThread()) {
        renderLayered();
    } else if (!render_pending_.exchange(true)) {
        if (!PostMessageW(hwnd_, kOverlayRenderMessage, 0, 0))
            render_pending_.store(false);
    }
}

void OverlayWindow::renderLayered() {
    if (!hwnd_ || destroying_.load() || width_ <= 0 || height_ <= 0) {
        return;
    }
    ensureGdiplus();
    std::lock_guard render_lock(g_gdiplus_mutex);

    std::vector<OverlayCommand> commands;
    {
        std::lock_guard lock(mutex_);
        commands = commands_;
    }

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) {
        return;
    }
    const ScopeExit release_screen([&]() noexcept { ReleaseDC(nullptr, screen_dc); });
    // Rendering is serialized above. Share one scratch DIB across all windows
    // so each full-screen overlay does not retain an extra 32 MiB at 4K.
    static OverlaySurface surface;
    if (!surface.prepare(screen_dc, width_, height_))
        return;
    const HDC mem_dc = surface.dc;

    {
        Gdiplus::Graphics graphics(mem_dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

        for (const auto& cmd : commands) {
            if (cmd.type == OverlayCommand::Type::Clear) {
                continue;
            }
            const auto color = gdipColor(cmd.bgr, cmd.alpha);
            Gdiplus::Pen pen(color, static_cast<Gdiplus::REAL>(std::max(1, cmd.width)));
            Gdiplus::SolidBrush brush(color);
            switch (cmd.type) {
            case OverlayCommand::Type::Line:
                graphics.DrawLine(&pen, static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                  static_cast<Gdiplus::REAL>(cmd.x2), static_cast<Gdiplus::REAL>(cmd.y2));
                break;
            case OverlayCommand::Type::Rect:
                if (cmd.width > 0) {
                    graphics.DrawRectangle(&pen, static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                           static_cast<Gdiplus::REAL>(cmd.x2 - cmd.x1),
                                           static_cast<Gdiplus::REAL>(cmd.y2 - cmd.y1));
                } else {
                    graphics.FillRectangle(
                        &brush, static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                        static_cast<Gdiplus::REAL>(cmd.x2 - cmd.x1), static_cast<Gdiplus::REAL>(cmd.y2 - cmd.y1));
                }
                break;
            case OverlayCommand::Type::RoundedRect: {
                Gdiplus::GraphicsPath path;
                addRoundedRectPath(path, static_cast<float>(cmd.x1), static_cast<float>(cmd.y1),
                                   static_cast<float>(cmd.x2), static_cast<float>(cmd.y2),
                                   static_cast<float>(cmd.radius));
                if (cmd.width > 0) {
                    graphics.DrawPath(&pen, &path);
                } else {
                    graphics.FillPath(&brush, &path);
                }
                break;
            }
            case OverlayCommand::Type::Circle:
                if (cmd.width > 0) {
                    graphics.DrawEllipse(&pen, static_cast<Gdiplus::REAL>(cmd.x1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.y1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0));
                } else {
                    graphics.FillEllipse(&brush, static_cast<Gdiplus::REAL>(cmd.x1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.y1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0));
                }
                break;
            case OverlayCommand::Type::Text:
            case OverlayCommand::Type::TextCenter: {
                const auto wide = widen(cmd.text);
                Gdiplus::FontFamily family(fontFamilyName());
                const Gdiplus::FontFamily* font_family =
                    family.IsAvailable() ? &family : Gdiplus::FontFamily::GenericSansSerif();
                Gdiplus::Font font(font_family, static_cast<Gdiplus::REAL>(cmd.font_size), Gdiplus::FontStyleBold,
                                   Gdiplus::UnitPixel);
                if (font.GetLastStatus() != Gdiplus::Ok) {
                    break;
                }
                Gdiplus::StringFormat format;
                if (cmd.type == OverlayCommand::Type::TextCenter) {
                    format.SetAlignment(Gdiplus::StringAlignmentCenter);
                    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
                    Gdiplus::RectF rect(static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                        static_cast<Gdiplus::REAL>(cmd.x2 - cmd.x1),
                                        static_cast<Gdiplus::REAL>(cmd.y2 - cmd.y1));
                    graphics.DrawString(wide.c_str(), static_cast<INT>(wide.size()), &font, rect, &format, &brush);
                } else {
                    Gdiplus::PointF point(static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1));
                    graphics.DrawString(wide.c_str(), static_cast<INT>(wide.size()), &font, point, &brush);
                }
                break;
            }
            case OverlayCommand::Type::Clear:
                break;
            }
        }
        graphics.Flush(Gdiplus::FlushIntentionFlush);
    }

    POINT src{0, 0};
    POINT dst{left_, top_};
    SIZE size{width_, height_};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, screen_dc, &dst, &size, mem_dc, &src, 0, &blend, ULW_ALPHA);
}

LRESULT CALLBACK OverlayWindow::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    switch (msg) {
    case WM_PAINT:
        if (self) {
            self->paint();
            return 0;
        }
        break;
    case kOverlayRenderMessage:
        if (self)
            self->render_pending_.store(false);
        if (self && !self->destroying_.load()) {
            self->renderLayered();
            return 0;
        }
        break;
    case kOverlayShowMessage:
        if (self && !self->destroying_.load()) {
            ShowWindow(hwnd, wp ? SW_SHOW : SW_HIDE);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (self) {
            self->destroying_.store(true);
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        if (self) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->hwnd_ = nullptr;
            self->owner_thread_id_ = 0;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void OverlayWindow::paint() {
    PAINTSTRUCT ps{};
    BeginPaint(hwnd_, &ps);
    EndPaint(hwnd_, &ps);
    renderLayered();
}

#endif

} // namespace pubg

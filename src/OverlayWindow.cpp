#include "OverlayWindow.hpp"
#include "TextEncoding.hpp"
#include "ScopeExit.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#ifdef _WIN32
#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")
#endif

namespace pubg {

#ifdef _WIN32
namespace {
ULONG_PTR g_gdiplus_token = 0;
std::atomic_bool g_gdiplus_ready{false};
std::mutex g_gdiplus_mutex;
constexpr UINT kOverlayRenderMessage = WM_APP + 0x431;
constexpr UINT kOverlayShowMessage = WM_APP + 0x432;

void ensureGdiplusLocked() {
    if (g_gdiplus_token) {
        return;
    }
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&g_gdiplus_token, &input, nullptr) == Gdiplus::Ok && g_gdiplus_token) {
        g_gdiplus_ready.store(true, std::memory_order_release);
    }
}

void ensureGdiplus() {
    if (g_gdiplus_ready.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard lock(g_gdiplus_mutex);
    ensureGdiplusLocked();
}

Gdiplus::Color gdipColor(const cv::Scalar& bgr, int alpha) {
    return Gdiplus::Color(
        static_cast<BYTE>(std::clamp(alpha, 0, 255)),
        static_cast<BYTE>(std::lround(std::clamp(bgr[2], 0.0, 255.0))),
        static_cast<BYTE>(std::lround(std::clamp(bgr[1], 0.0, 255.0))),
        static_cast<BYTE>(std::lround(std::clamp(bgr[0], 0.0, 255.0))));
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
    void* bits = nullptr;
    int capacity_w = 0, capacity_h = 0;
    RECT dirty{0, 0, 0, 0};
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
        bits = nullptr;
        capacity_w = capacity_h = 0;
        dirty = {0, 0, 0, 0};
    }
    void clearDirty() noexcept {
        if (!bits || capacity_w <= 0 || capacity_h <= 0) return;
        const int x0 = std::clamp(static_cast<int>(dirty.left), 0, capacity_w);
        const int y0 = std::clamp(static_cast<int>(dirty.top), 0, capacity_h);
        const int x1 = std::clamp(static_cast<int>(dirty.right), 0, capacity_w);
        const int y1 = std::clamp(static_cast<int>(dirty.bottom), 0, capacity_h);
        if (x1 <= x0 || y1 <= y0) {
            dirty = {0, 0, 0, 0};
            return;
        }
        const std::size_t row_pitch = static_cast<std::size_t>(capacity_w) * 4;
        const std::size_t span_bytes = static_cast<std::size_t>(x1 - x0) * 4;
        auto* base = static_cast<std::uint8_t*>(bits);
        if (x0 == 0 && x1 == capacity_w) {
            std::memset(base + static_cast<std::size_t>(y0) * row_pitch, 0,
                        static_cast<std::size_t>(y1 - y0) * row_pitch);
        } else {
            for (int y = y0; y < y1; ++y) {
                std::memset(base + static_cast<std::size_t>(y) * row_pitch + static_cast<std::size_t>(x0) * 4,
                            0, span_bytes);
            }
        }
        dirty = {0, 0, 0, 0};
    }
    bool prepare(HDC screen, int w, int h) {
        if (dc && bits && capacity_w >= w && capacity_h >= h)
            return true;
        const int alloc_w = std::max(capacity_w, w);
        const int alloc_h = std::max(capacity_h, h);
        reset();
        dc = CreateCompatibleDC(screen);
        if (!dc)
            return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = alloc_w;
        bi.bmiHeader.biHeight = -alloc_h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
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
        capacity_w = alloc_w;
        capacity_h = alloc_h;
        dirty = {0, 0, 0, 0};
        return true;
    }
};

RECT commandBounds(const std::vector<OverlayCommand>& commands, int max_w, int max_h) noexcept {
    if (commands.empty() || max_w <= 0 || max_h <= 0) {
        return {0, 0, 0, 0};
    }
    double min_x = max_w, min_y = max_h, max_x = 0.0, max_y = 0.0;
    bool any = false;
    auto includeBox = [&](double x0, double y0, double x1, double y1) {
        if (x0 > x1) std::swap(x0, x1);
        if (y0 > y1) std::swap(y0, y1);
        min_x = std::min(min_x, x0);
        min_y = std::min(min_y, y0);
        max_x = std::max(max_x, x1);
        max_y = std::max(max_y, y1);
        any = true;
    };
    for (const auto& cmd : commands) {
        const double pad = std::max(4.0, static_cast<double>(std::max(1, cmd.width)) + 3.0);
        switch (cmd.type) {
        case OverlayCommand::Type::Line:
        case OverlayCommand::Type::Rect:
        case OverlayCommand::Type::RoundedRect:
            includeBox(cmd.x1 - pad, cmd.y1 - pad, cmd.x2 + pad, cmd.y2 + pad);
            break;
        case OverlayCommand::Type::Circle:
            includeBox(cmd.x1 - cmd.radius - pad, cmd.y1 - cmd.radius - pad,
                       cmd.x1 + cmd.radius + pad, cmd.y1 + cmd.radius + pad);
            break;
        case OverlayCommand::Type::TextCenter:
            includeBox(cmd.x1 - 8.0, cmd.y1 - 8.0, cmd.x2 + 8.0, cmd.y2 + 8.0);
            break;
        case OverlayCommand::Type::Text: {
            const double approx_w = std::max(64.0, static_cast<double>(cmd.text.size()) * cmd.font_size * 1.15 + 32.0);
            const double approx_h = std::max(32.0, cmd.font_size * 2.2 + 16.0);
            includeBox(cmd.x1 - 8.0, cmd.y1 - 8.0, cmd.x1 + approx_w, cmd.y1 + approx_h);
            break;
        }
        case OverlayCommand::Type::Clear:
            break;
        }
    }
    if (!any) {
        return {0, 0, 0, 0};
    }
    const int l = std::clamp(static_cast<int>(std::floor(min_x)), 0, max_w);
    const int t = std::clamp(static_cast<int>(std::floor(min_y)), 0, max_h);
    const int r = std::clamp(static_cast<int>(std::ceil(max_x)), 0, max_w);
    const int b = std::clamp(static_cast<int>(std::ceil(max_y)), 0, max_h);
    if (r <= l || b <= t) {
        return {0, 0, 0, 0};
    }
    return {l, t, r, b};
}

RECT unionBounds(const RECT& a, const RECT& b) noexcept {
    const bool a_empty = a.right <= a.left || a.bottom <= a.top;
    const bool b_empty = b.right <= b.left || b.bottom <= b.top;
    if (a_empty) return b_empty ? RECT{0, 0, 0, 0} : b;
    if (b_empty) return a;
    return {std::min(a.left, b.left), std::min(a.top, b.top),
            std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

struct CachedGdipFonts {
    std::unique_ptr<Gdiplus::FontFamily> family;
    const Gdiplus::FontFamily* effective_family = nullptr;
    std::unique_ptr<Gdiplus::StringFormat> center_format;
    struct Slot {
        int tenths = 0;
        std::unique_ptr<Gdiplus::Font> font;
    };
    static constexpr int kSlotCount = 8;
    Slot slots[kSlotCount]{};
    int next_slot = 0;

    Gdiplus::Font* getFont(double font_size) {
        if (!effective_family) {
            family = std::make_unique<Gdiplus::FontFamily>(fontFamilyName());
            effective_family = family->IsAvailable() ? family.get() : Gdiplus::FontFamily::GenericSansSerif();
        }
        if (!center_format) {
            center_format = std::make_unique<Gdiplus::StringFormat>();
            center_format->SetAlignment(Gdiplus::StringAlignmentCenter);
            center_format->SetLineAlignment(Gdiplus::StringAlignmentCenter);
        }
        const int tenths = std::max(1, static_cast<int>(std::lround(font_size * 10.0)));
        for (auto& slot : slots) {
            if (slot.font && slot.tenths == tenths) {
                return slot.font.get();
            }
        }
        auto candidate = std::make_unique<Gdiplus::Font>(
            effective_family, static_cast<Gdiplus::REAL>(tenths * 0.1), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        if (candidate->GetLastStatus() != Gdiplus::Ok) {
            return nullptr;
        }
        auto& target = slots[next_slot];
        next_slot = (next_slot + 1) % kSlotCount;
        target.tenths = tenths;
        target.font = std::move(candidate);
        return target.font.get();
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
        has_submitted_commands_ = false;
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
    visible_state_.store(-1);
    window_dirty_ = {0, 0, 0, 0};
    initial_frame_rendered_ = false;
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
    visible_state_.store(-1);
    window_dirty_ = {0, 0, 0, 0};
    initial_frame_rendered_ = false;
#endif
    has_submitted_commands_ = false;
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
    DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (click_through) {
        ex |= WS_EX_TRANSPARENT;
    }
    owner_thread_id_ = GetCurrentThreadId();
    hwnd_ = CreateWindowExW(ex, cls, title.c_str(), WS_POPUP, left, top, width, height, nullptr, nullptr,
                            GetModuleHandleW(nullptr), this);
    if (!hwnd_) {
        owner_thread_id_ = 0;
        return false;
    }
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    visible_state_.store(1);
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
        const int target = visible ? 1 : 0;
        if (visible_state_.exchange(target) == target) {
            return;
        }
        if (isOwnerThread()) {
            ShowWindow(hwnd_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        } else if (!PostMessageW(hwnd_, kOverlayShowMessage, visible ? 1 : 0, 0)) {
            visible_state_.store(-1);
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
    std::erase_if(commands, [](const auto& c) {
        return c.type == OverlayCommand::Type::Clear || !validOverlayCommand(c);
    });
    {
        std::lock_guard lock(mutex_);
#ifdef _WIN32
        if (destroying_.load())
            return;
#endif
        if (has_submitted_commands_ && commands == commands_) {
            return;
        }
        commands_ = std::move(commands);
        has_submitted_commands_ = true;
    }
#ifdef _WIN32
    if (hwnd_) {
        requestRender();
    }
#endif
}

void OverlayWindow::clear() {
    setCommands({});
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
    const DWORD id = owner_thread_id_.load();
    return id != 0 && GetCurrentThreadId() == id;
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
    std::lock_guard render_lock(g_gdiplus_mutex);
    ensureGdiplusLocked();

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
    // Rendering is serialized above. Share one monotonically-sized scratch DIB
    // across all windows so alternating small and 4K overlays never thrash 33 MiB DIBs.
    static OverlaySurface surface;
    static CachedGdipFonts font_cache;
    if (!surface.prepare(screen_dc, width_, height_))
        return;
    surface.clearDirty();
    const RECT curr_bounds = commandBounds(commands, width_, height_);
    surface.dirty = curr_bounds;
    const HDC mem_dc = surface.dc;

    if (!commands.empty()) {
        Gdiplus::Graphics graphics(mem_dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        for (const auto& cmd : commands) {
            if (cmd.type == OverlayCommand::Type::Clear) {
                continue;
            }
            const auto color = gdipColor(cmd.bgr, cmd.alpha);
            switch (cmd.type) {
            case OverlayCommand::Type::Line: {
                Gdiplus::Pen pen(color, static_cast<Gdiplus::REAL>(std::max(1, cmd.width)));
                graphics.DrawLine(&pen, static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                  static_cast<Gdiplus::REAL>(cmd.x2), static_cast<Gdiplus::REAL>(cmd.y2));
                break;
            }
            case OverlayCommand::Type::Rect:
                if (cmd.width > 0) {
                    Gdiplus::Pen pen(color, static_cast<Gdiplus::REAL>(cmd.width));
                    graphics.DrawRectangle(&pen, static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                           static_cast<Gdiplus::REAL>(cmd.x2 - cmd.x1),
                                           static_cast<Gdiplus::REAL>(cmd.y2 - cmd.y1));
                } else {
                    Gdiplus::SolidBrush brush(color);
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
                    Gdiplus::Pen pen(color, static_cast<Gdiplus::REAL>(cmd.width));
                    graphics.DrawPath(&pen, &path);
                } else {
                    Gdiplus::SolidBrush brush(color);
                    graphics.FillPath(&brush, &path);
                }
                break;
            }
            case OverlayCommand::Type::Circle:
                if (cmd.width > 0) {
                    Gdiplus::Pen pen(color, static_cast<Gdiplus::REAL>(cmd.width));
                    graphics.DrawEllipse(&pen, static_cast<Gdiplus::REAL>(cmd.x1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.y1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0));
                } else {
                    Gdiplus::SolidBrush brush(color);
                    graphics.FillEllipse(&brush, static_cast<Gdiplus::REAL>(cmd.x1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.y1 - cmd.radius),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0),
                                         static_cast<Gdiplus::REAL>(cmd.radius * 2.0));
                }
                break;
            case OverlayCommand::Type::Text:
            case OverlayCommand::Type::TextCenter: {
                if (cmd.text.empty()) {
                    break;
                }
                Gdiplus::Font* font = font_cache.getFont(cmd.font_size);
                if (!font) {
                    break;
                }
                wchar_t stack_wide[256];
                std::wstring heap_wide;
                const wchar_t* wide_ptr = nullptr;
                int wide_len = 0;
                if (cmd.text.size() < std::size(stack_wide)) {
                    wide_len = MultiByteToWideChar(
                        CP_UTF8, 0, cmd.text.data(), static_cast<int>(cmd.text.size()),
                        stack_wide, static_cast<int>(std::size(stack_wide) - 1));
                    if (wide_len > 0) {
                        stack_wide[wide_len] = L'\0';
                        wide_ptr = stack_wide;
                    }
                } else {
                    heap_wide = widen(cmd.text);
                    wide_ptr = heap_wide.c_str();
                    wide_len = static_cast<int>(heap_wide.size());
                }
                if (wide_len <= 0 || !wide_ptr) {
                    break;
                }
                Gdiplus::SolidBrush brush(color);
                if (cmd.type == OverlayCommand::Type::TextCenter) {
                    Gdiplus::RectF rect(static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1),
                                        static_cast<Gdiplus::REAL>(cmd.x2 - cmd.x1),
                                        static_cast<Gdiplus::REAL>(cmd.y2 - cmd.y1));
                    graphics.DrawString(wide_ptr, static_cast<INT>(wide_len), font, rect,
                                        font_cache.center_format.get(), &brush);
                } else {
                    Gdiplus::PointF point(static_cast<Gdiplus::REAL>(cmd.x1), static_cast<Gdiplus::REAL>(cmd.y1));
                    graphics.DrawString(wide_ptr, static_cast<INT>(wide_len), font, point, &brush);
                }
                break;
            }
            case OverlayCommand::Type::Clear:
                break;
            }
        }
        graphics.Flush(Gdiplus::FlushIntentionFlush);
    }

    RECT update_dirty = initial_frame_rendered_
        ? unionBounds(window_dirty_, curr_bounds)
        : RECT{0, 0, width_, height_};
    window_dirty_ = curr_bounds;
    initial_frame_rendered_ = true;
    if (update_dirty.right <= update_dirty.left || update_dirty.bottom <= update_dirty.top) {
        return;
    }

    POINT src{0, 0};
    POINT dst{left_, top_};
    SIZE size{width_, height_};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UPDATELAYEREDWINDOWINFO ulwi{};
    ulwi.cbSize = sizeof(ulwi);
    ulwi.hdcDst = screen_dc;
    ulwi.pptDst = &dst;
    ulwi.psize = &size;
    ulwi.hdcSrc = mem_dc;
    ulwi.pptSrc = &src;
    ulwi.crKey = 0;
    ulwi.pblend = &blend;
    ulwi.dwFlags = ULW_ALPHA;
    ulwi.prcDirty = &update_dirty;
    if (!UpdateLayeredWindowIndirect(hwnd_, &ulwi)) {
        UpdateLayeredWindow(hwnd_, screen_dc, &dst, &size, mem_dc, &src, 0, &blend, ULW_ALPHA);
    }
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
            const int latest = self->visible_state_.load();
            const bool make_visible = latest >= 0 ? (latest != 0) : (wp != 0);
            ShowWindow(hwnd, make_visible ? SW_SHOWNOACTIVATE : SW_HIDE);
            return 0;
        }
        break;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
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

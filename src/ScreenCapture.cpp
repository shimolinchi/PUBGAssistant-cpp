#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"

#include <algorithm>
#include <opencv2/imgproc.hpp>

namespace pubg {

ScreenCapture::ScreenCapture() = default;

ScreenCapture::~ScreenCapture() {
#ifdef _WIN32
    releaseSurface();
#endif
}

#ifdef _WIN32
void ScreenCapture::releaseSurface() const noexcept {
    if (mem_dc_ && previous_bitmap_) {
        SelectObject(mem_dc_, previous_bitmap_);
        previous_bitmap_ = nullptr;
    }
    if (bitmap_) {
        DeleteObject(bitmap_);
        bitmap_ = nullptr;
    }
    if (mem_dc_) {
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    dib_bits_ = nullptr;
    cached_width_ = 0;
    cached_height_ = 0;
}
#endif

cv::Mat ScreenCapture::grabBgr(const Rect& rect) const {
    if (!rect.valid()) {
        return {};
    }
#ifdef _WIN32
    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) {
        return {};
    }
    const ScopeExit release_screen([&]() noexcept { ReleaseDC(nullptr, screen_dc); });

    if (!mem_dc_) {
        mem_dc_ = CreateCompatibleDC(screen_dc);
        if (!mem_dc_) {
            return {};
        }
    }
    if (!bitmap_ || !dib_bits_ || cached_width_ < rect.width || cached_height_ < rect.height) {
        const int alloc_w = std::max(cached_width_, rect.width);
        const int alloc_h = std::max(cached_height_, rect.height);
        if (mem_dc_ && previous_bitmap_) {
            SelectObject(mem_dc_, previous_bitmap_);
            previous_bitmap_ = nullptr;
        }
        if (bitmap_) {
            DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }
        dib_bits_ = nullptr;
        cached_width_ = 0;
        cached_height_ = 0;

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = alloc_w;
        bi.bmiHeader.biHeight = -alloc_h; // top-down DIB
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        bitmap_ = CreateDIBSection(screen_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap_ || !bits) {
            releaseSurface();
            return {};
        }
        HGDIOBJ prev = SelectObject(mem_dc_, bitmap_);
        if (!prev || prev == HGDI_ERROR) {
            releaseSurface();
            return {};
        }
        previous_bitmap_ = prev;
        dib_bits_ = bits;
        cached_width_ = alloc_w;
        cached_height_ = alloc_h;
    }

    if (!BitBlt(mem_dc_, 0, 0, rect.width, rect.height, screen_dc, rect.left, rect.top, SRCCOPY)) {
        return {};
    }
    GdiFlush();

    const cv::Mat bgra_surface(cached_height_, cached_width_, CV_8UC4, dib_bits_);
    const cv::Mat bgra_roi = bgra_surface(cv::Rect(0, 0, rect.width, rect.height));
    cv::Mat bgr;
    cv::cvtColor(bgra_roi, bgr, cv::COLOR_BGRA2BGR);
    return bgr;
#else
    (void)rect;
    return {};
#endif
}

} // namespace pubg

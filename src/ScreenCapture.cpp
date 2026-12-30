#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"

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
    if (bitmap_) {
        DeleteObject(bitmap_);
        bitmap_ = nullptr;
    }
    if (mem_dc_) {
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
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
    if (!bitmap_ || cached_width_ != rect.width || cached_height_ != rect.height) {
        if (bitmap_) {
            DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }
        cached_width_ = 0;
        cached_height_ = 0;
        bitmap_ = CreateCompatibleBitmap(screen_dc, rect.width, rect.height);
        if (!bitmap_) {
            return {};
        }
        cached_width_ = rect.width;
        cached_height_ = rect.height;
    }

    HGDIOBJ old = SelectObject(mem_dc_, bitmap_);
    if (!old || old == HGDI_ERROR) {
        releaseSurface();
        return {};
    }
    ScopeExit restore_bitmap([&]() noexcept { SelectObject(mem_dc_, old); });

    if (!BitBlt(mem_dc_, 0, 0, rect.width, rect.height, screen_dc, rect.left, rect.top, SRCCOPY)) {
        return {};
    }

    // GetDIBits requires the source bitmap not to be selected into a DC.
    const HGDIOBJ restored = SelectObject(mem_dc_, old);
    if (!restored || restored == HGDI_ERROR) {
        restore_bitmap.dismiss();
        releaseSurface();
        return {};
    }
    restore_bitmap.dismiss();

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = rect.width;
    bi.bmiHeader.biHeight = -rect.height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    bgra_.create(rect.height, rect.width, CV_8UC4);
    const int rows = GetDIBits(mem_dc_, bitmap_, 0, rect.height, bgra_.data, &bi, DIB_RGB_COLORS);

    if (rows != rect.height) {
        return {};
    }

    cv::Mat bgr;
    cv::cvtColor(bgra_, bgr, cv::COLOR_BGRA2BGR);
    return bgr;
#else
    (void)rect;
    return {};
#endif
}

} // namespace pubg

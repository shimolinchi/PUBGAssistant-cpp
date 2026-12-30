#include "ScreenCapture.hpp"
#include "ScopeExit.hpp"

#include <opencv2/imgproc.hpp>

namespace pubg {

ScreenCapture::ScreenCapture() {
#ifdef _WIN32
    screen_dc_ = GetDC(nullptr);
#endif
}

ScreenCapture::~ScreenCapture() {
#ifdef _WIN32
    if (screen_dc_) {
        ReleaseDC(nullptr, screen_dc_);
    }
#endif
}

cv::Mat ScreenCapture::grabBgr(const Rect& rect) const {
    if (!rect.valid()) {
        return {};
    }
#ifdef _WIN32
    if (!screen_dc_) {
        return {};
    }
    HDC mem_dc = CreateCompatibleDC(screen_dc_);
    if (!mem_dc) {
        return {};
    }
    const ScopeExit delete_dc([&]() noexcept { DeleteDC(mem_dc); });
    HBITMAP bitmap = CreateCompatibleBitmap(screen_dc_, rect.width, rect.height);
    if (!bitmap) {
        return {};
    }
    const ScopeExit delete_bitmap([&]() noexcept { DeleteObject(bitmap); });
    HGDIOBJ old = SelectObject(mem_dc, bitmap);
    if (!old || old == HGDI_ERROR) {
        return {};
    }
    ScopeExit restore_bitmap([&]() noexcept { SelectObject(mem_dc, old); });

    if (!BitBlt(mem_dc, 0, 0, rect.width, rect.height, screen_dc_, rect.left, rect.top, SRCCOPY)) {
        return {};
    }

    // GetDIBits requires the source bitmap not to be selected into a DC.
    const HGDIOBJ restored = SelectObject(mem_dc, old);
    if (!restored || restored == HGDI_ERROR) return {};
    restore_bitmap.dismiss();

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = rect.width;
    bi.bmiHeader.biHeight = -rect.height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    cv::Mat bgra(rect.height, rect.width, CV_8UC4);
    const int rows = GetDIBits(mem_dc, bitmap, 0, rect.height, bgra.data, &bi, DIB_RGB_COLORS);

    if (rows != rect.height) {
        return {};
    }

    cv::Mat bgr;
    cv::cvtColor(bgra, bgr, cv::COLOR_BGRA2BGR);
    return bgr;
#else
    (void)rect;
    return {};
#endif
}

} // namespace pubg

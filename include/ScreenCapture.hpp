#pragma once

#include "FrameCapture.hpp"
#ifdef _WIN32
#include <windows.h>
#endif

namespace pubg {

// 屏幕截图封装。Windows 上使用 GDI BitBlt + CAPTUREBLT 截取指定物理像素区域。
// 对应 Python 版各模块中的 mss.grab(rect)。
class ScreenCapture final : public IFrameCapture {
public:
    // 获取桌面 DC。一个 ScreenCapture 对象可以在同一线程循环里重复截图。
    ScreenCapture();

    // 释放桌面 DC。
    ~ScreenCapture() override;

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // 截取 rect 区域并返回 BGR 格式 cv::Mat。
    // 返回空 Mat 表示区域无效、非 Windows 环境或截图失败。
    [[nodiscard]] cv::Mat grabBgr(const Rect& rect) const override;

private:
#ifdef _WIN32
    void releaseSurface() const noexcept;
    mutable HDC mem_dc_ = nullptr;
    mutable HBITMAP bitmap_ = nullptr;
    mutable HGDIOBJ previous_bitmap_ = nullptr;
    mutable void* dib_bits_ = nullptr;
    mutable int cached_width_ = 0;
    mutable int cached_height_ = 0;
#endif
};

} // namespace pubg

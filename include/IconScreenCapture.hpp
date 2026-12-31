#pragma once
#include "FrameCapture.hpp"
#include <memory>

namespace pubg {
// Both training and inference consume the same display-referred 8-bit BGR pixels.
std::unique_ptr<IFrameCapture> makeIconScreenCapture();
cv::Mat iconSrgbFromScRgb(const cv::Mat& rgbaHalf, float sdrWhiteScale);

// Windows allows at most one IDXGIOutputDuplication session per output per process.
// High-frequency consumers (such as AI Aim's 120 Hz DxgiFrameSource) acquire this
// lease before opening their duplication session so IconScreenCapture synchronously
// releases its HDR duplication handle and falls back to GDI capture until all leases end.
[[nodiscard]] std::shared_ptr<void> acquireExclusiveDxgiOutputSession();
[[nodiscard]] bool isDxgiOutputSessionYielded() noexcept;
}

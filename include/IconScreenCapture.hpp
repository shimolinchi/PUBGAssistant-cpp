#pragma once
#include "FrameCapture.hpp"

namespace pubg {
// Both training and inference consume the same display-referred 8-bit BGR pixels.
std::unique_ptr<IFrameCapture> makeIconScreenCapture();
cv::Mat iconSrgbFromScRgb(const cv::Mat& rgbaHalf, float sdrWhiteScale);
}

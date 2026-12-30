#pragma once
#include <opencv2/core.hpp>
#include <optional>
namespace pubg {
// Image-local center; frame capture and monitor coordinates belong to the adapter.
std::optional<cv::Point2d> circularCrosshairCenter(const cv::Mat& bgr);
} // namespace pubg

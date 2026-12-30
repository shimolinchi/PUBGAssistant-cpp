#pragma once
#include "MarkerTypes.hpp"
#include <opencv2/core/mat.hpp>
#include <optional>
namespace pubg {
std::optional<double> compassMarkerOffset(const cv::Mat& bgr, const Rect& region,
                                          const Rect& desktop, const MarkerColor& color);
}

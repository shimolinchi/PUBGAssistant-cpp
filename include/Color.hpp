#pragma once

#include <opencv2/core/types.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace pubg {

[[nodiscard]] inline cv::Scalar hexToBgr(std::string_view hex) noexcept {
    if (hex.size() != 7 || hex.front() != '#')
        return {255, 255, 255};
    unsigned rgb = 0;
    const auto parsed = std::from_chars(hex.data() + 1, hex.data() + hex.size(), rgb, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != hex.data() + hex.size())
        return {255, 255, 255};
    return {double(rgb & 255), double((rgb >> 8) & 255), double(rgb >> 16)};
}

[[nodiscard]] inline cv::Scalar dimBgr(const cv::Scalar& bgr, double ratio) noexcept {
    ratio = std::clamp(std::isfinite(ratio) ? ratio : 0.0, 0.0, 1.0);
    return {bgr[0] * ratio, bgr[1] * ratio, bgr[2] * ratio};
}

} // namespace pubg

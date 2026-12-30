#pragma once
#include "Geometry.hpp"
#include <opencv2/core/types.hpp>
#include <string>
#include <unordered_map>

namespace pubg {
// 一个游戏标点颜色的 HSV 阈值配置。
// 对应 config.json 中 pnt_colors 的 Yellow/Orange/Blue/Green 项。
struct MarkerColor {
    std::string name;
    cv::Scalar lower_hsv;
    cv::Scalar upper_hsv;
    std::string hex = "#FFFFFF";
};

// 小地图检测到的单个标点。
// x/y 是区域内局部坐标；distance_m 是换算后的游戏内距离；confidence 是模板匹配置信度。
struct TargetPoint {
    std::string color_name;
    std::string hex = "#FFFFFF";
    double x = 0.0;
    double y = 0.0;
    double distance_m = 0.0;
    double confidence = 1.0;
};

// 标点颜色名到距离/高度的映射，例如 {"Yellow": 123.4}。
using DistanceMap = std::unordered_map<std::string, double>;
using ElevationMap = std::unordered_map<std::string, double>;
} // namespace pubg

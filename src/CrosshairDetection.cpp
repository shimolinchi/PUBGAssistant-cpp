#include "CrosshairDetection.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
namespace pubg {
namespace {
int scaledOddKernel(double base, double scale, int minimum) {
    int value = std::max(minimum, static_cast<int>(std::round(base * scale)));
    return value % 2 == 0 ? value + 1 : value;
}
} // namespace
std::optional<cv::Point2d> circularCrosshairCenter(const cv::Mat& bgr) {
    if (bgr.empty() || bgr.type() != CV_8UC3)
        return {};
    const double max_side = static_cast<double>(std::max(bgr.cols, bgr.rows));
    const double scale = max_side > 180 ? 180 / max_side : 1;
    thread_local cv::Mat resized, gray, threshold;
    const cv::Mat* work = &bgr;
    if (scale < 1) {
        cv::resize(bgr, resized, {}, scale, scale, cv::INTER_AREA);
        work = &resized;
    }
    cv::cvtColor(*work, gray, cv::COLOR_BGR2GRAY);
    cv::threshold(gray, threshold, 25, 255, cv::THRESH_BINARY);
    const int open_k = scaledOddKernel(5, scale, 3);
    const int close_k = scaledOddKernel(21, scale, 7);
    thread_local int cached_open_k = 0, cached_close_k = 0;
    thread_local cv::Mat open_kernel, close_kernel;
    if (open_k != cached_open_k) {
        open_kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, {open_k, open_k});
        cached_open_k = open_k;
    }
    if (close_k != cached_close_k) {
        close_kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, {close_k, close_k});
        cached_close_k = close_k;
    }
    cv::morphologyEx(threshold, threshold, cv::MORPH_OPEN, open_kernel);
    cv::morphologyEx(threshold, threshold, cv::MORPH_CLOSE, close_kernel);
    thread_local std::vector<std::vector<cv::Point>> contours;
    contours.clear();
    cv::findContours(threshold, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    if (contours.empty())
        return {};
    size_t best_idx = 0;
    double area = cv::contourArea(contours[0]);
    for (size_t i = 1; i < contours.size(); ++i) {
        const double candidate_area = cv::contourArea(contours[i]);
        if (candidate_area > area) {
            area = candidate_area;
            best_idx = i;
        }
    }
    const double roi_area = static_cast<double>(threshold.cols) * threshold.rows;
    if (area <= roi_area * .08 || area >= roi_area * .85)
        return {};
    cv::Point2f center;
    float radius = 0;
    cv::minEnclosingCircle(contours[best_idx], center, radius);
    const double circle_area = std::numbers::pi * radius * radius;
    if (circle_area <= 0 || area / circle_area <= .7)
        return {};
    const double inverse = 1 / scale;
    return cv::Point2d{center.x * inverse, center.y * inverse};
}
} // namespace pubg

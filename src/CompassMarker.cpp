#include "CompassMarker.hpp"
#include <opencv2/imgproc.hpp>
namespace pubg {
std::optional<double> compassMarkerOffset(const cv::Mat& bgr, const Rect& region,
                                          const Rect& desktop, const MarkerColor& color) {
    if (bgr.empty() || bgr.type() != CV_8UC3 || !region.valid() || !desktop.valid()) return {};
    static const cv::Mat kOpen2x2 = cv::Mat::ones(2, 2, CV_8U);
    static const cv::Mat kDilate3x3 = cv::Mat::ones(3, 3, CV_8U);
    thread_local cv::Mat hsv, mask;
    cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
    cv::inRange(hsv, color.lower_hsv, color.upper_hsv, mask);
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kOpen2x2);
    cv::dilate(mask, mask, kDilate3x3, {-1, -1}, 1);
    thread_local std::vector<std::vector<cv::Point>> contours;
    contours.clear();
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    double best_area = 0; cv::Rect best;
    for (const auto& contour : contours) {
        const double area = cv::contourArea(contour);
        if (area < 4 || area < best_area) continue;
        const auto bound = cv::boundingRect(contour);
        if (bound.width > region.width / 3 || bound.height > region.height / 2) continue;
        best_area = area; best = bound;
    }
    if (best_area <= 0) return {};
    return region.left + best.x + best.width * 0.5 - (desktop.left + desktop.width * 0.5);
}
} // namespace pubg

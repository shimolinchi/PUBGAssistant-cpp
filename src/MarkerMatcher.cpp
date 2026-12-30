#include "MarkerMatcher.hpp"
#include "TemplateMatcher.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace pubg {
MarkerMatcher::MarkerMatcher(std::vector<cv::Mat> templates)
    : originals_(std::move(templates)), kernel_(cv::Mat::ones(3, 3, CV_8U)) { setScale(1); }
void MarkerMatcher::setScale(double scale) {
    if (!std::isfinite(scale)) return;
    scale = std::clamp(scale, 0.35, 3.0);
    if (scale == scale_) return;
    templates_.clear(); max_width_ = max_height_ = 1;
    for (const auto& original : originals_) {
        if (original.empty() || original.type() != CV_8UC1) continue;
        cv::Mat resized = original;
        if (std::abs(scale - 1.0) > 0.01) {
            cv::resize(original, resized, {std::max(1, static_cast<int>(std::lround(original.cols * scale))),
                       std::max(1, static_cast<int>(std::lround(original.rows * scale)))}, 0, 0, cv::INTER_NEAREST);
            cv::threshold(resized, resized, 128, 255, cv::THRESH_BINARY);
        }
        const int nz = cv::countNonZero(resized);
        if (nz == 0 || nz == resized.rows * resized.cols) continue;
        max_width_ = std::max(max_width_, resized.cols); max_height_ = std::max(max_height_, resized.rows);
        templates_.push_back(resized);
    }
    scale_ = scale;
}
std::vector<MarkerMatch> MarkerMatcher::match(const cv::Mat& mask, double threshold, MarkerSearch search,
                                            const std::function<bool()>& cancelled) const {
    std::vector<MarkerMatch> matches;
    if (mask.empty() || mask.type() != CV_8UC1 || templates_.empty() || !std::isfinite(threshold)) return matches;
    if (cv::countNonZero(mask) == 0) return matches;
    thread_local cv::Mat dilated;
    cv::dilate(mask, dilated, kernel_, {-1, -1}, 1);
    thread_local std::vector<std::vector<cv::Point>> contours;
    contours.clear();
    cv::findContours(dilated, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    thread_local std::vector<cv::Rect> candidates;
    candidates.clear();
    const int max_width = std::max(search == MarkerSearch::Minimap ? 48 : 8, max_width_ * 4);
    const int max_height = std::max(search == MarkerSearch::Minimap ? 56 : 8, max_height_ * 4);
    for (const auto& contour : contours) {
        const auto bound = cv::boundingRect(contour);
        if (bound.area() < 4 || (search != MarkerSearch::Elevation && (bound.width > max_width || bound.height > max_height))) continue;
        candidates.push_back(bound);
    }
    if (search == MarkerSearch::LargeMap) {
        const int target_area = std::max(1, max_width_ * max_height_);
        const auto by_area_error = [target_area](const auto& a, const auto& b) {
            return std::abs(a.area() - target_area) < std::abs(b.area() - target_area);
        };
        if (candidates.size() > 24) {
            std::partial_sort(candidates.begin(), candidates.begin() + 24, candidates.end(), by_area_error);
            candidates.resize(24);
        } else {
            std::sort(candidates.begin(), candidates.end(), by_area_error);
        }
    }
    thread_local cv::Mat result;
    for (const auto& bound : candidates) {
        if (cancelled && cancelled()) break;
        const int x = std::max(0, bound.x - max_width_), y = std::max(0, bound.y - max_height_);
        const auto roi = mask(cv::Rect(x, y, std::min(mask.cols, bound.x + bound.width + max_width_) - x,
                                      std::min(mask.rows, bound.y + bound.height + max_height_) - y));
        for (const auto& tpl : templates_) {
            if (tpl.rows > roi.rows || tpl.cols > roi.cols) continue;
            cv::matchTemplate(roi, tpl, result, cv::TM_CCOEFF_NORMED);
            double score = 0; cv::Point point;
            cv::minMaxLoc(result, nullptr, &score, nullptr, &point);
            if (std::isfinite(score) && score >= threshold) {
                const MarkerMatch match{x + point.x, y + point.y, tpl.cols, tpl.rows, score};
                if (search == MarkerSearch::Minimap || matches.empty()) matches.push_back(match);
                else if (score > matches.front().score) matches.front() = match;
            }
        }
    }
    return matches;
}
std::vector<cv::Mat> loadMarkerMasks(const std::filesystem::path& root, const char* category) {
    auto masks = TemplateMatcher::loadAlphaBinaryTemplates(root / category);
    return masks.empty() ? TemplateMatcher::loadAlphaBinaryTemplates(root) : masks;
}
} // namespace pubg

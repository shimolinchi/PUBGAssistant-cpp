#pragma once
#include <opencv2/core/mat.hpp>
#include <vector>
#include <filesystem>
#include <functional>

namespace pubg {
enum class MarkerSearch { Minimap, Elevation, LargeMap };
struct MarkerMatch {
    int left = 0, top = 0, width = 0, height = 0;
    double score = 0;
    double x() const { return left + width / 2.0; }
    double y() const { return top + height; }
};
class MarkerMatcher {
public:
    explicit MarkerMatcher(std::vector<cv::Mat> templates = {});
    void setScale(double scale);
    [[nodiscard]] std::vector<MarkerMatch> match(const cv::Mat& mask, double threshold, MarkerSearch search,
                                               const std::function<bool()>& cancelled = {}) const;
private:
    std::vector<cv::Mat> originals_, templates_;
    int max_width_ = 1, max_height_ = 1;
    double scale_ = -1;
    cv::Mat kernel_;
};
std::vector<cv::Mat> loadMarkerMasks(const std::filesystem::path& root, const char* category);
} // namespace pubg

#include "ScopeMotionTracker.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace pubg {

ScopeMotionTracker::ScopeMotionTracker(IRegionLayoutSource& regions, std::string region_name, ScopeTrackerSettings config)
    : regions_(regions), region_name_(std::move(region_name)), config_(config) {}

void ScopeMotionTracker::setRegionName(std::string region_name) {
    region_name_ = std::move(region_name);
    reset();
}

void ScopeMotionTracker::reset() {
    last_edge_y_.reset();
    last_layout_.reset();
}

std::tuple<double, double, bool> ScopeMotionTracker::detectMotion(IFrameCapture& capture) {
    const auto layout = regions_.layoutSnapshot();
    if (layout != last_layout_) { last_edge_y_.reset(); last_layout_ = layout; }
    auto rect = layout->region(region_name_);
    if (!rect) return {0.0, 0.0, false};
    cv::Mat bgr = capture.grabBgr(*rect);
    if (bgr.empty() || layout != regions_.layoutSnapshot()) { reset(); return {0.0, 0.0, false}; }
    auto [edge_y, confidence, found] = detectTopEdge(bgr, *rect);
    if (!found) {
        return {0.0, confidence, false};
    }
    if (!last_edge_y_) {
        last_edge_y_ = edge_y;
        return {0.0, confidence, true};
    }
    const double dy = edge_y - *last_edge_y_;
    if (std::abs(dy) > config_.max_edge_jump) {
        // Do not overwrite last_edge_y_ with a rejected 1-frame outlier jump;
        // reset so the next clean frame re-anchors with dy = 0 instead of an inverse spike.
        last_edge_y_.reset();
        return {0.0, 0.0, false};
    }
    last_edge_y_ = edge_y;
    return {dy, confidence, true};
}

std::tuple<double, double, bool> ScopeMotionTracker::detectTopEdge(const cv::Mat& frame, const Rect& rect) const {
    if (frame.empty() || frame.type() != CV_8UC3) {
        return {0.0, 0.0, false};
    }
    cv::cvtColor(frame, gray_, cv::COLOR_BGR2GRAY);
    const int h = gray_.rows;
    const int w = gray_.cols;
    if (h < 12 || w < 6) {
        return {0.0, 0.0, false};
    }
    cv::GaussianBlur(gray_, blurred_gray_, {3, 3}, 0.0);

    // 1x9 and 1x11 vertical Gaussian blurs have zero horizontal coupling across columns,
    // so operating on the full h x w matrix is mathematically identical to per-column blurs
    // while replacing 2*w FilterEngine dispatches and 4*w heap allocations with 2 blurs & 0 allocations.
    blurred_gray_.convertTo(gray_f_, CV_32F);
    cv::GaussianBlur(gray_f_, smooth_, {1, 9}, 0.0);
    cv::compare(smooth_, static_cast<float>(config_.black_threshold), mask_, cv::CMP_GT);
    mask_.convertTo(bright_, CV_32F, 1.0 / 255.0);
    cv::GaussianBlur(bright_, bright_ratio_, {1, 11}, 0.0);

    col_edges_.clear();
    col_scores_.clear();
    col_edges_.reserve(static_cast<size_t>(w));
    col_scores_.reserve(static_cast<size_t>(w));

    const float* base_ptr = bright_ratio_.ptr<float>(0);
    const std::size_t row_stride = bright_ratio_.step1();
    const double min_grad = config_.min_gradient;
    const double min_bright = config_.min_bright_ratio;
    for (int x = 0; x < w; ++x) {
        int candidate = -1;
        double candidate_grad = 0.0;
        const float* col_ptr = base_ptr + x;
        float cur = *col_ptr;
        for (int y = 0; y < h - 1; ++y) {
            col_ptr += row_stride;
            const float nxt = *col_ptr;
            const double grad = static_cast<double>(nxt - cur);
            if (grad >= min_grad && static_cast<double>(nxt) >= min_bright) {
                candidate = y;
                candidate_grad = grad;
                break;
            }
            cur = nxt;
        }
        if (candidate < 0) {
            continue;
        }
        const int y = candidate + 1;
        if (y < 2 || y > h - 3) {
            continue;
        }
        col_edges_.emplace_back(static_cast<double>(x), static_cast<double>(y));
        col_scores_.push_back(candidate_grad);
    }

    if (static_cast<int>(col_edges_.size()) < config_.min_points) {
        return {0.0, 0.0, false};
    }

    ys_.clear();
    ys_.reserve(col_edges_.size());
    for (const auto& p : col_edges_) {
        ys_.push_back(p.y);
    }
    const double median_y = medianInPlace(ys_);
    abs_deviation_.clear();
    abs_deviation_.reserve(ys_.size());
    for (double y : ys_) {
        abs_deviation_.push_back(std::abs(y - median_y));
    }
    const double mad = std::max(1.0, medianInPlace(abs_deviation_));
    const double keep_threshold = std::max(6.0, 3.5 * mad);

    inliers_.clear();
    inliers_.reserve(col_edges_.size());
    double inlier_score_sum = 0.0;
    for (size_t i = 0; i < col_edges_.size(); ++i) {
        const auto& p = col_edges_[i];
        if (std::abs(p.y - median_y) <= keep_threshold) {
            inliers_.push_back(p);
            inlier_score_sum += col_scores_[i];
        }
    }
    if (static_cast<int>(inliers_.size()) < config_.min_points) {
        return {0.0, 0.0, false};
    }

    double edge_y_local = 0.0;
    double min_x = inliers_.front().x;
    double max_x = inliers_.front().x;
    for (const auto& p : inliers_) {
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
    }
    const double center_x = (static_cast<double>(w) - 1.0) / 2.0;

    if (inliers_.size() >= 12 && max_x - min_x >= 6.0 && min_x <= center_x && center_x <= max_x) {
        const int n = static_cast<int>(inliers_.size());
        qr_a_.create(n, 3, CV_64F);
        qr_b_.create(n, 1, CV_64F);
        for (int i = 0; i < n; ++i) {
            const double x = inliers_[static_cast<size_t>(i)].x;
            double* a_row = qr_a_.ptr<double>(i);
            a_row[0] = x * x;
            a_row[1] = x;
            a_row[2] = 1.0;
            qr_b_.ptr<double>(i)[0] = inliers_[static_cast<size_t>(i)].y;
        }
        if (cv::solve(qr_a_, qr_b_, qr_coeff_, cv::DECOMP_QR)) {
            edge_y_local = qr_coeff_.at<double>(0, 0) * center_x * center_x +
                qr_coeff_.at<double>(1, 0) * center_x +
                qr_coeff_.at<double>(2, 0);
        } else {
            inlier_ys_.clear();
            inlier_ys_.reserve(inliers_.size());
            for (const auto& p : inliers_) inlier_ys_.push_back(p.y);
            edge_y_local = medianInPlace(inlier_ys_);
        }
    } else {
        inlier_ys_.clear();
        inlier_ys_.reserve(inliers_.size());
        for (const auto& p : inliers_) inlier_ys_.push_back(p.y);
        edge_y_local = medianInPlace(inlier_ys_);
    }

    if (!std::isfinite(edge_y_local) || edge_y_local < 0.0 || edge_y_local >= static_cast<double>(h)) {
        return {0.0, 0.0, false};
    }

    const double inlier_ratio = static_cast<double>(inliers_.size()) / std::max(1, w);
    const double score = inliers_.empty() ? 0.0 : inlier_score_sum / static_cast<double>(inliers_.size());
    const double confidence = std::clamp(inlier_ratio * 1.5 + score, 0.0, 1.0);
    return {static_cast<double>(rect.top) + edge_y_local, confidence, confidence >= 0.25};
}

double ScopeMotionTracker::medianInPlace(std::vector<double>& values) {
    if (values.empty()) {
        return 0.0;
    }
    const size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid), values.end());
    double med = values[mid];
    if (values.size() % 2 == 0) {
        const auto max_left = std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(mid));
        med = (*max_left + med) * 0.5;
    }
    return med;
}

} // namespace pubg

#pragma once

#include "RegionLayout.hpp"
#include "FrameCapture.hpp"
#include "RecoilModel.hpp"
#include <opencv2/core/types.hpp>
#include <tuple>
#include <vector>

namespace pubg {

// SR 呼吸控制用的镜内边缘运动检测器。
// 对应 Python 版 ScopeMotionTracker/压枪模块中的 scope_top_edge_*_region 检测逻辑。
class ScopeMotionTracker {
public:
    ScopeMotionTracker(IRegionLayoutSource& regions, std::string region_name, ScopeTrackerSettings config = {});

    void setRegionName(std::string region_name);
    void reset();

    // 检测当前帧相对上一帧的垂直位移。
    // 返回 dy/confidence/found；found=false 表示没找到可靠边缘。
    std::tuple<double, double, bool> detectMotion(IFrameCapture& capture);

private:
    std::tuple<double, double, bool> detectTopEdge(const cv::Mat& frame, const Rect& rect) const;
    static double medianInPlace(std::vector<double>& values);

    IRegionLayoutSource& regions_;
    std::string region_name_;
    ScopeTrackerSettings config_;
    std::shared_ptr<const RegionLayout> last_layout_;
    std::optional<double> last_edge_y_;
    mutable cv::Mat gray_;
    mutable cv::Mat blurred_gray_;
    mutable cv::Mat gray_f_;
    mutable cv::Mat smooth_;
    mutable cv::Mat mask_;
    mutable cv::Mat bright_;
    mutable cv::Mat bright_ratio_;
    mutable cv::Mat qr_a_;
    mutable cv::Mat qr_b_;
    mutable cv::Mat qr_coeff_;
    mutable std::vector<cv::Point2d> col_edges_;
    mutable std::vector<double> col_scores_;
    mutable std::vector<double> ys_;
    mutable std::vector<double> abs_deviation_;
    mutable std::vector<cv::Point2d> inliers_;
    mutable std::vector<double> inlier_ys_;
};

} // namespace pubg

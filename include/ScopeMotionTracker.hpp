#pragma once

#include "RegionLayout.hpp"
#include "FrameCapture.hpp"
#include "RecoilModel.hpp"
#include <tuple>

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
    static double median(std::vector<double> values);

    IRegionLayoutSource& regions_;
    std::string region_name_;
    ScopeTrackerSettings config_;
    std::shared_ptr<const RegionLayout> last_layout_;
    std::optional<double> last_edge_y_;
};

} // namespace pubg

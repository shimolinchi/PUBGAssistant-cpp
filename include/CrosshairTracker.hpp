#pragma once
#include "CrosshairDetection.hpp"
#include "FrameCapture.hpp"
#include "RegionLayout.hpp"
#include <functional>
namespace pubg {
// Worker-owned capture and positive-result cache. Destruct on the same worker.
class CrosshairTracker {
  public:
    CrosshairTracker(IRegionLayoutSource& regions, FrameCaptureFactory capture, std::function<double()> clock = {});
    std::optional<cv::Point2d> sample(std::uint64_t epoch);
    void clear() noexcept;

  private:
    IRegionLayoutSource& regions_;
    FrameCaptureFactory factory_;
    std::function<double()> clock_;
    std::unique_ptr<IFrameCapture> capture_;
    std::shared_ptr<const RegionLayout> layout_;
    std::optional<cv::Point2d> cached_;
    double sampled_at_ = 0;
    std::uint64_t epoch_ = 0;
};
} // namespace pubg

#include "CrosshairTracker.hpp"
#include "FrameTiming.hpp"
#include <cmath>
#include <stdexcept>
namespace pubg {
CrosshairTracker::CrosshairTracker(IRegionLayoutSource& regions, FrameCaptureFactory capture,
                                   std::function<double()> clock)
    : regions_(regions), factory_(std::move(capture)), clock_(clock ? std::move(clock) : nowSeconds) {}
void CrosshairTracker::clear() noexcept {
    cached_.reset();
    layout_.reset();
    capture_.reset();
}
std::optional<cv::Point2d> CrosshairTracker::sample(std::uint64_t epoch) {
    const auto layout = regions_.layoutSnapshot();
    const auto region = layout->region("crosshair_region");
    const double now = clock_();
    if (!region || !std::isfinite(now)) {
        cached_.reset();
        return {};
    }
    if (cached_ && layout_ == layout && epoch_ == epoch && now >= sampled_at_ && now - sampled_at_ < .08)
        return cached_;
    cached_.reset();
    layout_ = layout;
    epoch_ = epoch;
    sampled_at_ = now;
    try {
        if (!capture_)
            capture_ = factory_();
        if (!capture_)
            throw std::runtime_error("Crosshair capture factory returned null");
        const auto frame = capture_->grabBgr(*region);
        if (frame.empty())
            throw std::runtime_error("Crosshair capture unavailable");
        if (frame.cols != region->width || frame.rows != region->height)
            return {};
        const auto center = circularCrosshairCenter(frame);
        if (center && layout == regions_.layoutSnapshot())
            cached_ = cv::Point2d{region->left + center->x, region->top + center->y};
        return cached_;
    } catch (...) {
        clear();
        throw;
    }
}
} // namespace pubg

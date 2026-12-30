#pragma once
#include "FrameCapture.hpp"
#include "RegionLayout.hpp"
#include "RecognitionThread.hpp"
#include "FrameTiming.hpp"
#include <filesystem>
#include <vector>
namespace pubg {
class Config;
class MortarMountDetector {
public:
    MortarMountDetector(Config& config, IRegionLayoutSource& regions);
    MortarMountDetector(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, FrameCaptureFactory capture_factory = {});
    [[nodiscard]] bool detectMounted();
    [[nodiscard]] bool recentlyMounted(double max_age = 0.4) const;
    [[nodiscard]] RecognitionHealth health() const { return diagnostics_.health(); }
private:
    IRegionLayoutSource& regions_;
    FrameCaptureFactory capture_factory_;
    std::vector<cv::Mat> templates_;
    RecognitionThread diagnostics_{"mortar-mount"};
    mutable std::mutex confirmation_mutex_;
    double confirmed_at_ = -1;
    std::shared_ptr<const RegionLayout> confirmed_layout_;
};
} // namespace pubg

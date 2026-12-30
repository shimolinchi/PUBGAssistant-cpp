#pragma once

#include "RegionLayout.hpp"
#include <opencv2/core/mat.hpp>

namespace pubg {

struct ScaleCalibrationRequest {
    cv::Mat source;
    cv::Mat reference;
    std::string region;
    RegionSize base;
    RegionSize start;
};
struct ScaleCalibrationResult { RegionSize size; double score = 0; };

// Replace the algorithm without changing widgets, configuration or detection.
class IRegionScaleCalibrator {
public:
    virtual ~IRegionScaleCalibrator() = default;
    [[nodiscard]] virtual std::optional<ScaleCalibrationResult> calibrate(const ScaleCalibrationRequest&) const = 0;
    [[nodiscard]] virtual std::optional<double> score(const cv::Mat&, const cv::Mat&, const std::string&) const {
        return std::nullopt;
    }
};
class TemplateScaleCalibrator final : public IRegionScaleCalibrator {
public:
    [[nodiscard]] std::optional<ScaleCalibrationResult> calibrate(const ScaleCalibrationRequest&) const override;
    [[nodiscard]] std::optional<double> score(const cv::Mat&, const cv::Mat&, const std::string&) const override;
};
[[nodiscard]] std::optional<double> matchRegionTemplate(const cv::Mat& roi, const cv::Mat& reference,
                                                       const std::string& region);

} // namespace pubg

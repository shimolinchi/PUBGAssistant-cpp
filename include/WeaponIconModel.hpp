#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <opencv2/core/mat.hpp>

namespace pubg {

// CPU classifier for a cropped in-game HUD icon. Empty labels mean uncertain or background.
class WeaponIconModel {
public:
    static std::optional<WeaponIconModel> load(const std::filesystem::path& file);
    [[nodiscard]] std::pair<std::string, double> classify(const cv::Mat& bgr) const;

private:
    std::vector<std::string> names_;
    cv::Mat kernels_, offsets_, hidden_weights_, hidden_bias_, output_weights_, output_bias_;
};

} // namespace pubg

#include "WeaponIconModel.hpp"

#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace pubg {
namespace {
constexpr int width = 64, height = 20, pool = 4, channels = 24, hidden = 192;
constexpr int pooled_area = (width / pool) * (height / pool);

cv::Mat matrix(const cv::FileStorage& file, const char* name, int rows, int cols) {
    cv::Mat result;
    file[name] >> result;
    if (result.type() != CV_32FC1 || result.rows != rows || result.cols != cols || !cv::checkRange(result))
        throw std::runtime_error(std::string("Invalid model parameter: ") + name);
    return result;
}
} // namespace

std::optional<WeaponIconModel> WeaponIconModel::load(const std::filesystem::path& path) {
    try {
        if (!std::filesystem::is_regular_file(path)) return std::nullopt;
        cv::FileStorage file(path.string(), cv::FileStorage::READ);
        if (!file.isOpened() || static_cast<int>(file["version"]) != 2)
            throw std::runtime_error("Unsupported weapon icon model");
        WeaponIconModel model;
        std::istringstream words(static_cast<std::string>(file["labels"]));
        for (std::string name; words >> name;) model.names_.push_back(name);
        const auto& names = model.names_;
        if (names.size() < 2 || names.size() > 256 || names.front() != "unknown" ||
            std::unordered_set<std::string>(names.begin(), names.end()).size() != names.size())
            throw std::runtime_error("Invalid weapon icon label table");
        model.kernels_ = matrix(file, "filters", channels, 25);
        model.offsets_ = matrix(file, "offsets", 1, channels);
        model.hidden_weights_ = matrix(file, "weight0", hidden, channels * pooled_area);
        model.hidden_bias_ = matrix(file, "bias0", 1, hidden);
        model.output_weights_ = matrix(file, "weight1", static_cast<int>(names.size()), hidden);
        model.output_bias_ = matrix(file, "bias1", 1, static_cast<int>(names.size()));
        return model;
    } catch (const std::exception& error) {
        std::cerr << "[weapon-icon-model] " << error.what() << '\n';
        return std::nullopt;
    }
}

std::pair<std::string, double> WeaponIconModel::classify(const cv::Mat& bgr) const {
    if (bgr.empty() || bgr.type() != CV_8UC3) return {};
    cv::Mat gray, small, smooth;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    cv::resize(gray, small, {width, height}, 0, 0, cv::INTER_AREA);
    small.convertTo(small, CV_32F);
    cv::GaussianBlur(small, smooth, {9, 9}, 0);
    small -= smooth;
    cv::Scalar mean, deviation;
    cv::meanStdDev(small, mean, deviation);
    small /= std::max(8.0, deviation[0]);
    cv::max(small, -4, small);
    cv::min(small, 4, small);

    // A single convolution bank followed by ReLU and non-overlapping 4x4 max pooling.
    cv::Mat features(1, channels * pooled_area, CV_32F), filtered;
    float* dst = features.ptr<float>();
    for (int channel = 0; channel < channels; ++channel) {
        cv::filter2D(small, filtered, CV_32F, kernels_.row(channel).reshape(1, 5),
                     {-1, -1}, offsets_.at<float>(0, channel), cv::BORDER_CONSTANT);
        for (int y = 0; y < height; y += pool) {
            for (int x = 0; x < width; x += pool) {
                float peak = 0;
                for (int dy = 0; dy < pool; ++dy) {
                    const float* row = filtered.ptr<float>(y + dy) + x;
                    peak = std::max(peak, *std::max_element(row, row + pool));
                }
                *dst++ = peak;
            }
        }
    }
    cv::Mat activation, logits;
    cv::gemm(features, hidden_weights_, 1, hidden_bias_, 1, activation, cv::GEMM_2_T);
    cv::max(activation, 0, activation);
    cv::gemm(activation, output_weights_, 1, output_bias_, 1, logits, cv::GEMM_2_T);
    cv::Point best;
    double highest;
    cv::minMaxLoc(logits, nullptr, &highest, nullptr, &best);
    cv::exp(logits - highest, logits);
    const double confidence = 1.0 / cv::sum(logits)[0];
    return {best.x > 0 && confidence >= 0.80 ? names_[best.x] : std::string{}, confidence};
}
} // namespace pubg

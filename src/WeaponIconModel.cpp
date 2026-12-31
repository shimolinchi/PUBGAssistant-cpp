#include "WeaponIconModel.hpp"
#include "ScopeExit.hpp"

#include <opencv2/imgproc.hpp>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace pubg {
namespace {
constexpr int width = 64, height = 20, pool = 4, channels = 24, hidden = 192;
constexpr int pooled_area = (width / pool) * (height / pool);
constexpr std::size_t kMaxCompressedModelBytes = 16ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxXmlModelBytes = 32ULL * 1024ULL * 1024ULL;

std::string loadXmlTextUnicode(const std::filesystem::path& path) {
    std::error_code ec;
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec || file_size == 0 || file_size > kMaxCompressedModelBytes) {
        throw std::runtime_error("Unreadable or oversized weapon icon model file");
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Cannot open weapon icon model file");
    }
    std::string raw(static_cast<std::size_t>(file_size), '\0');
    input.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    if (input.gcount() != static_cast<std::streamsize>(raw.size())) {
        throw std::runtime_error("Truncated read of weapon icon model file");
    }
    const bool is_gzip = raw.size() >= 2 &&
        static_cast<std::uint8_t>(raw[0]) == 0x1FU &&
        static_cast<std::uint8_t>(raw[1]) == 0x8BU;
    if (!is_gzip) {
        return raw;
    }
    z_stream stream{};
    stream.next_in = reinterpret_cast<Bytef*>(raw.data());
    stream.avail_in = static_cast<uInt>(raw.size());
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK) {
        throw std::runtime_error("Failed to initialize gzip decompressor");
    }
    const ScopeExit cleanup([&]() noexcept { inflateEnd(&stream); });
    std::string xml;
    xml.reserve(std::min<std::size_t>(raw.size() * 4, kMaxXmlModelBytes));
    std::array<char, 32768> chunk{};
    int status = Z_OK;
    while (status != Z_STREAM_END) {
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        status = inflate(&stream, Z_NO_FLUSH);
        if (status != Z_OK && status != Z_STREAM_END) {
            throw std::runtime_error("Corrupt gzip weapon icon model");
        }
        const std::size_t produced = chunk.size() - stream.avail_out;
        if (xml.size() + produced > kMaxXmlModelBytes) {
            throw std::runtime_error("Decompressed weapon icon model exceeds size limit");
        }
        xml.append(chunk.data(), produced);
    }
    return xml;
}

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
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
        const std::string xml = loadXmlTextUnicode(path);
        cv::FileStorage file(xml, cv::FileStorage::READ | cv::FileStorage::MEMORY | cv::FileStorage::FORMAT_XML);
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
    thread_local cv::Mat gray, small_u8, small, smooth, padded, col_patches, conv_out, features, activation, logits;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    cv::resize(gray, small_u8, {width, height}, 0, 0, cv::INTER_AREA);
    small_u8.convertTo(small, CV_32F);
    cv::GaussianBlur(small, smooth, {9, 9}, 0);
    small -= smooth;
    cv::Scalar mean, deviation;
    cv::meanStdDev(small, mean, deviation);
    small /= std::max(8.0, deviation[0]);
    cv::max(small, -4, small);
    cv::min(small, 4, small);

    // Single im2col + AVX2 GEMM replaces 24 separate cv::filter2D calls and zero-paddings,
    // computing identical 5x5 correlation + bias + ReLU + 4x4 max pooling across all 24 channels.
    cv::copyMakeBorder(small, padded, 2, 2, 2, 2, cv::BORDER_CONSTANT, 0.0);
    col_patches.create(height * width, 25, CV_32F);
    const float* padded_base = padded.ptr<float>(0);
    const std::size_t padded_stride = padded.step1();
    float* patch = col_patches.ptr<float>(0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x, patch += 25) {
            const float* src_row = padded_base + static_cast<std::size_t>(y) * padded_stride + x;
            for (int ky = 0; ky < 5; ++ky, src_row += padded_stride) {
                std::copy_n(src_row, 5, patch + ky * 5);
            }
        }
    }
    // conv_out: (height * width) x channels = col_patches * kernels_^T
    cv::gemm(col_patches, kernels_, 1.0, cv::Mat(), 0.0, conv_out, cv::GEMM_2_T);

    features.create(1, channels * pooled_area, CV_32F);
    float* dst = features.ptr<float>();
    const float* bias_ptr = offsets_.ptr<float>(0);
    const float* conv_base = conv_out.ptr<float>(0);
    const std::size_t conv_stride = conv_out.step1();
    constexpr int pooled_cols = width / pool;
    constexpr int pooled_rows = height / pool;
    for (int py = 0; py < pooled_rows; ++py) {
        for (int px = 0; px < pooled_cols; ++px) {
            std::array<float, channels> peaks;
            peaks.fill(-std::numeric_limits<float>::infinity());
            for (int dy = 0; dy < pool; ++dy) {
                const int row_base = (py * pool + dy) * width + px * pool;
                for (int dx = 0; dx < pool; ++dx) {
                    const float* row = conv_base + static_cast<std::size_t>(row_base + dx) * conv_stride;
                    for (int c = 0; c < channels; ++c) {
                        peaks[static_cast<std::size_t>(c)] =
                            std::max(peaks[static_cast<std::size_t>(c)], row[c]);
                    }
                }
            }
            const int cell_index = py * pooled_cols + px;
            for (int c = 0; c < channels; ++c) {
                dst[c * pooled_area + cell_index] =
                    std::max(0.0f, peaks[static_cast<std::size_t>(c)] + bias_ptr[c]);
            }
        }
    }
    cv::gemm(features, hidden_weights_, 1, hidden_bias_, 1, activation, cv::GEMM_2_T);
    cv::max(activation, 0, activation);
    cv::gemm(activation, output_weights_, 1, output_bias_, 1, logits, cv::GEMM_2_T);

    const int class_count = logits.cols;
    if (class_count <= 0) return {};
    const float* logit_ptr = logits.ptr<float>(0);
    int best_idx = 0;
    float highest = logit_ptr[0];
    for (int i = 1; i < class_count; ++i) {
        if (logit_ptr[i] > highest) {
            highest = logit_ptr[i];
            best_idx = i;
        }
    }
    double exp_sum = 0.0;
    for (int i = 0; i < class_count; ++i) {
        exp_sum += static_cast<double>(std::exp(logit_ptr[i] - highest));
    }
    const double confidence = exp_sum > 0.0 ? (1.0 / exp_sum) : 0.0;
    return {best_idx > 0 && confidence >= 0.80 ? names_[static_cast<std::size_t>(best_idx)] : std::string{},
            confidence};
}
} // namespace pubg

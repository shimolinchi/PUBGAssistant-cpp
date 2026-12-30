#include "TemplateMatcher.hpp"
#include "TextEncoding.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>

namespace pubg {

namespace {
bool isPngFile(const std::filesystem::directory_entry& file) {
    return file.is_regular_file() && hasExtensionIgnoreCase(file.path(), L".png");
}

cv::Mat ensure8U(const cv::Mat& img) {
    if (img.depth() == CV_8U) return img;
    cv::Mat converted;
    if (img.depth() == CV_16U) {
        img.convertTo(converted, CV_8U, 1.0 / 257.0);
    } else {
        img.convertTo(converted, CV_8U);
    }
    return converted;
}
} // namespace

cv::Mat TemplateMatcher::imreadUnicode(const std::filesystem::path& path, int flags) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return {};
    }
    const auto file_size = std::filesystem::file_size(path, ec);
    if (ec || file_size == 0 || file_size > 64ULL * 1024ULL * 1024ULL) {
        return {};
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return {};
    }
    std::vector<uchar> bytes(static_cast<std::size_t>(file_size));
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (input.gcount() != static_cast<std::streamsize>(bytes.size())) {
        return {};
    }
    return cv::imdecode(bytes, flags);
}

std::vector<cv::Mat> TemplateMatcher::loadFlatGrayTemplates(const std::filesystem::path& directory, int width, int height) {
    std::vector<cv::Mat> templates;
    if (width <= 0 || height <= 0 || !std::filesystem::exists(directory)) return templates;
    for (const auto& file : std::filesystem::directory_iterator(directory)) {
        if (!isPngFile(file)) continue;
        auto image = imreadUnicode(file.path(), cv::IMREAD_GRAYSCALE);
        if (image.empty()) continue;
        cv::resize(image, image, {width, height});
        cv::Scalar mean, deviation; cv::meanStdDev(image, mean, deviation);
        if (deviation[0] > 0) templates.push_back(image);
    }
    return templates;
}

void TemplateMatcher::preprocessWeapon(const cv::Mat& bgr, cv::Mat& gray_scratch, cv::Mat& edges_out) {
    static const cv::Mat kDilate2x2 = cv::Mat::ones(2, 2, CV_8U);
    cv::cvtColor(bgr, gray_scratch, cv::COLOR_BGR2GRAY);
    cv::GaussianBlur(gray_scratch, gray_scratch, {3, 3}, 0);
    cv::Canny(gray_scratch, edges_out, 50, 150);
    cv::dilate(edges_out, edges_out, kDilate2x2, {-1, -1}, 1);
}

cv::Mat TemplateMatcher::preprocessWeapon(const cv::Mat& bgr) {
    cv::Mat gray, edges;
    preprocessWeapon(bgr, gray, edges);
    return edges;
}

std::vector<WeaponTemplate> TemplateMatcher::loadWeaponTemplates(const std::filesystem::path& dir) {
    std::vector<WeaponTemplate> out;
    if (!std::filesystem::exists(dir)) {
        std::cerr << "[templates] missing weapon dir " << utf8Path(dir) << "\n";
        return out;
    }
    static const cv::Mat kDilate5x5 = cv::Mat::ones(5, 5, CV_8U);
    for (const auto& weapon_dir : std::filesystem::directory_iterator(dir)) {
        if (!weapon_dir.is_directory()) {
            continue;
        }
        const std::string weapon = utf8Path(weapon_dir.path().filename());
        for (const auto& file : std::filesystem::directory_iterator(weapon_dir.path())) {
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = imreadUnicode(file.path(), cv::IMREAD_COLOR);
            if (img.empty()) {
                continue;
            }
            cv::Mat edges = preprocessWeapon(img);
            cv::Mat mask;
            cv::dilate(edges, mask, kDilate5x5, {-1, -1}, 1);
            if (cv::countNonZero(mask) == 0) {
                continue;
            }
            out.push_back({weapon, edges, mask});
        }
    }
    std::cerr << "[templates] weapon templates: " << out.size() << "\n";
    return out;
}

std::unordered_map<std::string, std::vector<cv::Mat>> TemplateMatcher::loadGrayTemplates(const std::filesystem::path& dir) {
    std::unordered_map<std::string, std::vector<cv::Mat>> out;
    if (!std::filesystem::exists(dir)) {
        return out;
    }
    for (const auto& item_dir : std::filesystem::directory_iterator(dir)) {
        if (!item_dir.is_directory()) {
            continue;
        }
        const std::string name = utf8Path(item_dir.path().filename());
        for (const auto& file : std::filesystem::directory_iterator(item_dir.path())) {
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = imreadUnicode(file.path(), cv::IMREAD_UNCHANGED);
            if (img.empty()) {
                continue;
            }
            img = ensure8U(img);
            cv::Mat gray;
            if (img.channels() == 4) {
                cv::cvtColor(img, gray, cv::COLOR_BGRA2GRAY);
            } else if (img.channels() == 3) {
                cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);
            } else if (img.channels() == 2) {
                std::vector<cv::Mat> ch;
                cv::split(img, ch);
                gray = ch[0];
            } else if (img.channels() == 1) {
                gray = img;
            } else {
                continue;
            }
            out[name].push_back(gray);
        }
    }
    return out;
}

std::unordered_map<std::string, std::vector<MaskedTemplate>> TemplateMatcher::loadMaskedTemplates(const std::filesystem::path& dir) {
    std::unordered_map<std::string, std::vector<MaskedTemplate>> out;
    if (!std::filesystem::exists(dir)) {
        return out;
    }
    for (const auto& item_dir : std::filesystem::directory_iterator(dir)) {
        if (!item_dir.is_directory()) {
            continue;
        }
        const std::string name = utf8Path(item_dir.path().filename());
        for (const auto& file : std::filesystem::directory_iterator(item_dir.path())) {
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = imreadUnicode(file.path(), cv::IMREAD_UNCHANGED);
            if (img.empty()) {
                continue;
            }
            img = ensure8U(img);
            cv::Mat bgr;
            cv::Mat mask;
            if (img.channels() == 4) {
                std::vector<cv::Mat> channels;
                cv::split(img, channels);
                cv::merge(std::vector<cv::Mat>{channels[0], channels[1], channels[2]}, bgr);
                cv::threshold(channels[3], mask, 1, 255, cv::THRESH_BINARY);
                const int nz = cv::countNonZero(mask);
                if (nz == 0) {
                    continue;
                }
                if (nz == mask.rows * mask.cols) {
                    mask.release();
                }
            } else if (img.channels() == 3) {
                bgr = img;
            } else if (img.channels() == 2) {
                std::vector<cv::Mat> channels;
                cv::split(img, channels);
                cv::cvtColor(channels[0], bgr, cv::COLOR_GRAY2BGR);
                cv::threshold(channels[1], mask, 1, 255, cv::THRESH_BINARY);
                const int nz = cv::countNonZero(mask);
                if (nz == 0) {
                    continue;
                }
                if (nz == mask.rows * mask.cols) {
                    mask.release();
                }
            } else if (img.channels() == 1) {
                cv::cvtColor(img, bgr, cv::COLOR_GRAY2BGR);
            } else {
                continue;
            }
            out[name].push_back({name, bgr, mask});
        }
    }
    return out;
}

namespace {
std::vector<cv::Mat> loadAlphaBinaryTemplatesImpl(const std::filesystem::path& dir, double scale) {
    std::vector<cv::Mat> out;
    auto loadFrom = [&out, scale](const std::filesystem::path& path) {
        if (!std::filesystem::exists(path)) {
            return;
        }
        for (const auto& file : std::filesystem::directory_iterator(path)) {
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = TemplateMatcher::imreadUnicode(file.path(), cv::IMREAD_UNCHANGED);
            if (img.empty() || img.channels() != 4) {
                continue;
            }
            img = ensure8U(img);
            std::vector<cv::Mat> channels;
            cv::split(img, channels);
            cv::Mat binary;
            cv::threshold(channels[3], binary, 128, 255, cv::THRESH_BINARY);
            if (std::isfinite(scale) && std::abs(scale - 1.0) > 0.01) {
                const int width = std::max(1, static_cast<int>(std::lround(binary.cols * scale)));
                const int height = std::max(1, static_cast<int>(std::lround(binary.rows * scale)));
                cv::resize(binary, binary, cv::Size(width, height), 0.0, 0.0, cv::INTER_NEAREST);
                cv::threshold(binary, binary, 128, 255, cv::THRESH_BINARY);
            }
            out.push_back(binary);
        }
    };
    loadFrom(dir);
    return out;
}
} // namespace

std::vector<cv::Mat> TemplateMatcher::loadAlphaBinaryTemplates(const std::filesystem::path& dir) {
    return loadAlphaBinaryTemplatesImpl(dir, 1.0);
}

std::vector<cv::Mat> TemplateMatcher::loadScaledAlphaBinaryTemplates(const std::filesystem::path& dir, double scale) {
    scale = std::clamp(scale, 0.35, 3.0);
    return loadAlphaBinaryTemplatesImpl(dir, scale);
}

std::pair<std::string, double> TemplateMatcher::matchGray(
    const cv::Mat& roi_gray,
    const std::unordered_map<std::string, std::vector<cv::Mat>>& templates) {
    std::string best;
    double best_score = 0.0;
    thread_local cv::Mat res;
    for (const auto& [name, list] : templates) {
        for (const auto& tpl : list) {
            if (tpl.rows > roi_gray.rows || tpl.cols > roi_gray.cols) {
                continue;
            }
            cv::matchTemplate(roi_gray, tpl, res, cv::TM_CCOEFF_NORMED);
            double max_val = 0.0;
            cv::minMaxLoc(res, nullptr, &max_val);
            if (std::isfinite(max_val) && max_val > best_score) {
                best_score = max_val;
                best = name;
            }
        }
    }
    return {best, best_score};
}

std::pair<std::string, double> TemplateMatcher::matchMasked(
    const cv::Mat& roi_bgr,
    const std::unordered_map<std::string, std::vector<MaskedTemplate>>& templates) {
    std::string best;
    double best_score = 0.0;
    thread_local cv::Mat res;
    for (const auto& [name, list] : templates) {
        for (const auto& tpl : list) {
            if (tpl.image.rows > roi_bgr.rows || tpl.image.cols > roi_bgr.cols) {
                continue;
            }
            if (tpl.mask.empty()) {
                cv::matchTemplate(roi_bgr, tpl.image, res, cv::TM_CCOEFF_NORMED);
            } else {
                cv::matchTemplate(roi_bgr, tpl.image, res, cv::TM_CCOEFF_NORMED, tpl.mask);
            }
            double max_val = 0.0;
            cv::minMaxLoc(res, nullptr, &max_val);
            if (std::isfinite(max_val) && max_val > best_score) {
                best_score = max_val;
                best = name;
            }
        }
    }
    return {best, best_score};
}

} // namespace pubg

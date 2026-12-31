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
    std::error_code ec;
    return file.is_regular_file(ec) && !ec && hasExtensionIgnoreCase(file.path(), L".png");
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
    std::error_code ec;
    if (width <= 0 || height <= 0 || !std::filesystem::exists(directory, ec) || ec) return templates;
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& file = *it;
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
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) {
        std::cerr << "[templates] missing weapon dir " << utf8Path(dir) << "\n";
        return out;
    }
    static const cv::Mat kDilate5x5 = cv::Mat::ones(5, 5, CV_8U);
    cv::Mat gray_scratch;
    for (std::filesystem::directory_iterator w_it(dir, ec), w_end; !ec && w_it != w_end; w_it.increment(ec)) {
        const auto& weapon_dir = *w_it;
        std::error_code dir_ec;
        if (!weapon_dir.is_directory(dir_ec) || dir_ec) {
            continue;
        }
        const std::string weapon = utf8Path(weapon_dir.path().filename());
        for (std::filesystem::directory_iterator f_it(weapon_dir.path(), dir_ec), f_end;
             !dir_ec && f_it != f_end; f_it.increment(dir_ec)) {
            const auto& file = *f_it;
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = imreadUnicode(file.path(), cv::IMREAD_COLOR);
            if (img.empty()) {
                continue;
            }
            cv::Mat edges;
            preprocessWeapon(img, gray_scratch, edges);
            cv::Mat mask;
            cv::dilate(edges, mask, kDilate5x5, {-1, -1}, 1);
            if (cv::countNonZero(mask) == 0) {
                continue;
            }
            out.push_back({weapon, std::move(edges), std::move(mask)});
        }
    }
    std::cerr << "[templates] weapon templates: " << out.size() << "\n";
    return out;
}

std::unordered_map<std::string, std::vector<cv::Mat>> TemplateMatcher::loadGrayTemplates(const std::filesystem::path& dir) {
    std::unordered_map<std::string, std::vector<cv::Mat>> out;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) {
        return out;
    }
    for (std::filesystem::directory_iterator i_it(dir, ec), i_end; !ec && i_it != i_end; i_it.increment(ec)) {
        const auto& item_dir = *i_it;
        std::error_code dir_ec;
        if (!item_dir.is_directory(dir_ec) || dir_ec) {
            continue;
        }
        const std::string name = utf8Path(item_dir.path().filename());
        for (std::filesystem::directory_iterator f_it(item_dir.path(), dir_ec), f_end;
             !dir_ec && f_it != f_end; f_it.increment(dir_ec)) {
            const auto& file = *f_it;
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
                cv::extractChannel(img, gray, 0);
            } else if (img.channels() == 1) {
                gray = img;
            } else {
                continue;
            }
            out[name].push_back(std::move(gray));
        }
    }
    return out;
}

std::unordered_map<std::string, std::vector<MaskedTemplate>> TemplateMatcher::loadMaskedTemplates(const std::filesystem::path& dir) {
    std::unordered_map<std::string, std::vector<MaskedTemplate>> out;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || ec) {
        return out;
    }
    for (std::filesystem::directory_iterator i_it(dir, ec), i_end; !ec && i_it != i_end; i_it.increment(ec)) {
        const auto& item_dir = *i_it;
        std::error_code dir_ec;
        if (!item_dir.is_directory(dir_ec) || dir_ec) {
            continue;
        }
        const std::string name = utf8Path(item_dir.path().filename());
        for (std::filesystem::directory_iterator f_it(item_dir.path(), dir_ec), f_end;
             !dir_ec && f_it != f_end; f_it.increment(dir_ec)) {
            const auto& file = *f_it;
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
                cv::cvtColor(img, bgr, cv::COLOR_BGRA2BGR);
                cv::extractChannel(img, mask, 3);
                cv::threshold(mask, mask, 1, 255, cv::THRESH_BINARY);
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
                cv::Mat ch0;
                cv::extractChannel(img, ch0, 0);
                cv::cvtColor(ch0, bgr, cv::COLOR_GRAY2BGR);
                cv::extractChannel(img, mask, 1);
                cv::threshold(mask, mask, 1, 255, cv::THRESH_BINARY);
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
            out[name].push_back({name, std::move(bgr), std::move(mask)});
        }
    }
    return out;
}

namespace {
std::vector<cv::Mat> loadAlphaBinaryTemplatesImpl(const std::filesystem::path& dir, double scale) {
    std::vector<cv::Mat> out;
    auto loadFrom = [&out, scale](const std::filesystem::path& path) {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec) {
            return;
        }
        for (std::filesystem::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& file = *it;
            if (!isPngFile(file)) {
                continue;
            }
            cv::Mat img = TemplateMatcher::imreadUnicode(file.path(), cv::IMREAD_UNCHANGED);
            if (img.empty() || img.channels() != 4) {
                continue;
            }
            img = ensure8U(img);
            cv::Mat binary;
            cv::extractChannel(img, binary, 3);
            cv::threshold(binary, binary, 128, 255, cv::THRESH_BINARY);
            if (std::isfinite(scale) && std::abs(scale - 1.0) > 0.01) {
                const int width = std::max(1, static_cast<int>(std::lround(binary.cols * scale)));
                const int height = std::max(1, static_cast<int>(std::lround(binary.rows * scale)));
                cv::resize(binary, binary, cv::Size(width, height), 0.0, 0.0, cv::INTER_NEAREST);
                cv::threshold(binary, binary, 128, 255, cv::THRESH_BINARY);
            }
            out.push_back(std::move(binary));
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
    const std::string* best_name = nullptr;
    double best_score = 0.0;
    thread_local cv::Mat res;
    for (const auto& [name, list] : templates) {
        for (const auto& tpl : list) {
            if (tpl.rows > roi_gray.rows || tpl.cols > roi_gray.cols) {
                continue;
            }
            cv::matchTemplate(roi_gray, tpl, res, cv::TM_CCOEFF_NORMED);
            double max_val = 0.0;
            if (res.rows == 1 && res.cols == 1) {
                max_val = static_cast<double>(*res.ptr<float>(0));
            } else {
                cv::minMaxLoc(res, nullptr, &max_val);
            }
            if (std::isfinite(max_val) && max_val > best_score) {
                best_score = max_val;
                best_name = &name;
            }
        }
    }
    return {best_name ? *best_name : std::string{}, best_score};
}

std::pair<std::string, double> TemplateMatcher::matchMasked(
    const cv::Mat& roi_bgr,
    const std::unordered_map<std::string, std::vector<MaskedTemplate>>& templates) {
    const std::string* best_name = nullptr;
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
            if (res.rows == 1 && res.cols == 1) {
                max_val = static_cast<double>(*res.ptr<float>(0));
            } else {
                cv::minMaxLoc(res, nullptr, &max_val);
            }
            if (std::isfinite(max_val) && max_val > best_score) {
                best_score = max_val;
                best_name = &name;
            }
        }
    }
    return {best_name ? *best_name : std::string{}, best_score};
}

} // namespace pubg

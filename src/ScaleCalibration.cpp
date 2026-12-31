#include "ScaleCalibration.hpp"
#include "TemplateMatcher.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_set>

namespace pubg {
namespace {
cv::Mat preprocess(const cv::Mat& input, const std::string& region) {
    if (region != "weapon_region") {
        cv::Mat gray;
        if (input.channels() == 1) return input;
        cv::cvtColor(input, gray, input.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
        return gray;
    }
    cv::Mat bgr;
    if (input.channels() == 4) cv::cvtColor(input,bgr,cv::COLOR_BGRA2BGR);
    else if (input.channels() == 1) cv::cvtColor(input,bgr,cv::COLOR_GRAY2BGR);
    else bgr=input;
    return TemplateMatcher::preprocessWeapon(bgr);
}

bool supportedImage(const cv::Mat& image) {
    return !image.empty() && image.depth() == CV_8U &&
        (image.channels() == 1 || image.channels() == 3 || image.channels() == 4);
}
class PreparedTemplate {
public:
    PreparedTemplate(const cv::Mat& reference, const std::string& region)
        : is_weapon_(region == "weapon_region"), reference_(preprocess(reference,region)) {
        if(is_weapon_) {
            static const cv::Mat kDilate5x5 = cv::Mat::ones(5,5,CV_8U);
            cv::dilate(reference_,mask_,kDilate5x5,{-1,-1},1);
            mask_nonzero_ = cv::countNonZero(mask_);
        }
    }
    std::optional<double> score(const cv::Mat& roi, cv::Mat& result_scratch,
                                cv::Mat& gray_scratch, cv::Mat& edges_scratch) const {
        if(roi.empty() || reference_.empty() || reference_.rows>roi.rows || reference_.cols>roi.cols) return std::nullopt;
        if(is_weapon_) {
            if(mask_nonzero_==0) return std::nullopt;
            TemplateMatcher::preprocessWeapon(roi, gray_scratch, edges_scratch);
            if(cv::countNonZero(edges_scratch)<5) return std::nullopt;
            cv::matchTemplate(edges_scratch,reference_,result_scratch,cv::TM_CCORR_NORMED,mask_);
        } else {
            if (roi.channels() == 1) {
                cv::matchTemplate(roi,reference_,result_scratch,cv::TM_CCOEFF_NORMED);
            } else {
                cv::cvtColor(roi, gray_scratch, roi.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
                cv::matchTemplate(gray_scratch,reference_,result_scratch,cv::TM_CCOEFF_NORMED);
            }
        }
        double maximum=0; cv::minMaxLoc(result_scratch,nullptr,&maximum);
        return std::isfinite(maximum)?std::optional(maximum):std::nullopt;
    }
private:
    bool is_weapon_ = false;
    cv::Mat reference_;
    cv::Mat mask_;
    int mask_nonzero_ = 0;
};
}
std::optional<double> matchRegionTemplate(const cv::Mat& roi,const cv::Mat& reference,const std::string& region) {
    if(!supportedImage(roi) || !supportedImage(reference)) return std::nullopt;
    thread_local cv::Mat result_scratch, gray_scratch, edges_scratch;
    return PreparedTemplate(reference,region).score(roi, result_scratch, gray_scratch, edges_scratch);
}
std::optional<double> TemplateScaleCalibrator::score(const cv::Mat& roi,const cv::Mat& reference,const std::string& region) const {
    return matchRegionTemplate(roi,reference,region);
}
std::optional<ScaleCalibrationResult> TemplateScaleCalibrator::calibrate(const ScaleCalibrationRequest& request) const {
    if(!supportedImage(request.source) || !supportedImage(request.reference) || request.base.width<=0 || request.base.height<=0 ||
        request.base.width>2000 || request.base.height>2000) return std::nullopt;
    const PreparedTemplate reference(request.reference,request.region);
    const cv::Mat prepared_source = request.region == "weapon_region"
        ? (request.source.channels() == 3 ? request.source : [&] {
            cv::Mat bgr;
            cv::cvtColor(request.source, bgr, request.source.channels() == 4 ? cv::COLOR_BGRA2BGR : cv::COLOR_GRAY2BGR);
            return bgr;
        }())
        : (request.source.channels() == 1 ? request.source : [&] {
            cv::Mat gray;
            cv::cvtColor(request.source, gray, request.source.channels() == 4 ? cv::COLOR_BGRA2GRAY : cv::COLOR_BGR2GRAY);
            return gray;
        }());
    ScaleCalibrationResult best{{std::clamp(request.start.width,1,2000),std::clamp(request.start.height,1,2000)},
        -std::numeric_limits<double>::infinity()};
    std::unordered_set<std::uint32_t> evaluated;
    evaluated.reserve(2048);
    thread_local cv::Mat resized;
    thread_local cv::Mat result_scratch, gray_scratch, edges_scratch;
    auto consider=[&](int w,int h) {
        if(w<=0 || h<=0 || w>2000 || h>2000) return;
        const std::uint32_t key = (static_cast<std::uint32_t>(w) << 16U) | static_cast<std::uint32_t>(h);
        if (!evaluated.insert(key).second) return;
        cv::resize(prepared_source,resized,{w,h},0,0,cv::INTER_AREA);
        if(const auto score=reference.score(resized, result_scratch, gray_scratch, edges_scratch); score && *score>best.score) best={{w,h},*score};
    };
    auto scaled=[](int base,int percent) {return std::max(1,static_cast<int>(std::lround(base*percent/100.0)));};
    const int min_w=scaled(request.base.width,50),max_w=std::min(2000,scaled(request.base.width,220));
    const int min_h=scaled(request.base.height,50),max_h=std::min(2000,scaled(request.base.height,220));
    const int step_w=std::max(1,request.base.width/20),step_h=std::max(1,request.base.height/20);
    for(int w=min_w;w<=max_w;w+=step_w) for(int h=min_h;h<=max_h;h+=step_h) consider(w,h);
    consider(std::max(1,request.start.width),std::max(1,request.start.height)); consider(max_w,max_h);
    const int fine_w_min=std::max(min_w,best.size.width-step_w*2),fine_w_max=std::min(max_w,best.size.width+step_w*2);
    const int fine_h_min=std::max(min_h,best.size.height-step_h*2),fine_h_max=std::min(max_h,best.size.height+step_h*2);
    for(int w=fine_w_min;w<=fine_w_max;++w) for(int h=fine_h_min;h<=fine_h_max;++h) consider(w,h);
    return std::isfinite(best.score)?std::optional(best):std::nullopt;
}
} // namespace pubg

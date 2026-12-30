#include "ScaleCalibration.hpp"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

int main() {
    try {
        auto require=[](bool ok,const char* message) {if(!ok) throw std::runtime_error(message);};
        cv::Mat reference(8,8,CV_8UC3);
        cv::RNG random(714); random.fill(reference,cv::RNG::UNIFORM,0,256);
        cv::Mat source; cv::resize(reference,source,{16,16},0,0,cv::INTER_NEAREST);
        pubg::TemplateScaleCalibrator concrete;
        const pubg::IRegionScaleCalibrator& algorithm=concrete;
        const pubg::ScaleCalibrationRequest request{source,reference,"weapon1_name_region",{8,8},{8,8}};
        const auto result=algorithm.calibrate(request);
        require(result && result->size==pubg::RegionSize{8,8} && result->score>0.9999,"scale calibration failed known resize");
        cv::Mat resized; cv::resize(source,resized,{8,8},0,0,cv::INTER_AREA);
        require(algorithm.score(resized,reference,request.region).value_or(0)>0.9999,"preview score differs from calibration");
        require(!algorithm.calibrate({}),"empty inputs accepted");
        auto invalid=request; invalid.base={0,8};
        require(!algorithm.calibrate(invalid),"invalid search bounds accepted");
        invalid=request; invalid.source=cv::Mat(8,8,CV_32FC3);
        require(!algorithm.calibrate(invalid),"unsupported pixel depth accepted");
        require(!algorithm.score({},reference,request.region),"empty preview accepted");
        const auto repeated=algorithm.calibrate(request);
        require(repeated && repeated->size==result->size && repeated->score==result->score,"search is not repeatable");
        cv::Mat weapon_ref(24,48,CV_8UC3,cv::Scalar(0));
        cv::rectangle(weapon_ref,{8,6},{38,18},cv::Scalar(255,255,255),2);
        cv::line(weapon_ref,{12,12},{34,12},cv::Scalar(255,255,255),2);
        cv::Mat weapon_src; cv::resize(weapon_ref,weapon_src,{96,48},0,0,cv::INTER_NEAREST);
        const auto weapon_res=algorithm.calibrate({weapon_src,weapon_ref,"weapon_region",{48,24},{48,24}});
        require(weapon_res && weapon_res->size==pubg::RegionSize{48,24} && weapon_res->score>0.99,
            "weapon_region edge scale calibration failed");
        std::cout<<"Independent template-calibration strategy, known scale, score and invalid inputs passed\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
}

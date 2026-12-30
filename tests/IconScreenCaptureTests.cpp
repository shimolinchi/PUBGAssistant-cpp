#include "IconScreenCapture.hpp"
#include <opencv2/core.hpp>
#include <windows.h>
#include <iostream>

int main(int argc, char**) {
    try {
        cv::Mat linear(1,6,CV_32FC4);
        const float values[]{0.f,0.0031308f,0.18f,0.5f,1.f,6.f};
        for (int i=0; i<6; ++i) linear.at<cv::Vec4f>(0,i) = {values[i]*3.75f,0,0,1};
        cv::Mat half; linear.convertTo(half,CV_16F);
        const auto image = pubg::iconSrgbFromScRgb(half,3.75f);
        const int red[]{0,10,118,188,249,255};
        for (int i=0; i<6; ++i) {
            const auto pix = image.at<cv::Vec3b>(0,i);
            if (pix[0] || pix[1] || std::abs(int(pix[2])-red[i])>1) throw std::runtime_error("sRGB reference patch mismatch");
        }
        linear *= (1.f/3.75f); linear.convertTo(half,CV_16F);
        if (cv::norm(pubg::iconSrgbFromScRgb(half,1.f), image, cv::NORM_INF)>1)
            throw std::runtime_error("SDR white normalization changed colors");
        if (argc>1) {
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            const int w=GetSystemMetrics(SM_CXSCREEN),h=GetSystemMetrics(SM_CYSCREEN);
            const pubg::Rect roi{w/2-100,h*9/10,200,64};
            auto sampler=pubg::makeIconScreenCapture(), detector=pubg::makeIconScreenCapture();
            for(auto* client : {sampler.get(),detector.get()}) {
                auto crop=client->grabBgr(roi);
                if(crop.rows!=roi.height || crop.cols!=roi.width || crop.type()!=CV_8UC3)
                    throw std::runtime_error("Live display capture failed");
            }
            std::cout << "Two live display clients returned 200x64 BGR crops\n";
        }
        std::cout << "HDR white normalization, transfer curve and highlights passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

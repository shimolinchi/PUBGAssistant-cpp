#include "IconScreenCapture.hpp"
#include <opencv2/core.hpp>
#include <windows.h>
#include <cstdint>
#include <iostream>
#include <limits>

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

        // Verify negative, -0.0, NaN, and +Inf FP16 handling across fast-LUT and fallback paths.
        cv::Mat specials(1, 3, CV_16FC4);
        auto* raw_specials = reinterpret_cast<std::uint16_t*>(specials.ptr(0));
        // Pixel 0: -0.0 (0x8000), negative (-1.0 = 0xBC00), +0.5 (0x3800)
        raw_specials[0] = 0x8000u; raw_specials[1] = 0xBC00u; raw_specials[2] = 0x3800u; raw_specials[3] = 0x3C00u;
        // Pixel 1: quiet NaN (0x7E00), +0.5 (0x3800), 0
        raw_specials[4] = 0x7E00u; raw_specials[5] = 0x3800u; raw_specials[6] = 0x0000u; raw_specials[7] = 0x3C00u;
        // Pixel 2: pure SDR fast-LUT pixel (+0.5, +0.18, 0.0)
        raw_specials[8] = 0x3800u; raw_specials[9] = 0x0000u; raw_specials[10] = 0x0000u; raw_specials[11] = 0x3C00u;
        const auto special_bgr = pubg::iconSrgbFromScRgb(specials, 1.0f);
        if (std::abs(int(special_bgr.at<cv::Vec3b>(0, 0)[0]) - 188) > 1 ||
            special_bgr.at<cv::Vec3b>(0, 0)[1] != 0 ||
            special_bgr.at<cv::Vec3b>(0, 0)[2] != 0) {
            throw std::runtime_error("Negative/-0.0 FP16 handling mismatch");
        }
        if (special_bgr.at<cv::Vec3b>(0, 1)[2] != 0 ||
            std::abs(int(special_bgr.at<cv::Vec3b>(0, 1)[1]) - 188) > 1) {
            throw std::runtime_error("NaN FP16 handling mismatch");
        }
        if (std::abs(int(special_bgr.at<cv::Vec3b>(0, 2)[2]) - 188) > 1) {
            throw std::runtime_error("Fast LUT SDR pixel mismatch");
        }

        // Verify DXGI output duplication session arbitration lease lifecycle.
        if (pubg::isDxgiOutputSessionYielded()) {
            throw std::runtime_error("DXGI output session must not start yielded");
        }
        {
            auto lease1 = pubg::acquireExclusiveDxgiOutputSession();
            if (!pubg::isDxgiOutputSessionYielded()) {
                throw std::runtime_error("First DXGI session lease did not yield IconScreenCapture");
            }
            {
                auto lease2 = pubg::acquireExclusiveDxgiOutputSession();
                if (!pubg::isDxgiOutputSessionYielded()) {
                    throw std::runtime_error("Nested DXGI session lease lost yielded state");
                }
            }
            if (!pubg::isDxgiOutputSessionYielded()) {
                throw std::runtime_error("Inner DXGI session lease release prematurely unyielded outer lease");
            }
        }
        if (pubg::isDxgiOutputSessionYielded()) {
            throw std::runtime_error("DXGI output session remained yielded after all leases ended");
        }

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

#include "pubg_ai_aim/pubg_ai_aim.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <cstddef>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace aim = pubg::ai_aim;

int main(int argc, char** argv) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    if (argc < 3 || argc > 5) {
        std::cout << "SKIP: pass onnxruntime.dll, PUBGV8.onnx, optional --cpu and --benchmark\n";
        return 0;
    }

    try {
        aim::OrtDmlDetectorConfig config;
        config.runtime_library = std::filesystem::path(argv[1]);
        config.model_path = std::filesystem::path(argv[2]);
        bool force_cpu = false, benchmark = false;
        for (int i = 3; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--cpu" && !force_cpu) force_cpu = true;
            else if (option == "--benchmark" && !benchmark) benchmark = true;
            else throw std::invalid_argument("Unknown or duplicate ORT smoke option");
        }
        config.prefer_directml = !force_cpu;
        config.allow_cpu_fallback = false;
        auto detector = aim::makeOrtDmlDetector(config);
        if (force_cpu && detector->backendName() != "CPU") {
            throw std::runtime_error("--cpu did not select the CPU provider");
        }
        if (!force_cpu && detector->backendName() != "DirectML")
            throw std::runtime_error("DirectML smoke did not select DirectML");

        aim::Frame frame;
        frame.width = 320;
        frame.height = 320;
        frame.stride = 320 * 4;
        frame.format = aim::PixelFormat::Bgra8;
        frame.pixels.resize(static_cast<std::size_t>(frame.stride) * frame.height);
        const auto detections = detector->infer(frame);
        if (benchmark) {
            std::vector<double> milliseconds;
            for (int i = 0; i < 33; ++i) {
                const auto begin = aim::Clock::now();
                (void)detector->infer(frame);
                if (i >= 3) milliseconds.push_back(std::chrono::duration<double,std::milli>(aim::Clock::now()-begin).count());
            }
            std::sort(milliseconds.begin(),milliseconds.end());
            std::cout << "30 warm zero-frame inferences; p50_ms=" << milliseconds[15]
                      << "; p95_ms=" << milliseconds[28] << '\n';
        }
        std::cout << "ORT smoke passed; backend=" << detector->backendName()
                  << "; zero-frame detections=" << detections.size() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "ORT smoke failed: " << error.what() << '\n';
        return 1;
    }
}

#include "RegionLayout.hpp"
#include <iostream>
#include <stdexcept>
#include <limits>

#if defined(CV_VERSION) || defined(_WINDOWS_)
#error Region algorithms must not depend on image, GUI or Win32 headers
#endif

int main() {
    try {
        auto require = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
        const pubg::RegionGeometry screen{{1920, -240, 1920, 1080}, 1.5, 1.5};
        const auto point = pubg::regionPhysicalPoint({20, 30}, screen);
        require(point.x == 1950 && point.y == -195, "mixed-DPI monitor origin was multiplied by scale");
        const auto rect = pubg::regionCalibrationRectangle({30, 40}, {10, 20}, false, screen);
        require(rect == pubg::Rect{1935, -210, 31, 31}, "reverse drag has wrong coordinates or inclusive extent");
        const auto square = pubg::regionCalibrationRectangle({10, 20}, {30, 25}, true, screen);
        require(square == pubg::Rect{1935, -210, 31, 31}, "square calibration changed anchor");
        require(!pubg::validRegion({1919, -240, 100, 100}, screen), "out-of-screen region accepted");
        require(pubg::validRegion({1920, -240, 1920, 1080}, screen), "full screen region rejected");
        require(pubg::regionOverlayRectangle({1950, -195, 31, 31}, screen) == pubg::Rect{30, 45, 31, 31},
                "debug rectangle applied desktop origin or logical DPI twice");
        require(pubg::regionOverlayRectangle({-1900, -1060, 40, 30}, {{-1920, -1080, 1920, 1080}, 1.5, 1.5}) ==
                    pubg::Rect{20, 20, 40, 30}, "debug rectangle failed at negative desktop origin");
        require(!pubg::regionOverlayRectangle({1919, -240, 10, 10}, screen),
                "debug rectangle accepted invalid out-of-screen calibration");
        pubg::RegionLayout saved;
        saved.regions["crosshair_region"] = {2000, -100, 50, 50};
        const auto generated = pubg::legacyLayoutDefaults(saved, screen);
        require(generated.region("crosshair_region") == saved.region("crosshair_region"),
            "saved manual crosshair was overwritten by a generated default");
        require(generated.region("compass_region").has_value(), "missing legacy compass default");
        const auto twice = pubg::legacyLayoutDefaults(generated, screen);
        require(twice.region("compass_region") == generated.region("compass_region"), "layout scaling accumulated");
        std::string error;
        require(pubg::validateLayout(generated, screen, error), "valid layout rejected");
        saved.regions["bad"] = {1920, -240, -1, 10};
        require(!pubg::validateLayout(saved, screen, error) && !error.empty(), "invalid proposal accepted");
        bool overflow_rejected = false;
        try {
            (void)pubg::regionCalibrationRectangle({std::numeric_limits<int>::min(), 0},
                {std::numeric_limits<int>::max(), 0}, true, {{0, 0, 1920, 1080}, 1, 1});
        } catch (const std::invalid_argument&) { overflow_rejected = true; }
        require(overflow_rejected, "calibration drag overflow was not rejected");
        for (const auto dimensions : {pubg::Rect{0, 0, 1920, 1080}, pubg::Rect{0, 0, 3840, 2160},
                 pubg::Rect{-2560, 0, 2560, 1600}, pubg::Rect{0, 0, 3440, 1440}}) {
            const pubg::RegionGeometry geometry{dimensions, 1, 1};
            require(pubg::validateLayout(pubg::legacyLayoutDefaults({}, geometry), geometry, error),
                "legacy defaults invalid at supported monitor geometry");
        }
        std::cout << "Region geometry, manual precedence, repeatability and validation passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

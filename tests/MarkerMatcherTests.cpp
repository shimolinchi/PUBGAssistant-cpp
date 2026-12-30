#include "MarkerMatcher.hpp"
#include "MapGeometry.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Map geometry/matching must not depend on host/config/UI
#endif
#include <opencv2/imgproc.hpp>
#include <iostream>
#include <limits>
#include <stdexcept>
int main() {
    try {
        auto require = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
        cv::Mat point(9, 11, CV_8UC1, cv::Scalar(0));
        cv::rectangle(point, {2, 1}, {8, 5}, cv::Scalar(255), -1);
        cv::line(point, {5, 5}, {5, 8}, cv::Scalar(255), 1);
        pubg::MarkerMatcher matcher({point});
        cv::Mat mask(64, 64, CV_8UC1, cv::Scalar(0));
        point.copyTo(mask(cv::Rect(23, 17, point.cols, point.rows)));
        for (const auto search : {pubg::MarkerSearch::Minimap, pubg::MarkerSearch::Elevation, pubg::MarkerSearch::LargeMap}) {
            const auto matches = matcher.match(mask, 0.99, search);
            require(!matches.empty(), "known marker was lost");
            bool correct = false;
            for (const auto& match : matches) correct |= match.x() == 28.5 && match.y() == 26 && match.score > 0.99;
            require(correct, "marker anchor/score changed");
        }
        require(matcher.match({}, 0.5, pubg::MarkerSearch::Minimap).empty(), "empty mask was accepted");
        require(matcher.match(mask, 0.5, pubg::MarkerSearch::LargeMap, [] { return true; }).empty(), "cancelled search continued");
        matcher.setScale(2);
        cv::Mat doubled; cv::resize(point, doubled, {}, 2, 2, cv::INTER_NEAREST);
        mask.setTo(0); doubled.copyTo(mask(cv::Rect(20, 10, doubled.cols, doubled.rows)));
        require(!matcher.match(mask, 0.99, pubg::MarkerSearch::Minimap).empty(), "live template scaling failed");
        matcher.setScale(std::numeric_limits<double>::quiet_NaN());
        require(!matcher.match(mask, 0.99, pubg::MarkerSearch::Minimap).empty(), "invalid scale destroyed valid templates");
        require(pubg::minimapDistance(20, 40, {0, 0, 40, 80}) == 0, "non-square minimap used width for vertical center");
        require(pubg::mapDistance(-2147483647.0, 0, 2147483647.0, 0, 1000) == 4294967294.0, "manual coordinate subtraction overflowed");
        require(!pubg::mapNormalizedPoint(2, 0, {0, 0, 100, 100}), "out-of-map normalized coordinate was accepted");
        require(pubg::mapNormalizedPoint(0, 0, {-1920, 100, 100, 80}) == std::pair{-1870.0, 140.0}, "map desktop origin was lost");
        std::cout << "Three marker strategies, anchors, scale/cancel and map geometry boundaries passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

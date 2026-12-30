#include "SniperBreathControl.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Scope tracking must depend on frame/layout data, not the host
#endif
#include <opencv2/imgproc.hpp>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
class Layout final : public pubg::IRegionLayoutSource {
public:
    std::shared_ptr<pubg::RegionLayout> value = std::make_shared<pubg::RegionLayout>();
    Layout() {
        for (const auto* name : {"scope_top_edge_4x_region", "scope_top_edge_6x_region", "scope_top_edge_8x_region", "edge"})
            value->regions[name] = {0, 1000, 64, 64};
    }
    std::shared_ptr<const pubg::RegionLayout> layoutSnapshot() const override { return value; }
};
class Capture final : public pubg::IFrameCapture {
public:
    int edge = 20; bool unavailable = false, blank = false;
    cv::Mat grabBgr(const pubg::Rect&) const override {
        if (unavailable) return {};
        cv::Mat result(64, 64, CV_8UC3, cv::Scalar(0, 0, 0));
        if (!blank) result.rowRange(edge, 64).setTo(cv::Scalar(255, 255, 255));
        return result;
    }
};
}
int main() {
    try {
        cv::setNumThreads(1);
        Layout layout; Capture capture;
        pubg::ScopeTrackerSettings edge_settings;
        edge_settings.min_gradient = 0.05;
        pubg::ScopeMotionTracker tracker(layout, "edge", edge_settings);
        auto [dy, confidence, found] = tracker.detectMotion(capture);
        require(found && dy == 0 && confidence >= 0.25, "first valid scope edge was not anchored");
        capture.edge = 23;
        std::tie(dy, confidence, found) = tracker.detectMotion(capture);
        require(found && std::abs(dy - 3) < 1e-6, "known vertical edge movement changed");
        capture.unavailable = true;
        require(!std::get<2>(tracker.detectMotion(capture)), "empty frame produced scope movement");
        capture.unavailable = false; capture.edge = 30;
        require(std::get<0>(tracker.detectMotion(capture)) == 0, "capture gap replayed old edge displacement");
        auto next = std::make_shared<pubg::RegionLayout>(*layout.value);
        next->regions["edge"].top += 100;
        layout.value = next;
        require(std::get<0>(tracker.detectMotion(capture)) == 0, "new calibration was compared to old desktop edge");
        pubg::SniperBreathControl breath(&layout);
        pubg::SniperBreathSettings settings;
        settings.scope_delay = 0; settings.confirm_frames = 1; settings.max_step = 2; settings.edge = edge_settings;
        breath.configure(settings); breath.toggle("4", 10);
        capture.edge = 20;
        require(!breath.track(capture, "4", 10, false), "confirmation emitted movement");
        require(!breath.track(capture, "4", 10.1, false), "tracker anchor emitted movement");
        capture.edge = 23;
        const auto movement = breath.track(capture, "4", 10.2, false);
        require(movement && *movement == -2, "sniper movement inversion/clamp changed");
        require(!breath.track(capture, "4", 10.3, true), "physical movement did not pause tracking");
        capture.edge = 28;
        require(!breath.track(capture, "4", 10.4, false), "movement resume replayed stale displacement");
        capture.blank = true;
        require(!breath.track(capture, "4", 20, false) && !breath.active(), "lost scope did not stop after timeout");
        breath.toggle("6", 30); breath.toggle("6", 30.1);
        require(!breath.active(), "second scope toggle did not stop");
        pubg::SniperBreathControl no_regions(nullptr); no_regions.toggle("4", 0);
        require(!no_regions.active(), "missing layout source enabled sniper control");
        std::cout << "Scope edge displacement, capture/layout reset, confirmation, inversion/clamp, movement and timeout passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

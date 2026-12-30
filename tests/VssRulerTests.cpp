#include "CrosshairTracker.hpp"
#include "WeaponRulers.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Crosshair tracking and ruler models must be independent of platform/config/UI
#endif
#include "SpecialAssistants.hpp"
#include "Config.hpp"
#include "RegionManager.hpp"
#include "MouseMotionTestSupport.hpp"
#include <opencv2/imgproc.hpp>
#include <fstream>
#include <iostream>
#include <limits>
using namespace std::chrono_literals;
namespace {
std::mutex drawing_mutex;
std::vector<pubg::OverlayCommand> drawing;
std::vector<pubg::OverlayCommand> commands() {
    std::lock_guard lock(drawing_mutex);
    return drawing;
}
bool hasText(const std::string& value) {
    for (const auto& command : commands())
        if (command.text == value)
            return true;
    return false;
}
} // namespace
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) {
    return false;
}
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand> value) {
    std::lock_guard lock(drawing_mutex);
    drawing = std::move(value);
}
void OverlayWindow::clear() {
    std::lock_guard lock(drawing_mutex);
    drawing.clear();
}
void OverlayWindow::close() {}
void OverlayWindow::pumpMessages() {}
} // namespace pubg
namespace {
using pubg::test::require;
using pubg::test::waitUntil;
cv::Mat circleFrame(int side = 300) {
    cv::Mat image(side, side, CV_8UC3, cv::Scalar(0));
    cv::circle(image, {side / 2, side / 2}, side * 3 / 10, cv::Scalar(255, 255, 255), -1);
    return image;
}
struct CaptureState {
    std::mutex mutex;
    cv::Mat frame = circleFrame();
    std::atomic_int grabs{0}, created{0}, wrong_thread{0};
    std::atomic_bool fail{false};
    std::function<void()> after_grab;
    void set(cv::Mat value) {
        std::lock_guard lock(mutex);
        frame = std::move(value);
    }
};
class Capture final : public pubg::IFrameCapture {
  public:
    explicit Capture(CaptureState& state) : state_(state), owner_(std::this_thread::get_id()) {
        ++state_.created;
    }
    ~Capture() {
        if (owner_ != std::this_thread::get_id())
            ++state_.wrong_thread;
    }
    cv::Mat grabBgr(const pubg::Rect&) const override {
        ++state_.grabs;
        if (state_.fail)
            throw std::runtime_error("injected crosshair capture error");
        cv::Mat value;
        {
            std::lock_guard lock(state_.mutex);
            value = state_.frame;
        }
        if (state_.after_grab)
            state_.after_grab();
        return value;
    }

  private:
    CaptureState& state_;
    std::thread::id owner_;
};
class Layout : public pubg::IRegionLayoutSource {
  public:
    std::shared_ptr<pubg::RegionLayout> value = std::make_shared<pubg::RegionLayout>();
    std::shared_ptr<const pubg::RegionLayout> layoutSnapshot() const override {
        return value;
    }
};
void tracking() {
    for (int side : {90, 180, 300, 600}) {
        const auto point = pubg::circularCrosshairCenter(circleFrame(side));
        require(point && std::abs(point->x - side / 2.) < 2 && std::abs(point->y - side / 2.) < 2,
                "circular crosshair scaling changed");
    }
    require(!pubg::circularCrosshairCenter({}) && !pubg::circularCrosshairCenter(cv::Mat::zeros(300, 300, CV_8UC3)) &&
                !pubg::circularCrosshairCenter(cv::Mat(300, 300, CV_8UC3, cv::Scalar(255, 255, 255))),
            "empty/uniform image produced crosshair");
    cv::Mat line = cv::Mat::zeros(300, 300, CV_8UC3);
    cv::rectangle(line, {20, 140, 260, 20}, cv::Scalar(255, 255, 255), -1);
    require(!pubg::circularCrosshairCenter(line), "noncircular region produced crosshair");
    Layout layout;
    layout.value->regions["crosshair_region"] = {2100, -100, 300, 300};
    CaptureState state;
    double now = 10;
    pubg::CrosshairTracker tracker(layout, [&] { return std::make_unique<Capture>(state); }, [&] { return now; });
    auto point = tracker.sample(1);
    require(point && std::abs(point->x - 2250) < 2 && std::abs(point->y - 50) < 2,
            "crosshair physical origin incorrect");
    now = 10.079;
    require(tracker.sample(1) && state.grabs == 1, "positive cache ignored original 80ms lifetime");
    now = 10.081;
    require(tracker.sample(1) && state.grabs == 2 && state.created == 1, "capture not reused on same worker");
    layout.value = std::make_shared<pubg::RegionLayout>(*layout.value);
    layout.value->regions["crosshair_region"].left += 100;
    now = 10.082;
    point = tracker.sample(1);
    require(point && std::abs(point->x - 2350) < 2 && state.grabs == 3, "layout change retained cached crosshair");
    now = 10.083;
    require(tracker.sample(2) && state.grabs == 4, "mode change reused old crosshair");
    state.set(cv::Mat::zeros(300, 300, CV_8UC3));
    now = 10.2;
    require(!tracker.sample(2), "missing crosshair retained old point");
    now = 10.201;
    const int before = state.grabs;
    require(!tracker.sample(2) && state.grabs == before + 1, "negative cache delayed reacquisition");
    state.fail = true;
    bool failed = false;
    try {
        tracker.sample(2);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    require(failed, "capture error hidden");
    state.fail = false;
    state.set(circleFrame());
    now = 10.21;
    require(tracker.sample(2) && state.created == 2, "capture error did not rebuild adapter");
    now = 10.3;
    state.after_grab = [&] { layout.value = std::make_shared<pubg::RegionLayout>(*layout.value); };
    require(!tracker.sample(2), "old layout capture was published");
    state.after_grab = {};
    tracker.clear();
    require(state.wrong_thread == 0, "capture destroyed on wrong thread");
}
void geometry() {
    for (int height : {1080, 2160})
        for (int i = 0; i <= 32000; ++i) {
            double distance = 100 + i * .01, ratio = (i % 1000) * .0001;
            auto mark = pubg::vssRulerMark(height, 500, 400, distance, ratio);
            require(mark && mark->x == 500 && mark->y == 400 + ratio * height, "VSS geometry differs from original");
        }
    require(pubg::vssRulerMark(1080, 500, 400, 100, 0).has_value(), "valid zero-drop calibration rejected");
    for (double distance : {99.99, 420.01, std::numeric_limits<double>::quiet_NaN()})
        require(!pubg::vssRulerMark(1080, 500, 400, distance, .1), "invalid VSS range accepted");
    require(!pubg::vssRulerMark(1080, 500, 400, 200, {}) &&
                !pubg::vssRulerMark(1080, 500, 400, 200, std::numeric_limits<double>::infinity()),
            "missing/invalid drop rendered");
}
} // namespace
int main() {
    try {
        cv::setNumThreads(1);
        tracking();
        geometry();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty())
            temporary = temporary.parent_path();
        const auto root =
            temporary / ("pubg-vss-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid VSS fixture");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "VSS config fixture failed");
        auto calibrate = [&] {
            config.write([](pubg::Json& data) {
                data["vss_config"] = {{"calib_dists", {100, 420}}, {"calib_drops_ratio", {0, .04}}};
            });
        };
        calibrate();
        pubg::RegionManager::DisplayInfo display;
        display.left = 1920;
        display.top = -200;
        pubg::RegionManager regions(config, display);
        require(regions.setRealRegion("crosshair_region", {2100, -100, 300, 300}), "VSS region fixture failed");
        CaptureState state;
        std::atomic<double> distance{100};
        pubg::SpecialAssistantServices services;
        services.distances = [&] { return pubg::DistanceMap{{"Yellow", distance}}; };
        services.capture = [&] { return std::make_unique<Capture>(state); };
        pubg::SpecialAssistants assistant(config, regions, std::move(services));
        assistant.setManualEnabled("vss", true);
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m"); }), "known VSS frame not rendered");
        for (const auto& command : commands())
            if (command.text == "100m")
                require(std::abs(command.x1 - 360) < 2 && std::abs(command.y1 - 241) < 2,
                        "VSS physical origin not converted to overlay-local coordinates");
        state.set(cv::Mat::zeros(300, 300, CV_8UC3));
        require(waitUntil([] { return hasText("未找到VSS准星"); }), "missing crosshair retained ruler");
        state.set(circleFrame());
        require(waitUntil([] { return hasText("100m"); }), "crosshair did not recover");
        require(regions.setRealRegion("crosshair_region", {2200, -100, 300, 300}), "VSS layout update failed");
        require(waitUntil([] {
                    for (const auto& command : commands())
                        if (command.text == "100m" && std::abs(command.x1 - 460) < 2)
                            return true;
                    return false;
                }),
                "new VSS layout reused old cache");
        config.write([](pubg::Json& data) { data["vss_config"]["calib_dists"] = pubg::Json::array(); });
        require(waitUntil([] { return commands().empty(); }), "missing VSS calibration drew false zero-drop ruler");
        calibrate();
        require(waitUntil([] { return hasText("100m"); }), "VSS calibration reload did not recover");
        state.fail = true;
        require(waitUntil([&] { return commands().empty() && assistant.health().failures > 0; }),
                "VSS capture failure not isolated");
        state.fail = false;
        require(waitUntil([] { return hasText("100m"); }), "VSS capture error did not recover");
        distance = std::numeric_limits<double>::quiet_NaN();
        require(waitUntil([] { return commands().empty(); }), "nonfinite VSS distance rendered");
        distance = 100;
        assistant.setDisplayEnabled(false);
        require(commands().empty(), "VSS disable left frame");
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m"); }), "VSS did not resume");
        assistant.shutdown();
        require(commands().empty() && state.wrong_thread == 0, "VSS shutdown left display/capture on wrong thread");
        std::cout << "64002 exact VSS marks, circular images, 80ms/layout/mode cache, capture reuse/ownership, invalid "
                     "calibration and lifecycle passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

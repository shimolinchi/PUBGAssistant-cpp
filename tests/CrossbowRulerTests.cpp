#include "WeaponRulers.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Crossbow geometry must be independent of platform/config/UI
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
struct State {
    std::mutex mutex;
    cv::Mat frame;
    std::atomic_bool fail{false};
    std::atomic_int created{0}, wrong_thread{0};
    void set(bool circle) {
        cv::Mat value = cv::Mat::zeros(300, 300, CV_8UC3);
        if (circle)
            cv::circle(value, {150, 150}, 90, cv::Scalar(255, 255, 255), -1);
        std::lock_guard lock(mutex);
        frame = std::move(value);
    }
};
class Capture final : public pubg::IFrameCapture {
  public:
    Capture(State& state) : state_(state), owner_(std::this_thread::get_id()) {
        ++state_.created;
    }
    ~Capture() {
        if (owner_ != std::this_thread::get_id())
            ++state_.wrong_thread;
    }
    cv::Mat grabBgr(const pubg::Rect&) const override {
        if (state_.fail)
            throw std::runtime_error("injected crossbow capture failure");
        std::lock_guard lock(state_.mutex);
        return state_.frame;
    }

  private:
    State& state_;
    std::thread::id owner_;
};
void geometry() {
    for (int height : {1080, 2160})
        for (int i = 1; i <= 32000; ++i) {
            double distance = 30 + i * .01, ratio = (i % 1000) * .0002;
            const auto mark = pubg::crossbowRulerMark(height, 500, 400, distance, ratio);
            require(mark && mark->x == 500 && mark->y == 400 + ratio * height, "crossbow mark differs from original");
        }
    require(pubg::crossbowRulerMark(1080, 500, 400, 350, 0).has_value(), "350m/zero drop boundary rejected");
    for (double distance :
         {0., 30., 350.01, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        require(!pubg::crossbowRulerMark(1080, 500, 400, distance, .1), "invalid crossbow distance accepted");
    require(!pubg::crossbowRulerMark(1080, 500, 400, 100, {}) &&
                !pubg::crossbowRulerMark(1080, 500, 400, 100, std::numeric_limits<double>::infinity()),
            "invalid crossbow calibration accepted");
}
} // namespace
int main() {
    try {
        cv::setNumThreads(1);
        geometry();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty())
            temporary = temporary.parent_path();
        const auto root =
            temporary / ("pubg-crossbow-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid crossbow fixture");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "crossbow config fixture failed");
        auto calibrate = [&] {
            config.write([](pubg::Json& data) {
                data["crossbow_config"] = {{"calib_dists", {30, 350}}, {"calib_drops_ratio", {0, 0}}};
                data["vss_config"] = {{"calib_dists", {100, 420}}, {"calib_drops_ratio", {0, 0}}};
            });
        };
        calibrate();
        pubg::RegionManager::DisplayInfo display;
        display.left = -1920;
        display.top = -200;
        pubg::RegionManager regions(config, display);
        require(regions.setRealRegion("crosshair_region", {-1740, -100, 300, 300}), "crossbow region fixture failed");
        State state;
        state.set(true);
        std::atomic<double> distance{100};
        pubg::SpecialAssistantServices services;
        services.distances = [&] { return pubg::DistanceMap{{"Yellow", distance}}; };
        services.capture = [&] { return std::make_unique<Capture>(state); };
        pubg::SpecialAssistants assistant(config, regions, std::move(services));
        assistant.setManualEnabled("crossbow", true);
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m") && commands().size() == 4; }), "crossbow center/ruler not drawn");
        auto frame = commands();
        require(std::abs(frame[0].x1 - 323) < 2 && std::abs(frame[0].y1 - 243) < 2,
                "crossbow center cross lost local coordinates");
        for (const auto& command : frame)
            if (command.text == "100m")
                require(std::abs(command.x1 - 366) < 2 && std::abs(command.y1 - 240) < 2,
                        "crossbow ruler has double monitor offset");
        distance = 30;
        require(waitUntil([] { return !hasText("100m") && commands().size() == 2; }),
                "30m exclusion or center cross changed");
        distance = 350;
        require(waitUntil([] { return hasText("350m"); }), "350m boundary missing");
        distance = std::numeric_limits<double>::quiet_NaN();
        require(waitUntil([] { return commands().size() == 2; }), "NaN crossbow marker rendered");
        distance = 100;
        config.write([](pubg::Json& data) { data["crossbow_config"]["calib_dists"] = pubg::Json::array(); });
        require(waitUntil([] { return commands().size() == 2 && !hasText("100m"); }),
                "missing calibration rendered false zero drop");
        calibrate();
        require(waitUntil([] { return hasText("100m"); }), "crossbow calibration reload failed");
        state.set(false);
        require(waitUntil([] { return hasText("未找到十字弩准星"); }), "missing crosshair retained crossbow marker");
        state.set(true);
        require(waitUntil([] { return hasText("100m"); }), "crossbow crosshair did not resume");
        assistant.setManualEnabled("vss", true);
        require(waitUntil([] { return commands().size() == 6; }),
                "shared tracker did not support both independent rulers");
        require(state.created == 1, "normal scoped-ruler loop recreated capture contexts");
        assistant.setManualEnabled("vss", false);
        state.fail = true;
        require(waitUntil([&] { return commands().empty() && assistant.health().failures > 0; }),
                "crossbow capture failure retained drawing");
        state.fail = false;
        require(waitUntil([] { return hasText("100m"); }), "crossbow capture did not recover");
        assistant.setDisplayEnabled(false);
        require(commands().empty(), "crossbow disable retained drawing");
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m"); }), "crossbow did not restart");
        std::thread first([&] { assistant.shutdown(); }), second([&] { assistant.shutdown(); });
        first.join();
        second.join();
        require(commands().empty() && state.wrong_thread == 0, "crossbow shutdown leaked drawing or capture ownership");
        std::cout << "64000 exact crossbow marks, independent range, center cross, negative monitor origin, shared "
                     "tracker, invalid calibration and recovery passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

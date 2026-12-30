#include "WeaponRulers.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Ruler geometry must not depend on the platform, configuration or UI
#endif
#include "SpecialAssistants.hpp"
#include "Config.hpp"
#include "RegionManager.hpp"
#include "MouseMotionTestSupport.hpp"
#include <fstream>
#include <iostream>
#include <limits>
using namespace std::chrono_literals;
namespace {
std::mutex commands_mutex;
std::vector<pubg::OverlayCommand> drawn;
std::vector<pubg::OverlayCommand> commands() {
    std::lock_guard lock(commands_mutex);
    return drawn;
}
std::atomic_int origin_x{0}, origin_y{0};
bool hasText(const std::string& text) {
    for (const auto& command : commands())
        if (command.text == text)
            return true;
    return false;
}
} // namespace
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring&, int left, int top, int, int, bool, bool) {
    origin_x = left;
    origin_y = top;
    return false;
}
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand> value) {
    std::lock_guard lock(commands_mutex);
    drawn = std::move(value);
}
void OverlayWindow::clear() {
    std::lock_guard lock(commands_mutex);
    drawn.clear();
}
void OverlayWindow::close() {}
void OverlayWindow::pumpMessages() {}
} // namespace pubg
namespace {
using pubg::test::require;
using pubg::test::waitUntil;
void algorithms() {
    for (const auto& [width, height] : {std::pair{1920, 1080}, std::pair{3840, 2160}})
        for (int i = 1; i <= 17500; ++i) {
            double distance = i * .01, ratio = .0001 * i;
            const auto mark = pubg::rocketRulerMark(width, height, distance, ratio);
            require(mark && mark->x == width / 2. &&
                        mark->y == std::min(height / 2. + ratio * (height * .42), height - 10.) &&
                        mark->distance == distance,
                    "rocket geometry differs from original");
        }
    for (double distance :
         {-1., 0., 175.01, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        require(!pubg::rocketRulerMark(1920, 1080, distance, .1), "invalid rocket distance accepted");
    require(pubg::rocketRulerMark(1920, 1080, 175, .1).has_value() && !pubg::rocketRulerMark(0, 1080, 100, .1) &&
                !pubg::rocketRulerMark(1920, 1080, 100, 0) &&
                !pubg::rocketRulerMark(1920, 1080, 100, std::numeric_limits<double>::infinity()),
            "rocket ratio/geometry boundaries wrong");
}
} // namespace
int main() {
    try {
        algorithms();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty())
            temporary = temporary.parent_path();
        const auto root =
            temporary / ("pubg-rocket-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid rocket fixture");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "rocket config fixture failed");
        config.write(
            [](pubg::Json& data) { data["rocket_config"] = {{"calib_dists", {0, 175}}, {"calib_ratios", {.1, .3}}}; });
        pubg::RegionManager::DisplayInfo display;
        display.left = 1920;
        display.top = -200;
        pubg::RegionManager regions(config, display);
        std::atomic<double> distance{100};
        std::atomic_bool fail{false}, block{false}, entered{false}, resume{false};
        pubg::SpecialAssistantServices services;
        services.distances = [&] {
            if (block.exchange(false)) {
                entered = true;
                const auto deadline = pubg::MotionClock::now() + 2s;
                while (!resume && pubg::MotionClock::now() < deadline)
                    std::this_thread::sleep_for(1ms);
            }
            if (fail)
                throw std::runtime_error("injected distance failure");
            return pubg::DistanceMap{{"Yellow", distance}};
        };
        pubg::SpecialAssistants assistant(config, regions, std::move(services));
        assistant.setManualEnabled("rocket", true);
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m"); }), "rocket ruler not published");
        require(origin_x == 1920 && origin_y == -200, "overlay lost physical monitor origin");
        for (const auto& command : commands())
            if (command.type == pubg::OverlayCommand::Type::Text)
                require(command.x1 == 996, "rocket command mixed physical and local coordinates");
        distance = 176;
        require(waitUntil([] { return !hasText("100m") && commands().size() == 1; }),
                "out-of-range rocket retained marker");
        distance = 100;
        fail = true;
        require(waitUntil([] { return commands().empty(); }) && assistant.health().failures > 0,
                "worker exception escaped or retained stale ruler");
        fail = false;
        require(waitUntil([] { return hasText("100m"); }), "rocket did not recover after distance error");
        assistant.setMarkerHex({{"Yellow", "#XX0000"}});
        require(waitUntil([] {
            for (const auto& c : commands())
                if (c.text == "100m" && c.bgr == cv::Scalar(255, 255, 255)) return true;
            return false;
        }), "invalid color did not fall back to white");
        assistant.setMarkerHex({{"Yellow", "#FFFF00"}});
        require(waitUntil([] { return hasText("100m"); }), "rocket color error did not recover");
        block = true;
        require(waitUntil([&] { return entered.load(); }), "old frame fixture did not enter");
        assistant.setDisplayEnabled(false);
        resume = true;
        std::this_thread::sleep_for(70ms);
        require(commands().empty(), "late frame repainted disabled rocket overlay");
        assistant.setDisplayEnabled(true);
        require(waitUntil([] { return hasText("100m"); }), "rocket did not resume");
        assistant.setManualEnabled("rocket", false);
        require(waitUntil([] { return commands().empty(); }), "manual rocket disable retained drawing");
        for (int i = 0; i < 20; ++i) {
            assistant.setDisplayEnabled(false);
            assistant.setDisplayEnabled(true);
        }
        std::thread first([&] { assistant.shutdown(); }), second([&] { assistant.shutdown(); });
        first.join();
        second.join();
        assistant.setDisplayEnabled(true);
        assistant.setManualEnabled("rocket", true);
        std::this_thread::sleep_for(40ms);
        require(commands().empty(), "shutdown resurrected ruler");
        std::cout << "35000 exact rocket marks, range/finite checks, monitor coordinates, injected errors, cancel "
                     "publication and lifecycle passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#include "MinimapRadar.hpp"
#include "ElevationRadar.hpp"
#include "LargeMapRadar.hpp"
#include "MapPointAssistant.hpp"
#include "ScopeExit.hpp"
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace std::chrono_literals;
namespace {
std::atomic_int clears{0};
constexpr int desktop_left = -1920, desktop_top = -1080;
std::mutex draw_mutex;
std::map<const pubg::OverlayWindow*, std::wstring> windows;
std::map<std::wstring, std::vector<pubg::OverlayCommand>> drawings;
std::vector<pubg::OverlayCommand> drawn(const std::wstring& title) {
    std::lock_guard lock(draw_mutex); return drawings[title];
}
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class Predicate> bool wait(Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + 3s;
    while (!predicate() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(1ms);
    return predicate();
}
struct Frames {
    cv::Mat scaled, original;
    std::atomic_bool unavailable{false}, throw_large{false};
    std::mutex mutex; std::condition_variable condition;
    bool block = false, entered = false, release = false;
};
class Capture final : public pubg::IFrameCapture {
public:
    explicit Capture(Frames& frames) : frames_(frames) {}
    cv::Mat grabBgr(const pubg::Rect& rect) const override {
        if (rect.left - desktop_left == 200) {
            std::unique_lock lock(frames_.mutex);
            if (frames_.block) {
                frames_.entered = true; frames_.condition.notify_all();
                frames_.condition.wait(lock, [&] { return frames_.release; });
                frames_.block = false;
            }
            if (frames_.throw_large) throw std::runtime_error("injected map capture failure");
        }
        if (frames_.unavailable) return {};
        return (rect.left - desktop_left == 100 ? frames_.original : frames_.scaled).clone();
    }
private:
    Frames& frames_;
};
}
// No windows or desktop capture are created in this replay test.
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring& title, int, int, int, int, bool, bool) {
    std::lock_guard lock(draw_mutex); windows[this] = title; return true;
}
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand> commands) {
    std::lock_guard lock(draw_mutex); drawings[windows[this]] = std::move(commands);
}
void OverlayWindow::clear() { ++clears; std::lock_guard lock(draw_mutex); drawings[windows[this]].clear(); }
void OverlayWindow::pumpMessages() {}
}
int main() {
    try {
        cv::setNumThreads(1);
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty()) temporary = temporary.parent_path();
        const auto root = temporary /
            ("pubg-maps-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "config/regions");
        const pubg::ScopeExit cleanup([&]() noexcept {
            if (root.parent_path() == temporary) { std::error_code error; std::filesystem::remove_all(root, error); }
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Json profile = {
            {"real_regions", {{"minimap_region", {{"left", 0}, {"top", 0}, {"width", 64}, {"height", 64}}},
                              {"elevation_region", {{"left", 100}, {"top", 0}, {"width", 64}, {"height", 64}}},
                              {"largemap_region", {{"left", 200}, {"top", 0}, {"width", 64}, {"height", 64}}}}},
            {"real_scales", {{"largemap_1km_px", 54.0}}}, {"region_scaling_settings", pubg::Json::object()}};
        for (auto& [name, region] : profile["real_regions"].items()) {
            region["left"] = region["left"].get<int>() + desktop_left;
            region["top"] = region["top"].get<int>() + desktop_top;
        }
        std::ofstream(root / "config/regions/1920_1080.json") << profile.dump();
        cv::Mat mask(9, 11, CV_8UC1, cv::Scalar(0));
        cv::rectangle(mask, {2, 1}, {8, 5}, cv::Scalar(255), -1); cv::line(mask, {5, 5}, {5, 8}, cv::Scalar(255));
        cv::Mat image(9, 11, CV_8UC4, cv::Scalar(255, 255, 255, 0));
        cv::insertChannel(mask, image, 3);
        for (const auto* name : {"minimap", "elevation", "largemap"}) {
            const auto dir = root / "assets/templates/pnt" / name;
            std::filesystem::create_directories(dir); cv::imwrite((dir / "test.png").string(), image);
        }
        Frames frames;
        frames.original = cv::Mat(64, 64, CV_8UC3, cv::Scalar(0)); frames.scaled = frames.original.clone();
        frames.original(cv::Rect(20, 20, 11, 9)).setTo(cv::Scalar(255, 255, 255), mask);
        cv::Mat small; cv::resize(mask, small, {4, 3}, 0, 0, cv::INTER_NEAREST);
        frames.scaled(cv::Rect(20, 20, 4, 3)).setTo(cv::Scalar(255, 255, 255), small);
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load() && config.loadRegionProfile(1920, 1080), "map fixture failed to load");
        pubg::RegionManager::DisplayInfo display; display.left = desktop_left; display.top = desktop_top;
        pubg::RegionManager regions(config, display);
        auto factory = [&] { return std::make_unique<Capture>(frames); };
        const std::vector<pubg::MarkerColor> colors{{"White", {0, 0, 200}, {180, 255, 255}, "#FFFFFF"}};
        {
            pubg::MinimapRadar minimap(config, regions, 200, factory);
            pubg::ElevationRadar elevation(config, regions, 200, factory);
            minimap.setMarkerColors(colors); elevation.setMarkerColors(colors);
            minimap.setDisplay(true); elevation.setDisplay(true);
            minimap.setEnabled(true); elevation.setEnabled(true);
            require(wait([&] { return !minimap.latestTargets().empty() && elevation.measuredElevations().contains("White"); }), "map marker replay failed");
            require(elevation.measuredElevations().at("White") == 29.0 / 64, "elevation marker anchor changed");
            require(wait([&] { return !drawn(L"PUBGAssistant Minimap").empty() && !drawn(L"PUBGAssistant Elevation").empty(); }), "map drawing missing");
            const auto mini = drawn(L"PUBGAssistant Minimap");
            require(mini.front().x1 == 26 && mini.front().y1 == 32, "minimap duplicated monitor origin");
            const auto elev = drawn(L"PUBGAssistant Elevation");
            require(elev.front().x1 == 118 && elev.front().y1 == 18, "elevation rectangle duplicated monitor origin");
            frames.unavailable = true;
            require(wait([&] { return minimap.measuredDistance().empty() && elevation.measuredElevations().empty(); }), "capture failure retained stale map measurements");
            frames.unavailable = false;
            require(wait([&] { return !minimap.latestTargets().empty(); }), "map capture recovery failed");
            minimap.setEnabled(false); elevation.setEnabled(false);
            require(minimap.measuredDistance().empty() && elevation.measuredElevations().empty(), "disabled map detector retained measurements");
        }
        {
            pubg::LargeMapRadar map(config, regions, factory); map.setMarkerColors(colors);
            require(!map.isAwaitingClick(), "idle LargeMapRadar reported awaiting click");
            const pubg::ScopeExit unblock([&]() noexcept {
                { std::lock_guard lock(frames.mutex); frames.release = true; } frames.condition.notify_all();
            });
            { std::lock_guard lock(frames.mutex); frames.block = true; }
            map.toggleMode();
            require(map.isAwaitingClick(), "waiting LargeMapRadar did not report awaiting click");
            map.onMouseClick(desktop_left + 200, desktop_top, true);
            require(!map.isAwaitingClick(), "calculating LargeMapRadar remained awaiting click");
            { std::unique_lock lock(frames.mutex); require(frames.condition.wait_for(lock, 2s, [&] { return frames.entered; }), "large-map job never reached capture"); }
            map.cancel(); map.toggleMode();
            { std::lock_guard lock(frames.mutex); frames.release = true; } frames.condition.notify_all();
            std::this_thread::sleep_for(30ms);
            require(map.measuredDistance().empty() && map.isBusy(), "cancelled old map job published into a new session");
            map.onMouseClick(desktop_left + 210, desktop_top, true);
            require(wait([&] { return !map.isBusy(); }) && map.measuredDistance().at("White") > 0, "new map measurement did not complete");
            frames.throw_large = true; map.toggleMode(); map.onMouseClick(desktop_left + 210, desktop_top, true);
            require(wait([&] { return !map.isBusy(); }), "failed map job left calculating state stuck");
            frames.throw_large = false; map.toggleMode(); map.onMouseClick(desktop_left + 210, desktop_top, true);
            require(wait([&] { return !map.isBusy(); }), "map worker did not recover after exception");

            // Manual two-point measurement on negative virtual-desktop origin must convert line/circles
            // to overlay-local coordinates and retain the distance prompt across setMarkerColors().
            map.setDisplay(true);
            map.startManualMeasure();
            map.onMouseClick(desktop_left + 205, desktop_top + 10, true);
            map.onMouseClick(desktop_left + 259, desktop_top + 10, true);
            map.setMarkerColors(colors);
            const auto manual_cmds = drawn(L"PUBGAssistant LargeMap");
            bool saw_local_line = false, saw_distance_text = false;
            for (const auto& cmd : manual_cmds) {
                if (cmd.type == pubg::OverlayCommand::Type::Line && cmd.x1 == 205.0 && cmd.y1 == 10.0 && cmd.x2 == 259.0)
                    saw_local_line = true;
                if (cmd.type == pubg::OverlayCommand::Type::TextCenter && cmd.text.find("1000m") != std::string::npos)
                    saw_distance_text = true;
            }
            require(saw_local_line && saw_distance_text, "manual measurement lost local origin offset or distance prompt");
            map.cancel();
        }
        config.write([](pubg::Json& root) { root["map_data"]["test"]["vehicles"] = {{0.0, 0.0}}; });
        pubg::MapPointAssistant points(config, regions); points.setMap("test"); points.setEnabled(true);
        const auto point_drawing = drawn(L"PUBGAssistant MapPoints");
        require(point_drawing.size() == 3 && point_drawing[0].x1 == 232 && point_drawing[0].y1 == 32 &&
                point_drawing[1].x1 == 40 && point_drawing[1].y1 == 42,
                "map point or legend duplicated monitor origin");
        const int before = clears; points.setMap("missing-map");
        require(clears > before, "missing map left old point overlay visible");
        std::cout << "Map marker replay, capture recovery, stop cleanup, cancelled job epochs, exception recovery and stale overlay clearing passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

#include "DistancePanelLayout.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error Distance panel geometry must not depend on platform, configuration or UI
#endif
#include "StatusHud.hpp"
#include "DisplayStyle.hpp"
#include "MouseMotionTestSupport.hpp"
#include <fstream>
#include <iostream>
#include <limits>

namespace {
std::mutex draw_mutex;
std::vector<pubg::OverlayCommand> drawing;
std::atomic_int publications{0};
std::vector<pubg::OverlayCommand> commands() {
    std::lock_guard lock(draw_mutex);
    return drawing;
}
bool hasText(const std::string& text) {
    for (const auto& c : commands())
        if (c.text == text)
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
void OverlayWindow::setCommands(std::vector<OverlayCommand> value) {
    std::lock_guard lock(draw_mutex);
    drawing = std::move(value);
    ++publications;
}
void OverlayWindow::pumpMessages() {}
} // namespace pubg

int main() {
    using namespace std::chrono_literals;
    using pubg::test::require;
    using pubg::test::waitUntil;
    try {
        for (const auto origin : {std::pair{0, 0}, std::pair{-1920, -1080}, std::pair{3840, 200}}) {
            const auto panel = pubg::distancePanelLayout(pubg::Rect{origin.first + 1400, origin.second + 700, 400, 350},
                                                         {origin.first, origin.second, 1920, 1080}, 1.0);
            require(panel.x == 1474 && panel.large_y == 610 && panel.mortar_y == 645,
                    "distance panel duplicated physical monitor origin");
            const auto fallback = pubg::distancePanelLayout({}, {origin.first, origin.second, 1920, 1080},
                                                            std::numeric_limits<double>::quiet_NaN());
            require(fallback.box_w == 90 && fallback.x == 1490, "fallback distance panel changed");
        }
        for (const char* hex : {"", "#", "#XX0000", "#12345Z", "#12 456", "1234567", "#12345678"})
            require(pubg::hexToBgr(hex) == cv::Scalar(255, 255, 255), "invalid hex did not use white");
        require(pubg::hexToBgr("#fF001a") == cv::Scalar(26, 0, 255), "valid color changed");
        require(pubg::dimBgr({1, 2, 3}, std::numeric_limits<double>::quiet_NaN()) == cv::Scalar(0, 0, 0),
                "invalid dim ratio was propagated");
        auto parent = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (parent.filename().empty())
            parent = parent.parent_path();
        const auto root = parent / ("pubg-hud-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == parent, "invalid fixture root");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "HUD config fixture failed");
        pubg::RegionManager::DisplayInfo display;
        display.left = -1920;
        display.top = -1080;
        pubg::RegionManager regions(config, display);
        config.write([](pubg::Json& r) { r["ui_state"]["display"] = "bad"; });
        require(pubg::displaySettings(config).empty() && pubg::assistTextSize(config, 18) == 18,
                "malformed display section did not fall back");
        config.write([](pubg::Json& r) {
            r["ui_state"]["display"] = {{"status_font_size", "bad"},
                                        {"status_text_alpha", 1e300},
                                        {"assist_text_size", 1e300},
                                        {"assist_text_alpha", -1e300},
                                        {"status_offset_x", nullptr}};
        });
        require(pubg::assistTextSize(config, 18) == 28 && pubg::assistTextAlpha(config) == 0,
                "display bounds overflowed before conversion");
        {
            pubg::StatusHud hud(config, regions);
            for (const auto& c : commands())
                require(pubg::validOverlayCommand(c), "HUD emitted invalid geometry");
            bool local = false;
            for (const auto& c : commands())
                if (c.text.starts_with("武器1:"))
                    local = c.x1 == 35;
            require(local, "HUD added a physical desktop origin");
            hud.setCurrentWeapon("M416");
            const int count = publications;
            hud.setCurrentWeapon("M416");
            require(publications == count, "unchanged HUD state redrew");
            hud.showTemporaryMessage("A:first", 30, "#XX0000");
            require(hasText("A:first"), "invalid message color terminated publication");
            hud.showTemporaryMessage("B:replacement", 160);
            std::this_thread::sleep_for(60ms);
            require(hasText("B:replacement"), "old message deadline cleared replacement");
            hud.clearTemporaryMessageWithPrefix("A:");
            require(hasText("B:replacement"), "another module cleared the message");
            require(waitUntil([] { return !hasText("B:replacement"); }), "message did not expire");
            hud.showTemporaryMessage("A:clear", 1000);
            hud.clearTemporaryMessageWithPrefix("A:");
            require(!hasText("A:clear"), "owned message was not cleared");
            hud.showTemporaryMessage("pending-at-shutdown", 10000);
        }
        std::cout << "HUD invalid config/color, local geometry, idempotence, replacement/expiry/ownership and shutdown "
                     "passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

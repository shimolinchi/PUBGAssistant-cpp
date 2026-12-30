#include "C4Timer.hpp"
#if defined(_WINDOWS_) || defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(QT_VERSION)
#error C4 timer must not depend on the platform, configuration or UI
#endif
#include "C4Assistant.hpp"
#include "Config.hpp"
#include "RegionManager.hpp"
#include "MouseMotionTestSupport.hpp"
#include <fstream>
#include <iostream>
#include <limits>
using namespace std::chrono_literals;
namespace {
std::mutex commands_mutex;
std::string text;
std::string renderedText() {
    std::lock_guard lock(commands_mutex);
    return text;
}
} // namespace
namespace pubg {
OverlayWindow::OverlayWindow() = default;
OverlayWindow::~OverlayWindow() = default;
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) {
    return false;
}
void OverlayWindow::show(bool) {}
void OverlayWindow::setCommands(std::vector<OverlayCommand> commands) {
    std::lock_guard lock(commands_mutex);
    text.clear();
    for (const auto& command : commands)
        text += command.text + "\n";
}
void OverlayWindow::clear() {
    std::lock_guard lock(commands_mutex);
    text.clear();
}
void OverlayWindow::close() {}
void OverlayWindow::pumpMessages() {}
} // namespace pubg
namespace {
using pubg::test::require;
using pubg::test::waitUntil;
void algorithms() {
    pubg::C4Timer timer;
    require(!timer.begin(0), "unrecognized C4 started installation");
    require(!timer.observeWeapon(false), "unchanged non-C4 weapon reported state change");
    require(timer.observeWeapon(true) && !timer.observeWeapon(true), "C4 weapon change detection wrong");
    require(timer.canBegin(), "recognized idle C4 was not ready to begin");
    require(timer.begin(0) && !timer.canBegin() && !timer.begin(1), "C4 installation reentered");
    require(timer.tick(3.999, {}).phase == pubg::C4Phase::Installing, "C4 installed early");
    auto view = timer.tick(4, 140);
    require(view.countdown == 14 && view.speed == 36 && view.start_prompt, "C4 countdown/speed formula changed");
    require(!timer.tick(4.1, 140).start_prompt, "start prompt repeated");
    require(timer.tick(5, 20).jump_prompt && !timer.tick(5.1, 20).jump_prompt,
            "jump prompt threshold/repetition wrong");
    view = timer.tick(6, {});
    require(view.distance == 0 && view.speed == 0, "missing marker retained old distance");
    view = timer.tick(6, std::numeric_limits<double>::infinity());
    require(view.distance == 0, "infinite marker accepted");
    require(timer.tick(18, 20).phase == pubg::C4Phase::Idle && !timer.active(), "expired C4 retained overlay state");
    timer.begin(0);
    view = timer.tick(6, 140);
    require(view.countdown == 12, "worker lag extended explosion deadline");
    timer.observeWeapon(false);
    require(timer.active(), "weapon change canceled deployed C4");
    timer.tick(100, 140);
    require(!timer.active() && !timer.begin(101), "old weapon observation allowed new installation");
    timer.observeWeapon(true);
    timer.begin(0);
    require(timer.rightButton(true, 1), "initial right press during installation ignored");
    require(!timer.rightButton(true, 1.2), "duplicate right press reported state change");
    require(timer.tick(1.349, {}).phase == pubg::C4Phase::Installing, "right-button cancel occurred too early");
    require(timer.tick(1.35, {}).phase == pubg::C4Phase::Idle, "repeated right press reset cancellation deadline");
    require(!timer.rightButton(true, 1.5), "right press while idle reported state change");
    timer.begin(0);
    timer.rightButton(true, 1);
    timer.rightButton(false, 1.2);
    require(timer.tick(4, {}).phase == pubg::C4Phase::Installed, "brief right click canceled installation");
    timer.reset();
    require(!timer.active() && !timer.begin(std::numeric_limits<double>::quiet_NaN()), "invalid timer start accepted");
    require(pubg::c4Enabled(true, true, false, true) && !pubg::c4Enabled(false, true, false, true) &&
                !pubg::c4Enabled(true, false, true, true),
            "C4 routing ignored active countdown/global or assistant switch");
    for (int i = 0; i < 10000; ++i) {
        timer.reset();
        timer.observeWeapon(true);
        timer.begin(i * 20.);
        auto sample = timer.tick(i * 20. + 4., 140);
        require(sample.countdown == 14 && sample.speed == 36, "repeated timer changed numerical output");
    }
}
} // namespace
int main() {
    try {
        algorithms();
        auto temporary = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        if (temporary.filename().empty())
            temporary = temporary.parent_path();
        const auto root =
            temporary / ("pubg-c4-" + std::to_string(pubg::MotionClock::now().time_since_epoch().count()));
        require(root.parent_path() == temporary, "invalid fixture root");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        });
        std::ofstream(root / "config/config.json") << "{}";
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "C4 fixture configuration failed");
        pubg::RegionManager regions(config, {});
        std::atomic<double> now{0}, distance{140};
        std::atomic_bool allowed{true}, have_marker{true}, fail{false};
        pubg::C4Assistant assistant(config, regions,
                                    pubg::C4Services{[&] {
                                                         if (fail)
                                                             throw std::runtime_error("injected C4 distance failure");
                                                         return have_marker ? pubg::DistanceMap{{"Yellow", distance}}
                                                                            : pubg::DistanceMap{};
                                                     },
                                                     [&] { return now.load(); }, [&] { return allowed.load(); }});
        assistant.setEnabled(true);
        assistant.onWeaponDetected("C4", .8);
        assistant.onMouseLeftPress();
        require(assistant.active(), "recognized C4 did not start");
        now = 4;
        require(waitUntil([] { return renderedText().find("14.0 s") != std::string::npos; }),
                "C4 completed installation not drawn");
        assistant.onWeaponDetected("M416", .8);
        require(assistant.active(), "installed C4 canceled on weapon change");
        have_marker = false;
        require(waitUntil([] { return renderedText().find("N/A") != std::string::npos; }),
                "lost marker retained speed guidance");
        now = 18;
        require(waitUntil([&] { return !assistant.active() && renderedText().empty(); }), "C4 expiry left old text");
        assistant.onMouseLeftPress();
        require(!assistant.active(), "stale weapon started second C4");
        now = 20;
        assistant.onWeaponDetected("C4", .8);
        assistant.onMouseLeftPress();
        now = 21;
        assistant.onMouseRightClick(true);
        now = 21.4;
        require(waitUntil([&] { return !assistant.active() && renderedText().empty(); }),
                "C4 cancellation did not clear display");
        now = 30;
        assistant.onMouseLeftPress();
        allowed = false;
        require(waitUntil([&] { return !assistant.active(); }), "focus loss during installation was not canceled");
        allowed = true;
        now = 40;
        assistant.onMouseLeftPress();
        now = 44;
        have_marker = true;
        fail = true;
        std::this_thread::sleep_for(120ms);
        fail = false;
        require(waitUntil([] { return renderedText().find("14.0 s") != std::string::npos; }),
                "C4 failed to recover after distance exception");
        config.write([](pubg::Json& root) { root["c4_config"]["target_speed"] = "invalid"; });
        require(waitUntil([] { return renderedText().empty(); }), "invalid C4 configuration left old display");
        config.write([](pubg::Json& root) { root["c4_config"]["target_speed"] = 60.; });
        require(waitUntil([] { return renderedText().find("14.0 s") != std::string::npos; }),
                "C4 did not recover after valid reload");
        assistant.setEnabled(false);
        require(!assistant.active() && renderedText().empty(), "disable retained C4 state");
        std::thread first([&] { assistant.shutdown(); }), second([&] { assistant.shutdown(); });
        first.join();
        second.join();
        assistant.setEnabled(true);
        assistant.onMouseLeftPress();
        require(!assistant.active() && renderedText().empty(), "shutdown allowed resurrection");
        std::cout << "C4 time/speed, right hold, missing marker, expiry clearing, worker lag, recognition/routing, "
                     "exception/reload and shutdown passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

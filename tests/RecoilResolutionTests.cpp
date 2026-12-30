#include "AutoFirePulse.hpp"
#include "RecoilControl.hpp"
#include "WeaponDetector.hpp"
#include "GestureIdentifier.hpp"
#include "MouseMotionTestSupport.hpp"
#include "RegionManager.hpp"
#include "ScreenCapture.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
std::atomic_bool left_down{false};
std::atomic_bool logical_left_cleared{false};
std::atomic_bool fire_down{false};
std::array<std::atomic_bool, 256> held_keys{};
std::array<std::atomic_bool, 256> physical_keys{};
std::array<std::atomic_uint, 256> key_presses{};
std::mutex input_mutex;
std::vector<std::pair<bool, double>> fire_edges;
cv::Mat weapon_frame;
cv::Mat stance_frame;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

// Test-only capture/input backend: these tests never capture the desktop or
// send keyboard/mouse events to Windows.
namespace pubg {
ScreenCapture::ScreenCapture() = default;
ScreenCapture::~ScreenCapture() = default;
cv::Mat ScreenCapture::grabBgr(const Rect& rect) const {
    return (rect.width == 40 ? stance_frame : weapon_frame).clone();
}
bool OverlayWindow::createAt(const std::wstring&, int, int, int, int, bool, bool) { return false; }
bool InputController::isLeftMouseDown() { return left_down && !logical_left_cleared; }
bool InputController::isKeyDown(int vk) { return vk == VK_F8 ? fire_down.load() : (vk > 0 && vk < 256 && held_keys[vk]); }
int InputController::parseVirtualKey(const std::string& key) { return key == "<f8>" ? VK_F8 : key == "<f9>" ? VK_F9 : 'P'; }
void InputController::keyDown(int vk) {
    if (vk > 0 && vk < 256) held_keys[vk] = true;
    if (vk > 0 && vk < 256) ++key_presses[vk];
    if (vk == VK_F8 && !fire_down.exchange(true)) {
        std::lock_guard lock(input_mutex);
        fire_edges.emplace_back(true, nowSeconds());
    }
}
void InputController::keyUp(int vk) {
    if (vk > 0 && vk < 256) held_keys[vk] = false;
    if (vk == VK_F8 && fire_down.exchange(false)) {
        std::lock_guard lock(input_mutex);
        fire_edges.emplace_back(false, nowSeconds());
    }
}
void InputController::pressVirtualKey(int vk) { keyDown(vk); }
void InputController::releaseVirtualKey(int vk) { keyUp(vk); }
bool InputController::trySetVirtualKey(int vk, bool down, unsigned long* error) noexcept {
    if (error) *error = 0;
    if (down) keyDown(vk); else keyUp(vk);
    return true;
}
std::shared_ptr<MouseMotionDispatcher> sharedDefaultMouseMotionDispatcher() {
    return std::make_shared<MouseMotionDispatcher>(std::make_shared<test::RecordingMouseBackend>());
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "source root required");
        const std::filesystem::path source = argv[1];
        const auto root = source / ".tmp" / ("recoil-resolution-test-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "config/regions");
        std::filesystem::copy_file(source / "config/config.json", root / "config/config.json");
        std::filesystem::copy_file(source / "config/recoil_settings.json", root / "config/recoil_settings.json");
        std::filesystem::copy_file(source / "config/regions/3840_2160.json", root / "config/regions/3840_2160.json");
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load() && config.loadRegionProfile(3840, 2160), "4K calibration did not load");
        config.write([](pubg::Json& data) { data["hotkeys"]["fire_key"] = "<f8>"; });
        pubg::RegionManager::DisplayInfo display;
        display.width = 3840;
        display.height = 2160;
        pubg::RegionManager regions(config, display);

        auto backend = std::make_shared<pubg::test::RecordingMouseBackend>();
        auto dispatcher = std::make_shared<pubg::MouseMotionDispatcher>(backend);
        std::atomic_bool context_allowed{true};
        {
            pubg::RecoilControl recoil(config, &regions, dispatcher, [&] { return context_allowed.load(); });
            recoil.setPhysicalKeyQuery([](int key) {
                return key == VK_LBUTTON ? left_down.load() : (key > 0 && key < 256 && physical_keys[key]);
            });
            recoil.updateCurrentWeapon("MK47");
            recoil.setEnabled(true);
            left_down = true;
            require(backend->waitForCalls(10), "4K MK47 produced no recoil movement");
            left_down = false;
            require(pubg::test::waitUntil([&] { return !recoil.isFiring() && !fire_down; }), "release did not stop firing");
            {
                std::lock_guard lock(input_mutex);
                require(fire_edges.size() >= 4, "MK47 did not repeat F8");
                for (size_t i = 1; i + 1 < fire_edges.size(); ++i) {
                    require(fire_edges[i].second - fire_edges[i - 1].second >= 0.025,
                        "F8 press/release pulse is too short for frame polling");
                }
            }
            for (int key : std::array<int, 6>{0, 'W', 'C', 'Z', 'P', VK_SPACE}) {
                if (key) physical_keys[key] = held_keys[key] = true;
                {
                    std::lock_guard lock(input_mutex);
                    fire_edges.clear();
                }
                const auto start_count = key_presses[VK_F8].load();
                left_down = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(400));
                left_down = false;
                require(pubg::test::waitUntil([&] { return !recoil.isFiring() && !fire_down; }), "release stuck");
                if (key) physical_keys[key] = held_keys[key] = false;
                std::lock_guard lock(input_mutex);
                const auto downs = std::count_if(fire_edges.begin(), fire_edges.end(), [](auto e){ return e.first; });
                require(downs >= 2 && downs == key_presses[VK_F8].load() - start_count, "pulse missing or duplicated");
            }
            const auto calls_before = backend->callCount();
            recoil.updateCurrentWeapon("M416");
            left_down = true;
            require(backend->waitForCalls(calls_before + 5), "automatic weapon lost recoil output");
            require(fire_down, "automatic weapon fire key was not held");
            logical_left_cleared = true;
            const auto before_logical_release = backend->callCount();
            require(backend->waitForCalls(before_logical_release + 4) && fire_down,
                    "injected logical mouse release stopped a physically held burst");
            logical_left_cleared = false;
            context_allowed = false;
            require(pubg::test::waitUntil([&] { return !recoil.isFiring() && !fire_down; }),
                    "blocked context did not stop recoil/fire bridge");
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            const auto blocked_calls = backend->callCount();
            const auto blocked_keys = key_presses[VK_F8].load();
            std::this_thread::sleep_for(std::chrono::milliseconds(70));
            require(backend->callCount() == blocked_calls && key_presses[VK_F8] == blocked_keys,
                    "blocked context continued movement or keyboard output");
            context_allowed = true;
            require(backend->waitForCalls(blocked_calls + 3) && fire_down, "context recovery did not resume held fire");
            config.write([](pubg::Json& data) { data["hotkeys"]["fire_key"] = "<f9>"; });
            recoil.reloadConfig();
            left_down = false;
            require(pubg::test::waitUntil([&] { return !fire_down; }), "fire-key reload left the old F8 key held");
            const auto original_curve = config.read([](const pubg::Json& data) {
                return data.at("recoil_settings").at("weapons").at("M416").at("recoil_curve");
            });
            config.write([](pubg::Json& data) { data["recoil_settings"]["weapons"]["M416"]["recoil_curve"] = {1, "invalid"}; });
            recoil.reloadConfig();
            require(pubg::test::waitUntil([&] { return recoil.health().failures > 0; }), "invalid reload was not diagnosed");
            require(recoil.supportsWeapon("MK47") && recoil.supportsWeapon("M416"), "invalid reload partially replaced the weapon table");
            config.write([&](pubg::Json& data) { data["recoil_settings"]["weapons"]["M416"]["recoil_curve"] = original_curve; });
            const auto before_recovery = backend->callCount();
            left_down = true;
            require(backend->waitForCalls(before_recovery + 3) && held_keys[VK_F9], "worker did not recover with last valid settings/new fire key");
            left_down = false;
            require(pubg::test::waitUntil([&] { return !held_keys[VK_F9]; }), "new fire key remained held after release");
            recoil.setEnabled(false);
            const auto stopped = backend->callCount();
            std::this_thread::sleep_for(std::chrono::milliseconds(70));
            require(backend->callCount() == stopped, "disabled recoil still moves the mouse");
            left_down = false;
            recoil.updateCurrentWeapon("S12K");
            recoil.setSgPeekDirection(1);
            recoil.updateCurrentWeapon("");
            require(!recoil.shouldShowSgPeekDirection() && recoil.sgPeekDirection() == 0, "empty weapon kept shotgun direction");
            recoil.updateCurrentWeapon("S12K");
            recoil.setSgPeekDirection(1);
            recoil.setEnabled(true);
            held_keys['Q'] = true; // Player already owns the lean key.
            left_down = true;
            require(pubg::test::waitUntil([&] { return held_keys['P'].load(); }), "shotgun action did not begin");
            left_down = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            recoil.setEnabled(false);
            const auto fire_after_cancel = key_presses[VK_F9].load();
            require(!held_keys['P'] && !held_keys['A'] && !held_keys['D'] && !held_keys[VK_CONTROL] && held_keys['Q'],
                    "shotgun cancel leaked owned keys or released player lean");
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            require(key_presses[VK_F9] == fire_after_cancel, "shotgun action fired after disable returned");
            held_keys['Q'] = false;
            recoil.setEnabled(true);
            left_down = true;
            require(pubg::test::waitUntil([&] { return held_keys['Q'].load() && held_keys['P'].load(); }),
                    "late ownership fixture did not acquire shotgun keys");
            physical_keys['Q'] = true; physical_keys['P'] = true;
            left_down = false;
            recoil.setEnabled(false);
            require(held_keys['Q'] && held_keys['P'] && !held_keys['A'] && !held_keys[VK_CONTROL],
                    "shotgun cleanup released keys taken over by the player");
            physical_keys['Q'] = false; physical_keys['P'] = false;
            held_keys['Q'] = false; held_keys['P'] = false;
            physical_keys[VK_F9] = true; held_keys[VK_F9] = true;
            recoil.updateCurrentWeapon("M416");
            require(held_keys[VK_F9], "weapon update released the player's configured fire key");
            physical_keys[VK_F9] = false; held_keys[VK_F9] = false;
            recoil.updateObservation({"", "stand", {}, 20});
            recoil.updateObservation({"MK47", "lie", {}, 19});
            recoil.setEnabled(true);
            const auto before_stale = backend->callCount();
            left_down = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            require(backend->callCount() == before_stale, "stale host observation reopened a cleared weapon");
            recoil.updateObservation({"MK47", "stand", {}, 21});
            require(backend->waitForCalls(before_stale + 3), "fresh host observation did not restore recoil");
            left_down = false;
            recoil.setEnabled(false);
            std::thread shutdown_one([&] { recoil.shutdown(); });
            std::thread shutdown_two([&] { recoil.shutdown(); });
            shutdown_one.join(); shutdown_two.join();
            require(!fire_down, "shutdown left F8 held");
            require(!held_keys[VK_F9], "shutdown left new F9 held");
        }
        dispatcher->shutdown();
        config.write([](pubg::Json& data) { data["hotkeys"]["fire_key"] = "<f8>"; });

        // Construct before calibration, then save new dimensions while both
        // recognizers run. The old implementation retained the undersized ROI.
        const auto weapon_dir = root / "assets/templates/weapons/MK47";
        const auto stance_dir = root / "assets/templates/gestures/stand";
        std::filesystem::create_directories(weapon_dir);
        std::filesystem::create_directories(stance_dir);
        cv::Mat weapon(50, 160, CV_8UC3);
        cv::Mat stance(20, 20, CV_8UC3);
        cv::RNG rng(42);
        rng.fill(weapon, cv::RNG::UNIFORM, 0, 256);
        rng.fill(stance, cv::RNG::UNIFORM, 0, 256);
        cv::imwrite((weapon_dir / "test.png").string(), weapon);
        cv::imwrite((stance_dir / "test.png").string(), stance);
        cv::resize(weapon, weapon_frame, {320, 100}, 0, 0, cv::INTER_NEAREST);
        cv::resize(stance, stance_frame, {40, 40}, 0, 0, cv::INTER_NEAREST);
        regions.setRealRegion("weapon_region", {0, 0, 320, 100});
        regions.setRealRegion("stance_region", {0, 0, 40, 40});
        config.write([](pubg::Json& data) {
            data["region_scaling_settings"]["weapon_region"] = {{"width", 10}, {"height", 10}};
            data["region_scaling_settings"]["stance_region"] = {{"width", 10}, {"height", 10}};
        });
        {
            auto recognition_backend = std::make_shared<pubg::test::RecordingMouseBackend>();
            auto recognition_dispatcher = std::make_shared<pubg::MouseMotionDispatcher>(recognition_backend);
            pubg::RecoilControl recognized_recoil(config, &regions, recognition_dispatcher);
            recognized_recoil.setEnabled(true);
            std::atomic_int recognized_updates{0};
            pubg::WeaponDetector weapons(config.paths().templatesDir(), regions, 30, 0.55,
                [] { return std::make_unique<pubg::ScreenCapture>(); });
            pubg::GestureIdentifier gestures(config.paths().templatesDir(), regions);
            weapons.updatePrimaryWeapons("MK47", std::nullopt);
            weapons.setEnabled(true, [&](const std::string& weapon, double) {
                recognized_recoil.updateCurrentWeapon(weapon);
                if (!weapon.empty()) ++recognized_updates;
            });
            gestures.setEnabled(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(90));
            require(weapons.currentWeapon().first.empty() && gestures.currentGesture().empty(), "invalid scale unexpectedly matched");
            config.write([](pubg::Json& data) {
                data["region_scaling_settings"]["weapon_region"] = {{"width", 160}, {"height", 50}};
                data["region_scaling_settings"]["stance_region"] = {{"width", 20}, {"height", 20}};
            });
            require(config.save(), "calibration save failed");
            require(pubg::test::waitUntil([&] {
                return weapons.currentWeapon().first == "MK47" && gestures.currentGesture() == "stand";
            }), "live calibration did not reach recognition without restart");
            const int before_restart = recognized_updates;
            weapons.setEnabled(false);
            // App clears the downstream weapon when recognition is disabled.
            recognized_recoil.updateCurrentWeapon("");
            weapons.setEnabled(true);
            require(pubg::test::waitUntil([&] { return recognized_updates > before_restart; }),
                "same weapon was never republished after recognition restart");
            left_down = true;
            require(recognition_backend->waitForCalls(4), "recognition restart left recoil without a weapon");
            left_down = false;
            weapons.setEnabled(false);
            gestures.setEnabled(false);
            recognized_recoil.shutdown();
            recognition_dispatcher->shutdown();
        }
        pubg::AutoFirePulse pulse;
        require(pulse.update(true, 0.0) == true, "first pulse missing");
        require(!pulse.update(true, 0.001), "pulse released after 1 ms");
        require(pulse.update(false, 0.002) == false, "deactivation did not release");
        require(pulse.update(true, 10.0) == true, "reactivation did not start fresh");
        require(pulse.update(true, 20.0) == false && !pulse.update(true, 20.001), "stall replayed stale edges");
        std::filesystem::remove_all(root);
        std::cout << "4K recoil, MK47 pulses, automatic fire and live calibration passed\n";
        return 0;
    } catch (const std::exception& e) {
        left_down = false;
        std::cerr << e.what() << '\n';
        return 1;
    }
}

#include "WeaponDetector.hpp"
#include "WeaponHandoff.hpp"
#include "GestureIdentifier.hpp"
#include "EquipmentDetector.hpp"

// Public recognition contracts must remain independent of the host/config/UI.
#if defined(_WINDOWS_) || defined(QT_VERSION) || defined(NLOHMANN_JSON_VERSION_MAJOR)
#error Recognition headers pulled in a platform, UI or JSON dependency
#endif

#include "ScopeExit.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <iostream>
#include <stdexcept>

using namespace std::chrono_literals;
namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class Predicate> bool wait(Predicate&& predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!predicate() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(1ms);
    return predicate();
}
class LayoutSource final : public pubg::IRegionLayoutSource {
public:
    std::atomic<std::shared_ptr<const pubg::RegionLayout>> value;
    std::shared_ptr<const pubg::RegionLayout> layoutSnapshot() const override { return value.load(); }
};
struct Frames {
    std::map<int, cv::Mat> images;
    std::atomic_int fault_tag{-1}, fault_mode{0}, created{0}, destroyed{0}, wrong_thread{0}, captures{0};
    std::atomic_bool reject_factory{false}, replace_layout{false};
    LayoutSource layout;
};
class Capture final : public pubg::IFrameCapture {
public:
    explicit Capture(Frames& frames) : frames_(frames), owner_(std::this_thread::get_id()) { ++frames_.created; }
    ~Capture() override { ++frames_.destroyed; if (owner_ != std::this_thread::get_id()) ++frames_.wrong_thread; }
    cv::Mat grabBgr(const pubg::Rect& rect) const override {
        require(owner_ == std::this_thread::get_id(), "capture crossed worker threads");
        ++frames_.captures;
        if (rect.left == 1 && frames_.replace_layout.exchange(false)) {
            auto next = std::make_shared<pubg::RegionLayout>(*frames_.layout.layoutSnapshot());
            ++next->revision;
            next->regions.erase("weapon_region");
            frames_.layout.value = next;
        }
        const auto found = frames_.images.find(rect.left);
        require(found != frames_.images.end(), "unexpected capture region");
        if (rect.left == frames_.fault_tag) {
            if (frames_.fault_mode == 1) throw std::runtime_error("injected capture exception");
            if (frames_.fault_mode == 2) return {};
            if (frames_.fault_mode == 3) return cv::Mat::zeros(found->second.size(), CV_8UC3);
        }
        return found->second.clone();
    }
private:
    Frames& frames_;
    std::thread::id owner_;
};
struct Fixture {
    Frames frames;
    std::filesystem::path temporary = [] {
        auto path = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path());
        return path.filename().empty() ? path.parent_path() : path;
    }();
    std::filesystem::path root = temporary /
        ("pubg-recognition-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    pubg::FrameCaptureFactory factory = [&]() -> std::unique_ptr<pubg::IFrameCapture> {
        if (frames.reject_factory) return {};
        return std::make_unique<Capture>(frames);
    };
    Fixture() {
        cv::RNG rng(20261201);
        auto image = [&](int width, int height) {
            cv::Mat result(height, width, CV_8UC3);
            rng.fill(result, cv::RNG::UNIFORM, 0, 256);
            return result;
        };
        auto save = [&](const char* relative, const cv::Mat& data) {
            const auto path = root / relative;
            std::filesystem::create_directories(path.parent_path());
            require(cv::imwrite(path.string(), data), "fixture template save failed");
        };
        frames.images[1] = image(160, 50);
        frames.images[2] = image(20, 20);
        const auto name = image(64, 16), part = image(50, 50), number = image(32, 32);
        save("weapons/MK47/test.png", frames.images.at(1));
        save("gestures/stand/test.png", frames.images.at(2));
        save("equipments/names/MK47/test.png", name);
        save("equipments/numbers/1/test.png", number(cv::Rect(2, 2, 28, 28)));
        save("equipments/numbers/2/test.png", number(cv::Rect(2, 2, 28, 28)));
        for (const auto* kind : {"scopes", "grips", "muzzles", "stocks"})
            save((std::string("equipments/") + kind + "/part/test.png").c_str(), part);
        auto layout = std::make_shared<pubg::RegionLayout>();
        layout->revision = 1;
        layout->regions["weapon_region"] = {1, 0, 160, 50};
        layout->regions["stance_region"] = {2, 0, 20, 20};
        layout->target_sizes["weapon_region"] = {160, 50};
        layout->target_sizes["stance_region"] = {20, 20};
        for (int slot = 1; slot <= 2; ++slot) {
            const auto prefix = "weapon" + std::to_string(slot);
            const int base = slot * 10;
            layout->regions[prefix + "_number_region"] = {base, 0, 32, 32};
            layout->regions[prefix + "_name_region"] = {base + 1, 0, 64, 16};
            layout->target_sizes[prefix + "_name_region"] = {64, 16};
            frames.images[base] = number;
            frames.images[base + 1] = name;
            int tag = base + 2;
            for (const auto* kind : {"scope", "grip", "muzzle", "stock"}) {
                layout->regions[prefix + "_" + kind + "_region"] = {tag, 0, 50, 50};
                frames.images[tag++] = part;
            }
        }
        frames.layout.value = layout;
    }
    ~Fixture() {
        // This fixture owns only its unique child of the Windows temp folder.
        if (root.parent_path() == temporary) { std::error_code error; std::filesystem::remove_all(root, error); }
    }
};
void testWeaponAndStance() {
    Fixture fixture;
    auto& frames = fixture.frames;
    std::atomic_bool aiming{false};
    pubg::WeaponDetector weapons(fixture.root, frames.layout, 200, 0.55, fixture.factory, [&]{return aiming.load();});
    pubg::GestureIdentifier stance(fixture.root, frames.layout, 200, 0.65, fixture.factory);
    std::atomic_int weapons_seen{0}, stances_seen{0};
    std::atomic_bool throw_observer{false};
    weapons.updatePrimaryWeapons("MK47", std::nullopt);
    auto weapon_observer = [&](const std::string& name, double score) {
        if (!name.empty()) {
            if (throw_observer.exchange(false)) throw std::runtime_error("injected observer exception");
            require(name == "MK47" && score > 0.99, "weapon identity/score changed");
            ++weapons_seen;
        }
    };
    auto stance_observer = [&](const std::string& name, double score) {
        if (!name.empty()) { require(name == "stand" && score > 0.99, "stance identity/score changed"); ++stances_seen; }
    };
    require(weapons.setEnabled(true, weapon_observer) && stance.setEnabled(true, stance_observer), "start failed");
    require(wait([&] { return weapons_seen == 1 && stances_seen == 1; }), "initial recognition failed");
    std::this_thread::sleep_for(30ms);
    require(weapons_seen == 1 && stances_seen == 1, "unchanged frames bypassed notification debounce");
    for (int i = 0; i < 20; ++i) {
        weapons.setEnabled(false); stance.setEnabled(false);
        require(weapons.currentWeapon().first.empty() && stance.currentGesture().empty(), "stop retained stale observation");
        const int before_weapon = weapons_seen, before_stance = stances_seen;
        require(weapons.setEnabled(true) && stance.setEnabled(true), "restart failed");
        require(wait([&] { return weapons_seen > before_weapon && stances_seen > before_stance; }), "restart did not republish unchanged observations");
    }
    // A valid empty HUD frame is expected while holding shoulder aim. Faults
    // and a revoked loadout must still clear the confirmed weapon.
    aiming = true;
    frames.fault_tag = 1;
    frames.fault_mode = 3;
    std::this_thread::sleep_for(100ms);
    require(weapons.currentWeapon().first == "MK47", "aim animation cleared a confirmed primary");
    weapons.updatePrimaryWeapons(std::nullopt, std::nullopt);
    require(wait([&] { return weapons.currentWeapon().first.empty(); }), "removed slot survived aim retention");
    weapons.updatePrimaryWeapons("MK47", std::nullopt);
    frames.fault_mode = 0;
    require(wait([&] { return weapons.currentWeapon().first == "MK47"; }), "failed to reacquire primary");
    frames.fault_mode = 3;
    aiming = false;
    require(wait([&] { return weapons.currentWeapon().first.empty(); }), "release retained a hidden or holstered weapon");
    frames.fault_mode = 0;
    require(wait([&] { return weapons.currentWeapon().first == "MK47"; }), "release failed to recover");
    for (int mode : {1, 2, 3}) {
        frames.fault_tag = 1; frames.fault_mode = mode;
        require(wait([&] { return weapons.currentWeapon().first.empty(); }), "weapon failure retained stale output");
        const int before = weapons_seen;
        frames.fault_mode = 0;
        require(wait([&] { return weapons_seen > before; }), "weapon did not recover after bad capture");
    }
    frames.fault_tag = 2; frames.fault_mode = 2;
    require(wait([&] { return stance.currentGesture().empty(); }), "stance failure retained stale output");
    const int before_stance = stances_seen;
    frames.fault_mode = 0;
    require(wait([&] { return stances_seen > before_stance; }), "stance did not recover");
    const auto before_failure = weapons.health().failures;
    weapons.setEnabled(false);
    throw_observer = true;
    const int before_observer = weapons_seen;
    weapons.setEnabled(true);
    require(wait([&] { return weapons_seen > before_observer; }) && weapons.health().failures > before_failure,
            "observer exception killed recognizer or suppressed retry");
    // Revoke the ROI during capture: an old frame must never become a new positive result.
    weapons.setEnabled(false);
    const int before_layout = weapons_seen;
    frames.replace_layout = true;
    weapons.setEnabled(true);
    require(wait([&] { return !frames.replace_layout.load(); }), "layout race fixture was not consumed");
    std::this_thread::sleep_for(30ms);
    require(weapons_seen == before_layout && weapons.currentWeapon().first.empty(), "obsolete layout published a weapon");
    weapons.setEnabled(false); stance.setEnabled(false);
    require(frames.wrong_thread == 0 && frames.created == frames.destroyed, "capture lifetime leaked or crossed threads");
}
void testEquipment() {
    Fixture fixture;
    auto& frames = fixture.frames;
    pubg::EquipmentDetector equipment(fixture.root, frames.layout, 200, fixture.factory);
    std::atomic_int callbacks{0}; std::atomic_bool throw_observer{false};
    equipment.setEnabled(true, [&](const std::map<int, pubg::WeaponSlotInfo>& slots) {
        if (throw_observer.exchange(false)) throw std::runtime_error("injected equipment observer exception");
        require(slots.at(1).name == "MK47" && slots.at(2).name == "MK47", "equipment name recognition changed");
        for (const auto& [_, info] : slots)
            require(info.scope == "part" && info.grip == "part" && info.muzzle == "part" && info.stock == "part",
                    "equipment attachment recognition changed");
        ++callbacks;
    });
    equipment.requestEquipmentConfirmation();
    require(wait([&] { return callbacks > 0; }), "equipment confirmation never scanned both slots");
    for (int tag : {11, 21, 12, 22}) {
        const auto before_failure = equipment.health().failures;
        frames.fault_tag = tag; frames.fault_mode = 1;
        equipment.requestScan();
        require(wait([&] { return equipment.health().failures > before_failure; }), "slot capture exception was not recovered");
        const int before = callbacks;
        frames.fault_mode = 0;
        require(wait([&] { return callbacks > before; }), "equipment did not rescan after slot failure");
    }
    throw_observer = true;
    const auto before_failure = equipment.health().failures;
    equipment.requestScan();
    require(wait([&] { return equipment.health().failures > before_failure; }), "equipment observer failure disappeared");
    const int before = callbacks;
    require(wait([&] { return callbacks > before; }), "equipment did not retry observer failure");
    // Null factories are a backend failure, never a dereference or a lost worker.
    equipment.setEnabled(false); frames.reject_factory = true;
    const auto before_null = equipment.health().failures;
    equipment.setEnabled(true);
    require(wait([&] { return equipment.health().failures > before_null; }), "null factory was not diagnosed");
    frames.reject_factory = false;
    equipment.requestEquipmentConfirmation();
    const int before_recovery = callbacks;
    require(wait([&] { return callbacks > before_recovery; }), "null factory recovery lost confirmation");
    equipment.setEnabled(false);
    const int stopped = callbacks;
    std::this_thread::sleep_for(30ms);
    require(callbacks == stopped && !equipment.health().enabled, "equipment callback escaped stop fence");

    // Concurrent requestEquipmentConfirmation() racing setEnabled(false) must never leave status != "closed".
    std::mutex status_mutex;
    std::string last_status = "closed";
    equipment.setStatusCallback([&](const std::string& st) {
        std::lock_guard lock(status_mutex);
        last_status = st;
    });
    for (int round = 0; round < 30; ++round) {
        equipment.setEnabled(true);
        std::thread requester([&] {
            for (int j = 0; j < 20; ++j) equipment.requestEquipmentConfirmation();
        });
        equipment.setEnabled(false);
        requester.join();
        std::lock_guard lock(status_mutex);
        require(last_status == "closed", "requestEquipmentConfirmation left status open/confirming after stop");
    }

    require(frames.wrong_thread == 0 && frames.created == frames.destroyed, "equipment capture lifetime leaked or crossed threads");
}
}
int main() {
    try {
        pubg::WeaponHandoff handoff;
        const auto old = handoff.observe("", 0);
        const auto latest = handoff.observe("MK47", 1);
        require(!handoff.consume(old.revision) && handoff.pending()->name == "MK47", "old release consumed newer detection");
        require(handoff.consume(latest.revision) && !handoff.consume(old.revision), "delayed release reopened stale weapon");
        auto during_press = handoff.observe("MK47", 1);
        require(handoff.consume(during_press.revision, true, true), "held left blocked first confirmed primary");
        auto clear = handoff.observe("", 0);
        require(!handoff.consume(clear.revision, true, false) && handoff.consume(clear.revision), "fire-release clear broken");
        const auto stopped = handoff.observe("MK47", 1);
        handoff.reset();
        require(!handoff.consume(stopped.revision), "disabled recognition accepted an old result");

        cv::setNumThreads(1);
        testWeaponAndStance(); testEquipment();
        std::cout << "Recognition replay, debounce, 20 restarts, stale layouts, capture/observer/slot recovery and lifetimes passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

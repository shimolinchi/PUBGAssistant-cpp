#include "App.hpp"
#include "AutomaticRegionProfile.hpp"

#include "AiAimCoordinatorProduction.hpp"
#include "BuildConfig.hpp"
#include "EquipmentSelection.hpp"
#include "AssistantRouting.hpp"
#include "WeaponCapabilities.hpp"
#include "PrimaryHotkeys.hpp"
#include "ShutdownSequence.hpp"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>
#include <QApplication>
#include <QMetaObject>

#include "GameDisplay.hpp"
#include "ScopeExit.hpp"
#include "StopWait.hpp"
#include "AiAimHostContext.hpp"
#include "AiAimRuntimeErrorTracker.hpp"
#include "EquipmentDetector.hpp"
#include "ElevationRadar.hpp"
#include "GestureIdentifier.hpp"
#include "C4Assistant.hpp"
#include "LargeMapRadar.hpp"
#include "MapPointAssistant.hpp"
#include "MinimapRadar.hpp"
#include "MortarAutoAim.hpp"
#include "MortarMountDetector.hpp"
#include "RecoilControl.hpp"
#include "SpecialAssistants.hpp"
#include "StatusHud.hpp"
#include "ThrowablesAssistant.hpp"
#include "WeaponDetector.hpp"
#include "ui/MainWindow.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
namespace {
bool heapCheckEnabled() {
    static const bool on = [] {
        size_t len = 0;
        char buf[8]{};
        return getenv_s(&len, buf, sizeof(buf), "PUBG_HEAPCHECK") == 0 && len > 0 && buf[0] == '1';
    }();
    return on;
}
void heapProbe(const char* where) {
    if (!heapCheckEnabled()) return;
    if (_CrtCheckMemory()) {
        std::cerr << "[heapcheck] OK at " << where << "\n";
    } else {
        std::cerr << "[heapcheck] *** CORRUPTED detected at " << where << " ***\n";
    }
    std::cerr.flush();
}
} // namespace
#define PUBG_HEAP_PROBE(where) heapProbe(where)
#else
#define PUBG_HEAP_PROBE(where) ((void)0)
#endif

namespace pubg {
namespace {

int parseHotkeyVkFromMap(const std::unordered_map<std::string, std::string>& hotkeys,
                         const std::string& name,
                         const std::string& fallback) {
    const auto it = hotkeys.find(name);
    const auto& value = it != hotkeys.end() ? it->second : fallback;
    const int vk = InputController::parseVirtualKey(value);
    return vk ? vk : InputController::parseVirtualKey(fallback);
}

HotkeyManager::HotkeyCombo parseHotkeyComboFromMap(
    const std::unordered_map<std::string, std::string>& hotkeys,
    const std::string& name,
    const std::string& fallback) {
    const auto it = hotkeys.find(name);
    const std::string& value = it != hotkeys.end() ? it->second : fallback;
    HotkeyManager::HotkeyCombo combo;
    auto parse = [](std::string part) {
        part.erase(std::remove_if(part.begin(), part.end(), [](unsigned char c) { return std::isspace(c) != 0; }), part.end());
        return InputController::parseVirtualKey(part);
    };
    size_t start = 0;
    while (start <= value.size()) {
        const size_t plus = value.find('+', start);
        const std::string part = value.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        const int vk = parse(part);
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU) {
            combo.modifiers.push_back(vk);
        } else if (vk) {
            combo.key = vk;
        }
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    if (!combo.key) {
        combo.key = InputController::parseVirtualKey(fallback);
        combo.modifiers.clear();
    }
    return combo;
}

} // namespace

App::App(ResourcePaths paths)
    : paths_(std::move(paths)),
      config_(paths_) {
    // A throwing constructor does not call ~App(). Quiesce services while
    // state/mutex members still exist, before member unwinding begins.
    auto startup_cleanup = ScopeExit([this]() noexcept { shutdown(); });
    PUBG_HEAP_PROBE("ctor.start");
    if (!config_.load()) {
        throw std::runtime_error("Cannot load configuration; existing settings have been preserved");
    }
    PUBG_HEAP_PROBE("ctor.afterConfigLoad");
    const auto display = resolveGameDisplay(config_, paths_);
    const bool profile_exists = std::filesystem::exists(paths_.selectedRegionConfigFile(display.width, display.height));
    if (!config_.loadSelectedRegionProfile(display.width, display.height) && profile_exists) {
        throw std::runtime_error("Cannot load calibration profile; existing calibration has been preserved");
    }
    migrateLegacyDefaultHotkeys();
    PUBG_HEAP_PROBE("ctor.afterHotkeyMigrate");
    config_.save();
    ai_aim_settings_ = config_.aiAimSettings();
    regions_ = std::make_unique<RegionManager>(config_, display);
    std::string automatic_layout_error;
    if (!installAutomaticRegionProfile(*regions_, paths_.configDir() / "automatic_region_layout.json", automatic_layout_error))
        throw std::runtime_error("Cannot initialize automatic region layout: " + automatic_layout_error);
    PUBG_HEAP_PROBE("ctor.afterRegions");
    minimap_ = std::make_unique<MinimapRadar>(config_, *regions_, 60);
    PUBG_HEAP_PROBE("ctor.afterMinimap");
    elevation_ = std::make_unique<ElevationRadar>(config_, *regions_, 30);
    PUBG_HEAP_PROBE("ctor.afterElevation");
    weapon_detector_ = std::make_unique<WeaponDetector>(paths_.templatesDir(), *regions_, 30, 0.55,
        FrameCaptureFactory{}, [this] { return input_.physical.physicalKeyDown(hip_aim_key_) && gameInputAllowed(); });
    PUBG_HEAP_PROBE("ctor.afterWeaponDetector");
    equipment_detector_ = std::make_unique<EquipmentDetector>(paths_.templatesDir(), *regions_, 60);
    PUBG_HEAP_PROBE("ctor.afterEquipmentDetector");
    gesture_identifier_ = std::make_unique<GestureIdentifier>(paths_.templatesDir(), *regions_, 30, 0.65);
    PUBG_HEAP_PROBE("ctor.afterGestureIdentifier");
    input_.motion = makeMouseMotionDispatcher();
    recoil_ = std::make_unique<RecoilControl>(config_, regions_.get(), input_.motion, [this] { return gameInputAllowed(); }, input_.keys);
    recoil_->setPhysicalKeyQuery([this](int key) { return input_.physical.physicalKeyDown(key); });
    PUBG_HEAP_PROBE("ctor.afterRecoil");
    large_map_ = std::make_unique<LargeMapRadar>(config_, *regions_);
    PUBG_HEAP_PROBE("ctor.afterLargeMap");
    special_ = std::make_unique<SpecialAssistants>(config_, *regions_, *minimap_, *elevation_, *large_map_);
    PUBG_HEAP_PROBE("ctor.afterSpecial");
    map_points_ = std::make_unique<MapPointAssistant>(config_, *regions_);
    PUBG_HEAP_PROBE("ctor.afterMapPoints");
    mortar_auto_aim_ = std::make_unique<MortarAutoAim>(config_, *regions_, *minimap_, *large_map_, *elevation_,
        input_.motion,
        [this](const std::string& message, const std::string& marker_color) {
        if (status_hud_) {
            const auto hex = config_.markerHex();
            const auto it = hex.find(marker_color);
            status_hud_->showTemporaryMessage(message, 1500, it != hex.end() ? it->second : "#FFFFFF");
        }
    }, [this] {
        if (shutting_down_.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard lock(state_mutex_);
            if (!display_enabled_ || !mortar_mounted_) return false;
        }
        return gameInputAllowed() && mortar_mount_detector_ && mortar_mount_detector_->recentlyMounted();
    }, KeyOutput::actions(input_.keys, KeySource::Mortar), [this](int ticks) { return input_.scroll(ticks); });
    PUBG_HEAP_PROBE("ctor.afterMortarAutoAim");
    mortar_mount_detector_ = std::make_unique<MortarMountDetector>(config_, *regions_);
    PUBG_HEAP_PROBE("ctor.afterMortarMountDetector");
    throwables_ = std::make_unique<ThrowablesAssistant>(config_, *regions_, ThrowableServices{
        [this] { return minimap_->measuredDistance(); },
        KeyOutput::actions(input_.keys, KeySource::Throwable),
        [this] {
            {
                std::lock_guard lock(state_mutex_);
                if (!display_enabled_ || current_weapon_ != "Grenade") return false;
            }
            return gameInputAllowed();
        }});
    PUBG_HEAP_PROBE("ctor.afterThrowables");
    c4_ = std::make_unique<C4Assistant>(config_, *regions_, *minimap_, [this] {
        if (shutting_down_.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard lock(state_mutex_);
            if (!display_enabled_) return false;
        }
        return gameInputAllowed();
    });
    PUBG_HEAP_PROBE("ctor.afterC4");
    status_hud_ = std::make_unique<StatusHud>(config_, *regions_);
    PUBG_HEAP_PROBE("ctor.afterStatusHud");
    ai_aim_ = makeProductionAiAimCoordinator(
        paths_, ai_aim_settings_, *regions_, input_.motion);
    ai_aim_->setStatusCallback([this](const AiAimRuntimeStatus& status) {
        handleAiAimStatus(status);
    });
    PUBG_HEAP_PROBE("ctor.afterAiAim");
    assistant_enabled_ = {
        {"mortar", true}, {"rocket", true}, {"throwables", true},
        {"vss", true}, {"crossbow", true}, {"c4", true},
        {"auto_recoil", true}, {"dmr_tap", true},
        {"sr_breath", true}, {"sg_peek", true},
    };
    loadUiState();
    wireCallbacks();
    PUBG_HEAP_PROBE("ctor.afterWireCallbacks");
    startup_cleanup.dismiss();
}

App::~App() noexcept {
    shutdown();
}

void App::wireCallbacks() {
    weapon_detector_->setEnabled(false, [this](const std::string& weapon, double score) {
        if (shutting_down_.load(std::memory_order_acquire)) return;
        c4_->onWeaponDetected(weapon, score);
        updateWeaponFromDetectors(weapon, score);
    });
    equipment_detector_->setEnabled(false, [this](const std::map<int, WeaponSlotInfo>& equipment_slots) {
        if (shutting_down_.load(std::memory_order_acquire)) return;
        updateEquipment(equipment_slots);
    });
    equipment_detector_->setStatusCallback([this](const std::string& status) {
        if (shutting_down_.load(std::memory_order_acquire)) return;
        {
            std::lock_guard lock(state_mutex_);
            equipment_ui_open_ = status != "closed";
        }
        if (status_hud_) {
            status_hud_->setEquipmentStatus(status);
        }
        publishAiActivation(input_.physical.isGameForeground());
    });
    gesture_identifier_->setEnabled(false, [this](const std::string& stance, double) {
        if (shutting_down_.load(std::memory_order_acquire)) return;
        {
            std::lock_guard lock(state_mutex_);
            current_stance_ = stance;
        }
        publishRecoilObservation();
        updateStatusHud();
        publishAiCombatContext();
    });

    registerHotkeys();
}

std::string App::currentMarkerColor() const {
    std::lock_guard lock(state_mutex_);
    return current_marker_color_;
}

void App::registerHotkeys() {
    const auto configured_hotkeys = config_.hotkeys();
    auto vkOf = [&](const char* name, const char* fallback) {
        return parseHotkeyVkFromMap(configured_hotkeys, name, fallback);
    };
    auto comboOf = [&](const char* name, const char* fallback) {
        return parseHotkeyComboFromMap(configured_hotkeys, name, fallback);
    };
    hip_aim_key_ = vkOf("hip_aim_key", "mouse_right");
    game_minimap_key_ = vkOf("game_minimap", "n");
    input_.physical.setPassthroughProcess(config_.read([](const Json& data) {
        const auto it = data.find("game_process");
        return (it != data.end() && it->is_string()) ? it->get<std::string>() : std::string("TslGame.exe");
    }));
    auto addPrimaryHotkey = [&](const char* action, auto callback) {
        if (configured_hotkeys.contains(action)) {
            input_.physical.addHotkey(action, comboOf(action, ""), std::move(callback));
        }
    };
    addPrimaryHotkey("toggle_weapon_detection", [this] { toggleWeaponDetection(); });
    addPrimaryHotkey("toggle_display", [this] { toggleDisplay(); });
#if PUBG_ENABLE_INPUT_CONTROL
    addPrimaryHotkey("toggle_recoil", [this] { toggleRecoil(); });
    addPrimaryHotkey("toggle_ai_aim", [this] { toggleAiAim(); });
#endif
    addPrimaryHotkey("measure_map", [this] {
        handleMeasureMapHotkey();
    });
    input_.physical.addStateWatcher("mortar_auto_aim", vkOf("mortar_auto_aim", "mouse_right"), [this](bool pressed) {
        if (!pressed) {
            ++mortar_auto_aim_hold_session_;
            joinMortarAutoAimHoldWorker();
            return;
        }
        bool can_arm = false;
        {
            std::lock_guard lock(state_mutex_);
            if (!shutting_down_.load(std::memory_order_acquire) && display_enabled_) {
                const auto it = assistant_enabled_.find("mortar");
                const bool mortar_allowed = it != assistant_enabled_.end() && it->second;
                can_arm = mortar_allowed && mortar_mounted_;
                if (!can_arm && mortar_allowed) {
                    std::lock_guard worker_lock(mortar_mount_mutex_);
                    can_arm = mortar_mount_worker_.joinable();
                }
            }
        }
        if (!can_arm) {
            return;
        }
        const auto session = ++mortar_auto_aim_hold_session_;
        joinMortarAutoAimHoldWorker();
        const int hold_ms = config_.read([](const Json& data) {
            const auto it = data.find("mortar_config");
            return (it != data.end() && it->is_object()) ? it->value("direction_auto_aim_hold_ms", 180) : 180;
        });
        {
            std::lock_guard worker_lock(mortar_auto_aim_hold_mutex_);
            mortar_auto_aim_hold_worker_ = std::jthread([this, session, hold_ms](std::stop_token stop) {
                if (!stopWait(stop, std::chrono::milliseconds(std::max(0, hold_ms)))) return;
                if (session != mortar_auto_aim_hold_session_.load()) {
                    return;
                }
                bool can_trigger = false;
                {
                    std::lock_guard lock(state_mutex_);
                    can_trigger = !shutting_down_.load(std::memory_order_acquire) &&
                                  display_enabled_ && mortar_mounted_;
                }
                if (can_trigger && mortar_auto_aim_) {
                    mortar_auto_aim_->trigger(currentMarkerColor());
                }
            });
        }
    });
    input_.physical.addHotkey("toggle_window", comboOf("toggle_window", "<home>"), [this] {
        if (auto* window = main_window_.load(std::memory_order_acquire)) {
            QMetaObject::invokeMethod(window, [this] {
                if (auto* current = main_window_.load(std::memory_order_acquire)) {
                    current->toggleWindowVisible();
                }
            }, Qt::QueuedConnection);
        }
    });
    input_.physical.addHotkey("toggle_equipment", comboOf("toggle_equipment", ""), [this] {
        const bool enabled = [this] {
            std::lock_guard lock(state_mutex_);
            return weapon_detection_enabled_;
        }();
        holdMortarStateForBlockingUi();
        if (enabled) {
            equipment_detector_->requestEquipmentConfirmation();
        }
    });
    input_.physical.addHotkey("toggle_icon_collection", HotkeyManager::HotkeyCombo{{VK_CONTROL, VK_MENU}, 'G'}, [this] {
        if (auto* window = main_window_.load(std::memory_order_acquire))
            QMetaObject::invokeMethod(window, &ui::MainWindow::toggleIconCollection, Qt::QueuedConnection);
    });
    input_.physical.addHotkey("marker_prev", comboOf("marker_prev", "<up>"), [this] { cycleMarkerColor(-1); });
    input_.physical.addHotkey("marker_next", comboOf("marker_next", "<down>"), [this] { cycleMarkerColor(1); });
    input_.physical.addStateWatcher("sg_peek_left", InputController::parseVirtualKey("q"), [this](bool pressed) {
        {
            std::lock_guard lock(state_mutex_);
            lean_left_pressed_ = pressed;
        }
        if (pressed && recoil_) {
            recoil_->setSgPeekDirection(1);
            updateStatusHud();
        }
        publishAiCombatContext();
    });
    input_.physical.addStateWatcher("sg_peek_right", InputController::parseVirtualKey("e"), [this](bool pressed) {
        {
            std::lock_guard lock(state_mutex_);
            lean_right_pressed_ = pressed;
        }
        if (pressed && recoil_) {
            recoil_->setSgPeekDirection(2);
            updateStatusHud();
        }
        publishAiCombatContext();
    });
    input_.physical.addStateWatcher("throw", vkOf("throw", "b"), [this](bool pressed) {
        const bool should_throw = [this] {
            std::lock_guard lock(state_mutex_);
            return display_enabled_ && current_weapon_ == "Grenade";
        }();
        if (should_throw) {
            throwables_->onThrowKey(pressed);
        }
    });
    input_.physical.addStateWatcher("left_mouse", VK_LBUTTON, [this](bool pressed) {
        bool show_map_points = false;
        bool weapon_detection = false;
        std::optional<WeaponReading> pending_weapon;
        {
            std::lock_guard lock(state_mutex_);
            left_pressed_ = pressed;
            show_map_points = left_pressed_ && middle_pressed_;
            weapon_detection = weapon_detection_enabled_;
            if (!pressed) {
                pending_weapon = weapon_handoff_.pending();
            }
        }
        if (show_map_points) {
            show_map_points = canShowMapPointsNow();
        }
        if (pressed) {
            if (large_map_ && large_map_->isAwaitingClick()) {
                const auto [x, y] = InputController::cursorPosition();
                large_map_->onMouseClick(x, y, true);
            }
            c4_->onMouseLeftPress();
        } else if (weapon_detection) {
            if (pending_weapon) {
                applyWeaponUpdate(*pending_weapon);
            }
            equipment_detector_->requestScan();
        }
        if (show_map_points) {
            map_points_->setEnabled(true);
        }
        publishAiCombatContext();
    });
    input_.physical.addStateWatcher("middle_mouse", VK_MBUTTON, [this](bool pressed) {
        bool show_map_points = false;
        {
            std::lock_guard lock(state_mutex_);
            middle_pressed_ = pressed;
            show_map_points = left_pressed_ && middle_pressed_;
        }
        if (show_map_points) {
            show_map_points = canShowMapPointsNow();
        }
        if (show_map_points) {
            map_points_->setEnabled(true);
        }
    });
    input_.physical.addStateWatcher("right_mouse", VK_RBUTTON, [this](bool pressed) {
        bool hide_map_points = false;
        bool weapon_detection = false;
        {
            std::lock_guard lock(state_mutex_);
            right_pressed_ = pressed;
            hide_map_points = pressed && !alt_pressed_;
            weapon_detection = weapon_detection_enabled_;
        }
        c4_->onMouseRightClick(pressed);
        if (pressed && large_map_) {
            large_map_->cancel();
        }
        if (!pressed && weapon_detection) {
            equipment_detector_->requestScan();
        }
        if (hide_map_points && map_points_) {
            map_points_->setEnabled(false);
        }
        publishAiCombatContext();
        publishAiActivation(input_.physical.isGameForeground());
    });
    input_.physical.addStateWatcher("ai_aim_hold", vkOf("ai_aim_hold", "mouse_right"), [this](bool pressed) {
        {
            std::lock_guard lock(state_mutex_);
            ai_aim_hold_pressed_ = pressed;
        }
        publishAiActivation(input_.physical.isGameForeground());
    });
    input_.physical.addStateWatcher("cancel_map_helpers", vkOf("open_large_map", "m"), [this](bool pressed) {
        if (!pressed) {
            return;
        }
        holdMortarStateForBlockingUi();
        if (large_map_) {
            large_map_->cancel();
        }
        if (map_points_) {
            map_points_->setEnabled(false);
        }
        {
            std::lock_guard lock(state_mutex_);
            large_map_open_ = !large_map_open_;
        }
        publishAiActivation(input_.physical.isGameForeground());
    });
    input_.physical.addStateWatcher("mortar_interact", InputController::parseVirtualKey("f"), [this](bool pressed) {
        handleMortarInteractKey(pressed);
    });
    input_.physical.addStateWatcher("manual_game_minimap", game_minimap_key_.load(std::memory_order_relaxed), [this](bool pressed) {
        handleManualGameMinimapToggle(pressed);
    });
    input_.physical.addStateWatcher("game_menu_escape", VK_ESCAPE, [this](bool pressed) {
        handleEscapeKey(pressed);
    });
    input_.physical.addStateWatcher("alt", VK_MENU, [this](bool pressed) {
        std::lock_guard lock(state_mutex_);
        alt_pressed_ = pressed;
    });
}

void App::reloadHotkeys() {
    const bool was_running = input_.physical.isRunning();
    input_.physical.clear();
    std::lock_guard control_lock(control_mutex_);
    {
        std::lock_guard state_lock(state_mutex_);
        left_pressed_ = false;
        middle_pressed_ = false;
        right_pressed_ = false;
        ai_aim_hold_pressed_ = false;
        lean_left_pressed_ = false;
        lean_right_pressed_ = false;
        alt_pressed_ = false;
    }
    registerHotkeys();
    recoil_->reloadConfig();
    if (was_running) {
        input_.physical.start();
    }
    publishAiCombatContext();
    publishAiActivation(input_.physical.isGameForeground());
}

void App::requireOwnerThread() const noexcept {
    if (std::this_thread::get_id() != owner_thread_id_) {
        // Qt UI ownership and App-owned worker joins require a single owner.
        // Continuing teardown from a worker would permit self-join/UAF paths.
        std::terminate();
    }
}

void App::stopRuntimeForShutdown() noexcept {
    requireOwnerThread();
    {
        std::lock_guard lock(state_mutex_);
        if (!runtime_shutdown_.begin()) {
            return;
        }
        shutting_down_.store(true, std::memory_order_release);
    }
    PUBG_HEAP_PROBE("shutdown.enter");
    ShutdownSequence shutdown;
    shutdown.runMandatory([this] { input_.physical.stop(); });
    shutdown.runMandatory([this] { stopAiStateMonitor(); });
    if (ai_aim_) {
        shutdown.runMandatory([this] { ai_aim_->setEnabled(false); });
        shutdown.runMandatory([this] { ai_aim_->shutdown(); });
    }
    ++mortar_auto_aim_hold_session_;
    shutdown.runMandatory([this] { joinMortarAutoAimHoldWorker(); });
    ++mortar_mount_session_;
    shutdown.runMandatory([this] { joinMortarMountWorker(); });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (equipment_detector_) equipment_detector_->setEnabled(false);
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (weapon_detector_) weapon_detector_->setEnabled(false);
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (gesture_identifier_) gesture_identifier_->setEnabled(false);
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (recoil_) recoil_->shutdown();
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (minimap_) {
            minimap_->setEnabled(false);
            minimap_->setDisplay(false);
        }
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (elevation_) {
            elevation_->setEnabled(false);
            elevation_->setDisplay(false);
        }
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (large_map_) large_map_->setDisplay(false);
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (mortar_auto_aim_) mortar_auto_aim_->shutdown();
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (throwables_) throwables_->shutdown();
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (c4_) c4_->setEnabled(false);
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (special_) special_->shutdown();
    });
    shutdown.runMandatory([this] {
        std::lock_guard control_lock(control_mutex_);
        if (c4_) c4_->shutdown();
    });
    if (input_.motion) {
        shutdown.runMandatory([this] { input_.motion->shutdown(); });
    }
    input_.keys->retryReleases();
    if (!shutdown.succeeded()) {
        // Releasing App state after an unproven join would permit callbacks to
        // touch destroyed dependencies. This invariant failure is not safely
        // recoverable at the orchestration layer.
        std::terminate();
    }
    {
        std::lock_guard lock(state_mutex_);
        runtime_shutdown_.markStopped();
    }
    PUBG_HEAP_PROBE("shutdown.afterStop");
}

void App::prepareForUiClose() {
    stopRuntimeForShutdown();
}

void App::shutdown() noexcept {
    requireOwnerThread();
    stopRuntimeForShutdown();
    {
        std::lock_guard lock(state_mutex_);
        if (!runtime_shutdown_.stopped()) {
            // A same-thread re-entrant call during mandatory quiescence must
            // not release dependencies owned by the outer stop sequence.
            return;
        }
        if (resources_released_) {
            return;
        }
        resources_released_ = true;
    }

    ai_aim_.reset();
    status_hud_.reset();
    c4_.reset();
    throwables_.reset();
    mortar_auto_aim_.reset();
    mortar_mount_detector_.reset();
    special_.reset();
    large_map_.reset();
    map_points_.reset();
    recoil_.reset();
    input_.motion.reset();
    gesture_identifier_.reset();
    equipment_detector_.reset();
    weapon_detector_.reset();
    elevation_.reset();
    minimap_.reset();
    regions_.reset();
    PUBG_HEAP_PROBE("shutdown.afterReset");
}

int App::hotkeyVk(const std::string& name, const std::string& fallback) const {
    return parseHotkeyVkFromMap(config_.hotkeys(), name, fallback);
}

HotkeyManager::HotkeyCombo App::hotkeyCombo(const std::string& name, const std::string& fallback) const {
    return parseHotkeyComboFromMap(config_.hotkeys(), name, fallback);
}

void App::migrateLegacyDefaultHotkeys() {
    bool changed = false;
    Json migrated_hotkeys = config_.read([&](const Json& data) {
        Json hotkeys = (data.contains("hotkeys") && data["hotkeys"].is_object())
            ? data["hotkeys"]
            : Json::object();
        if (!data.contains("hotkeys") || !data["hotkeys"].is_object()) {
            changed = true;
        }

        HotkeyStringMap current_hotkeys;
        for (auto it = hotkeys.begin(); it != hotkeys.end(); ++it) {
            if (it.value().is_string()) {
                current_hotkeys.emplace(it.key(), it.value().get<std::string>());
            }
        }
        const auto configured = withAvailablePrimaryHotkeyDefaults(current_hotkeys);
        for (const auto& binding : kPrimaryHotkeyDefaults) {
            const std::string action(binding.action);
            const auto planned = configured.find(binding.action);
            if (planned == configured.end()) {
                continue;
            }
            const auto current = hotkeys.find(action);
            if (current == hotkeys.end() || !current->is_string() ||
                current->get<std::string>() != planned->second) {
                hotkeys[action] = planned->second;
                changed = true;
            }
        }

        if (!hotkeys.contains("sprint_key") || !hotkeys["sprint_key"].is_string()) {
            hotkeys["sprint_key"] = "shift";
            changed = true;
        }
        if (!hotkeys.contains("toggle_window") || !hotkeys["toggle_window"].is_string()) {
            hotkeys["toggle_window"] = "<home>";
            changed = true;
        }
        if (!hotkeys.contains("mortar_auto_aim") || !hotkeys["mortar_auto_aim"].is_string()) {
            hotkeys["mortar_auto_aim"] = "mouse_right";
            changed = true;
        } else if (hotkeys["mortar_auto_aim"].get<std::string>() == "<f6>") {
            hotkeys["mortar_auto_aim"] = "mouse_right";
            changed = true;
        }
        if (!hotkeys.contains("ai_aim_hold") || !hotkeys["ai_aim_hold"].is_string()) {
            hotkeys["ai_aim_hold"] = "mouse_right";
            changed = true;
        }
        if (!hotkeys.contains("game_minimap") || !hotkeys["game_minimap"].is_string()) {
            hotkeys["game_minimap"] = "n";
            changed = true;
        }
        if (!hotkeys.contains("hip_aim_key") || !hotkeys["hip_aim_key"].is_string()) {
            hotkeys["hip_aim_key"] = "mouse_right";
            changed = true;
        }
        if (!hotkeys.contains("open_large_map") || !hotkeys["open_large_map"].is_string()) {
            hotkeys["open_large_map"] = "m";
            changed = true;
        }
        auto hotkeyOr = [&](const char* action, const char* fallback) {
            const auto value = hotkeys.find(action);
            return value != hotkeys.end() && value->is_string()
                ? value->get<std::string>()
                : std::string(fallback);
        };
        if (hotkeyOr("fire_key", "end") == hotkeyOr("toggle_window", "<home>")) {
            hotkeys["fire_key"] = "end";
            hotkeys["toggle_window"] = "<home>";
            changed = true;
        }
        return hotkeys;
    });
    if (changed) {
        config_.write([&](Json& data) {
            data["hotkeys"] = std::move(migrated_hotkeys);
        });
    }
}

void App::syncMarkerColorsFromConfig() {
    const auto colors = config_.markerColors();
    const auto hex = config_.markerHex();
    minimap_->setMarkerColors(colors);
    elevation_->setMarkerColors(colors);
    large_map_->setMarkerColors(colors);
    special_->setMarkerHex(hex);
    throwables_->setMarkerHex(hex);
    c4_->setMarkerHex(hex);
    if (status_hud_) {
        status_hud_->reloadMarkerHex();
    }
}

void App::loadUiState() {
    std::string marker_color;
    config_.read([&](const Json& data) {
        std::lock_guard lock(state_mutex_);
        const auto ui = data.find("ui_state");
        const Json* switches = nullptr;
        const Json* assistants = nullptr;
        if (ui != data.end() && !ui->is_null()) {
            if (!ui->is_object()) {
                throw std::invalid_argument("ui_state must be a JSON object");
            }
            if (const auto sw = ui->find("switches"); sw != ui->end() && !sw->is_null()) {
                switches = &*sw;
            }
            if (const auto as = ui->find("assistants"); as != ui->end() && !as->is_null()) {
                assistants = &*as;
            }
            if (const auto mc = ui->find("current_marker_color"); mc != ui->end() && mc->is_string()) {
                current_marker_color_ = mc->get<std::string>();
            }
        }
        weapon_detection_enabled_ = switches ? switches->value("weapon_detection", true) : true;
        display_enabled_ = switches ? switches->value("display", false) : false;
        recoil_enabled_ = switches ? switches->value("recoil", false) : false;
        // AI 瞄准每次进程启动均要求用户重新手动开启，不恢复上次运行态。
        ai_aim_enabled_ = false;
        marker_color = current_marker_color_;
        if (assistants) {
            for (auto& [key, value] : assistant_enabled_) {
                value = assistants->value(key, value);
            }
        }
    });
    if (throwables_) {
        throwables_->setSelectedColor(marker_color);
    }
    if (c4_) {
        c4_->setSelectedColor(marker_color);
    }
    if (status_hud_) {
        status_hud_->setMarkerColor(marker_color);
    }
    if (recoil_) {
        for (const auto& key : {"auto_recoil", "dmr_tap", "sr_breath", "sg_peek"}) {
            auto it = assistant_enabled_.find(key);
            recoil_->setFeatureEnabled(key, it == assistant_enabled_.end() ? true : it->second);
        }
    }
}

void App::saveSwitchState(const std::string& key, bool enabled) {
    const bool already_matches = config_.read([&](const Json& data) {
        const auto ui = data.find("ui_state");
        if (ui == data.end() || !ui->is_object()) return false;
        const auto switches = ui->find("switches");
        if (switches == ui->end() || !switches->is_object()) return false;
        const auto slot = switches->find(key);
        return slot != switches->end() && slot->is_boolean() && slot->get<bool>() == enabled;
    });
    if (already_matches) {
        return;
    }
    config_.write([&](Json& data) {
        data["ui_state"]["switches"][key] = enabled;
    });
    config_.save();
}

void App::setWeaponDetectionEnabled(bool enabled) {
    if (!enabled) {
        const bool disable_ai = [this] {
            std::lock_guard lock(state_mutex_);
            return ai_aim_enabled_;
        }();
        if (disable_ai) {
            setAiAimEnabled(false);
        }
    }
    std::lock_guard control_lock(control_mutex_);
    {
        std::lock_guard lock(state_mutex_);
        weapon_detection_enabled_ = enabled;
    }
    const bool weapon_started = weapon_detector_->setEnabled(enabled);
    const bool equipment_started = equipment_detector_->setEnabled(enabled);
    const bool stance_started = gesture_identifier_->setEnabled(enabled);
    if (enabled && (!weapon_started || !equipment_started || !stance_started)) {
        weapon_detector_->setEnabled(false);
        equipment_detector_->setEnabled(false);
        gesture_identifier_->setEnabled(false);
        enabled = false;
        std::lock_guard lock(state_mutex_);
        weapon_detection_enabled_ = false;
        std::cerr << "[recognition] Could not start all workers; recognition remains disabled\n";
    }
    if (auto* window = main_window_.load(std::memory_order_acquire)) {
        QMetaObject::invokeMethod(window, [this, enabled] {
            if (auto* current = main_window_.load(std::memory_order_acquire)) {
                current->setWeaponDetectionState(enabled);
            }
        }, Qt::QueuedConnection);
    }
    saveSwitchState("weapon_detection", enabled);
    if (!enabled) {
        applyWeaponUpdate({"", 0.0, 0});
    }
    updateStatusHud();
    printStatus();
}

void App::setDisplayEnabled(bool enabled) {
    std::lock_guard control_lock(control_mutex_);
    std::string current_weapon;
    {
        std::lock_guard lock(state_mutex_);
        display_enabled_ = enabled;
        current_weapon = current_weapon_;
        if (!enabled) {
            special_display_active_ = false;
        }
    }
    if (auto* window = main_window_.load(std::memory_order_acquire)) {
        QMetaObject::invokeMethod(window, [this, enabled] {
            if (auto* current = main_window_.load(std::memory_order_acquire)) {
                current->setDisplayState(enabled);
            }
        }, Qt::QueuedConnection);
    }
    saveSwitchState("display", enabled);
    if (!enabled) {
        setGameMinimapOpen(false);
        setSpecialDisplayActive(false);
        map_points_->setEnabled(false);
        throwables_->setEnabled(false);
        c4_->setEnabled(false);
        setMortarMounted(false);
    } else {
        updateSpecialWeaponMinimapState("", current_weapon);
    }
    updateAssistantRouting();
    updateStatusHud();
    printStatus();
}

void App::setRecoilEnabled(bool enabled) {
    std::lock_guard control_lock(control_mutex_);
    {
        std::lock_guard lock(state_mutex_);
        recoil_enabled_ = enabled;
    }
    if (auto* window = main_window_.load(std::memory_order_acquire)) {
        QMetaObject::invokeMethod(window, [this, enabled] {
            if (auto* current = main_window_.load(std::memory_order_acquire)) {
                current->setRecoilState(enabled);
            }
        }, Qt::QueuedConnection);
    }
    saveSwitchState("recoil", enabled);
    recoil_->setEnabled(enabled);
    publishRecoilObservation();
    updateStatusHud();
    printStatus();
}

void App::setAiAimEnabled(bool enabled) {
#if !PUBG_ENABLE_INPUT_CONTROL
    enabled = false;
#endif
    if (enabled) {
        const bool recognition_enabled = [this] {
            std::lock_guard lock(state_mutex_);
            return weapon_detection_enabled_;
        }();
        if (!recognition_enabled) {
            setWeaponDetectionEnabled(true);
        }
    }

    std::lock_guard control_lock(control_mutex_);
    std::lock_guard status_lock(ai_aim_status_mutex_);
    bool session_changed = false;
    std::uint64_t session_revision = 0;
    {
        std::lock_guard lock(state_mutex_);
        session_changed = ai_aim_enabled_ != enabled;
        if (session_changed) {
            ++ai_aim_session_revision_;
        }
        session_revision = ai_aim_session_revision_;
        ai_aim_enabled_ = enabled;
        if (!enabled) {
            ai_aim_hold_pressed_ = false;
            ai_aim_runtime_error_.clear();
        }
    }
    if (session_changed && status_hud_) {
        status_hud_->clearTemporaryMessageWithPrefix("AI瞄准");
    }
    if (auto* window = main_window_.load(std::memory_order_acquire)) {
        QMetaObject::invokeMethod(window, [this, enabled, session_revision] {
            bool current = false;
            {
                std::lock_guard lock(state_mutex_);
                current = ai_aim_session_revision_ == session_revision &&
                          ai_aim_enabled_ == enabled;
            }
            if (current) {
                if (auto* main_window = main_window_.load(std::memory_order_acquire)) {
                    main_window->setAiAimState(enabled);
                }
            }
        }, Qt::QueuedConnection);
    }

    // 运行态不持久化为 true；下次启动仍要求用户主动确认。
    saveSwitchState("ai_aim", false);
    if (ai_aim_) {
        ai_aim_->setEnabled(enabled);
    }
    publishAiCombatContext();
    publishAiActivation(input_.physical.isGameForeground());
    updateStatusHud();
    printStatus();
}

void App::toggleWeaponDetection() {
    const bool next = [this] {
        std::lock_guard lock(state_mutex_);
        return !weapon_detection_enabled_;
    }();
    setWeaponDetectionEnabled(next);
}

void App::toggleDisplay() {
    const bool next = [this] {
        std::lock_guard lock(state_mutex_);
        return !display_enabled_;
    }();
    setDisplayEnabled(next);
}

void App::toggleRecoil() {
    const bool next = [this] {
        std::lock_guard lock(state_mutex_);
        return !recoil_enabled_;
    }();
    setRecoilEnabled(next);
}

void App::toggleAiAim() {
    const bool next = [this] {
        std::lock_guard lock(state_mutex_);
        return !ai_aim_enabled_;
    }();
    setAiAimEnabled(next);
}

void App::cycleMarkerColor(int direction) {
    if (!shouldShowMarkerIndicator()) {
        return;
    }
    std::string color;
    {
        std::lock_guard lock(state_mutex_);
        auto it = std::find(marker_color_order_.begin(), marker_color_order_.end(), current_marker_color_);
        int index = it == marker_color_order_.end() ? 0 : static_cast<int>(std::distance(marker_color_order_.begin(), it));
        index = (index + direction + static_cast<int>(marker_color_order_.size())) % static_cast<int>(marker_color_order_.size());
        current_marker_color_ = marker_color_order_[index];
        color = current_marker_color_;
    }
    throwables_->setSelectedColor(color);
    c4_->setSelectedColor(color);
    config_.write([&](Json& data) {
        data["ui_state"]["current_marker_color"] = color;
    });
    config_.save();
    updateStatusHud();
}

void App::updateWeaponFromDetectors(const std::string& weapon, double score) {
    WeaponReading reading;
    {
        std::lock_guard lock(state_mutex_);
        if (!weapon_detection_enabled_ || shutting_down_) return;
        reading = weapon_handoff_.observe(weapon, score);
    }
    applyWeaponUpdate(reading);
}

void App::applyWeaponUpdate(const WeaponReading& reading) {
    const auto& [weapon, score, revision] = reading;
    std::string previous_weapon;
    bool ignore_empty_special_jitter = false;
    {
        std::lock_guard lock(state_mutex_);
        if (revision) {
            if (!weapon_detection_enabled_ || !weapon_handoff_.consume(
                    revision, input_.physical.physicalKeyDown(VK_LBUTTON), current_weapon_.empty())) return;
        } else {
            weapon_handoff_.reset();
        }
        previous_weapon = current_weapon_;
        ignore_empty_special_jitter = weapon.empty() && special_display_active_ &&
                                      hasMinimapAssistance(previous_weapon);
        if (!ignore_empty_special_jitter) {
            if (hold_mortar_until_reacquired_ && mortar_mounted_ && weapon != "Mortar") {
                return;
            }
            current_weapon_ = weapon;
        }
    }
    if (ignore_empty_special_jitter) {
        std::cout << "[weapon] ignore empty special jitter after " << previous_weapon
                  << " score=" << score << "\n";
        return;
    }
    publishRecoilObservation();
    if (!weapon.empty() && !isRecoilWeapon(weapon)) recoil_->hideSgPeekDirection();
    if (!weapon.empty()) {
        map_points_->setEnabled(false);
    }
    updateSpecialWeaponMinimapState(previous_weapon, weapon);
    updateAssistantRouting();
    updateStatusHud();
    publishAiCombatContext();
    publishAiActivation(input_.physical.isGameForeground());
    std::cout << "[weapon] " << (weapon.empty() ? "(none)" : weapon) << " score=" << score << "\n";
}

void App::updateEquipment(const std::map<int, WeaponSlotInfo>& equipment_slots) {
    auto sameSlotSemantics = [](const WeaponSlotInfo& a, const WeaponSlotInfo& b) {
        return a.name == b.name && a.scope == b.scope && a.grip == b.grip &&
               a.muzzle == b.muzzle && a.stock == b.stock;
    };
    bool semantics_changed = false;
    {
        std::lock_guard lock(state_mutex_);
        if (equipment_.size() != equipment_slots.size()) {
            semantics_changed = true;
        } else {
            for (const auto& [slot, info] : equipment_slots) {
                const auto existing = equipment_.find(slot);
                if (existing == equipment_.end() || !sameSlotSemantics(existing->second, info)) {
                    semantics_changed = true;
                    break;
                }
            }
        }
        equipment_ = equipment_slots;
    }
    if (!semantics_changed) {
        return;
    }
    if (status_hud_) {
        status_hud_->setEquipment(equipment_slots);
    }
    std::optional<std::string> w1;
    std::optional<std::string> w2;
    if (auto it = equipment_slots.find(1); it != equipment_slots.end() && !it->second.name.empty()) {
        w1 = it->second.name;
    }
    if (auto it = equipment_slots.find(2); it != equipment_slots.end() && !it->second.name.empty()) {
        w2 = it->second.name;
    }
    weapon_detector_->updatePrimaryWeapons(w1, w2);
    for (const auto& [slot, info] : equipment_slots) {
        std::cout << "[equipment] slot " << slot << " weapon=" << info.name
                  << " scope=" << info.scope << " grip=" << info.grip
                  << " muzzle=" << info.muzzle << " stock=" << info.stock << "\n";
    }
    publishRecoilObservation();
    publishAiCombatContext();
}

bool App::isRecoilWeapon(const std::string& weapon) const {
    return !weapon.empty() && !hasMinimapAssistance(weapon);
}

void App::publishRecoilObservation() {
    RecoilObservation observation;
    {
        std::lock_guard lock(state_mutex_);
        if (isRecoilWeapon(current_weapon_)) observation.weapon = current_weapon_;
        observation.stance = current_stance_;
        observation.attachments = recognizedEquipmentForWeapon(equipment_, observation.weapon);
        observation.revision = ++recoil_observation_revision_;
    }
    recoil_->updateObservation(observation);
}

void App::setAssistantEnabled(const std::string& key, bool enabled) {
    std::lock_guard control_lock(control_mutex_);
    const bool recoil_feature =
        key == "auto_recoil" || key == "dmr_tap" || key == "sr_breath" || key == "sg_peek";
    std::string current_weapon;
    bool disabling_mortar = false;
    {
        std::lock_guard lock(state_mutex_);
        assistant_enabled_[key] = enabled;
        current_weapon = current_weapon_;
        if (key == "mortar" && !enabled) {
            mortar_mounted_ = false;
            ++mortar_mount_session_;
            disabling_mortar = true;
        }
    }
    const bool already_matches = config_.read([&](const Json& data) {
        const auto ui = data.find("ui_state");
        if (ui == data.end() || !ui->is_object()) return false;
        const auto assistants = ui->find("assistants");
        if (assistants == ui->end() || !assistants->is_object()) return false;
        const auto slot = assistants->find(key);
        return slot != assistants->end() && slot->is_boolean() && slot->get<bool>() == enabled;
    });
    if (!already_matches) {
        config_.write([&](Json& data) {
            data["ui_state"]["assistants"][key] = enabled;
        });
        config_.save();
    }
    if (recoil_feature && recoil_) {
        recoil_->setFeatureEnabled(key, enabled);
    }
    if (disabling_mortar) {
        setGameMinimapOpen(false);
        if (!hasMinimapAssistance(current_weapon)) {
            setSpecialDisplayActive(false);
        }
    }
    if (recoil_feature) {
        updateStatusHud();
        printStatus();
        return;
    }
    updateSpecialWeaponMinimapState(current_weapon, current_weapon);
    updateAssistantRouting();
}

bool App::gameInputAllowed() {
    if (!input_.physical.physicalTrackingReady()) return false;
    {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire) || equipment_ui_open_ || large_map_open_ ||
            game_menu_state_.active() || nowSeconds() < game_menu_input_suppress_until_) return false;
    }
    const auto cursor = InputController::cursorVisibility();
    return cursor && !*cursor && input_.physical.isGameForeground();
}


GameMenuStateTracker::KnownUiState App::knownGameUiStateLocked() const noexcept {
    return {
        equipment_ui_open_,
        large_map_open_,
        manual_game_minimap_open_,
        game_minimap_opened_by_app_,
    };
}

bool App::shouldHoldMortarStateAfterEsc() const {
    std::lock_guard lock(state_mutex_);
    return hold_mortar_until_reacquired_;
}

void App::setGameMinimapOpen(bool open) {
    {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire) || game_minimap_opened_by_app_ == open) {
            return;
        }
    }
    std::lock_guard command(minimap_command_mutex_);
    int key = game_minimap_key_.load(std::memory_order_relaxed);
    if (!key) {
        key = hotkeyVk("game_minimap", "n");
    }
    if (!key || !input_.physical.physicalTrackingReady() || !input_.physical.isGameForeground()) return;
    {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire) || game_minimap_opened_by_app_ == open ||
            game_menu_state_.active() || nowSeconds() < game_menu_input_suppress_until_) return;
        if (input_.keys->hold(KeySource::Map, key, true) != KeyResult::Ok) return;
        game_minimap_opened_by_app_ = open;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    (void)input_.keys->release(KeySource::Map, key);
}

void App::handleManualGameMinimapToggle(bool pressed) {
    if (!pressed) {
        return;
    }
    bool should_close_assist_display = false;
    bool should_open_assist_display = false;
    bool weapon_detection_enabled = false;
    std::string current_weapon;
    {
        std::lock_guard lock(state_mutex_);
        manual_game_minimap_open_ = !manual_game_minimap_open_;
        const double now = nowSeconds();
        if (manual_minimap_toggle_ignore_until_ > 0.0 && now < manual_minimap_toggle_ignore_until_) {
            // A quick second press of the in-game minimap key should leave the
            // game minimap where it was, while the assistant display changes
            // only once for this pair of key presses.
            manual_minimap_toggle_ignore_until_ = 0.0;
            return;
        }
        should_close_assist_display = special_display_active_;
        weapon_detection_enabled = weapon_detection_enabled_;
        current_weapon = current_weapon_;
        if (should_close_assist_display) {
            game_minimap_opened_by_app_ = false;
            manual_special_display_suppressed_ = true;
            manual_minimap_toggle_ignore_until_ = now + 0.32;
        } else {
            const bool current_allowed = assistantAllowsWeapon(assistant_enabled_, current_weapon_, mortar_mounted_);
            should_open_assist_display = hasMinimapAssistance(current_weapon_) && current_allowed;
            if (should_open_assist_display) {
                game_minimap_opened_by_app_ = true;
                manual_special_display_suppressed_ = false;
                manual_minimap_toggle_ignore_until_ = now + 0.32;
            } else {
                game_minimap_opened_by_app_ = false;
                manual_minimap_toggle_ignore_until_ = 0.0;
            }
        }
    }
    if (should_close_assist_display) {
        setSpecialDisplayActive(false);
        if (weapon_detection_enabled && current_weapon != "Mortar") {
            weapon_detector_->setEnabled(true);
        }
        updateAssistantRouting();
        updateStatusHud();
    } else if (should_open_assist_display) {
        setSpecialDisplayActive(true);
        updateAssistantRouting();
        updateStatusHud();
    }
    publishAiActivation(input_.physical.isGameForeground());
}

void App::handleEscapeKey(bool pressed) {
    if (pressed) {
        bool should_close_assist_display = false;
        bool should_resume_weapon_detection = false;
        {
            std::lock_guard lock(state_mutex_);
            const auto transition =
                game_menu_state_.onEscapePressed(knownGameUiStateLocked());
            if (transition.close_app_minimap) {
                game_minimap_opened_by_app_ = false;
                manual_special_display_suppressed_ = true;
                manual_minimap_toggle_ignore_until_ = 0.0;
                should_close_assist_display = special_display_active_;
                should_resume_weapon_detection =
                    weapon_detection_enabled_ && current_weapon_ != "Mortar";
            }
            large_map_open_ = false;
            manual_game_minimap_open_ = false;
        }
        if (should_close_assist_display) {
            setSpecialDisplayActive(false);
            if (should_resume_weapon_detection) {
                weapon_detector_->setEnabled(true);
            }
            updateStatusHud();
        }
        holdMortarStateForBlockingUi();
    } else {
        std::lock_guard lock(state_mutex_);
        game_menu_input_suppress_until_ = nowSeconds() + 0.45;
    }
    publishAiActivation(input_.physical.isGameForeground());
}

void App::holdMortarStateForBlockingUi() {
    std::lock_guard lock(state_mutex_);
    if (!mortar_mounted_ && current_weapon_ != "Mortar") {
        return;
    }
    mortar_mounted_ = true;
    current_weapon_ = "Mortar";
    hold_mortar_until_reacquired_ = true;
    game_menu_input_suppress_until_ = std::max(game_menu_input_suppress_until_, nowSeconds() + 2.0);
}

void App::handleMeasureMapHotkey() {
    const bool display_enabled = [this] {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire)) {
            return false;
        }
        return display_enabled_;
    }();
    if (!display_enabled) {
        return;
    }
    holdMortarStateForBlockingUi();

    const double now = nowSeconds();
    bool double_click = false;
    {
        std::lock_guard lock(state_mutex_);
        double_click = last_measure_map_hotkey_time_ > 0.0 && now - last_measure_map_hotkey_time_ <= 0.35;
        last_measure_map_hotkey_time_ = double_click ? 0.0 : now;
    }
    large_map_->setDisplay(true);
    if (double_click) {
        large_map_->startManualMeasure();
        return;
    }
    large_map_->toggleMode();
}

void App::setSpecialDisplayActive(bool active) {
    bool changed = false;
    {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire) && active) {
            return;
        }
        changed = special_display_active_ != active;
        special_display_active_ = active;
    }
    minimap_->setEnabled(active);
    minimap_->setDisplay(active);
    elevation_->setEnabled(active);
    elevation_->setDisplay(active);
    large_map_->setDisplay(active);
    special_->setDisplayEnabled(active);
    if (!active) {
        throwables_->setEnabled(false);
    }
    if (changed) {
        updateAssistantRouting();
    }
}

void App::updateSpecialWeaponMinimapState(const std::string& previous_weapon, const std::string& current_weapon) {
    bool display_enabled = false;
    bool current_allowed = false;
    bool previous_special = hasMinimapAssistance(previous_weapon);
    bool current_special = hasMinimapAssistance(current_weapon);
    bool current_unknown = current_weapon.empty();
    bool mortar_mounted = false;
    bool special_display_active = false;
    bool manual_suppressed = false;
    {
        std::lock_guard lock(state_mutex_);
        display_enabled = display_enabled_;
        mortar_mounted = mortar_mounted_;
        special_display_active = special_display_active_;
        manual_suppressed = manual_special_display_suppressed_;
        if (!current_special && !current_unknown) {
            manual_special_display_suppressed_ = false;
            manual_minimap_toggle_ignore_until_ = 0.0;
            manual_suppressed = false;
        }
        current_allowed = assistantAllowsWeapon(assistant_enabled_, current_weapon, mortar_mounted_);
    }

    if (!display_enabled) {
        setGameMinimapOpen(false);
        setSpecialDisplayActive(false);
        return;
    }

    if (current_special && current_allowed) {
        if (manual_suppressed) {
            return;
        }
        if (!special_display_active) {
            setGameMinimapOpen(true);
        }
        setSpecialDisplayActive(true);
        return;
    }

    if (current_unknown && special_display_active) {
        return;
    }

    if (((previous_special && !current_special) || (current_special && !current_allowed)) && !mortar_mounted) {
        setGameMinimapOpen(false);
    }
    if (!mortar_mounted) {
        setSpecialDisplayActive(false);
    }
}

void App::handleMortarInteractKey(bool pressed) {
    if (!pressed) {
        return;
    }
    bool display_enabled = false;
    bool mortar_allowed = false;
    bool mounted = false;
    {
        std::lock_guard lock(state_mutex_);
        if (shutting_down_.load(std::memory_order_acquire)) {
            return;
        }
        display_enabled = display_enabled_;
        const auto it = assistant_enabled_.find("mortar");
        mortar_allowed = it != assistant_enabled_.end() && it->second;
        mounted = mortar_mounted_;
    }
    if (!display_enabled || !mortar_allowed) {
        return;
    }
    if (mounted) {
        {
            std::lock_guard lock(state_mutex_);
            if (hold_mortar_until_reacquired_) {
                return;
            }
            hold_mortar_until_reacquired_ = false;
        }
        setMortarMounted(false);
        return;
    }
    startMortarMountConfirmation();
}

void App::joinMortarAutoAimHoldWorker() {
    std::jthread worker;
    {
        std::lock_guard worker_lock(mortar_auto_aim_hold_mutex_);
        if (!mortar_auto_aim_hold_worker_.joinable()) {
            return;
        }
        if (mortar_auto_aim_hold_worker_.get_id() == std::this_thread::get_id()) {
            return;
        }
        mortar_auto_aim_hold_worker_.request_stop();
        worker = std::move(mortar_auto_aim_hold_worker_);
    }
    worker.join();
}

void App::startMortarMountConfirmation() {
    const std::uint64_t session = ++mortar_mount_session_;
    joinMortarMountWorker();
    {
        std::lock_guard worker_lock(mortar_mount_mutex_);
        mortar_mount_worker_ = std::jthread([this, session](std::stop_token stop) {
            const double deadline = nowSeconds() + 0.8;
            bool mounted = false;
            while (!stop.stop_requested() && nowSeconds() <= deadline && session == mortar_mount_session_.load()) {
                bool display_enabled = false;
                bool mortar_allowed = false;
                {
                    std::lock_guard lock(state_mutex_);
                    display_enabled = display_enabled_;
                    const auto it = assistant_enabled_.find("mortar");
                    mortar_allowed = it != assistant_enabled_.end() && it->second;
                }
                if (!display_enabled || !mortar_allowed || !mortar_mount_detector_) {
                    break;
                }
                if (mortar_mount_detector_->detectMounted()) {
                    mounted = true;
                    break;
                }
                if (!stopWait(stop, std::chrono::milliseconds(40))) break;
            }
            if (stop.stop_requested() || session != mortar_mount_session_.load()) {
                return;
            }
            applyMortarMounted(mounted);
            if (!mounted) {
                return;
            }

            int missed_frames = 0;
            while (!stop.stop_requested() && session == mortar_mount_session_.load()) {
                bool display_enabled = false;
                bool mortar_allowed = false;
                bool menu_suppressed = false;
                bool hold_after_esc = false;
                {
                    std::lock_guard lock(state_mutex_);
                    display_enabled = display_enabled_;
                    const auto it = assistant_enabled_.find("mortar");
                    mortar_allowed = it != assistant_enabled_.end() && it->second;
                    menu_suppressed = game_menu_state_.active() ||
                                      nowSeconds() < game_menu_input_suppress_until_;
                    hold_after_esc = hold_mortar_until_reacquired_;
                }
                if (!display_enabled || !mortar_allowed || !mortar_mount_detector_) {
                    break;
                }
                if (menu_suppressed) {
                    missed_frames = 0;
                    if (!stopWait(stop, std::chrono::milliseconds(120))) break;
                    continue;
                }
                if (mortar_mount_detector_->detectMounted()) {
                    missed_frames = 0;
                    std::lock_guard lock(state_mutex_);
                    hold_mortar_until_reacquired_ = false;
                } else {
                    if (hold_after_esc) {
                        missed_frames = 0;
                        if (!stopWait(stop, std::chrono::milliseconds(120))) break;
                        continue;
                    }
                    ++missed_frames;
                    if (missed_frames >= 2) {
                        break;
                    }
                }
                if (!stopWait(stop, std::chrono::milliseconds(80))) break;
            }
            if (!stop.stop_requested() && session == mortar_mount_session_.load()) {
                if (shouldHoldMortarStateAfterEsc()) {
                    return;
                }
                applyMortarMounted(false);
            }
        });
    }
}

void App::setMortarMounted(bool mounted) {
    ++mortar_mount_session_;
    joinMortarMountWorker();
    applyMortarMounted(mounted);
}

void App::applyMortarMounted(bool mounted) {
    bool display_enabled = false;
    bool mortar_allowed = false;
    std::string current_weapon;
    bool weapon_detection_enabled = false;
    bool was_mortar_weapon = false;
    {
        std::lock_guard lock(state_mutex_);
        was_mortar_weapon = current_weapon_ == "Mortar";
        mortar_mounted_ = mounted;
        display_enabled = display_enabled_;
        current_weapon = current_weapon_;
        weapon_detection_enabled = weapon_detection_enabled_;
        auto it = assistant_enabled_.find("mortar");
        mortar_allowed = it != assistant_enabled_.end() && it->second;
        if (mounted) {
            current_weapon_ = "Mortar";
            hold_mortar_until_reacquired_ = false;
            manual_special_display_suppressed_ = false;
            manual_minimap_toggle_ignore_until_ = 0.0;
            weapon_handoff_.reset();
        }
    }
    if (mounted && display_enabled && mortar_allowed) {
        weapon_detector_->setEnabled(false);
        c4_->onWeaponDetected("", 0.0);
        publishRecoilObservation();
        updateStatusHud();
        setGameMinimapOpen(true);
        setSpecialDisplayActive(true);
    } else if (!mounted && was_mortar_weapon) {
        {
            std::lock_guard lock(state_mutex_);
            current_weapon_.clear();
            weapon_handoff_.reset();
            hold_mortar_until_reacquired_ = false;
            manual_special_display_suppressed_ = false;
            manual_minimap_toggle_ignore_until_ = 0.0;
        }
        c4_->onWeaponDetected("", 0.0);
        publishRecoilObservation();
        updateStatusHud();
        setGameMinimapOpen(false);
        setSpecialDisplayActive(false);
        if (weapon_detection_enabled) {
            weapon_detector_->setEnabled(true);
        }
    } else if (!mounted && !hasMinimapAssistance(current_weapon)) {
        setGameMinimapOpen(false);
        setSpecialDisplayActive(false);
        if (weapon_detection_enabled) {
            weapon_detector_->setEnabled(true);
        }
    }
    updateAssistantRouting();
    publishAiCombatContext();
    publishAiActivation(input_.physical.isGameForeground());
}

void App::joinMortarMountWorker() {
    std::jthread worker;
    {
        std::lock_guard worker_lock(mortar_mount_mutex_);
        if (!mortar_mount_worker_.joinable()) {
            return;
        }
        if (mortar_mount_worker_.get_id() == std::this_thread::get_id()) {
            return;
        }
        mortar_mount_worker_.request_stop();
        worker = std::move(mortar_mount_worker_);
    }
    worker.join();
}

bool App::shouldShowMarkerIndicator() const {
    std::lock_guard lock(state_mutex_);
    return display_enabled_;
}

bool App::canShowMapPointsNow() const {
    {
        std::lock_guard lock(state_mutex_);
        if (mortar_mounted_) {
            return false;
        }
    }
    if (!weapon_detector_) {
        return true;
    }
    const auto [weapon, score] = weapon_detector_->currentWeapon();
    return weapon.empty();
}

void App::updateAssistantRouting() {
    const auto revision = routing_publication_.issue();
    const bool c4_active = c4_->active();
    AssistantRoute route;
    {
        std::lock_guard lock(state_mutex_);
        route = routeAssistants(display_enabled_, special_display_active_, current_weapon_,
                                assistant_enabled_, mortar_mounted_, c4_active);
    }
    routing_publication_.publishIfLatest(revision, [&] {
        c4_->setEnabled(route.c4);
        for (std::size_t i = 0; i < kScopedAssistants.size(); ++i)
            special_->setManualEnabled(kScopedAssistants[i], route.scoped[i]);
        throwables_->setEnabled(route.throwables);
    });
    updateStatusHud();
}

bool App::isAiAimWeapon(const std::string& weapon) const {
    if (weapon == "VSS") {
        return true;
    }
    if (!isRecoilWeapon(weapon)) {
        return false;
    }
    return recoil_ && recoil_->supportsWeapon(weapon);
}

bool App::applyAiAimSettings(const AiAimSettings& settings, std::string& error) {
    requireOwnerThread();
    std::lock_guard control_lock(control_mutex_);
    std::lock_guard status_lock(ai_aim_status_mutex_);
    if (!settings.valid() || shutting_down_.load(std::memory_order_acquire) || !ai_aim_) {
        error = settings.valid() ? "程序正在关闭或 AI 模块不可用" : settings.validation_error;
        return false;
    }
    // Context/activation publishers use the same status lock, so no stale host
    // activation can reopen output between algorithm and high-zoom policy updates.
    ai_aim_->updateActivation({});
    try {
        if (!applyProductionAiAimSettings(*ai_aim_, paths_, ai_aim_settings_, settings, *regions_)) {
            error = "AI 模块正在关闭";
            return false;
        }
        bool boxes = false;
        int max_age = 80;
        {
            std::lock_guard lock(state_mutex_);
            ai_aim_settings_ = settings;
            ++ai_aim_session_revision_;
            ai_aim_runtime_error_.clear();
            boxes = settings.display.target_boxes;
            max_age = settings.algorithm.tracking.max_frame_age_ms;
        }
        if (status_hud_) {
            status_hud_->setAiSnapshot({}, boxes, max_age);
        }
        publishAiCombatContext();
        publishAiActivation(input_.physical.isGameForeground());
    } catch (const std::exception& exception) {
        error = exception.what();
        return false; // Output remains fail-closed until the host refreshes state.
    }
    return true;
}

void App::publishAiCombatContext() {
    std::lock_guard status_lock(ai_aim_status_mutex_);
    if (!ai_aim_) {
        return;
    }

    AiAimHostCombatSnapshot host;
    std::optional<WeaponSlotInfo> matched_equipment;
    std::uint64_t source_revision = 0;
    {
        std::lock_guard lock(state_mutex_);
        host.weapon = current_weapon_;
        host.stance = current_stance_;
        matched_equipment = recognizedEquipmentForWeapon(equipment_, host.weapon);
        host.firing = left_pressed_;
        host.ads = right_pressed_;
        host.lean_left = lean_left_pressed_;
        host.lean_right = lean_right_pressed_;
        host.disable_variable_high_zoom = !ai_aim_settings_.valid() ||
            ai_aim_settings_.activation.disable_variable_high_zoom;
        ai_context_valid_ = false;
        source_revision = ++ai_context_source_revision_;
    }

    host.weapon_supported = !host.weapon.empty() && isAiAimWeapon(host.weapon);
    auto context = buildAiAimCombatContext(host, matched_equipment);
    const bool context_valid = !context.weapon.empty();
    ai_aim_->updateCombatContext(std::move(context), source_revision);
    {
        std::lock_guard lock(state_mutex_);
        if (source_revision == ai_context_source_revision_) {
            ai_context_valid_ = context_valid;
        }
    }
}

void App::publishAiActivation(bool game_foreground) {
    std::lock_guard status_lock(ai_aim_status_mutex_);
    if (!ai_aim_) {
        return;
    }

    bool enabled = false;
    bool aim_hold = false;
    bool blocking_ui = false;
    bool paused = false;
    bool context_valid = false;
    std::string weapon;
    {
        std::lock_guard lock(state_mutex_);
        enabled = ai_aim_enabled_ && !shutting_down_.load(std::memory_order_acquire);
        aim_hold = ai_aim_hold_pressed_;
        blocking_ui = equipment_ui_open_ || large_map_open_ ||
                      game_menu_state_.aimInputBlocked() ||
                      manual_game_minimap_open_ || game_minimap_opened_by_app_ ||
                      nowSeconds() < game_menu_input_suppress_until_;
        paused = shutting_down_.load(std::memory_order_acquire) || mortar_mounted_;
        context_valid = ai_context_valid_;
        if (enabled && !paused && context_valid) {
            weapon = current_weapon_;
        }
    }
    paused = paused || !context_valid || (enabled && !isAiAimWeapon(weapon));

    pubg::ai_aim::ActivationState activation;
    activation.enabled = enabled;
    activation.aim_primary = aim_hold;
    activation.paused = paused;
    activation.game_foreground = game_foreground;
    activation.blocking_ui_open = blocking_ui;
    ai_aim_->updateActivation(activation);
}

void App::startAiStateMonitor() {
    if (ai_state_worker_.joinable()) {
        return;
    }
    ai_state_worker_ = std::jthread([this](std::stop_token stop) {
        AiAimRuntimeErrorTracker error_tracker;
        bool had_active_sample = false;
        while (!stop.stop_requested()) {
            const bool game_foreground = input_.physical.isGameForeground();
            const auto cursor_visibility = InputController::cursorVisibility();
            {
                std::lock_guard lock(state_mutex_);
                (void)game_menu_state_.observeCursorVisibility(
                    cursor_visibility,
                    knownGameUiStateLocked(),
                    game_foreground,
                    nowSeconds() >= game_menu_input_suppress_until_);
            }
            publishAiActivation(game_foreground);

            bool enabled = false;
            std::uint64_t observed_session = 0;
            {
                std::lock_guard lock(state_mutex_);
                enabled = ai_aim_enabled_ && !shutting_down_.load(std::memory_order_acquire);
                observed_session = ai_aim_session_revision_;
            }
            if (enabled && ai_aim_) {
                const auto snapshot = ai_aim_->snapshot();
                AiAimRuntimeErrorTransition transition;
                bool sample_accepted = false;
                bool boxes = false;
                int max_age = 80;
                {
                    std::lock_guard lock(state_mutex_);
                    sample_accepted = shouldAcceptAiAimRuntimeSample(
                        ai_aim_enabled_ && !shutting_down_.load(std::memory_order_acquire),
                        observed_session,
                        ai_aim_session_revision_);
                    if (sample_accepted) {
                        had_active_sample = true;
                        boxes = ai_aim_settings_.display.target_boxes;
                        max_age = ai_aim_settings_.algorithm.tracking.max_frame_age_ms;
                        transition = error_tracker.observe(
                            snapshot.last_error,
                            observed_session);
                        if (transition.changed) {
                            ai_aim_runtime_error_ = transition.active_error;
                        }
                    }
                }
                if (!sample_accepted) {
                    error_tracker.reset();
                } else {
                    if (status_hud_) {
                        status_hud_->setAiSnapshot(snapshot, boxes, max_age);
                    }
                    if (transition.changed) {
                        updateStatusHud();
                        if (!transition.active_error.empty() && status_hud_) {
                            // Hold the App state lock across the final session check
                            // and message write. A concurrent disable then clears the
                            // module-owned message after invalidating this session.
                            std::lock_guard lock(state_mutex_);
                            if (shouldAcceptAiAimRuntimeSample(
                                    ai_aim_enabled_ && !shutting_down_.load(std::memory_order_acquire),
                                    observed_session,
                                    ai_aim_session_revision_)) {
                                status_hud_->showTemporaryMessage(
                                    "AI瞄准错误: " + transition.active_error,
                                    2500,
                                    "#EF4444");
                            }
                        }
                    }
                }
            } else {
                error_tracker.reset();
                bool cleared = false;
                bool reset_hud_snapshot = false;
                bool boxes = false;
                int max_age = 80;
                {
                    std::lock_guard lock(state_mutex_);
                    cleared = !ai_aim_runtime_error_.empty();
                    ai_aim_runtime_error_.clear();
                    if (had_active_sample) {
                        had_active_sample = false;
                        reset_hud_snapshot = true;
                        boxes = ai_aim_settings_.display.target_boxes;
                        max_age = ai_aim_settings_.algorithm.tracking.max_frame_age_ms;
                    }
                }
                if (reset_hud_snapshot && status_hud_) {
                    status_hud_->setAiSnapshot({}, boxes, max_age);
                }
                if (cleared) {
                    updateStatusHud();
                }
            }
            if (!stopWait(stop, std::chrono::milliseconds(50))) break;
        }
    });
}

void App::stopAiStateMonitor() {
    if (!ai_state_worker_.joinable()) {
        return;
    }
    ai_state_worker_.request_stop();
    ai_state_worker_.join();
}

void App::handleAiAimStatus(const AiAimRuntimeStatus& status) {
    std::lock_guard status_lock(ai_aim_status_mutex_);
    if (!ai_aim_) {
        return;
    }
    const auto current_status = ai_aim_->status();
    if (current_status.lifecycle_generation != status.lifecycle_generation ||
        current_status.revision != status.revision) {
        return;
    }

    const bool rollback = status.state == AiAimRuntimeState::Error;
    bool show_warning = false;
    std::uint64_t message_session = 0;
    {
        std::lock_guard lock(state_mutex_);
        if (status.state != AiAimRuntimeState::Off && !ai_aim_enabled_) {
            return;
        }
        show_warning = !status.warning.empty() &&
                       status.warning != ai_aim_status_.warning;
        ai_aim_status_ = status;
        if (rollback) {
            if (ai_aim_enabled_) {
                ++ai_aim_session_revision_;
            }
            ai_aim_enabled_ = false;
            ai_aim_hold_pressed_ = false;
            ai_aim_runtime_error_.clear();
        } else if (status.state == AiAimRuntimeState::Off) {
            ai_aim_runtime_error_.clear();
        }
        message_session = ai_aim_session_revision_;
    }
    if (rollback) {
        auto* window = main_window_.load(std::memory_order_acquire);
        if (window) {
            QMetaObject::invokeMethod(window, [this, message_session] {
                bool current = false;
                {
                    std::lock_guard lock(state_mutex_);
                    current = ai_aim_session_revision_ == message_session &&
                              !ai_aim_enabled_;
                }
                if (current) {
                    if (auto* main_window = main_window_.load(std::memory_order_acquire)) {
                        main_window->setAiAimState(false);
                    }
                }
            }, Qt::QueuedConnection);
        }
    }
    updateStatusHud();
    if (!status_hud_ || (!rollback && !show_warning)) {
        return;
    }

    // The switch path uses the same recursive lifecycle lock and clears an
    // owned message after changing sessions. Holding state_mutex_ through the
    // final check + write makes the ordering deterministic.
    std::lock_guard lock(state_mutex_);
    const bool expected_enabled = !rollback;
    const auto latest_status = ai_aim_->status();
    if (ai_aim_session_revision_ != message_session ||
        ai_aim_enabled_ != expected_enabled ||
        latest_status.lifecycle_generation != status.lifecycle_generation ||
        latest_status.revision != status.revision) {
        return;
    }
    if (rollback) {
        status_hud_->showTemporaryMessage(
            "AI瞄准加载失败: " + status.detail, 3000, "#EF4444");
    } else {
        status_hud_->showTemporaryMessage(
            "AI瞄准提示: " + status.warning, 3500, "#F59E0B");
    }
}

void App::updateStatusHud() {
    if (!status_hud_) return;
    const auto revision = hud_publication_.issue();
    bool weapon_detection, display, recoil, ai_aim, marker;
    std::string weapon, stance, color;
    {
        std::lock_guard lock(state_mutex_);
        weapon_detection = weapon_detection_enabled_;
        display = display_enabled_;
        recoil = recoil_enabled_;
        ai_aim = ai_aim_enabled_;
        weapon = current_weapon_;
        stance = current_stance_;
        color = current_marker_color_;
        marker = display && special_display_active_;
    }
    hud_publication_.publishIfLatest(revision, [&] {
        const auto [peek_dir, peek_vis] = recoil_ ? recoil_->sgPeekHudState() : std::pair{0, false};
        status_hud_->updateState(weapon_detection, display, recoil, ai_aim,
                                 weapon, stance, color,
                                 peek_dir,
                                 peek_vis,
                                 marker);
    });
}


void App::printStatus() const {
    bool weapon_detection = false;
    bool display = false;
    bool recoil = false;
    bool ai_aim = false;
    {
        std::lock_guard lock(state_mutex_);
        weapon_detection = weapon_detection_enabled_;
        display = display_enabled_;
        recoil = recoil_enabled_;
        ai_aim = ai_aim_enabled_;
    }
    std::cout << "[status] weapon_detection=" << weapon_detection
              << " display=" << display
              << " recoil=" << recoil
              << " ai_aim=" << ai_aim << "\n";
}

int App::run() {
    requireOwnerThread();
    std::cout << "PUBGAssistant C++ port started.\n";
    std::cout << "Default hotkeys: F1 weapon detection, F2 distance display, F3 recoil, F4 AI aim, F5 large-map measurement; all are configurable.\n";
    PUBG_HEAP_PROBE("run.start");
    syncMarkerColorsFromConfig();
    bool initial_weapon_detection = false;
    bool initial_display = false;
    bool initial_recoil = false;
    {
        std::lock_guard lock(state_mutex_);
        initial_weapon_detection = weapon_detection_enabled_;
        initial_display = display_enabled_;
        initial_recoil = recoil_enabled_;
    }
    setWeaponDetectionEnabled(initial_weapon_detection);
    setDisplayEnabled(initial_display);
    setRecoilEnabled(initial_recoil);
    setAiAimEnabled(false);
    {
        std::string current_weapon;
        {
            std::lock_guard lock(state_mutex_);
            current_weapon = current_weapon_;
        }
        updateSpecialWeaponMinimapState("", current_weapon);
        updateAssistantRouting();
    }
    PUBG_HEAP_PROBE("run.afterEnableDetection");
    pubg::ui::MainWindow::ControlCallbacks callbacks;
    callbacks.set_weapon_detection = [this](bool enabled) { setWeaponDetectionEnabled(enabled); };
    callbacks.set_display = [this](bool enabled) { setDisplayEnabled(enabled); };
    callbacks.set_recoil = [this](bool enabled) { setRecoilEnabled(enabled); };
    callbacks.set_ai_aim = [this](bool enabled) { setAiAimEnabled(enabled); };
    callbacks.apply_ai_aim_settings = [this](const AiAimSettings& settings, std::string& error) {
        return applyAiAimSettings(settings, error);
    };
    callbacks.set_assistant = [this](const std::string& key, bool enabled) { setAssistantEnabled(key, enabled); };
    callbacks.sync_marker_colors = [this] { syncMarkerColorsFromConfig(); };
    // Display edits change presentation only. Existing recognition state is already
    // in the HUD; refreshing five state setters would redraw the full overlay five times.
    callbacks.refresh_status_hud = [this] { if (status_hud_) status_hud_->render(); };
    callbacks.reload_hotkeys = [this] { reloadHotkeys(); };
    callbacks.game_foreground = [this] { return input_.physical.isGameForeground(); };
    callbacks.prepare_for_close = [this] { prepareForUiClose(); };
    int code = 0;
    {
        pubg::ui::MainWindow window(config_, *regions_, *minimap_, *elevation_, *weapon_detector_,
                                    *equipment_detector_, *gesture_identifier_, *recoil_, *special_,
                                    *map_points_, *large_map_, *throwables_, *c4_, std::move(callbacks));
        main_window_.store(&window, std::memory_order_release);
        auto window_lifetime = ScopeExit([this]() noexcept {
            // Keep the QObject alive until every producer that can queue work to
            // it has stopped. This also covers partial hotkey startup failures.
            stopRuntimeForShutdown();
            main_window_.store(nullptr, std::memory_order_release);
        });
        window.move(regions_->qtScreenLeft(), regions_->qtScreenTop());
        window.show();
        input_.physical.start();
        startAiStateMonitor();
        code = QApplication::exec();
        PUBG_HEAP_PROBE("run.afterExec");
    }
    PUBG_HEAP_PROBE("run.afterWindowDestroyed");
    shutdown();
    return code;
}

} // namespace pubg

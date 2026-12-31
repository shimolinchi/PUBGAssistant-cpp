#include "RecoilControl.hpp"

#include "BuildConfig.hpp"
#include "NativeKeyDevice.hpp"
#include "Config.hpp"
#include "RecoilConfig.hpp"
#include "ScreenCapture.hpp"
#include <fstream>
#include <cstdlib>
#include <sstream>

namespace pubg {

RecoilControl::RecoilControl(Config& config, IRegionLayoutSource* regions)
    : RecoilControl(config, regions, sharedDefaultMouseMotionDispatcher()) {}

RecoilControl::RecoilControl(
    Config& config,
    IRegionLayoutSource* regions,
    std::shared_ptr<MouseMotionDispatcher> motion_dispatcher,
    std::function<bool()> allowed, std::shared_ptr<KeyOutput> keys)
    : config_(config),
      breath_(regions),
      allowed_(allowed ? std::move(allowed) : [] { return true; }),
      keys_(keys ? std::move(keys) : std::make_shared<KeyOutput>(
          nativeKeyDevice([this](int key) { return physical_keys_.down(key); }))),
      sg_action_(KeyOutput::actions(keys_, KeySource::Shotgun)),
      motion_dispatcher_(motion_dispatcher ? std::move(motion_dispatcher)
                                           : sharedDefaultMouseMotionDispatcher()),
      recoil_motion_channel_(motion_dispatcher_->createChannel(
          MotionSource::Recoil, MotionPolicy::Accumulate)),
      breath_motion_channel_(motion_dispatcher_->createChannel(
          MotionSource::SrBreath, MotionPolicy::Latest)) {
    loadConfig();
#if PUBG_ENABLE_INPUT_CONTROL
    if (!worker_.setEnabled(true, [this] { workerLoop(); }, [] {}))
        throw std::runtime_error("Could not start recoil worker");
#endif
}

RecoilControl::~RecoilControl() {
    shutdown();
}

void RecoilControl::shutdown() {
    std::lock_guard control(control_mutex_);
    if (shutting_down_.exchange(true)) return;
    enabled_ = false; running_ = false;
    {
        std::lock_guard lock(mutex_);
        firing_ = false; fire_start_ = 0;
        breath_.stop(); sg_action_.cancel();
#if PUBG_ENABLE_INPUT_CONTROL
        releaseFireKey(settings_.fire_key);
#endif
    }
    sg_action_.stop();
    recoil_motion_channel_->closeAndFence();
    breath_motion_channel_->closeAndFence();
    worker_.stop();
    sg_action_.stop();
#if PUBG_ENABLE_INPUT_CONTROL
    releaseFireKey(settings_.fire_key);
    keys_->retryReleases();
#endif
}

void RecoilControl::loadConfig() {
    auto next = config_.read([](const Json& document) { return parseRecoilSettings(document); });
    const int previous_fire_key = settings_.fire_key;
    settings_ = std::move(next);
    breath_.configure(settings_.breath);
    applyCurrentWeaponConfigLocked(current_weapon_);
#if PUBG_ENABLE_INPUT_CONTROL
    if (previous_fire_key && previous_fire_key != settings_.fire_key) releaseFireKey(previous_fire_key);
#else
    (void)previous_fire_key;
#endif
}

void RecoilControl::reloadConfig() {
#if PUBG_ENABLE_INPUT_CONTROL
    reload_requested_ = true;
#else
    std::lock_guard lock(mutex_);
    loadConfig();
#endif
}

bool RecoilControl::isFiring() const {
    std::lock_guard lock(mutex_);
    return firing_;
}

bool RecoilControl::supportsWeapon(std::string_view weapon) const {
    std::lock_guard lock(mutex_);
    return !weapon.empty() && settings_.weapons.contains(weapon);
}

void RecoilControl::setSgPeekDirection(int direction) {
    std::lock_guard lock(mutex_);
    if (!sg_peek_visible_) {
        return;
    }
    sg_peek_direction_ = direction >= 1 && direction <= 2 ? direction : 0;
}

int RecoilControl::sgPeekDirection() const {
    std::lock_guard lock(mutex_);
    return sg_peek_direction_;
}

bool RecoilControl::shouldShowSgPeekDirection() const {
    std::lock_guard lock(mutex_);
    return sg_peek_visible_;
}

std::pair<int, bool> RecoilControl::sgPeekHudState() const {
    std::lock_guard lock(mutex_);
    return {sg_peek_direction_, sg_peek_visible_};
}

void RecoilControl::hideSgPeekDirection() {
    std::lock_guard lock(mutex_);
    sg_peek_direction_ = 0;
    sg_peek_visible_ = false;
}

void RecoilControl::setEnabled(bool enabled) {
    std::lock_guard control(control_mutex_);
    if (shutting_down_) return;
    enabled_ = enabled;
    if (!enabled) {
        {
            std::lock_guard lock(mutex_);
            sg_action_.cancel();
            firing_ = false;
            fire_start_ = 0.0;
#if PUBG_ENABLE_INPUT_CONTROL
            releaseFireKey(settings_.fire_key);
#endif
            breath_.stop();
        }
        sg_action_.stop();
        recoil_motion_channel_->closeAndFence();
        breath_motion_channel_->closeAndFence();
        return;
    }

    bool enable_recoil_motion = false;
    bool enable_breath_motion = false;
    {
        std::lock_guard lock(mutex_);
        enable_recoil_motion = auto_recoil_enabled_ || dmr_tap_enabled_;
        enable_breath_motion = sr_breath_control_enabled_;
    }
    if (enable_recoil_motion) {
        recoil_motion_channel_->open();
    }
    if (enable_breath_motion) {
        breath_motion_channel_->open();
    }
}

void RecoilControl::setFeatureEnabled(const std::string& key, bool enabled) {
    std::lock_guard control(control_mutex_);
    if (shutting_down_) return;
    bool update_recoil_channel = false;
    bool update_breath_channel = false;
    bool recoil_channel_enabled = false;
    bool stop_sg_action = false;
    {
        std::lock_guard lock(mutex_);
        if (key == "auto_recoil") {
            auto_recoil_enabled_ = enabled;
            update_recoil_channel = true;
            if (!enabled) {
                firing_ = false;
                fire_start_ = 0.0;
            }
        } else if (key == "dmr_tap") {
            dmr_tap_enabled_ = enabled;
            update_recoil_channel = true;
        } else if (key == "sr_breath") {
            sr_breath_control_enabled_ = enabled;
            update_breath_channel = true;
            if (!enabled) {
                breath_.stop();
            }
        } else if (key == "sg_peek") {
            sg_quick_peek_enabled_ = enabled;
            if (!enabled) {
                sg_action_.cancel();
                stop_sg_action = true;
            }
        }
        recoil_channel_enabled = enabled_ && (auto_recoil_enabled_ || dmr_tap_enabled_);
        update_breath_channel = update_breath_channel || (key == "sr_breath");
    }
    if (stop_sg_action) {
        sg_action_.stop();
    }
    if (update_recoil_channel) {
        if (recoil_channel_enabled) {
            recoil_motion_channel_->open();
        } else {
            recoil_motion_channel_->closeAndFence();
        }
    }
    if (update_breath_channel) {
        if (enabled_ && enabled) {
            breath_motion_channel_->open();
        } else {
            breath_motion_channel_->closeAndFence();
        }
    }
}

void RecoilControl::updateCurrentWeapon(const std::string& weapon) {
    {
        std::lock_guard lock(mutex_);
        if (weapon == current_weapon_) {
            return;
        }
        applyCurrentWeaponConfigLocked(weapon);
    }
    sg_action_.stop();
}

void RecoilControl::updateObservation(const RecoilObservation& observation) {
    bool changed_weapon = false;
    {
        std::lock_guard lock(mutex_);
        if (observation.revision <= host_revision_) return;
        bool need_refresh = false;
        changed_weapon = current_weapon_ != observation.weapon;
        if (changed_weapon) {
            applyCurrentWeaponConfigLocked(observation.weapon, false);
            need_refresh = true;
            if (!observation.attachments) {
                setAttachmentStringsLocked({});
            }
        }
        if (observation.attachments) {
            if (setAttachmentStringsLocked(*observation.attachments)) {
                need_refresh = true;
            }
        }
        if (!observation.stance.empty() && stance_ != observation.stance) {
            stance_ = observation.stance;
            need_refresh = true;
        }
        if (need_refresh) {
            refreshResolvedMultipliersLocked();
        }
        host_revision_ = observation.revision;
    }
    if (changed_weapon) {
        sg_action_.stop();
    }
}

void RecoilControl::applyCurrentWeaponConfigLocked(std::string_view weapon, bool refresh) {
    sg_action_.cancel();
    const bool was_sg = weapon_type_ == "sg";
    if (current_weapon_ != weapon) {
        current_weapon_.assign(weapon);
    }
    firing_ = false;
    fire_start_ = 0.0;
    releaseFireKey(settings_.fire_key);
    auto it = settings_.weapons.find(current_weapon_);
    if (current_weapon_.empty() || it == settings_.weapons.end()) {
        weapon_type_ = "ar";
        active_weapon_curve_ = nullptr;
        auto_fire_ = false;
        sg_peek_direction_ = 0;
        sg_peek_visible_ = false;
        breath_.stop();
        if (refresh) refreshResolvedMultipliersLocked();
        return;
    }
    weapon_type_ = it->second.type;
    if (weapon_type_ == "sg") {
        sg_peek_visible_ = true;
        if (!was_sg) {
            sg_peek_direction_ = 0;
        }
    } else {
        sg_peek_direction_ = 0;
        sg_peek_visible_ = false;
    }
    auto_fire_ = it->second.auto_fire;
    active_weapon_curve_ = &it->second.curve;
    if (refresh) refreshResolvedMultipliersLocked();
}

void RecoilControl::updateAttachments(const WeaponSlotInfo& info) {
    std::lock_guard lock(mutex_);
    applyAttachmentsLocked(info);
}

bool RecoilControl::setAttachmentStringsLocked(const WeaponSlotInfo& info) {
    const std::string_view next_scope =
        info.scope.empty() ? std::string_view{"hip"} : canonicalRecoilAttachmentView(info.scope);
    const std::string_view next_grip = canonicalRecoilAttachmentView(info.grip);
    const std::string_view next_muzzle = canonicalRecoilAttachmentView(info.muzzle);
    const std::string_view next_stock = canonicalRecoilAttachmentView(info.stock);
    bool changed = false;
    if (scope_ != next_scope) { scope_.assign(next_scope); changed = true; }
    if (grip_ != next_grip) { grip_.assign(next_grip); changed = true; }
    if (muzzle_ != next_muzzle) { muzzle_.assign(next_muzzle); changed = true; }
    if (stock_ != next_stock) { stock_.assign(next_stock); changed = true; }
    return changed;
}

void RecoilControl::applyAttachmentsLocked(const WeaponSlotInfo& info) {
    if (setAttachmentStringsLocked(info)) {
        refreshResolvedMultipliersLocked();
    }
}

void RecoilControl::refreshResolvedMultipliersLocked() noexcept {
    auto findCurve = [](const RecoilCurveMap& map, std::string_view key) noexcept -> const RecoilCurve* {
        const auto it = map.find(key);
        return it != map.end() ? &it->second : nullptr;
    };
    active_scope_curve_ = findCurve(settings_.scopes, scope_);
    active_grip_curve_ = findCurve(settings_.grips, grip_);
    active_muzzle_curve_ = findCurve(settings_.muzzles, muzzle_);
    active_stock_curve_ = findCurve(settings_.stocks, stock_);
    active_stance_mult_ = 1.0;
    if (const auto wt = settings_.stances.find(weapon_type_); wt != settings_.stances.end()) {
        if (const auto st = wt->second.find(stance_); st != wt->second.end()) {
            active_stance_mult_ = st->second;
        }
    }
}

void RecoilControl::updateStance(const std::string& stance) {
    std::lock_guard lock(mutex_);
    if (!stance.empty() && stance_ != stance) {
        stance_ = stance;
        refreshResolvedMultipliersLocked();
    }
}

double RecoilControl::calculateStrength(double elapsed) {
    if (current_weapon_.empty() || !active_weapon_curve_ || active_weapon_curve_->empty()) {
        return 0.0;
    }
    const bool hip_aiming = settings_.hip_aim_key != 0 && playerDown(settings_.hip_aim_key);
    const double step = settings_.curve_step;
    const double scope_mult = (hip_aiming || !active_scope_curve_)
        ? 1.0
        : sampleRecoilCurve(*active_scope_curve_, elapsed, step);
    const double grip_mult = active_grip_curve_ ? sampleRecoilCurve(*active_grip_curve_, elapsed, step) : 1.0;
    const double muzzle_mult = active_muzzle_curve_ ? sampleRecoilCurve(*active_muzzle_curve_, elapsed, step) : 1.0;
    const double stock_mult = active_stock_curve_ ? sampleRecoilCurve(*active_stock_curve_, elapsed, step) : 1.0;
    return sampleRecoilCurve(*active_weapon_curve_, elapsed, step)
        * scope_mult * grip_mult * muzzle_mult * stock_mult * active_stance_mult_;
}

bool RecoilControl::playerDown(int key) const {
    if (const auto state = physical_keys_.state(key)) return *state;
    return key == VK_LBUTTON ? InputController::isLeftMouseDown() : InputController::isKeyDown(key);
}

void RecoilControl::releaseFireKey(int key) {
#if PUBG_ENABLE_INPUT_CONTROL
    (void)keys_->release(KeySource::Recoil, key);
#else
    (void)key;
#endif
}

void RecoilControl::workerLoop() {
#if PUBG_ENABLE_INPUT_CONTROL
    bool last_left = false;
    bool last_right = false;
    bool input_allowed = false;
    ScreenCapture capture;
    // Opt-in bounded diagnostic for comparing game-visible and physical key states.
    std::ofstream trace;
#ifdef _WIN32
    wchar_t* path = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&path, &length, L"PUBG_RECOIL_TRACE_PATH") == 0 && path)
        trace.open(std::filesystem::path(path));
    std::free(path);
#endif
    const double trace_end = nowSeconds() + 240;
    std::string last_trace;
    while (running_ && !worker_.stopRequested()) {
        const double loop_start = nowSeconds();
        const bool left = playerDown(VK_LBUTTON);
        const bool right = playerDown(VK_RBUTTON);
        keys_->retryReleases();
        double delay_seconds = 0.02;
        worker_.guardedStep([&] {
            const bool allowed = allowed_();
            if (trace.is_open()) {
                if (loop_start > trace_end) {
                    trace.close();
                } else {
                    std::lock_guard lock(mutex_);
                    std::ostringstream line;
                    line << " left=" << left << " logical_left=" << InputController::isLeftMouseDown()
                         << " hip_phys=" << playerDown(settings_.hip_aim_key)
                         << " hip_game=" << InputController::isKeyDown(settings_.hip_aim_key)
                         << " side1=" << playerDown(VK_XBUTTON1) << " side2=" << playerDown(VK_XBUTTON2)
                         << " gate=" << allowed << " enabled=" << enabled_.load()
                         << " auto=" << auto_recoil_enabled_ << " pulse=" << auto_fire_
                         << " firing=" << firing_ << " fire_physical=" << playerDown(settings_.fire_key)
                         << " fire_game=" << InputController::isKeyDown(settings_.fire_key)
                         << " weapon=" << current_weapon_ << " type=" << weapon_type_;
                    if (line.str() != last_trace) {
                        last_trace = line.str();
                        auto utc = std::chrono::system_clock::now().time_since_epoch();
                        trace << std::chrono::duration_cast<std::chrono::milliseconds>(utc).count()
                              << last_trace << std::endl;
                    }
                }
            }
            if (!allowed) {
                if (input_allowed) {
                    {
                        std::lock_guard lock(mutex_);
                        firing_ = false; fire_start_ = 0;
                        breath_.stop();
                        releaseFireKey(settings_.fire_key);
                    }
                    sg_action_.stop();
                    recoil_motion_channel_->closeAndFence();
                    breath_motion_channel_->closeAndFence();
                }
                input_allowed = false;
                return;
            }
            if (!input_allowed) {
                {
                    std::lock_guard control(control_mutex_);
                    bool open_recoil = false;
                    bool open_breath = false;
                    {
                        std::lock_guard lock(mutex_);
                        open_recoil = enabled_ && !shutting_down_ && (auto_recoil_enabled_ || dmr_tap_enabled_);
                        open_breath = enabled_ && !shutting_down_ && sr_breath_control_enabled_;
                    }
                    if (open_recoil) recoil_motion_channel_->open();
                    if (open_breath) breath_motion_channel_->open();
                }
                input_allowed = true;
            }
            // Reloading reapplies the current weapon and releases the configured fire key.
            // Defer it until the physical mouse button is up so an editor save cannot
            // turn a held automatic burst into a single shot.
            if (!left && reload_requested_.exchange(false)) {
                {
                    std::lock_guard lock(mutex_);
                    loadConfig();
                }
                sg_action_.stop();
            }
            bool need_sr_breath = false;
            {
                std::lock_guard lock(mutex_);
                delay_seconds = breath_.active() ? breath_.interval() : settings_.delay;
                if (right && !last_right && sr_breath_control_enabled_ && enabled_ && weapon_type_ == "sr" && !current_weapon_.empty())
                    breath_.toggle(scope_, nowSeconds());
                const bool sg_quick_peek = enabled_ && !current_weapon_.empty() &&
                    weapon_type_ == "sg" && sg_quick_peek_enabled_ && sg_peek_direction_ != 0;
                const bool continuous_recoil = left && enabled_ && auto_recoil_enabled_ &&
                    !sg_quick_peek && !current_weapon_.empty() && weapon_type_ != "dmr" && weapon_type_ != "sr";
                if (continuous_recoil && !firing_) fire_start_ = nowSeconds();
                firing_ = continuous_recoil;
                if (left && !sg_quick_peek) {
                    const auto result = continuous_recoil && auto_fire_
                        ? keys_->repeat(KeySource::Recoil, settings_.fire_key, nowSeconds())
                        : keys_->hold(KeySource::Recoil, settings_.fire_key);
                    if (result != KeyResult::Ok) {
                        firing_ = false;
                        if (result == KeyResult::Failed) throw std::runtime_error("Fire key output failed");
                        return;
                    }
                    if (!last_left && enabled_ && weapon_type_ == "dmr" && dmr_tap_enabled_) {
                        const double strength = calculateStrength(0.0);
                        if (strength > 0) (void)recoil_motion_channel_->submit(
                            0.0, strength, ++recoil_motion_sequence_, MotionClock::now(), std::chrono::milliseconds{100});
                    }
                } else {
                    if (last_left) releaseFireKey(settings_.fire_key);
                    if (left && !last_left) triggerSgQuickPeekShot(sg_peek_direction_);
                }
                if (continuous_recoil) {
                    const double t = nowSeconds() - fire_start_;
                    const double strength = calculateStrength(t);
                    if (strength > 0) {
                        (void)recoil_motion_channel_->submit(
                            0.0,
                            strength,
                            ++recoil_motion_sequence_,
                            MotionClock::now(),
                            std::chrono::milliseconds{100});
                    }
                }
                const bool sr_allowed = enabled_ && sr_breath_control_enabled_ &&
                    weapon_type_ == "sr" && !current_weapon_.empty();
                if (!sr_allowed) {
                    breath_.stop();
                }
                need_sr_breath = sr_allowed && breath_.active();
            }
            if (need_sr_breath) {
                applySrBreathControl(capture);
            }
        }, [&] {
            {
                std::lock_guard lock(mutex_);
                firing_ = false; fire_start_ = 0;
                breath_.stop();
                releaseFireKey(settings_.fire_key);
            }
            sg_action_.stop();
        });
        last_left = input_allowed && left; last_right = input_allowed && right;
        const double elapsed = nowSeconds() - loop_start;
        const double sleep_seconds = std::max(0.001, delay_seconds - elapsed);
        if (!worker_.waitFor(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::duration<double>(sleep_seconds)))) {
            break;
        }
    }
#endif
}

void RecoilControl::triggerSgQuickPeekShot(int direction) {
#if PUBG_ENABLE_INPUT_CONTROL
    if (direction != 1 && direction != 2) return;
    const int lean = direction == 1 ? 'Q' : 'E';
    const int move = direction == 1 ? 'A' : 'D';
    const int counter = direction == 1 ? 'D' : 'A';
    (void)sg_action_.start({
        {settings_.hip_aim_key, true, std::chrono::milliseconds(40)},
        {lean, true}, {move, true}, {VK_CONTROL, true, std::chrono::milliseconds(150)},
        {settings_.fire_key, true, std::chrono::milliseconds(50)},
        {settings_.fire_key, false}, {lean, false}, {move, false}, {VK_CONTROL, false}, {settings_.hip_aim_key, false},
        {counter, true, std::chrono::milliseconds(35)}, {counter, false}}, allowed_);
#else
    (void)direction;
#endif
}

void RecoilControl::applySrBreathControl(IFrameCapture& capture) {
#if PUBG_ENABLE_INPUT_CONTROL
    std::lock_guard lock(mutex_);
    if (!enabled_ || !sr_breath_control_enabled_ || weapon_type_ != "sr" || current_weapon_.empty()) {
        breath_.stop();
        return;
    }
    if (!breath_.active()) {
        return;
    }
    const bool moving = playerDown('W') || playerDown('A') ||
                        playerDown('S') || playerDown('D');
    if (const auto movement = breath_.track(capture, scope_, nowSeconds(), moving))
        (void)breath_motion_channel_->submit(0, *movement, ++breath_motion_sequence_, MotionClock::now(), std::chrono::milliseconds(50));
#else
    (void)capture;
#endif
}
} // namespace pubg

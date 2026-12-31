#pragma once
#include "InputController.hpp"
#include "MouseMotionDispatcher.hpp"
#include "RecoilModel.hpp"
#include "RecoilObservation.hpp"
#include "SniperBreathControl.hpp"
#include "InputSequence.hpp"
#include "PhysicalKeyQuery.hpp"
#include "RecognitionThread.hpp"
#include "KeyOutput.hpp"
#include "WeaponSlotInfo.hpp"

namespace pubg {
class Config;
// Host adapter: validated settings, current observation, input bridge and output
// channels. Curve math, sniper tracking and timed actions are separate modules.
class RecoilControl {
public:
    explicit RecoilControl(Config& config, IRegionLayoutSource* regions = nullptr);
    RecoilControl(Config& config, IRegionLayoutSource* regions, std::shared_ptr<MouseMotionDispatcher> dispatcher,
                  std::function<bool()> allowed = {}, std::shared_ptr<KeyOutput> keys = {});
    ~RecoilControl();
    void setEnabled(bool enabled);
    void shutdown();
    void setFeatureEnabled(const std::string& key, bool enabled);
    void updateCurrentWeapon(const std::string& weapon);
    void updateObservation(const RecoilObservation& observation);
    void updateAttachments(const WeaponSlotInfo& info);
    void updateStance(const std::string& stance);
    void reloadConfig();
    void setPhysicalKeyQuery(std::function<bool(int)> query) { physical_keys_.set(std::move(query)); }
    void setSgPeekDirection(int direction);
    [[nodiscard]] int sgPeekDirection() const;
    [[nodiscard]] bool shouldShowSgPeekDirection() const;
    [[nodiscard]] std::pair<int, bool> sgPeekHudState() const;
    void hideSgPeekDirection();
    [[nodiscard]] bool isFiring() const;
    [[nodiscard]] bool supportsWeapon(std::string_view weapon) const;
    [[nodiscard]] RecognitionHealth health() const { return worker_.health(); }
private:
    void loadConfig();
    void applyCurrentWeaponConfigLocked(std::string_view weapon, bool refresh = true);
    bool setAttachmentStringsLocked(const WeaponSlotInfo& info);
    void applyAttachmentsLocked(const WeaponSlotInfo& info);
    void refreshResolvedMultipliersLocked() noexcept;
    double calculateStrength(double elapsed);
    void workerLoop();
    void applySrBreathControl(IFrameCapture& capture);
    void triggerSgQuickPeekShot(int direction);
    void releaseFireKey(int key);
    bool playerDown(int key) const;
    Config& config_;
    RecoilSettings settings_;
    SniperBreathControl breath_;
    std::function<bool()> allowed_;
    PhysicalKeyQuery physical_keys_;
    std::shared_ptr<KeyOutput> keys_;
    InputSequence sg_action_;
    std::shared_ptr<MouseMotionDispatcher> motion_dispatcher_;
    std::shared_ptr<MouseMotionChannel> recoil_motion_channel_, breath_motion_channel_;
    std::atomic_uint64_t recoil_motion_sequence_{0}, breath_motion_sequence_{0};
    std::atomic_bool running_{true}, shutting_down_{false}, enabled_{false}, reload_requested_{false};
    RecognitionThread worker_{"recoil-control"};
    mutable std::mutex mutex_;
    std::mutex control_mutex_;
    std::string current_weapon_, weapon_type_ = "ar";
    std::uint64_t host_revision_ = 0;
    const RecoilCurve* active_weapon_curve_ = nullptr;
    bool auto_fire_ = false;
    std::string scope_ = "hip", grip_, muzzle_, stock_, stance_ = "stand";
    const RecoilCurve* active_scope_curve_ = nullptr;
    const RecoilCurve* active_grip_curve_ = nullptr;
    const RecoilCurve* active_muzzle_curve_ = nullptr;
    const RecoilCurve* active_stock_curve_ = nullptr;
    double active_stance_mult_ = 1.0;
    bool firing_ = false;
    double fire_start_ = 0;
    int sg_peek_direction_ = 0;
    bool sg_peek_visible_ = false;
    bool auto_recoil_enabled_ = true, dmr_tap_enabled_ = true, sr_breath_control_enabled_ = true, sg_quick_peek_enabled_ = true;
};
} // namespace pubg

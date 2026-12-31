#include "WeaponDetector.hpp"
#include "FrameTiming.hpp"
#include "IconTrialWorker.hpp"
#include "IconScreenCapture.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include "WeaponCapabilities.hpp"

#include <iostream>

namespace pubg {

WeaponDetector::WeaponDetector(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, int fps, double threshold, FrameCaptureFactory capture_factory, std::function<bool()> hip_aim_active)
    : regions_(regions), fps_(fps), threshold_(threshold),
      capture_factory_(capture_factory ? std::move(capture_factory) : makeIconScreenCapture),
      hip_aim_active_(std::move(hip_aim_active)) {
    trial_dir_ = templates_root.parent_path() / "icon_methods";
    templates_ = TemplateMatcher::loadWeaponTemplates(templates_root / "weapons");
    icon_model_ = WeaponIconModel::load(templates_root.parent_path() / "models" / "weapon_icons.xml.gz");
    target_size_layout_ = regions_.layoutSnapshot();
    loadTargetSize(*target_size_layout_);
}

WeaponDetector::~WeaponDetector() {
    setEnabled(false);
}

void WeaponDetector::loadTargetSize(const RegionLayout& layout) {
    const auto size = layout.targetSize("weapon_region", {
        templates_.empty() ? 160 : templates_.front().edges.cols,
        templates_.empty() ? 50 : templates_.front().edges.rows});
    target_w_ = size.width;
    target_h_ = size.height;
}

bool WeaponDetector::resetObservation() {
    std::lock_guard lock(mutex_);
    const bool had_value = !current_weapon_.empty();
    current_weapon_.clear(); current_score_ = 0.0;
    pending_weapon_.clear(); pending_counter_ = 0;
    return had_value;
}

bool WeaponDetector::setEnabled(bool enabled, Callback cb) {
    if (cb) { std::lock_guard lock(mutex_); callback_ = std::move(cb); }
    return worker_.setEnabled(enabled, [this] { run(); }, [this] { (void)resetObservation(); });
}

void WeaponDetector::updatePrimaryWeapons(std::optional<std::string> weapon1, std::optional<std::string> weapon2) {
    std::lock_guard lock(mutex_);
    primary_weapons_[0] = std::move(weapon1);
    primary_weapons_[1] = std::move(weapon2);
}

std::pair<std::string, double> WeaponDetector::currentWeapon() const {
    std::lock_guard lock(mutex_);
    return {current_weapon_, current_score_};
}

WeaponDetector::Callback WeaponDetector::callbackCopy() const {
    std::lock_guard lock(mutex_);
    return callback_;
}

bool WeaponDetector::available(IconMethod method) const {
    if (method == IconMethod::Template) return true;
    if (method == IconMethod::LocalCnn) return hasIconModel();
    return iconTrialAvailable(trial_dir_, method);
}

WeaponDetector::Match WeaponDetector::identifyOnce(IFrameCapture& capture, IconMethod method, IconTrialWorker& trial) {
    // Calibration is saved while this detector is alive. Read it on the
    // capture thread so the next frame uses the committed dimensions.
    const auto layout = regions_.layoutSnapshot();
    if (layout != target_size_layout_) {
        loadTargetSize(*layout);
        target_size_layout_ = layout;
    }
    const auto rect = layout->region("weapon_region");
    if (!rect || (method == IconMethod::Template && templates_.empty()) || target_w_ <= 0 || target_h_ <= 0) {
        return {"", 0.0};
    }
    if (method == IconMethod::Hosted && !IconTrialWorker::gameForeground()) return {};
    cv::Mat bgr = capture.grabBgr(*rect);
    if (bgr.empty()) throw std::runtime_error("WeaponDetector capture unavailable");
    std::array<std::optional<std::string>, 2> primary_weapons;
    {
        std::lock_guard lock(mutex_);
        primary_weapons = primary_weapons_;
    }
    auto allowed = [&](const std::string& name) {
        return isSpecialWeaponIcon(name) || std::find(primary_weapons.begin(), primary_weapons.end(), name) != primary_weapons.end();
    };
    if (method != IconMethod::Template) {
        if (method == IconMethod::LocalCnn && !icon_model_) return {};
        auto [name, score] = method == IconMethod::LocalCnn ? icon_model_->classify(bgr) :
            trial.classify(trial_dir_, method, bgr, [&] { return worker_.stopRequested() || method != model_requested_.load(); });
        if (worker_.stopRequested() || method != model_requested_.load() || layout != regions_.layoutSnapshot()) return {};
        return {allowed(name) ? name : std::string{}, score, true};
    }
    thread_local cv::Mat resized, gray_scratch, current, res;
    const cv::Mat* source = &bgr;
    if (bgr.cols != target_w_ || bgr.rows != target_h_) {
        cv::resize(bgr, resized, {target_w_, target_h_});
        source = &resized;
    }
    TemplateMatcher::preprocessWeapon(*source, gray_scratch, current);
    if (cv::countNonZero(current) < 5) {
        return {"", 0.0, layout == regions_.layoutSnapshot()};
    }


    const std::string* best_name = nullptr;
    double best_score = 0.0;
    const std::string* cached_name = nullptr;
    bool cached_allowed = false;
    for (const auto& tpl : templates_) {
        if (!cached_name || *cached_name != tpl.name) {
            cached_name = &tpl.name;
            cached_allowed = allowed(tpl.name);
        }
        if (!cached_allowed) {
            continue;
        }
        if (tpl.edges.rows > current.rows || tpl.edges.cols > current.cols) {
            continue;
        }
        cv::matchTemplate(current, tpl.edges, res, cv::TM_CCORR_NORMED, tpl.mask);
        double max_val = 0.0;
        cv::minMaxLoc(res, nullptr, &max_val);
        if (std::isfinite(max_val) && max_val > best_score) {
            best_score = max_val;
            best_name = &tpl.name;
        }
    }
    if (layout != regions_.layoutSnapshot()) return {"", 0.0};
    const double th = (best_name && *best_name == "Grenade") ? 0.70 : threshold_;
    if (best_name && best_score >= th) {
        return {*best_name, best_score, true};
    }
    return {"", best_score, true};
}

double WeaponDetector::recognitionHz() const noexcept {
    return nowSeconds() - last_rate_time_.load() < 2.5 ? measured_hz_.load() : 0.0;
}

void WeaponDetector::run() {
    double first_completion = 0;
    unsigned intervals = 0;
    auto reset_rate = [&] {
        first_completion = 0;
        intervals = 0;
        measured_hz_.store(0);
    };
    reset_rate();
    std::unique_ptr<IFrameCapture> capture;
    IconTrialWorker trial;
    auto model_mode = model_requested_.load();
    while (!worker_.stopRequested()) {
        const double start = nowSeconds();
        worker_.guardedStep([&] {
            const auto requested = model_requested_.load();
            if (requested != model_mode) {
                trial.close();
                model_mode = requested;
                reset_rate();
                if (resetObservation()) if (auto cb = callbackCopy()) cb("", 0.0);
            }
            if (!capture) capture = capture_factory_();
            if (!capture) throw std::runtime_error("Capture factory returned null");
            const auto [weapon, score, valid_region] = identifyOnce(*capture, model_mode, trial);
            if (worker_.stopRequested() || model_mode != model_requested_.load()) return;
            if (valid_region) {
                const double now = nowSeconds();
                if (first_completion == 0) {
                    first_completion = now;
                } else {
                    ++intervals;
                }
                if (now - first_completion >= 1.0) {
                    measured_hz_.store(intervals / (now - first_completion));
                    last_rate_time_.store(now);
                    intervals = 0;
                    first_completion = now;
                }
            } else {
                reset_rate();
            }
            const bool aiming_through_miss = valid_region && weapon.empty() && hip_aim_active_ && hip_aim_active_();
            std::string notify_weapon;
            double notify_score = 0.0;
            bool should_notify = false;

            {
                std::lock_guard lock(mutex_);
                if (!weapon.empty()) {
                    if (pending_weapon_ == weapon) {
                        pending_counter_ = std::min(pending_counter_ + 1, 2);
                        if (pending_counter_ >= 2 && current_weapon_ != weapon) {
                            current_weapon_ = weapon;
                            current_score_ = score;
                            notify_weapon = weapon;
                            notify_score = score;
                            should_notify = true;
                        }
                    } else {
                        pending_weapon_ = weapon;
                        pending_counter_ = 1;
                    }
                } else {
                    pending_weapon_.clear();
                    pending_counter_ = 0;
                    // The handheld icon can disappear during shoulder aim. Retain only a
                    // previously confirmed primary still present in the loadout. Check
                    // again every frame so release, a new match or invalid ROI ends this.
                    if (aiming_through_miss && !current_weapon_.empty() && !isSpecialWeaponIcon(current_weapon_) &&
                        std::find(primary_weapons_.begin(), primary_weapons_.end(), current_weapon_) != primary_weapons_.end()) return;
                    if (!current_weapon_.empty()) {
                        current_weapon_.clear();
                        current_score_ = 0.0;
                        should_notify = true;
                    }
                }
            }

            if (should_notify) {
                if (auto cb = callbackCopy()) {
                    cb(notify_weapon, notify_score);
                }
            }
        }, [&] {
            trial.close();
            capture.reset();
            reset_rate();
            if (resetObservation()) if (auto cb = callbackCopy()) cb("", 0.0);
        });
        if (!worker_.waitFor(std::chrono::milliseconds(sleepMsForFps(model_mode == IconMethod::Hosted ? 1 : model_mode != IconMethod::Template ? std::min(10, fps_) : fps_, nowSeconds() - start)))) break;
    }
    reset_rate();
}

} // namespace pubg

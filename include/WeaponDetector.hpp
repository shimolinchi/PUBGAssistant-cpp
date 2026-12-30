#pragma once

#include "RegionLayout.hpp"
#include "FrameCapture.hpp"
#include "TemplateMatcher.hpp"
#include "WeaponIconModel.hpp"
#include "IconTrialMethod.hpp"
#include <atomic>
#include <array>
#include "RecognitionThread.hpp"

namespace pubg {

// 当前手持武器识别模块，对应 Python 版 modules/weapon_detector.py。
// 它只识别屏幕下方 weapon_region 内的“当前手持武器图标”，并通过回调通知主控。
class WeaponDetector {
public:
    // 回调参数：武器名、匹配分数。武器名为空表示当前没有稳定识别到武器。
    using Callback = std::function<void(const std::string&, double)>;

    // 模板路径与区域快照独立注入；截图后端可替换。
    // 0.55 tolerates anti-aliasing/DPI scaling in the weapon icon while the
    // primary-weapon candidate list still prevents unrelated matches.
    WeaponDetector(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, int fps = 30, double threshold = 0.55,
                   FrameCaptureFactory capture_factory = {}, std::function<bool()> hip_aim_active = {});

    // 停止后台线程。
    ~WeaponDetector();

    // 开关识别线程。cb 非空时更新回调函数。
    bool setEnabled(bool enabled, Callback cb = {});
    [[nodiscard]] RecognitionHealth health() const { return worker_.health(); }

    [[nodiscard]] bool hasIconModel() const noexcept { return icon_model_.has_value(); }
    void useIconModel(bool enabled) noexcept { model_requested_.store(enabled && hasIconModel() ? IconMethod::LocalCnn : IconMethod::Template); }
    bool available(IconMethod method) const;
    [[nodiscard]] double recognitionHz() const noexcept;
    void selectMethod(IconMethod method) { if (available(method)) model_requested_.store(method); }

    // 更新装备栏识别出的两把主武器。
    // 手持识别只在这两把主武器 + 特殊武器列表中找候选，减少误报。
    void updatePrimaryWeapons(std::optional<std::string> weapon1, std::optional<std::string> weapon2);

    // 返回当前稳定识别到的武器名和分数。
    [[nodiscard]] std::pair<std::string, double> currentWeapon() const;

private:
    // 截一帧 weapon_region 并完成一次模板匹配。
    struct Match { std::string name; double score = 0; bool valid_region = false; };
    Match identifyOnce(IFrameCapture& capture, IconMethod method, IconTrialWorker& trial);

    // 后台识别循环：按 fps 截图、匹配，并用连续帧确认避免抖动。
    void run();

    // 线程安全地复制当前回调，避免后台线程和 UI 线程同时访问 std::function。
    Callback callbackCopy() const;

    // 从 region_scaling_settings.weapon_region 读取目标缩放尺寸。
    void loadTargetSize(const RegionLayout& layout);
    bool resetObservation();

    // 外部依赖只提供一致的区域及模板尺寸快照。
    IRegionLayoutSource& regions_;

    // 识别频率和阈值。target_w_/target_h_ 用于把截图缩放到和模板一致的尺寸。
    int fps_ = 30;
    double threshold_ = 0.55;
    int target_w_ = 160;
    int target_h_ = 50;
    std::shared_ptr<const RegionLayout> target_size_layout_;

    // 已加载的手持武器模板，以及当前允许参与匹配的主武器/特殊武器候选。
    std::optional<WeaponIconModel> icon_model_;
    std::atomic<double> measured_hz_{0}, last_rate_time_{0};
    std::atomic<IconMethod> model_requested_{IconMethod::Template};
    std::filesystem::path trial_dir_;
    std::vector<WeaponTemplate> templates_;
    std::array<std::optional<std::string>, 2> primary_weapons_{};

    // 线程和回调状态。
    mutable std::mutex mutex_;
    FrameCaptureFactory capture_factory_;
    std::function<bool()> hip_aim_active_;
    RecognitionThread worker_{"weapon-recognition"};
    Callback callback_;

    // 当前稳定识别结果，以及用于连续帧确认的 pending 状态。
    std::string current_weapon_;
    double current_score_ = 0.0;
    std::string pending_weapon_;
    int pending_counter_ = 0;
};

} // namespace pubg

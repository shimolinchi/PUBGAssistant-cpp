#pragma once

#include "RegionLayout.hpp"
#include "FrameCapture.hpp"
#include "TemplateMatcher.hpp"

#include <condition_variable>
#include <cstdint>
#include <map>
#include "WeaponSlotInfo.hpp"
#include "RecognitionThread.hpp"

namespace pubg {

// 装备栏识别模块，对应 Python 版 modules/equipment_detector.py。
// 它识别 Tab 装备栏中的 1/2 号武器名和配件，用于限定手持武器候选和计算压枪倍率。
class EquipmentDetector {
public:
    // 扫描完成后的回调。map key 为武器槽位 1/2。
    using Callback = std::function<void(const std::map<int, WeaponSlotInfo>&)>;

    // 预留状态回调，后续可用于通知装备栏 open/closed/idle。
    using StatusCallback = std::function<void(const std::string&)>;

    // 模板路径、区域快照和截图后端独立注入；fps 控制后台扫描频率。
    EquipmentDetector(const std::filesystem::path& templates_root, IRegionLayoutSource& regions, int fps = 30,
                      FrameCaptureFactory capture_factory = {});

    // 停止后台线程。
    ~EquipmentDetector();

    // 开关装备栏后台扫描。cb 非空时更新扫描结果回调。
    bool setEnabled(bool enabled, Callback cb = {});
    [[nodiscard]] RecognitionHealth health() const { return worker_.health(); }

    // 设置装备栏打开/关闭/确认状态回调，对应 Python on_status_change。
    void setStatusCallback(StatusCallback cb);

    // “打开装备栏”快捷键触发的确认入口。
    // 这里只启动确认扫描，不根据内部状态做开关判断。
    void requestEquipmentConfirmation();

    // 请求 worker 线程在下一帧强制扫描一次（鼠标左键松开等外部事件触发）。
    void requestScan();

    // 获取最近一次识别到的两个武器槽位信息。
    [[nodiscard]] std::map<int, WeaponSlotInfo> currentWeapons() const;

private:
    // 检测指定槽位的编号区域是否匹配 1/2 号编号模板。
    bool detectWeaponNumber(IFrameCapture& capture, int slot, const RegionLayout& layout);

    // 完整识别某个槽位：武器名、倍镜、握把、枪口、枪托。
    WeaponSlotInfo detectWeapon(IFrameCapture& capture, int slot, const RegionLayout& layout);

    // 识别当前装备栏两个槽位，只用识别到武器名的结果覆盖 current_（空结果不覆盖），
    // 有更新时回调通知。供快捷键确认扫描和后台上升沿复用。
    class Slot2CoWorker;
    void scanCurrentEquipment(IFrameCapture& capture, Slot2CoWorker& slot2_worker, std::uint64_t session_id);

    // 确认装备栏可见后扫描；开合过渡保留最近一次有效装备结果。
    void run();

    // 根据 region_scaling_settings 返回武器名称 ROI 的缩放目标尺寸。
    std::pair<int, int> nameTargetSize(std::string_view region_key, const RegionLayout& layout) const;

    // 外部依赖只提供一致的区域及模板尺寸快照。
    IRegionLayoutSource& regions_;

    // 后台扫描节奏。
    int fps_ = 15;

    // 各类别模板匹配阈值。名称阈值和配件阈值分开，便于后续调参。
    static constexpr double thresholdFor(std::string_view key) noexcept {
        if (key == "names") return 0.55;
        if (key == "scopes") return 0.65;
        if (key == "grips" || key == "muzzles" || key == "stocks") return 0.4;
        return 0.0;
    }

    // 装备栏模板缓存：武器名走灰度模板，配件走带 mask 的彩色模板，编号用于判断装备栏打开。
    std::unordered_map<std::string, std::vector<cv::Mat>> name_templates_;
    RegionSize name_fallback_size_{237, 36};
    std::unordered_map<std::string, std::vector<MaskedTemplate>> scope_templates_;
    std::unordered_map<std::string, std::vector<MaskedTemplate>> grip_templates_;
    std::unordered_map<std::string, std::vector<MaskedTemplate>> muzzle_templates_;
    std::unordered_map<std::string, std::vector<MaskedTemplate>> stock_templates_;
    std::unordered_map<int, cv::Mat> number_templates_;

    // 序列化 setEnabled 与 requestEquipmentConfirmation，避免停用后并发发出 confirming 状态锁死门控。
    mutable std::mutex lifecycle_mutex_;
    // 后台线程、回调和最近一次稳定识别结果。
    mutable std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::atomic_bool stopping_{false};
    std::atomic_bool active_{false};
    std::atomic_uint64_t session_id_{0};
    // 外部请求强制扫描一次（Tab 打开、鼠标左键松开）。worker 线程消费后清零。
    std::atomic_bool scan_requested_{false};
    std::atomic_bool urgent_scan_{false};
    FrameCaptureFactory capture_factory_;
    RecognitionThread worker_{"equipment-recognition"};
    Callback callback_;
    StatusCallback status_callback_;
    std::map<int, WeaponSlotInfo> current_;
    std::string last_status_ = "closed";

    double confirming_until_time_ = 0.0;
    int consecutive_no_numbers_ = 0;

    // 线程安全地复制当前回调，避免后台线程和 UI 线程同时访问 std::function。
    Callback callbackCopy() const;

    // 状态变化去重后通知 UI。
    void emitStatus(const std::string& status);
};

} // namespace pubg

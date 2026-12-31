#pragma once

#include "Config.hpp"
#include "OverlayWindow.hpp"
#include "RegionManager.hpp"
#include "ScreenCapture.hpp"
#include "MarkerMatcher.hpp"
#include "RecognitionThread.hpp"

#include <condition_variable>
#include "LatestRenderPublication.hpp"

namespace pubg {

// 大地图一次性测距模块，对应 Python 版 modules/largemap_radar.py。
// 大地图测距热键（默认 F5）触发后进入等待点击/计算模式，截取 largemap_region，识别大地图标点并把结果显示在小地图上方。
class LargeMapRadar {
public:
    LargeMapRadar(Config& config, RegionManager& regions, FrameCaptureFactory capture_factory = {});
    ~LargeMapRadar();

    // 开关结果 HUD 显示。通常跟 F2 瞄准辅助同步。
    void setDisplay(bool visible);

    // 更新色盲模式下的标点颜色阈值。
    void setMarkerColors(std::vector<MarkerColor> colors);

    // 进入/退出一次性测距模式。主窗口的大地图测距热键（默认 F5）会调用。
    void toggleMode();
    void startManualMeasure();

    // 取消当前等待/计算状态。
    void cancel();

    // 鼠标点击回调。等待模式下记录玩家在大地图上的位置，并启动单帧计算。
    void onMouseClick(int x, int y, bool pressed);
    [[nodiscard]] bool isAwaitingClick() const noexcept {
        return awaiting_click_.load(std::memory_order_acquire);
    }

    // 最近一次测得的各颜色标点距离。
    [[nodiscard]] DistanceMap measuredDistance() const;
    [[nodiscard]] bool isBusy() const;
    [[nodiscard]] bool isManualMeasureActive() const;

private:
    // 常驻工作线程循环：等待点击投递的测距任务并执行，避免在输入钩子线程上做重活。
    void workerLoop();

    // 截取大地图并匹配各颜色标点。
    void processSingleFrame(IFrameCapture& capture, int player_x, int player_y, std::uint64_t epoch);

    // 在 HUD 上显示等待点击、计算中或结果卡片。
    void renderHud(const std::string& prompt = {}, std::uint64_t expected_epoch = 0);
    void refreshAwaitingClickLocked() noexcept {
        awaiting_click_.store(
            waiting_click_ || manual_waiting_first_ || manual_waiting_second_,
            std::memory_order_release);
    }

    Config& config_;
    RegionManager& regions_;
    std::vector<MarkerColor> colors_;
    cv::Scalar blue_bgr_{194, 123, 1};
    bool panel_scale_cached_ = false;
    std::uint64_t cached_config_revision_ = 0;
    double cached_panel_scale_ = 1.0;
    MarkerMatcher matcher_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::atomic_bool display_{false};
    std::atomic_bool stop_{false};
    std::atomic_bool awaiting_click_{false};
    bool waiting_click_ = false;
    bool calculating_ = false;
    bool manual_waiting_first_ = false;
    bool manual_waiting_second_ = false;
    int manual_x1_ = 0;
    int manual_y1_ = 0;
    int manual_x2_ = 0;
    int manual_y2_ = 0;
    double manual_distance_m_ = 0.0;
    std::string active_prompt_;
    std::atomic_uint64_t epoch_{1};
    std::uint64_t job_epoch_ = 0;
    std::shared_ptr<const RegionLayout> manual_layout_;
    std::shared_ptr<const RegionLayout> published_layout_;
    FrameCaptureFactory capture_factory_;
    LatestRenderPublication render_publication_;
    // 待处理的一次性测距任务：点击在钩子线程写入，工作线程取出执行。
    bool job_pending_ = false;
    int job_x_ = 0;
    int job_y_ = 0;
    DistanceMap distances_;
    std::thread worker_;
    OverlayWindow overlay_;
};

} // namespace pubg

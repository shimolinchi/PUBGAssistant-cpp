#include "LargeMapRadar.hpp"
#include "DisplayStyle.hpp"
#include "DistancePanelLayout.hpp"
#include "MapGeometry.hpp"
#include <stdexcept>

namespace pubg {

namespace {
constexpr double kBaseLargeMapSide = 1079.0;

double largeMapTemplateScale(const RegionManager& regions) {
    const auto rect = regions.getRealRegion("largemap_region");
    if (!rect || rect->width <= 0 || rect->height <= 0) {
        return 1.0;
    }
    return std::clamp(std::min(rect->width, rect->height) / kBaseLargeMapSide, 0.35, 3.0);
}
cv::Scalar resolveBlueBgr(const std::vector<MarkerColor>& colors) {
    for (const auto& color : colors) {
        if (color.name == "Blue") {
            return hexToBgr(color.hex);
        }
    }
    return hexToBgr("#017BC2");
}
} // namespace

LargeMapRadar::LargeMapRadar(Config& config, RegionManager& regions, FrameCaptureFactory capture_factory)
    : config_(config), regions_(regions), colors_(config.markerColors()),
      blue_bgr_(resolveBlueBgr(colors_)),
      matcher_(loadMarkerMasks(config.paths().templatePath("pnt"), "largemap")) {
    capture_factory_ = capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); };
    matcher_.setScale(largeMapTemplateScale(regions_));
    regions_.createOverlay(overlay_, L"PUBGAssistant LargeMap", true);
    overlay_.show(false);
    worker_ = std::thread(&LargeMapRadar::workerLoop, this);
}

LargeMapRadar::~LargeMapRadar() {
    {
        std::lock_guard lock(mutex_);
        waiting_click_ = false;
        calculating_ = false;
        manual_waiting_first_ = false;
        manual_waiting_second_ = false;
        stop_ = true;
        refreshAwaitingClickLocked();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    overlay_.clear();
}

void LargeMapRadar::setDisplay(bool visible) {
    if (display_.exchange(visible) == visible) {
        return;
    }
    if (visible) {
        renderHud();
        overlay_.show(true);
    } else {
        overlay_.clear();
        overlay_.show(false);
    }
}

void LargeMapRadar::setMarkerColors(std::vector<MarkerColor> colors) {
    const cv::Scalar next_blue = resolveBlueBgr(colors);
    std::string prompt;
    bool requeue = false;
    {
        std::lock_guard lock(mutex_);
        colors_ = std::move(colors);
        blue_bgr_ = next_blue;
        ++epoch_;
        if (calculating_) {
            job_epoch_ = epoch_.load();
            job_pending_ = true;
            requeue = true;
        }
        prompt = waiting_click_ ? "点击大地图中的自己位置"
                                : (calculating_ ? "计算中..." : active_prompt_);
    }
    if (requeue) {
        cv_.notify_one();
    }
    renderHud(prompt);
}

void LargeMapRadar::toggleMode() {
    bool waiting = false;
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(mutex_);
        waiting_click_ = !waiting_click_;
        calculating_ = false;
        manual_waiting_first_ = false;
        manual_waiting_second_ = false;
        manual_distance_m_ = 0.0;
        active_prompt_ = waiting_click_ ? "点击大地图中的自己位置" : "";
        refreshAwaitingClickLocked();
        epoch = ++epoch_;
        job_pending_ = false;
        waiting = waiting_click_;
    }
    renderHud(waiting ? "点击大地图中的自己位置" : "", epoch);
}

void LargeMapRadar::startManualMeasure() {
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(mutex_);
        waiting_click_ = false;
        calculating_ = false;
        job_pending_ = false;
        epoch = ++epoch_;
        manual_waiting_first_ = true;
        manual_waiting_second_ = false;
        manual_distance_m_ = 0.0;
        active_prompt_ = "点击第一个测距点";
        distances_.clear();
        published_layout_.reset();
        refreshAwaitingClickLocked();
    }
    renderHud("点击第一个测距点", epoch);
}

void LargeMapRadar::cancel() {
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(mutex_);
        if (!waiting_click_ && !calculating_ && !job_pending_ &&
            !manual_waiting_first_ && !manual_waiting_second_ &&
            manual_distance_m_ <= 0.0 && active_prompt_.empty()) {
            return;
        }
        waiting_click_ = false;
        calculating_ = false;
        job_pending_ = false;
        manual_waiting_first_ = false;
        manual_waiting_second_ = false;
        manual_distance_m_ = 0.0;
        active_prompt_.clear();
        refreshAwaitingClickLocked();
        epoch = ++epoch_;
    }
    renderHud({}, epoch);
}

void LargeMapRadar::onMouseClick(int x, int y, bool pressed) {
    if (!pressed || !awaiting_click_.load(std::memory_order_acquire)) {
        return;
    }
    const auto layout = regions_.layoutSnapshot();
    std::string manual_prompt;
    std::uint64_t epoch = 0;
    bool wake_worker = false;
    {
        std::lock_guard lock(mutex_);
        if (manual_waiting_first_) {
            manual_layout_ = layout;
            manual_x1_ = x;
            manual_y1_ = y;
            manual_waiting_first_ = false;
            manual_waiting_second_ = true;
            manual_prompt = "点击第二个测距点";
            active_prompt_ = manual_prompt;
            refreshAwaitingClickLocked();
            epoch = epoch_.load();
        } else if (manual_waiting_second_) {
            manual_x2_ = x;
            manual_y2_ = y;
            const auto scale = layout->scales.find("largemap_1km_px");
            const double km_px = scale == layout->scales.end() ? 0 : scale->second;
            const auto old_scale = manual_layout_->scales.find("largemap_1km_px");
            const bool same_layout = manual_layout_->region("largemap_region") == layout->region("largemap_region") &&
                old_scale != manual_layout_->scales.end() && old_scale->second == km_px;
            if (!same_layout) {
                manual_prompt = "区域/比例尺已变化，请重新测距";
            } else if (km_px > 0.0) {
                manual_distance_m_ = mapDistance(manual_x1_, manual_y1_, x, y, km_px);
                manual_prompt = "手动距离：" + std::to_string(static_cast<int>(std::round(manual_distance_m_))) + "m";
            } else {
                manual_prompt = "未校准1km比例尺";
            }
            manual_waiting_second_ = false;
            active_prompt_ = manual_prompt;
            refreshAwaitingClickLocked();
            epoch = epoch_.load();
        } else if (waiting_click_) {
            waiting_click_ = false;
            calculating_ = true;
            active_prompt_ = "计算中...";
            refreshAwaitingClickLocked();
            ++epoch_;
            job_epoch_ = epoch = epoch_.load();
            job_x_ = x;
            job_y_ = y;
            job_pending_ = true;
            wake_worker = true;
        } else {
            refreshAwaitingClickLocked();
            return;
        }
    }
    if (!manual_prompt.empty()) {
        renderHud(manual_prompt, epoch);
        return;
    }
    renderHud("计算中...", epoch);
    if (wake_worker) {
        // 仅唤醒常驻工作线程，绝不在输入钩子线程上做截图/匹配或 join，避免鼠标卡顿。
        cv_.notify_one();
    }
}

void LargeMapRadar::workerLoop() {
    std::unique_ptr<IFrameCapture> capture;
    while (true) {
        int x = 0;
        int y = 0;
        std::uint64_t epoch = 0;
        {
            std::unique_lock lock(mutex_);
            cv_.wait(lock, [this] { return job_pending_ || stop_; });
            if (stop_) {
                return;
            }
            epoch = job_epoch_;
            x = job_x_;
            y = job_y_;
            job_pending_ = false;
        }
        try {
            if (!capture) capture = capture_factory_();
            if (!capture) throw std::runtime_error("Large-map capture factory returned null");
            processSingleFrame(*capture, x, y, epoch);
        } catch (...) {
            capture.reset();
            { std::lock_guard lock(mutex_); if (epoch != epoch_.load()) continue; calculating_ = false; active_prompt_ = "截图/识别失败"; }
            try { throw; }
            catch (const std::exception& error) { std::cerr << "[largemap] " << error.what() << '\n'; }
            catch (...) { std::cerr << "[largemap] Unknown frame failure\n"; }
            renderHud("截图/识别失败", epoch);
        }
    }
}

DistanceMap LargeMapRadar::measuredDistance() const {
    const auto current_layout = regions_.layoutSnapshot();
    std::lock_guard lock(mutex_);
    return published_layout_ == current_layout ? distances_ : DistanceMap{};
}

bool LargeMapRadar::isBusy() const {
    std::lock_guard lock(mutex_);
    return waiting_click_ || calculating_ || manual_waiting_first_ || manual_waiting_second_;
}

bool LargeMapRadar::isManualMeasureActive() const {
    std::lock_guard lock(mutex_);
    return manual_waiting_first_ || manual_waiting_second_ || manual_distance_m_ > 0.0;
}

void LargeMapRadar::processSingleFrame(IFrameCapture& capture, int player_x, int player_y, std::uint64_t epoch) {
    const auto layout = regions_.layoutSnapshot();
    const auto rect = layout->region("largemap_region");
    if (!rect) {
        {
            std::lock_guard lock(mutex_);
            if (epoch != epoch_.load()) return;
            calculating_ = false;
            active_prompt_ = "未校准大地图";
        }
        renderHud("未校准大地图", epoch);
        return;
    }
    cv::Mat bgr = capture.grabBgr(*rect);
    if (bgr.empty()) {
        {
            std::lock_guard lock(mutex_);
            if (epoch != epoch_.load()) return;
            calculating_ = false;
            active_prompt_ = "截图失败";
        }
        renderHud("截图失败", epoch);
        return;
    }
    matcher_.setScale(std::clamp(std::min(rect->width, rect->height) / kBaseLargeMapSide, 0.35, 3.0));
    thread_local cv::Mat hsv;
    cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
    DistanceMap next;
    const auto scale = layout->scales.find("largemap_1km_px");
    const double km_px = scale == layout->scales.end() ? 540.0 : scale->second;
    const double match_threshold = config_.read([](const Json& data) {
        const auto it = data.find("pnt_detection");
        return (it != data.end() && it->is_object()) ? it->value("largemap_threshold", 0.62) : 0.62;
    });
    std::vector<MarkerColor> colors;
    {
        std::lock_guard lock(mutex_);
        colors = colors_;
    }
    thread_local cv::Mat mask;
    for (const auto& color : colors) {
        cv::inRange(hsv, color.lower_hsv, color.upper_hsv, mask);
        double best_score = 0;
        cv::Point2d best{-1, -1};
        for (const auto& match : matcher_.match(mask, match_threshold, MarkerSearch::LargeMap,
                [&] { return stop_ || epoch != epoch_.load(); })) {
            if (match.score > best_score) { best_score = match.score; best = {match.x(), match.y()}; }
        }
        if (best.x >= 0) {
            next[color.name] = mapDistance(player_x, player_y, rect->left + best.x, rect->top + best.y, km_px);
        } else {
            next[color.name] = 0.0;
        }
    }
    const bool current_layout = layout == regions_.layoutSnapshot();
    const std::string result_prompt = current_layout ? "" : "区域已改变，请重新测距";
    {
        std::lock_guard lock(mutex_);
        if (stop_ || epoch != epoch_.load()) return;
        if (current_layout) {
            distances_ = next;
            published_layout_ = layout;
        }
        calculating_ = false;
        active_prompt_ = result_prompt;
    }
    renderHud(result_prompt, epoch);
}

void LargeMapRadar::renderHud(const std::string& prompt, std::uint64_t expected_epoch) {
    static const cv::Scalar kWhiteBgr = hexToBgr("#FFFFFF");
    LatestRenderPublication::Revision ticket = 0;
    if (!display_) {
        return;
    }
    cv::Scalar base;
    std::string effective_prompt = prompt;
    double manual_distance = 0.0;
    int manual_x1 = 0;
    int manual_y1 = 0;
    int manual_x2 = 0;
    int manual_y2 = 0;
    const std::uint64_t config_rev = config_.revision();
    double panel_scale = 1.0;
    bool scale_hit = false;
    {
        std::lock_guard lock(mutex_);
        if (expected_epoch && expected_epoch != epoch_.load()) return;
        expected_epoch = epoch_.load();
        ticket = render_publication_.issue();
        base = blue_bgr_;
        if (effective_prompt.empty()) {
            effective_prompt = active_prompt_;
        }
        manual_distance = manual_distance_m_;
        manual_x1 = manual_x1_;
        manual_y1 = manual_y1_;
        manual_x2 = manual_x2_;
        manual_y2 = manual_y2_;
        if (panel_scale_cached_ && cached_config_revision_ == config_rev) {
            panel_scale = cached_panel_scale_;
            scale_hit = true;
        }
    }
    if (!effective_prompt.empty() && !scale_hit) {
        panel_scale = displayValue(config_, "distance_panel_scale", 1.0);
        std::lock_guard lock(mutex_);
        panel_scale_cached_ = true;
        cached_config_revision_ = config_rev;
        cached_panel_scale_ = panel_scale;
    }
    std::vector<OverlayCommand> cmds;
    if (manual_distance > 0.0) {
        const int origin_x = regions_.screenLeft();
        const int origin_y = regions_.screenTop();
        const double x1 = static_cast<double>(manual_x1 - origin_x);
        const double y1 = static_cast<double>(manual_y1 - origin_y);
        const double x2 = static_cast<double>(manual_x2 - origin_x);
        const double y2 = static_cast<double>(manual_y2 - origin_y);
        cmds.reserve(effective_prompt.empty() ? 3 : 6);
        cmds.push_back({OverlayCommand::Type::Line, x1, y1, x2, y2, 0, "", base, 2, 18, 230});
        cmds.push_back({OverlayCommand::Type::Circle, x1, y1, 0, 0, 4.0, "", base, 0, 18, 230});
        cmds.push_back({OverlayCommand::Type::Circle, x2, y2, 0, 0, 4.0, "", base, 0, 18, 230});
    }
    if (!effective_prompt.empty()) {
        if (cmds.capacity() < 3) cmds.reserve(3);
        const auto layout = distancePanelLayout(regions_.getRealRegion("minimap_region"), regions_.geometry().desktop, panel_scale);
        const double prompt_y = layout.large_y;
        cmds.push_back({OverlayCommand::Type::RoundedRect, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        10, "", base, 0, 18, 51});
        cmds.push_back({OverlayCommand::Type::RoundedRect, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        10, "", base, 2, 18, 204});
        cmds.push_back({OverlayCommand::Type::TextCenter, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        0, effective_prompt, kWhiteBgr, 1, 12.0 * panel_scale, 255});
    }
    render_publication_.publishIfLatest(ticket, [&] {
        std::lock_guard lock(mutex_);
        if (expected_epoch == epoch_.load()) overlay_.setCommands(std::move(cmds));
    });
    overlay_.pumpMessages();
}

} // namespace pubg

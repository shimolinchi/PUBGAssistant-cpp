#include "LargeMapRadar.hpp"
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

struct AssistHudLayout {
    double x = 0.0;
    double large_y = 0.0;
    double mortar_y = 0.0;
    double box_w = 90.0;
    double box_h = 25.0;
    double spacing = 10.0;
    double total_w = 390.0;
};

AssistHudLayout assistHudLayout(const RegionManager& regions) {
    AssistHudLayout layout;
    if (const auto minimap = regions.getRealRegion("minimap_region")) {
        layout.box_h = 25.0;
        layout.spacing = 10.0;
        const double panel_w = std::floor(minimap->width * 0.82);
        layout.box_w = std::floor((panel_w - 3.0 * layout.spacing) / 4.0);
        layout.total_w = 4.0 * layout.box_w + 3.0 * layout.spacing;
        layout.x = minimap->left + minimap->width - layout.total_w;
        layout.large_y = minimap->top - layout.box_h - layout.spacing - layout.box_h - 30.0;
        layout.large_y = std::max(0.0, layout.large_y);
        layout.mortar_y = layout.large_y + layout.box_h + layout.spacing;
    } else {
        layout.box_w = 90.0;
        layout.box_h = 25.0;
        layout.spacing = 15.0;
        layout.total_w = 4.0 * layout.box_w + 3.0 * layout.spacing;
        layout.x = std::max(0.0, regions.screenWidth() - layout.total_w - 25.0);
        layout.large_y = regions.screenHeight() * 0.465;
        layout.mortar_y = layout.large_y + layout.box_h + layout.spacing;
    }
    return layout;
}
} // namespace

LargeMapRadar::LargeMapRadar(Config& config, RegionManager& regions, FrameCaptureFactory capture_factory)
    : config_(config), regions_(regions), colors_(config.markerColors()), matcher_(loadMarkerMasks(config.paths().templatePath("pnt"), "largemap")) {
    capture_factory_ = capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); };
    matcher_.setScale(largeMapTemplateScale(regions_));
    regions_.createOverlay(overlay_, L"PUBGAssistant LargeMap", true);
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
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    overlay_.clear();
}

void LargeMapRadar::setDisplay(bool visible) {
    display_ = visible;
    overlay_.show(visible);
    renderHud();
}

void LargeMapRadar::setMarkerColors(std::vector<MarkerColor> colors) {
    bool waiting = false;
    bool calculating = false;
    {
        std::lock_guard lock(mutex_);
        colors_ = std::move(colors);
        ++epoch_;
        if (calculating_) { job_epoch_ = epoch_.load(); job_pending_ = true; }
        waiting = waiting_click_;
        calculating = calculating_;
    }
    cv_.notify_one();
    // 切换色盲模式后立即重绘，让大地图测距的四个圆角矩形和迫击炮助手一样即时变色。
    // renderHud 内部会重新加锁，所以必须在释放 mutex_ 之后再调用；同时保留等待/计算中的提示文案。
    if (waiting) {
        renderHud("点击大地图中的自己位置");
    } else if (calculating) {
        renderHud("计算中...");
    } else {
        renderHud();
    }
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
        distances_.clear();
    }
    renderHud("点击第一个测距点", epoch);
}

void LargeMapRadar::cancel() {
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(mutex_);
        waiting_click_ = false;
        calculating_ = false;
        job_pending_ = false;
        manual_waiting_first_ = false;
        manual_waiting_second_ = false;
        manual_distance_m_ = 0.0;
        epoch = ++epoch_;
    }
    renderHud({}, epoch);
}

void LargeMapRadar::onMouseClick(int x, int y, bool pressed) {
    if (!pressed) {
        return;
    }
    const auto layout = regions_.layoutSnapshot();
    std::string manual_prompt;
    std::uint64_t epoch = 0;
    {
        std::lock_guard lock(mutex_);
        if (manual_waiting_first_) {
            manual_layout_ = layout;
            manual_x1_ = x;
            manual_y1_ = y;
            manual_waiting_first_ = false;
            manual_waiting_second_ = true;
            manual_prompt = "点击第二个测距点";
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
        }
        epoch = epoch_.load();
    }
    if (!manual_prompt.empty()) {
        renderHud(manual_prompt, epoch);
        return;
    }
    {
        std::lock_guard lock(mutex_);
        if (!waiting_click_) {
            return;
        }
        waiting_click_ = false;
        calculating_ = true;
        ++epoch_;
        job_pending_ = false;
        job_epoch_ = epoch = epoch_.load();
        job_x_ = x;
        job_y_ = y;
        job_pending_ = true;
    }
    renderHud("计算中...", epoch);
    // 仅唤醒常驻工作线程，绝不在输入钩子线程上做截图/匹配或 join，避免鼠标卡顿。
    cv_.notify_one();
}

void LargeMapRadar::workerLoop() {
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
        try { processSingleFrame(x, y, epoch); }
        catch (...) {
            { std::lock_guard lock(mutex_); if (epoch != epoch_.load()) continue; calculating_ = false; }
            try { throw; }
            catch (const std::exception& error) { std::cerr << "[largemap] " << error.what() << '\n'; }
            catch (...) { std::cerr << "[largemap] Unknown frame failure\n"; }
            renderHud("截图/识别失败", epoch);
        }
    }
}

DistanceMap LargeMapRadar::measuredDistance() const {
    std::lock_guard lock(mutex_);
    return distances_;
}

bool LargeMapRadar::isBusy() const {
    std::lock_guard lock(mutex_);
    return waiting_click_ || calculating_ || manual_waiting_first_ || manual_waiting_second_;
}

bool LargeMapRadar::isManualMeasureActive() const {
    std::lock_guard lock(mutex_);
    return manual_waiting_first_ || manual_waiting_second_ || manual_distance_m_ > 0.0;
}

void LargeMapRadar::processSingleFrame(int player_x, int player_y, std::uint64_t epoch) {
    const auto layout = regions_.layoutSnapshot();
    const auto rect = layout->region("largemap_region");
    if (!rect) {
        {
            std::lock_guard lock(mutex_);
            if (epoch != epoch_.load()) return;
            calculating_ = false;
        }
        renderHud("未校准大地图", epoch);
        return;
    }
    auto capture = capture_factory_();
    if (!capture) throw std::runtime_error("Large-map capture factory returned null");
    cv::Mat bgr = capture->grabBgr(*rect);
    matcher_.setScale(std::min(rect->width, rect->height) / kBaseLargeMapSide);
    if (bgr.empty()) {
        {
            std::lock_guard lock(mutex_);
            if (epoch != epoch_.load()) return;
            calculating_ = false;
        }
        renderHud("截图失败", epoch);
        return;
    }
    cv::Mat hsv;
    cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
    DistanceMap next;
    const auto scale = layout->scales.find("largemap_1km_px");
    const double km_px = scale == layout->scales.end() ? 540.0 : scale->second;
    const double match_threshold = config_.read([](const Json& data) {
        return data.value("pnt_detection", Json::object()).value("largemap_threshold", 0.62);
    });
    std::vector<MarkerColor> colors;
    {
        std::lock_guard lock(mutex_);
        colors = colors_;
    }
    for (const auto& color : colors) {
        cv::Mat mask;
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
    {
        std::lock_guard lock(mutex_);
        if (stop_ || epoch != epoch_.load()) return;
        if (current_layout) distances_ = next;
        calculating_ = false;
    }
    renderHud(current_layout ? "" : "区域已改变，请重新测距", epoch);
}

void LargeMapRadar::renderHud(const std::string& prompt, std::uint64_t expected_epoch) {
    LatestRenderPublication::Revision ticket = 0;
    if (!display_) {
        return;
    }
    std::vector<MarkerColor> colors;
    DistanceMap distances;
    double manual_distance = 0.0;
    int manual_x1 = 0;
    int manual_y1 = 0;
    int manual_x2 = 0;
    int manual_y2 = 0;
    {
        std::lock_guard lock(mutex_);
        if (expected_epoch && expected_epoch != epoch_.load()) return;
        expected_epoch = epoch_.load();
        ticket = render_publication_.issue();
        colors = colors_;
        distances = distances_;
        manual_distance = manual_distance_m_;
        manual_x1 = manual_x1_;
        manual_y1 = manual_y1_;
        manual_x2 = manual_x2_;
        manual_y2 = manual_y2_;
    }
    std::vector<OverlayCommand> cmds;
    const auto layout = assistHudLayout(regions_);
    const auto base = [&colors] {
        for (const auto& color : colors) {
            if (color.name == "Blue") return hexToBgr(color.hex);
        }
        return hexToBgr("#017BC2");
    }();
    if (manual_distance > 0.0) {
        cmds.push_back({OverlayCommand::Type::Line, static_cast<double>(manual_x1), static_cast<double>(manual_y1),
                        static_cast<double>(manual_x2), static_cast<double>(manual_y2), 0, "", base, 2, 18, 230});
        cmds.push_back({OverlayCommand::Type::Circle, static_cast<double>(manual_x1), static_cast<double>(manual_y1),
                        0, 0, 4.0, "", base, 0, 18, 230});
        cmds.push_back({OverlayCommand::Type::Circle, static_cast<double>(manual_x2), static_cast<double>(manual_y2),
                        0, 0, 4.0, "", base, 0, 18, 230});
    }
    if (!prompt.empty()) {
        const double prompt_y = layout.large_y;
        cmds.push_back({OverlayCommand::Type::RoundedRect, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        10, "", base, 0, 18, 51});
        cmds.push_back({OverlayCommand::Type::RoundedRect, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        10, "", base, 2, 18, 204});
        cmds.push_back({OverlayCommand::Type::TextCenter, layout.x, prompt_y,
                        layout.x + layout.total_w, prompt_y + layout.box_h,
                        0, prompt, hexToBgr("#FFFFFF"), 1, 12, 255});
    }
    render_publication_.publishIfLatest(ticket, [&] {
        std::lock_guard lock(mutex_);
        if (expected_epoch == epoch_.load()) overlay_.setCommands(std::move(cmds));
    });
    overlay_.pumpMessages();
}

} // namespace pubg

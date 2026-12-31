#include "ElevationRadar.hpp"
#include <stdexcept>

namespace pubg {

namespace {
constexpr double kBaseElevationScreenHeight = 1080.0;

double elevationTemplateScale(const RegionManager& regions) {
    const int sh = regions.screenHeight();
    return sh > 0 ? std::clamp(sh / kBaseElevationScreenHeight, 0.35, 3.0) : 1.0;
}
} // namespace

ElevationRadar::ElevationRadar(Config& config, RegionManager& regions, int fps, FrameCaptureFactory capture_factory)
    : config_(config), regions_(regions), fps_(fps), colors_(config.markerColors()), matcher_(loadMarkerMasks(config.paths().templatePath("pnt"), "elevation")) {
    capture_factory_ = capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); };
    matcher_.setScale(elevationTemplateScale(regions_));
    regions_.createOverlay(overlay_, L"PUBGAssistant Elevation", true);
}

ElevationRadar::~ElevationRadar() {
    setEnabled(false);
}

void ElevationRadar::clearObservation() {
    { std::lock_guard lock(mutex_); elevations_.clear(); published_layout_.reset(); }
    overlay_.clear();
}
void ElevationRadar::setEnabled(bool enabled) {
    worker_.setEnabled(enabled, [this] { run(); }, [this] { clearObservation(); });
}

void ElevationRadar::setDisplay(bool display) {
    if (display_.exchange(display) == display) {
        return;
    }
    if (!display) {
        overlay_.clear();
    }
    overlay_.show(display);
}

void ElevationRadar::setMarkerColors(std::vector<MarkerColor> colors) {
    {
        std::lock_guard lock(mutex_);
        colors_ = std::move(colors);
        ++colors_revision_; elevations_.clear(); published_layout_.reset();
    }
    overlay_.clear();
}

ElevationMap ElevationRadar::measuredElevations() const {
    const auto current_layout = regions_.layoutSnapshot();
    std::lock_guard lock(mutex_);
    return published_layout_ == current_layout ? elevations_ : ElevationMap{};
}

ElevationRadar::Match ElevationRadar::matchMarkerInMask(const cv::Mat& mask) const {
    Match best;
    for (const auto& match : matcher_.match(mask, 0.55, MarkerSearch::Elevation)) if (match.score > best.score)
        best = {match.y(), static_cast<double>(match.left), static_cast<double>(match.top),
                static_cast<double>(match.left + match.width), static_cast<double>(match.top + match.height), match.score};
    return best;
}

void ElevationRadar::run() {
    std::unique_ptr<IFrameCapture> capture;
    std::shared_ptr<const RegionLayout> last_layout;
    std::vector<MarkerColor> colors;
    std::vector<cv::Scalar> color_bgrs;
    std::uint64_t last_colors_revision = 0;
    cv::Mat hsv;
    cv::Mat mask;
    while (!worker_.stopRequested()) {
        const double start = nowSeconds();
        worker_.guardedStep([&] {
        const auto layout = regions_.layoutSnapshot();
        const auto rect = layout->region("elevation_region");
        if (!rect) { clearObservation(); return; }
        if (layout != last_layout) {
            clearObservation();
            last_layout = layout;
            matcher_.setScale(elevationTemplateScale(regions_));
        }
        if (!capture) capture = capture_factory_();
        if (!capture) throw std::runtime_error("Elevation capture factory returned null");
        cv::Mat bgr = capture->grabBgr(*rect);
        if (bgr.empty()) throw std::runtime_error("Elevation capture unavailable");
        cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);

        std::uint64_t colors_revision = 0;
        {
            std::lock_guard lock(mutex_);
            colors_revision = colors_revision_;
            if (colors_revision != last_colors_revision || colors.empty()) {
                colors = colors_;
                color_bgrs.clear();
                color_bgrs.reserve(colors.size());
                for (const auto& col : colors) {
                    color_bgrs.push_back(hexToBgr(col.hex));
                }
                last_colors_revision = colors_revision;
            }
        }
        const bool show_overlay = display_.load(std::memory_order_relaxed);
        ElevationMap next;
        next.reserve(colors.size());
        std::vector<OverlayCommand> cmds;
        if (show_overlay) {
            cmds.reserve(colors.size() * 2);
        }
        for (std::size_t idx = 0; idx < colors.size(); ++idx) {
            const auto& c = colors[idx];
            cv::inRange(hsv, c.lower_hsv, c.upper_hsv, mask);
            const auto match = matchMarkerInMask(mask);
            const double best_y = match.y;
            if (best_y >= 0.0) {
                const double ratio = best_y / std::max(1, rect->height);
                next[c.name] = ratio;
                if (show_overlay) {
                    constexpr double padding = 2.0;
                    const double x1 = rect->left - regions_.screenLeft() + match.left - padding;
                    const double y1 = rect->top - regions_.screenTop() + match.top - padding;
                    const double x2 = rect->left - regions_.screenLeft() + match.right + padding;
                    const double y2 = rect->top - regions_.screenTop() + match.bottom + padding;
                    const auto& color = color_bgrs[idx];
                    cmds.push_back({OverlayCommand::Type::Rect, x1, y1, x2, y2, 0, "", color, 0, 18, 70});
                    cmds.push_back({OverlayCommand::Type::Rect, x1, y1, x2, y2, 0, "", color, 2, 18, 220});
                }
            } else {
                next[c.name] = 0.0;
            }
        }
        {
            std::lock_guard lock(mutex_);
            if (colors_revision != colors_revision_ || layout != regions_.layoutSnapshot()) return;
            published_layout_ = layout;
            elevations_ = std::move(next);
        }
        if (show_overlay) {
            overlay_.setCommands(std::move(cmds));
        }
        overlay_.pumpMessages();
        }, [&] { capture.reset(); clearObservation(); });
        if (!worker_.waitFor(std::chrono::milliseconds(sleepMsForFps(fps_, nowSeconds() - start)))) break;
    }
}

} // namespace pubg

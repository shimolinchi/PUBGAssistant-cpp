#include "MinimapRadar.hpp"
#include "MapGeometry.hpp"
#include <array>
#include <charconv>
#include <stdexcept>

namespace pubg {

namespace {
constexpr double kBaseMinimapSide = 457.0;

double minimapTemplateScale(const RegionManager& regions) {
    const auto rect = regions.getRealRegion("minimap_region");
    if (!rect || rect->width <= 0 || rect->height <= 0) {
        return 1.0;
    }
    return std::clamp(std::min(rect->width, rect->height) / kBaseMinimapSide, 0.35, 3.0);
}
} // namespace

MinimapRadar::MinimapRadar(Config& config, RegionManager& regions, int fps, FrameCaptureFactory capture_factory)
    : config_(config), regions_(regions), fps_(fps), colors_(config.markerColors()), matcher_(loadMarkerMasks(config.paths().templatePath("pnt"), "minimap")) {
    capture_factory_ = capture_factory ? std::move(capture_factory) : [] { return std::make_unique<ScreenCapture>(); };
    matcher_.setScale(minimapTemplateScale(regions_));
    for (const auto& c : colors_) {
        distances_[c.name] = 0.0;
    }
    regions_.createOverlay(overlay_, L"PUBGAssistant Minimap", true, true);
}

MinimapRadar::~MinimapRadar() {
    setEnabled(false);
}

void MinimapRadar::clearObservation() {
    { std::lock_guard lock(mutex_); latest_.clear(); distances_.clear(); published_layout_.reset(); }
    stable_targets_.clear(); stable_seen_times_.clear();
    overlay_.clear();
}
void MinimapRadar::setEnabled(bool enabled) {
    worker_.setEnabled(enabled, [this] { run(); }, [this] { clearObservation(); });
}

void MinimapRadar::setDisplay(bool display) {
    if (display_.exchange(display) == display) {
        return;
    }
    if (!display) {
        overlay_.clear();
    }
    overlay_.show(display);
}

void MinimapRadar::setMarkerColors(std::vector<MarkerColor> colors) {
    {
        std::lock_guard lock(mutex_);
        colors_ = std::move(colors);
        ++colors_revision_; latest_.clear(); distances_.clear(); published_layout_.reset();
        for (const auto& c : colors_) {
            distances_.try_emplace(c.name, 0.0);
        }
    }
    overlay_.clear();
}

std::vector<TargetPoint> MinimapRadar::latestTargets() const {
    const auto current_layout = regions_.layoutSnapshot();
    std::lock_guard lock(mutex_);
    return published_layout_ == current_layout ? latest_ : std::vector<TargetPoint>{};
}

DistanceMap MinimapRadar::measuredDistance() const {
    const auto current_layout = regions_.layoutSnapshot();
    std::lock_guard lock(mutex_);
    return published_layout_ == current_layout ? distances_ : DistanceMap{};
}

std::vector<TargetPoint> MinimapRadar::matchColorCandidates(const cv::Mat& mask, const MarkerColor& color, double threshold) {
    std::vector<TargetPoint> out;
    for (const auto& match : matcher_.match(mask, threshold, MarkerSearch::Minimap))
        out.push_back({color.name, color.hex, match.x(), match.y(), 0, match.score});
    return out;
}

void MinimapRadar::draw(const std::vector<TargetPoint>& points, const Rect& physical_rect) {
    Rect rect = physical_rect;
    rect.left -= regions_.screenLeft();
    rect.top -= regions_.screenTop();
    if (!display_) {
        return;
    }
    std::vector<OverlayCommand> cmds;
    cmds.reserve(4 + points.size() * 3);
    const double cx = rect.left + rect.width / 2.0;
    const double cy = rect.top + rect.height / 2.0;
    cmds.push_back({OverlayCommand::Type::Line, cx - 6, cy, cx + 6, cy, 0, "", {0, 0, 0}, 4});
    cmds.push_back({OverlayCommand::Type::Line, cx, cy - 6, cx, cy + 6, 0, "", {0, 0, 0}, 4});
    cmds.push_back({OverlayCommand::Type::Line, cx - 6, cy, cx + 6, cy, 0, "", {255, 255, 255}, 2});
    cmds.push_back({OverlayCommand::Type::Line, cx, cy - 6, cx, cy + 6, 0, "", {255, 255, 255}, 2});
    for (const auto& p : points) {
        auto color = hexToBgr(p.hex);
        const double ax = rect.left + p.x;
        const double ay = rect.top + p.y;
        std::array<char, 24> dist_buf{};
        const int rounded_m = static_cast<int>(std::lround(p.distance_m));
        auto [end, ec] = std::to_chars(dist_buf.data(), dist_buf.data() + dist_buf.size() - 1, rounded_m);
        std::string dist_label;
        if (ec == std::errc{}) {
            *end++ = 'm';
            dist_label.assign(dist_buf.data(), static_cast<std::size_t>(end - dist_buf.data()));
        } else {
            dist_label = "0m";
        }
        cmds.push_back({OverlayCommand::Type::Circle, ax, ay, 0, 0, 3, "", color, 2});
        cmds.push_back({OverlayCommand::Type::Rect, ax - 10, ay - 20, ax + 10, ay, 0, "", color, 2});
        cmds.push_back({OverlayCommand::Type::Text, ax - 18, ay + 8, 0, 0, 0, std::move(dist_label), color, 1, 16});
    }
    overlay_.setCommands(std::move(cmds));
}

void MinimapRadar::run() {
    std::unique_ptr<IFrameCapture> capture;
    std::shared_ptr<const RegionLayout> last_layout;
    std::vector<MarkerColor> colors;
    std::uint64_t last_colors_revision = 0;
    std::uint64_t cached_config_rev = 0;
    double cached_threshold = 0.62;
    cv::Mat hsv;
    cv::Mat mask;
    while (!worker_.stopRequested()) {
        const double start = nowSeconds();
        worker_.guardedStep([&] {
        const auto layout = regions_.layoutSnapshot();
        const auto rect = layout->region("minimap_region");
        if (!rect) { clearObservation(); return; }
        if (layout != last_layout) {
            clearObservation(); last_layout = layout;
            matcher_.setScale(std::clamp(std::min(rect->width, rect->height) / kBaseMinimapSide, 0.35, 3.0));
        }
        if (!capture) capture = capture_factory_();
        if (!capture) throw std::runtime_error("Map capture factory returned null");
        cv::Mat bgr = capture->grabBgr(*rect);
        if (bgr.empty()) throw std::runtime_error("Minimap capture unavailable");
        cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);

        std::uint64_t colors_revision = 0;
        {
            std::lock_guard lock(mutex_);
            colors_revision = colors_revision_;
            if (colors_revision != last_colors_revision || colors.empty()) {
                colors = colors_;
            }
        }

        if (colors_revision != last_colors_revision) { stable_targets_.clear(); stable_seen_times_.clear(); last_colors_revision = colors_revision; }
        std::vector<TargetPoint> found;
        found.reserve(colors.size());
        DistanceMap distances;
        distances.reserve(colors.size());
        const double now = nowSeconds();
        const std::uint64_t config_rev = config_.revision();
        if (config_rev != cached_config_rev) {
            cached_threshold = config_.read([](const Json& data) {
                const auto it = data.find("pnt_detection");
                return (it != data.end() && it->is_object()) ? it->value("minimap_threshold", 0.62) : 0.62;
            });
            cached_config_rev = config_rev;
        }
        const double threshold = cached_threshold;
        for (const auto& c : colors) {
            cv::inRange(hsv, c.lower_hsv, c.upper_hsv, mask);
            const auto matches = matcher_.match(mask, threshold, MarkerSearch::Minimap);
            if (!matches.empty()) {
                const auto best_it = std::max_element(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
                    return a.score < b.score;
                });
                TargetPoint item{
                    c.name,
                    c.hex,
                    best_it->x(),
                    best_it->y(),
                    minimapDistance(best_it->x(), best_it->y(), *rect),
                    best_it->score,
                };
                if (auto it = stable_targets_.find(c.name); it != stable_targets_.end()) {
                    item.x = it->second.x * 0.35 + item.x * 0.65;
                    item.y = it->second.y * 0.35 + item.y * 0.65;
                    item.distance_m = it->second.distance_m * 0.35 + item.distance_m * 0.65;
                    item.confidence = std::max(item.confidence, it->second.confidence);
                }
                stable_targets_[c.name] = item;
                stable_seen_times_[c.name] = now;
                distances[c.name] = item.distance_m;
                found.push_back(std::move(item));
            } else if (auto seen = stable_seen_times_.find(c.name);
                       seen != stable_seen_times_.end() && now - seen->second <= 0.10 &&
                       stable_targets_.contains(c.name)) {
                const auto item = stable_targets_[c.name];
                distances[c.name] = item.distance_m;
                found.push_back(item);
            } else {
                stable_targets_.erase(c.name);
                stable_seen_times_.erase(c.name);
                distances[c.name] = 0.0;
            }
        }
        {
            std::lock_guard lock(mutex_);
            if (colors_revision != colors_revision_ || layout != regions_.layoutSnapshot()) return;
            published_layout_ = layout;
            latest_ = found;
            distances_ = std::move(distances);
        }
        draw(found, *rect);
        overlay_.pumpMessages();
        }, [&] { capture.reset(); clearObservation(); });
        if (!worker_.waitFor(std::chrono::milliseconds(sleepMsForFps(fps_, nowSeconds() - start)))) break;
    }
}

} // namespace pubg

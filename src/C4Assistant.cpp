#include "C4Assistant.hpp"
#include "Config.hpp"
#include "RegionManager.hpp"
#include "MinimapRadar.hpp"
#include <array>
#include <charconv>
namespace pubg {
namespace {
std::string oneDecimal(double value) {
    std::array<char, 32> buf{};
    const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value, std::chars_format::fixed, 1);
    return ec == std::errc{} ? std::string(buf.data(), static_cast<std::size_t>(end - buf.data())) : "0.0";
}
} // namespace

namespace {
C4Settings readSettings(const Config& config) {
    return config.read([](const Json& data) {
        const auto it = data.find("c4_config");
        if (it == data.end() || !it->is_object())
            return C4Settings{};
        return C4Settings{it->value("target_speed", 60.0), it->value("jump_distance_threshold", 20.0)};
    });
}
C4Services defaults(MinimapRadar& minimap) {
    return {[&] { return minimap.measuredDistance(); }, nowSeconds, [] { return true; }};
}
std::unordered_map<std::string, cv::Scalar> resolveHexBgrMap(const std::unordered_map<std::string, std::string>& hex) {
    std::unordered_map<std::string, cv::Scalar> out;
    out.reserve(hex.size());
    for (const auto& [name, code] : hex) {
        out.emplace(name, hexToBgr(code));
    }
    return out;
}
} // namespace
C4Assistant::C4Assistant(Config& config, RegionManager& regions, MinimapRadar& minimap, std::function<bool()> allowed)
    : C4Assistant(config, regions, [&] {
          auto services = defaults(minimap);
          if (allowed)
              services.allowed = std::move(allowed);
          return services;
      }()) {}
C4Assistant::C4Assistant(Config& config, RegionManager& regions, C4Services services)
    : config_(config), regions_(regions), services_(std::move(services)), bgr_map_(resolveHexBgrMap(config.markerHex())) {
    if (!services_.distances || !services_.now)
        throw std::invalid_argument("Incomplete C4 services");
    if (!services_.allowed)
        services_.allowed = [] { return true; };
    timer_.settings(readSettings(config));
    settings_revision_ = config.revision();
    regions_.createOverlay(overlay_, L"PUBGAssistant C4", true);
    overlay_.show(false);
    worker_.setEnabled(true, [this] { updateLoop(); }, [] {});
}
C4Assistant::~C4Assistant() {
    shutdown();
}
bool C4Assistant::active() const {
    std::lock_guard lock(mutex_);
    return timer_.active();
}
void C4Assistant::shutdown() {
    std::lock_guard shutting(shutdown_mutex_);
    {
        std::lock_guard lock(mutex_);
        stopped_ = true;
        enabled_ = false;
        timer_.reset();
        ++generation_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
    worker_.stop();
    const auto ticket = publication_.issue();
    publication_.publishIfLatest(ticket, [&] {
        overlay_.clear();
        overlay_.pumpMessages();
        overlay_.close();
    });
}
void C4Assistant::setEnabled(bool enabled) {
    LatestRenderPublication::Revision ticket;
    {
        std::lock_guard lock(mutex_);
        if (stopped_)
            return;
        if (enabled_ == enabled && (enabled || !timer_.active()))
            return;
        enabled_ = enabled;
        overlay_.show(enabled);
        if (enabled) {
            ++generation_;
            wake_cv_.notify_all();
            return;
        }
        timer_.reset();
        ++generation_;
        ticket = publication_.issue();
    }
    publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
    wake_cv_.notify_all();
}
void C4Assistant::setSelectedColor(const std::string& color) {
    bool notify = false;
    {
        std::lock_guard lock(mutex_);
        if (selected_color_ == color)
            return;
        selected_color_ = color;
        ++generation_;
        (void)publication_.issue();
        notify = enabled_;
    }
    if (notify)
        wake_cv_.notify_all();
}
void C4Assistant::setMarkerHex(std::unordered_map<std::string, std::string> hex) {
    auto resolved = resolveHexBgrMap(hex);
    {
        std::lock_guard lock(mutex_);
        bgr_map_ = std::move(resolved);
        ++generation_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
void C4Assistant::onWeaponDetected(const std::string& weapon, double score) {
    {
        std::lock_guard lock(mutex_);
        if (stopped_ || !timer_.observeWeapon(weapon == "C4" && std::isfinite(score) && score >= .5))
            return;
        ++generation_;
        (void)publication_.issue();
    }
    wake_cv_.notify_all();
}
void C4Assistant::onMouseLeftPress() {
    {
        std::lock_guard lock(mutex_);
        if (!enabled_ || stopped_ || !timer_.canBegin())
            return;
    }
    if (!services_.allowed())
        return;
    const auto now = services_.now();
    bool started = false;
    {
        std::lock_guard lock(mutex_);
        if (enabled_ && !stopped_ && timer_.begin(now)) {
            ++generation_;
            (void)publication_.issue();
            started = true;
        }
    }
    if (started)
        wake_cv_.notify_all();
}
void C4Assistant::onMouseRightClick(bool pressed) {
    {
        std::lock_guard lock(mutex_);
        if (stopped_ || timer_.phase() != C4Phase::Installing)
            return;
    }
    const auto now = services_.now();
    bool changed = false;
    {
        std::lock_guard lock(mutex_);
        if (!stopped_ && timer_.rightButton(pressed, now)) {
            ++generation_;
            (void)publication_.issue();
            changed = true;
        }
    }
    if (changed)
        wake_cv_.notify_all();
}
bool C4Assistant::updateFrame(std::uint64_t* idle_generation) {
    const auto revision = config_.revision();
    if (revision != settings_revision_) {
        const auto settings = readSettings(config_);
        if (config_.revision() != revision)
            return false;
        std::lock_guard lock(mutex_);
        timer_.settings(settings);
        settings_revision_ = revision;
    }
    static const cv::Scalar kWhiteBgr = hexToBgr("#FFFFFF");
    static const cv::Scalar kOrangeBgr = hexToBgr("#F39C12");
    C4Timer timer;
    std::uint64_t generation;
    std::string color;
    cv::Scalar marker_bgr = kWhiteBgr;
    {
        std::lock_guard lock(mutex_);
        if (!enabled_ || stopped_)
            return false;
        timer = timer_;
        generation = generation_;
        color = selected_color_;
        if (const auto it = bgr_map_.find(color); it != bgr_map_.end())
            marker_bgr = it->second;
    }
    if (timer.phase() == C4Phase::Installing && !services_.allowed())
        timer.reset();
    const auto distances = timer.active() ? services_.distances() : DistanceMap{};
    const auto found = distances.find(color);
    const auto view =
        timer.tick(services_.now(), found == distances.end() ? std::nullopt : std::optional<double>(found->second));
    LatestRenderPublication::Revision ticket;
    {
        std::lock_guard lock(mutex_);
        if (!enabled_ || stopped_ || generation_ != generation)
            return false;
        ticket = publication_.issue();
    }
    std::vector<OverlayCommand> cmds;
    if (view.phase == C4Phase::Installing) {
        const double cx = regions_.screenWidth() / 2.;
        const double y = regions_.screenHeight() * .62;
        cmds = {{OverlayCommand::Type::Text, cx - 135, y, 0, 0, 0, "C4安装中，长按鼠标右键取消", kOrangeBgr, 1,
                 15}};
    } else if (view.phase == C4Phase::Installed)
        cmds = commands(view.countdown, view.speed, view.start_prompt, view.jump_prompt, marker_bgr);
    bool published_idle = false;
    publication_.publishIfLatest(ticket, [&] {
        std::lock_guard lock(mutex_);
        if (!enabled_ || stopped_ || generation_ != generation)
            return;
        timer_ = timer;
        overlay_.setCommands(std::move(cmds));
        overlay_.pumpMessages();
        if (!timer_.active()) {
            published_idle = true;
            if (idle_generation)
                *idle_generation = generation;
        }
    });
    return published_idle;
}
void C4Assistant::updateLoop() {
    bool idle_rendered = false;
    std::uint64_t idle_generation = 0;
    while (!worker_.stopRequested()) {
        std::uint64_t generation = 0;
        {
            std::unique_lock lock(mutex_);
            wake_cv_.wait(lock, [&] {
                if (stopped_ || worker_.stopRequested())
                    return true;
                if (!enabled_)
                    return false;
                return timer_.active() || !idle_rendered || generation_ != idle_generation;
            });
            if (stopped_ || worker_.stopRequested())
                break;
            generation = generation_;
        }
        std::uint64_t published_idle_gen = 0;
        bool completed_idle = false;
        worker_.guardedStep([&] { completed_idle = updateFrame(&published_idle_gen); },
                            [&] {
                                LatestRenderPublication::Revision ticket;
                                {
                                    std::lock_guard lock(mutex_);
                                    if (generation_ != generation)
                                        return;
                                    ticket = publication_.issue();
                                }
                                publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
                            });
        std::unique_lock lock(mutex_);
        if (stopped_ || worker_.stopRequested())
            break;
        if (!enabled_) {
            idle_rendered = false;
            continue;
        }
        if (completed_idle && !timer_.active() && generation_ == published_idle_gen) {
            idle_rendered = true;
            idle_generation = published_idle_gen;
            continue;
        }
        idle_rendered = false;
        wake_cv_.wait_for(lock, std::chrono::milliseconds(100), [&] {
            return stopped_ || worker_.stopRequested();
        });
    }
}
std::vector<OverlayCommand> C4Assistant::commands(double countdown, double recommended_speed, bool start_prompt,
                                                  bool jump_prompt, const cv::Scalar& bgr) {
    static const cv::Scalar kRedBgr = hexToBgr("#E74C3C");
    static const cv::Scalar kOrangeBgr = hexToBgr("#F39C12");
    static const cv::Scalar kYellowBgr = hexToBgr("#F1C40F");
    static const cv::Scalar kWhiteBgr = hexToBgr("#FFFFFF");
    static const cv::Scalar kBlueBgr = hexToBgr("#3498DB");
    static const cv::Scalar kGreenBgr = hexToBgr("#2ECC71");
    const double cx = regions_.screenWidth() / 2.0;
    const double y = regions_.screenHeight() * 0.62;
    std::vector<OverlayCommand> cmds;
    cmds.reserve(6);
    const int font_size = countdown <= 6.0 ? 48 : 35;
    const cv::Scalar& countdown_color = countdown <= 2.0   ? kRedBgr
                                        : countdown <= 4.0 ? kOrangeBgr
                                        : countdown <= 6.0 ? kYellowBgr
                                                           : kWhiteBgr;
    cmds.push_back({OverlayCommand::Type::Text, cx - 70, y - 60, 0, 0, 0, oneDecimal(std::max(0.0, countdown)) + " s",
                    countdown_color, 1, static_cast<double>(font_size)});
    std::string speed_text = "N/A";
    if (recommended_speed > 0.0 && recommended_speed <= 160.0) {
        speed_text = oneDecimal(recommended_speed) + " km/h";
    } else if (recommended_speed > 160.0) {
        speed_text = ">160 km/h";
    }
    cmds.push_back(
        {OverlayCommand::Type::Text, cx - 88, y + 5, 0, 0, 0, "建议车速: " + speed_text, kBlueBgr, 1, 15});
    cmds.push_back({OverlayCommand::Type::Text, regions_.screenWidth() / 4.0 - 65.0, y + 40, 0, 0, 0, "当前使用标点：",
                    bgr, 1, 15});
    cmds.push_back({OverlayCommand::Type::Circle, regions_.screenWidth() / 4.0 + 70.0, y + 49, 0, 0, 6.0, "", bgr, 2});
    if (start_prompt)
        cmds.push_back({OverlayCommand::Type::Text, cx - 55, y + 50, 0, 0, 0, "推荐起步", kGreenBgr, 1, 15});
    if (jump_prompt)
        cmds.push_back({OverlayCommand::Type::Text, cx - 55, y + 100, 0, 0, 0, "推荐跳车", kRedBgr, 1, 15});
    return cmds;
}

} // namespace pubg

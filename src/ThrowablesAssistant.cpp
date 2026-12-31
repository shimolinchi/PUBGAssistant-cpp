#include "ThrowablesAssistant.hpp"
#include "ThrowableControl.hpp"
#include "Config.hpp"
#include "DisplayStyle.hpp"
#include "RegionManager.hpp"
#include "MinimapRadar.hpp"
#include "InputController.hpp"
#include "NativeKeyDevice.hpp"
#include <array>
#include <charconv>
#include <numbers>
#include <stdexcept>
namespace pubg {
namespace {
std::string oneDecimal(double value) {
    std::array<char, 32> buf{};
    const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value, std::chars_format::fixed, 1);
    return ec == std::errc{} ? std::string(buf.data(), static_cast<std::size_t>(end - buf.data())) : "0.0";
}

std::string metersLabel(double dist) {
    std::array<char, 24> buf{};
    const int meters = static_cast<int>(std::round(dist));
    const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size() - 1, meters);
    if (ec != std::errc{}) return std::to_string(meters) + "m";
    *end = 'm';
    return std::string(buf.data(), static_cast<std::size_t>((end + 1) - buf.data()));
}



int lookupHotkeyInRoot(const Json& root, const char* name, const char* fallback) {
    const auto hotkeys = root.find("hotkeys");
    if (hotkeys == root.end() || !hotkeys->is_object())
        return InputController::parseVirtualKey(fallback);
    const auto it = hotkeys->find(name);
    return InputController::parseVirtualKey(
        (it != hotkeys->end() && it->is_string()) ? it->get<std::string>() : std::string(fallback));
}

const std::array<std::string, 4>& throwableColorOrder() {
    static const std::array<std::string, 4> names{"Yellow", "Orange", "Blue", "Green"};
    return names;
}

std::array<cv::Scalar, 4> resolveThrowableColorBgr(const std::unordered_map<std::string, std::string>& hex) {
    std::array<cv::Scalar, 4> out{};
    const auto& names = throwableColorOrder();
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto it = hex.find(names[i]);
        out[i] = hexToBgr(it != hex.end() ? it->second : "#FFFFFF");
    }
    return out;
}

ThrowableSettings parseThrowableSettings(const Json& cfg) {
    ThrowableSettings s;
    s.normal_min = cfg.value("normal_min_dist", 20.0);
    s.normal_max = cfg.value("normal_max_dist", 50.0);
    s.jump_min = cfg.value("jump_min_dist", s.normal_max);
    s.jump_max = cfg.value("jump_max_dist", 65.0);
    s.run_min = cfg.value("run_jump_min_dist", s.jump_max);
    s.run_max = cfg.value("run_jump_max_dist", 90.0);
    s.run_seconds = cfg.value("run_jump_run_seconds", 2.0);
    s.jump_delay = cfg.value("jump_delay_after_release", .3);
    for (double value :
         {s.normal_min, s.normal_max, s.jump_min, s.jump_max, s.run_min, s.run_max, s.run_seconds, s.jump_delay})
        if (!std::isfinite(value))
            throw std::invalid_argument("Invalid throwable parameter");
    s.run_seconds = std::max(0.0, s.run_seconds);
    s.jump_delay = std::max(0.0, s.jump_delay);
    return s;
}
} // namespace

ThrowablesAssistant::ThrowablesAssistant(Config& config, RegionManager& regions, MinimapRadar& minimap,
                                       std::function<bool()> allowed)
    : ThrowablesAssistant(config, regions, ThrowableServices{
          [&minimap] { return minimap.measuredDistance(); }, {}, std::move(allowed)}) {}
ThrowablesAssistant::ThrowablesAssistant(Config& config, RegionManager& regions, ThrowableServices services)
    : config_(config), regions_(regions), ballistics_(config), physical_keys_(services.keys.physical_down),
      services_{std::move(services.distances), sequenceKeys(std::move(services.keys), physical_keys_, KeySource::Throwable),
                std::move(services.allowed)}, sequence_(services_.keys),
      color_bgr_(resolveThrowableColorBgr(config.markerHex())) {
    if (!services_.keys.is_down || !services_.keys.send || !services_.distances)
        throw std::invalid_argument("Incomplete throwable services");
    if (!services_.allowed)
        services_.allowed = [] { return true; };
    regions_.createOverlay(overlay_, L"PUBGAssistant Throwables", true);
    overlay_.show(false);
    worker_.setEnabled(true, [this] { workerLoop(); }, [] {});
}
ThrowablesAssistant::~ThrowablesAssistant() {
    shutdown();
}
void ThrowablesAssistant::shutdown() {
    std::lock_guard shutting(shutdown_mutex_);
    {
        std::lock_guard control(control_);
        stopped_ = true;
        enabled_ = false;
    }
    wake_cv_.notify_all();
    worker_.stop();
    std::lock_guard control(control_);
    sequence_.stop();
    const auto ticket = publication_.issue();
    publication_.publishIfLatest(ticket, [&] {
        overlay_.clear();
        overlay_.pumpMessages();
        overlay_.close();
    });
}
void ThrowablesAssistant::setEnabled(bool enabled) {
    std::lock_guard control(control_);
    if (stopped_)
        return;
    if (enabled_ == enabled && (enabled || !sequence_.active()))
        return;
    enabled_ = enabled;
    overlay_.show(enabled);
    if (!enabled) {
        sequence_.stop();
        {
            std::lock_guard lock(mutex_);
            warning_text_.clear();
            warning_until_ = 0;
        }
        const auto ticket = publication_.issue();
        publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
    }
    wake_cv_.notify_all();
}
void ThrowablesAssistant::setSelectedColor(const std::string& color) {
    std::lock_guard control(control_);
    if (stopped_)
        return;
    {
        std::lock_guard lock(mutex_);
        if (selected_color_ == color)
            return;
        selected_color_ = color;
    }
    sequence_.stop();
}
void ThrowablesAssistant::setMarkerHex(std::unordered_map<std::string, std::string> hex) {
    const auto resolved = resolveThrowableColorBgr(hex);
    std::lock_guard lock(mutex_);
    color_bgr_ = resolved;
}
void ThrowablesAssistant::setPhysicalKeyQuery(std::function<bool(int)> query) {
    physical_keys_.set(std::move(query));
}
void ThrowablesAssistant::showWarning(const std::string& text) {
    std::lock_guard lock(mutex_);
    warning_text_ = text;
    warning_until_ = nowSeconds() + 2;
}
void ThrowablesAssistant::onThrowKey(bool pressed) {
    if (!pressed)
        return;
    std::lock_guard control(control_);
    if (!enabled_ || stopped_ || sequence_.active())
        return;
    try {
        if (!services_.allowed())
            return;
        const auto player_left = services_.keys.release_existing ? physical_keys_.state(1) : std::nullopt;
        if (!(player_left ? *player_left : services_.keys.is_down(1))) {
            showWarning("左键未按下，无法触发瞬爆");
            return;
        }
        std::string color;
        {
            std::lock_guard lock(mutex_);
            color = selected_color_;
        }
        const auto revision = config_.revision();
        const auto distances = services_.distances();
        const auto found = distances.find(color);
        if (found == distances.end() || !std::isfinite(found->second) || found->second <= 0) {
            showWarning("未检测到标点，无法瞬爆");
            return;
        }
        const double distance = found->second;
        struct ThrowActionConfig {
            ThrowableSettings settings;
            std::array<bool, 3> mode_configured{};
            int sprint_key = 0;
        };
        const auto action_cfg = config_.read([](const Json& root) {
            ThrowActionConfig out;
            const auto it = root.find("throwables_config");
            const Json empty = Json::object();
            const Json& cfg = (it != root.end() && it->is_object()) ? *it : empty;
            out.settings = parseThrowableSettings(cfg);
            constexpr const char* x[] = {"calib_dists", "jump_calib_dists", "run_jump_calib_dists"};
            constexpr const char* y[] = {"calib_times", "jump_calib_times", "run_jump_calib_times"};
            for (int m = 0; m < 3; ++m) {
                const auto x_it = cfg.find(x[m]);
                const auto y_it = cfg.find(y[m]);
                out.mode_configured[static_cast<std::size_t>(m)] =
                    x_it != cfg.end() && x_it->is_array() && !x_it->empty() &&
                    y_it != cfg.end() && y_it->is_array() && !y_it->empty();
            }
            out.sprint_key = lookupHotkeyInRoot(root, "sprint_key", "shift");
            return out;
        });
        const auto& settings = action_cfg.settings;
        if (distance < settings.normal_min) {
            showWarning("距离太近，无法瞬爆");
            return;
        }
        if (distance > settings.run_max) {
            showWarning("距离太远，无法瞬爆");
            return;
        }
        const int mode = throwableMode(distance, settings);
        if (!action_cfg.mode_configured[static_cast<std::size_t>(mode)]) {
            showWarning("投掷参数未配置");
            return;
        }
        const double cook = ballistics_.throwableCookTime(distance, mode);
        if (!std::isfinite(cook) || cook <= 0) {
            showWarning("当前距离缺少瞬爆时间");
            return;
        }
        auto steps = throwableSequence(mode, cook, settings, action_cfg.sprint_key);
        sequence_revision_ = revision;
        ++action_generation_;
        sequence_.start(std::move(steps), [this, revision] {
            return enabled_ && !stopped_ && config_.revision() == revision && services_.allowed();
        });
        wake_cv_.notify_all();
    } catch (const std::exception&) {
        sequence_.stop();
        showWarning("投掷参数或输入异常，已取消");
    }
}
void ThrowablesAssistant::workerLoop() {
    unsigned failures = sequence_.failures();
    while (!stopped_.load() && !worker_.stopRequested()) {
        {
            std::unique_lock lock(control_);
            wake_cv_.wait(lock, [&] {
                return stopped_.load() || worker_.stopRequested() || enabled_.load() || sequence_.active() ||
                       sequence_.failures() != failures;
            });
            if (stopped_.load() || worker_.stopRequested())
                break;
        }
        const auto generation = action_generation_.load();
        worker_.guardedStep(
            [&] {
                {
                    std::lock_guard control(control_);
                    if (sequence_.active() &&
                        (!enabled_ || config_.revision() != sequence_revision_ || !services_.allowed()))
                        sequence_.stop();
                }
                if (sequence_.failures() != failures) {
                    failures = sequence_.failures();
                    showWarning("投掷输入失败，已取消");
                }
                render();
            },
            [&] {
                std::lock_guard control(control_);
                if (action_generation_.load() != generation)
                    return;
                sequence_.stop();
                const auto ticket = publication_.issue();
                publication_.publishIfLatest(ticket, [&] { overlay_.clear(); });
            });
        std::unique_lock lock(control_);
        wake_cv_.wait_for(lock, std::chrono::milliseconds(10), [&] {
            return stopped_.load() || worker_.stopRequested();
        });
    }
}
void ThrowablesAssistant::drawWarningBox(const std::string& text) {
    const double box_w = 300.0;
    const double box_h = 42.0;
    const double box_x = regions_.screenWidth() / 2.0 - box_w / 2.0;
    const double box_y = regions_.screenHeight() * 0.8 - box_h;
    static const cv::Scalar bgr(0x3C, 0x4C, 0xE7);
    static const cv::Scalar white(255, 255, 255);
    overlay_.setCommands({OverlayCommand{OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h,
                                         10, "", bgr, 0, 18, 89},
                          OverlayCommand{OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h,
                                         10, "", bgr, 2, 18, 204},
                          OverlayCommand{OverlayCommand::Type::TextCenter, box_x, box_y, box_x + box_w, box_y + box_h,
                                         0, text, white, 1, 18, 255}});
    overlay_.pumpMessages();
}

ThrowablesAssistant::CachedRenderConfig ThrowablesAssistant::loadRenderConfig() const {
    const auto current_rev = config_.revision();
    {
        std::lock_guard cache_lock(render_cache_mutex_);
        if (render_cache_valid_ && cached_render_revision_ == current_rev)
            return cached_render_cfg_;
    }
    std::uint64_t loaded_rev = 0;
    const auto loaded = config_.read([&](const Json& root) {
        loaded_rev = config_.revision();
        CachedRenderConfig out;
        const auto it = root.find("throwables_config");
        if (it != root.end() && it->is_object()) {
            out.settings = parseThrowableSettings(*it);
            out.total_time = std::max(0.1, it->value("grenade_total_time", 5.0));
            out.arc_radius_ratio = it->value("arc_radius_ratio", 0.097);
        } else {
            out.settings = parseThrowableSettings(Json::object());
        }
        const auto ui = root.find("ui_state");
        if (ui != root.end() && ui->is_object()) {
            const auto d = ui->find("display");
            if (d != ui->end() && d->is_object()) {
                out.text_size = std::round(std::clamp(displayNumber(*d, "assist_text_size", 16.0), 12.0, 28.0));
                out.text_alpha = static_cast<int>(
                    std::round(std::clamp(displayNumber(*d, "assist_text_alpha", 1.0), 0.0, 1.0) * 255.0));
            }
        }
        return out;
    });
    {
        std::lock_guard cache_lock(render_cache_mutex_);
        if (!render_cache_valid_ || loaded_rev >= cached_render_revision_) {
            cached_render_cfg_ = loaded;
            cached_render_revision_ = loaded_rev;
            render_cache_valid_ = true;
        }
    }
    return loaded;
}

void ThrowablesAssistant::render() {
    LatestRenderPublication::Revision ticket;
    {
        std::lock_guard control(control_);
        if (!enabled_ || stopped_)
            return;
        ticket = publication_.issue();
    }
    const auto dists = services_.distances();
    std::array<cv::Scalar, 4> color_bgr{};
    std::string warning;
    {
        std::lock_guard lock(mutex_);
        color_bgr = color_bgr_;
        if (!warning_text_.empty()) {
            if (nowSeconds() <= warning_until_) {
                warning = warning_text_;
            } else {
                warning_text_.clear();
            }
        }
    }
    if (!warning.empty()) {
        publication_.publishIfLatest(ticket, [&] {
            if (!enabled_ || stopped_)
                return;
            drawWarningBox(warning);
        });
        return;
    }
    const auto render_cfg = loadRenderConfig();
    const auto& settings = render_cfg.settings;
    const double total_time = render_cfg.total_time;
    const double arc_radius = regions_.screenWidth() * render_cfg.arc_radius_ratio;
    const double cx = regions_.screenWidth() / 2.0;
    const double cy = regions_.screenHeight() / 2.0;
    std::vector<OverlayCommand> cmds;
    constexpr double arc_span = 50.0 * std::numbers::pi / 180.0;
    const auto& color_order = throwableColorOrder();
    const double text_size = render_cfg.text_size;
    const int text_alpha = render_cfg.text_alpha;
    int drawn = 0;
    for (std::size_t i = 0; i < color_order.size(); ++i) {
        const auto dist_it = dists.find(color_order[i]);
        const double dist = dist_it != dists.end() ? dist_it->second : 0.0;
        if (!std::isfinite(dist) || dist <= 0.0)
            continue;

        const int mode_index = throwableMode(dist, settings);
        const auto [ratio, cook] = ballistics_.throwableElevationAndCook(dist, mode_index);
        if (!std::isfinite(ratio) || ratio <= 0.0 || !std::isfinite(cook) || cook <= 0.0) {
            continue;
        }

        if (drawn == 0) {
            cmds.reserve(17);
            cmds.push_back({OverlayCommand::Type::Line, cx, cy, cx, regions_.screenHeight() * 0.9, 0, "",
                            cv::Scalar(255, 255, 255), 1, 18, 255});
        }

        const double y = regions_.screenHeight() * ratio;
        const auto& bgr = color_bgr[i];
        cmds.push_back({OverlayCommand::Type::Line, cx - 30, y, cx + 30, y, 0, "", bgr, 1});
        cmds.push_back({OverlayCommand::Type::Text, cx + 34, y - 10, 0, 0, 0,
                        metersLabel(dist), bgr, 1,
                        text_size, text_alpha});

        const double clamped_cook = std::clamp(cook, 0.0, total_time);
        const double angle = arc_span * 0.5 - (clamped_cook / total_time) * arc_span;
        const double mark_x = cx + std::cos(angle) * arc_radius;
        const double mark_y = cy + std::sin(angle) * arc_radius + drawn * 14.0;
        const double pointer_len = 18.0;
        const double vx = cx - mark_x;
        const double vy = cy - mark_y;
        const double vlen = std::max(1.0, std::hypot(vx, vy));
        cmds.push_back({OverlayCommand::Type::Line, mark_x - 2.0, mark_y, mark_x - 2.0 + vx / vlen * pointer_len,
                        mark_y + vy / vlen * pointer_len, 0, "", bgr, 2});
        std::string secs = oneDecimal(cook);
        secs.push_back('s');
        cmds.push_back({OverlayCommand::Type::Text, mark_x + 10, mark_y - 7, 0, 0, 0, std::move(secs), bgr, 1,
                        text_size, text_alpha});
        ++drawn;
    }
    publication_.publishIfLatest(ticket, [&] {
        if (!enabled_ || stopped_)
            return;
        if (drawn > 0) {
            overlay_.setCommands(std::move(cmds));
            overlay_.pumpMessages();
        } else {
            overlay_.clear();
        }
    });
}

} // namespace pubg

#include "StatusHud.hpp"

#include "AiAimHudIndicator.hpp"
#include "BuildConfig.hpp"
#include "StatusHudLayout.hpp"
#include "DisplayStyle.hpp"
#include "WeaponCapabilities.hpp"

#include <algorithm>
#include <sstream>

namespace pubg {

namespace {
constexpr std::string_view scopeDisplayName(std::string_view value) noexcept {
    if (value == "red_dot") return "红点";
    if (value == "holographic") return "全息";
    if (value == "2") return "二倍";
    if (value == "3") return "三倍";
    if (value == "4") return "四倍";
    if (value == "6") return "六倍";
    if (value == "8") return "八倍";
    if (value == "multiple") return "蛤蟆";
    return value;
}

constexpr std::string_view gripDisplayName(std::string_view value) noexcept {
    if (value == "vertical") return "垂直";
    if (value == "half") return "半截";
    if (value == "tilted") return "斜向";
    if (value == "light") return "轻握";
    if (value == "laser") return "激光";
    if (value == "thumb") return "拇指";
    return value;
}

constexpr std::string_view muzzleDisplayName(std::string_view value) noexcept {
    if (value == "ar_dmr_compensator") return "步枪补偿";
    if (value == "ar_dmr_suppressor") return "步枪消焰";
    if (value == "ar_dmr_silencer") return "步枪消音";
    if (value == "ar_dmr_braker") return "制退";
    if (value == "dmr_sr_compensator") return "狙补偿";
    if (value == "dmr_sr_suppressor") return "狙消焰";
    if (value == "dmr_sr_silencer") return "狙消音";
    if (value == "smg_compensator") return "冲锋补偿";
    if (value == "smg_suppressor") return "冲锋消焰";
    if (value == "smg_silencer") return "冲锋消音";
    return value;
}

constexpr std::string_view stockDisplayName(std::string_view value) noexcept {
    if (value == "tactical") return "战术";
    if (value == "heavy") return "重型";
    if (value == "uzi") return "微托";
    if (value == "cheek_pad") return "托腮板";
    return value;
}

constexpr std::string_view stanceDisplayName(std::string_view value) noexcept {
    if (value == "stand") return "站立";
    if (value == "squat") return "蹲下";
    if (value == "lie") return "趴下";
    return value;
}

std::string_view displayWeaponNameView(std::string_view name) noexcept {
    if (name.empty()) {
        return "无";
    }
    if (const auto* capability = specialWeapon(name)) {
        return capability->display_name;
    }
    return name;
}

const cv::Scalar& aiAimHudColorBgr(AiAimHudState state) {
    static const cv::Scalar kRecognized = hexToBgr(aiAimHudColorHex(AiAimHudState::WeaponRecognized));
    static const cv::Scalar kWaiting = hexToBgr(aiAimHudColorHex(AiAimHudState::WaitingForWeapon));
    static const cv::Scalar kOff = hexToBgr(aiAimHudColorHex(AiAimHudState::Off));
    switch (state) {
    case AiAimHudState::WeaponRecognized:
        return kRecognized;
    case AiAimHudState::WaitingForWeapon:
        return kWaiting;
    case AiAimHudState::Off:
    default:
        return kOff;
    }
}

} // namespace

StatusHud::StatusHud(Config& config, RegionManager& regions) : config_(config), regions_(regions) {
    marker_hex_ = config_.markerHex();
    rebuildMarkerBgrLocked();
    temporary_message_color_bgr_ = hexToBgr("#F59E0B");
    equipment_[1] = {};
    equipment_[2] = {};
    rebuildWeaponLinesLocked();
    regions_.createOverlay(overlay_, L"PUBGAssistant Status", true);
    message_worker_ = std::thread(&StatusHud::messageLoop, this);
    render();
}

void StatusHud::rebuildMarkerBgrLocked() {
    marker_bgr_.clear();
    marker_bgr_.reserve(marker_hex_.size());
    for (const auto& [name, hex] : marker_hex_) {
        marker_bgr_.emplace(name, hexToBgr(hex));
    }
}

StatusHud::~StatusHud() {
    {
        std::lock_guard lock(message_mutex_);
        message_stop_ = true;
    }
    message_cv_.notify_all();
    if (message_worker_.joinable()) {
        message_worker_.join();
    }
}

void StatusHud::setSwitches(bool weapon_detection, bool display, bool recoil, bool ai_aim) {
    {
        std::lock_guard lock(mutex_);
        const bool freq_unchanged = ai_aim || ai_recognition_frequency_text_ == kAiAimDisabledFrequencyText;
        const bool clear_frame = (!display || !ai_aim) && ai_detection_frame_ != nullptr;
        if (weapon_detection_enabled_ == weapon_detection &&
            display_enabled_ == display &&
            recoil_enabled_ == recoil &&
            ai_aim_enabled_ == ai_aim &&
            !clear_frame &&
            freq_unchanged) {
            return;
        }
        weapon_detection_enabled_ = weapon_detection;
        display_enabled_ = display;
        recoil_enabled_ = recoil;
        ai_aim_enabled_ = ai_aim;
        if (!display || !ai_aim) ai_detection_frame_.reset();
        if (!ai_aim) ai_recognition_frequency_text_.assign(kAiAimDisabledFrequencyText.data(), kAiAimDisabledFrequencyText.size());
    }
    render();
}

void StatusHud::updateState(bool weapon_detection, bool display, bool recoil, bool ai_aim,
                            const std::string& weapon, const std::string& stance, const std::string& color,
                            int peek_direction, bool peek_visible, bool marker_visible) {
    const int norm_peek = peek_direction >= 1 && peek_direction <= 2 ? peek_direction : 0;
    {
        std::lock_guard lock(mutex_);
        const bool freq_unchanged = ai_aim || ai_recognition_frequency_text_ == kAiAimDisabledFrequencyText;
        const bool clear_frame = (!display || !ai_aim) && ai_detection_frame_ != nullptr;
        if (weapon_detection_enabled_ == weapon_detection &&
            display_enabled_ == display &&
            recoil_enabled_ == recoil &&
            ai_aim_enabled_ == ai_aim &&
            !clear_frame &&
            freq_unchanged &&
            current_weapon_ == weapon &&
            current_stance_ == stance &&
            marker_color_ == color &&
            peek_direction_ == norm_peek &&
            peek_direction_visible_ == peek_visible &&
            marker_indicator_visible_ == marker_visible) {
            return;
        }
        weapon_detection_enabled_ = weapon_detection;
        display_enabled_ = display;
        recoil_enabled_ = recoil;
        ai_aim_enabled_ = ai_aim;
        if (!display || !ai_aim) ai_detection_frame_.reset();
        if (!ai_aim) ai_recognition_frequency_text_.assign(kAiAimDisabledFrequencyText.data(), kAiAimDisabledFrequencyText.size());
        current_weapon_ = weapon;
        current_stance_ = stance;
        marker_color_ = color;
        peek_direction_ = norm_peek;
        peek_direction_visible_ = peek_visible;
        marker_indicator_visible_ = marker_visible;
    }
    render();
}

void StatusHud::setAiSnapshot(const ai_aim::AimSnapshot& snapshot,
                            bool boxes_enabled, int max_frame_age_ms) {
    {
        std::lock_guard lock(mutex_);
        auto frame = snapshot.detection_frame;
        const auto frequency_text = aiAimRecognitionFrequencyText(ai_aim_enabled_, snapshot.recognition_hz);
        const auto now = ai_aim::Clock::now();
        if (!boxes_enabled || !display_enabled_ || !ai_aim_enabled_ ||
            (frame && (frame->timestamp > now || now - frame->timestamp >
                std::chrono::milliseconds(std::clamp(max_frame_age_ms, 1, 150))))) {
            frame.reset();
        }
        if (ai_detection_frame_ == frame && ai_boxes_enabled_ == boxes_enabled &&
            ai_frame_max_age_ms_ == max_frame_age_ms &&
            ai_recognition_frequency_text_ == frequency_text) return;
        ai_detection_frame_ = std::move(frame);
        ai_recognition_frequency_text_ = frequency_text;
        ai_boxes_enabled_ = boxes_enabled;
        ai_frame_max_age_ms_ = max_frame_age_ms;
    }
    render();
}

void StatusHud::setEquipmentStatus(const std::string& status) {
    setAndRender(equipment_status_, status);
}

void StatusHud::setEquipment(const std::map<int, WeaponSlotInfo>& equipment_slots) {
    {
        std::lock_guard lock(mutex_);
        const bool same = equipment_.size() == equipment_slots.size() &&
            std::equal(equipment_.begin(), equipment_.end(), equipment_slots.begin(),
                       [](const auto& a, const auto& b) {
                           return a.first == b.first && a.second.sameLoadout(b.second);
                       });
        if (same) return;
        equipment_ = equipment_slots;
        rebuildWeaponLinesLocked();
    }
    render();
}

void StatusHud::setCurrentWeapon(const std::string& weapon) {
    setAndRender(current_weapon_, weapon);
}

void StatusHud::setStance(const std::string& stance) {
    setAndRender(current_stance_, stance);
}

void StatusHud::setPeekDirection(int direction, bool visible) {
    const int norm = direction >= 1 && direction <= 2 ? direction : 0;
    {
        std::lock_guard lock(mutex_);
        if (peek_direction_ == norm && peek_direction_visible_ == visible) return;
        peek_direction_ = norm;
        peek_direction_visible_ = visible;
    }
    render();
}

void StatusHud::setMarkerColor(const std::string& color) {
    setAndRender(marker_color_, color);
}

void StatusHud::reloadMarkerHex() {
    {
        std::lock_guard lock(mutex_);
        marker_hex_ = config_.markerHex();
        rebuildMarkerBgrLocked();
    }
    render();
}

void StatusHud::setMarkerIndicatorVisible(bool visible) {
    setAndRender(marker_indicator_visible_, visible);
}

void StatusHud::showTemporaryMessage(const std::string& text, int duration_ms, const std::string& color_hex) {
    const cv::Scalar color_bgr = hexToBgr(color_hex);
    {
        std::lock_guard lock(message_mutex_);
        temporary_message_ = text;
        temporary_message_color_bgr_ = color_bgr;
        message_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, duration_ms));
    }
    message_cv_.notify_all();
    render();
}

void StatusHud::clearTemporaryMessageWithPrefix(const std::string& prefix) {
    bool cleared = false;
    {
        std::lock_guard lock(message_mutex_);
        if (!temporary_message_.empty() &&
            temporary_message_.rfind(prefix, 0) == 0) {
            temporary_message_.clear();
            message_deadline_ = {};
            cleared = true;
        }
    }
    if (!cleared) {
        return;
    }
    message_cv_.notify_all();
    render();
}

void StatusHud::messageLoop() {
    std::unique_lock lock(message_mutex_);
    while (!message_stop_) {
        if (message_deadline_ == std::chrono::steady_clock::time_point{}) {
            message_cv_.wait(lock, [this] {
                return message_stop_ || message_deadline_ != std::chrono::steady_clock::time_point{};
            });
            continue;
        }
        const auto deadline = message_deadline_;
        if (message_cv_.wait_until(lock, deadline, [this, deadline] {
                return message_stop_ || message_deadline_ != deadline;
            })) {
            continue;
        }
        message_deadline_ = {};
        temporary_message_.clear();
        lock.unlock();
        render();
        lock.lock();
    }
}

std::string StatusHud::formatWeapon(const WeaponSlotInfo& info) const {
    const std::string_view base = displayWeaponNameView(info.name);
    std::string out;
    out.reserve(base.size() + 48);
    out.append(base.data(), base.size());
    auto appendPart = [&](std::string_view mapped_part, const std::string& raw) {
        if (!raw.empty()) {
            out += " | ";
            out.append(mapped_part.data(), mapped_part.size());
        }
    };
    appendPart(scopeDisplayName(info.scope), info.scope);
    appendPart(gripDisplayName(info.grip), info.grip);
    appendPart(muzzleDisplayName(info.muzzle), info.muzzle);
    appendPart(stockDisplayName(info.stock), info.stock);
    return out;
}

void StatusHud::rebuildWeaponLinesLocked() {
    static const WeaponSlotInfo kEmptySlot{};
    const auto it1 = equipment_.find(1);
    const auto it2 = equipment_.find(2);
    const auto& w1 = it1 != equipment_.end() ? it1->second : kEmptySlot;
    const auto& w2 = it2 != equipment_.end() ? it2->second : kEmptySlot;
    weapon1_line_ = "武器1: " + formatWeapon(w1);
    weapon2_line_ = "武器2: " + formatWeapon(w2);
}

cv::Scalar StatusHud::statusColor(std::string_view name) const {
    static const cv::Scalar kRedBgr = hexToBgr("#E74C3C");
    static const cv::Scalar kWhiteBgr = hexToBgr("#FFFFFF");
    if (name == "red") return kRedBgr;
    if (name == "white") return kWhiteBgr;
    const auto it = marker_bgr_.find(name);
    if (it != marker_bgr_.end()) {
        return it->second;
    }
    return kWhiteBgr;
}

void StatusHud::render() {
    const auto render_revision = render_publication_.issue();
    const std::uint64_t config_rev = config_.revision();
    CachedDisplayNumbers disp;
    bool cache_hit = false;
    {
        std::lock_guard cache_lock(display_cache_mutex_);
        if (display_cache_valid_ && cached_display_revision_ == config_rev) {
            disp = cached_display_;
            cache_hit = true;
        }
    }
    if (!cache_hit) {
        disp = config_.read([](const Json& root) {
            CachedDisplayNumbers values;
            const auto ui = root.find("ui_state");
            if (ui == root.end() || !ui->is_object()) return values;
            const auto d = ui->find("display");
            if (d == ui->end() || !d->is_object()) return values;
            values.font_size = displayNumber(*d, "status_font_size", 13.0);
            values.line_gap = displayNumber(*d, "status_line_gap", 25.0);
            values.offset_x = displayNumber(*d, "status_offset_x", 0.0);
            values.offset_y = displayNumber(*d, "status_offset_y", 0.0);
            values.text_alpha = displayNumber(*d, "status_text_alpha", 1.0);
            return values;
        });
        std::lock_guard cache_lock(display_cache_mutex_);
        display_cache_valid_ = true;
        cached_display_revision_ = config_rev;
        cached_display_ = disp;
    }
    std::string temporary_message;
    cv::Scalar temporary_message_color_bgr;
    {
        std::lock_guard lock(message_mutex_);
        temporary_message = temporary_message_;
        temporary_message_color_bgr = temporary_message_color_bgr_;
    }
    std::vector<OverlayCommand> cmds;
    cmds.reserve(16);
    {
        std::lock_guard lock(mutex_);
        const AiAimTargetOverlayState target_state{
            display_enabled_, ai_aim_enabled_, ai_boxes_enabled_,
            regions_.screenLeft(), regions_.screenTop(),
            regions_.screenWidth(), regions_.screenHeight(), ai_frame_max_age_ms_};
        for (const auto& outline : aiAimTargetOutlines(ai_detection_frame_.get(), target_state)) {
            cmds.push_back({OverlayCommand::Type::Rect,
                outline.left, outline.top, outline.right, outline.bottom,
                0, "", cv::Scalar(0, outline.green, outline.red),
                outline.width, 18, outline.alpha});
        }
        const auto layout = statusHudLayout(disp.font_size, disp.line_gap);
        const auto position = statusHudPosition(regions_.screenWidth(), regions_.screenHeight(),
            disp.offset_x, disp.offset_y, layout);
        const double base_x = position.x;
        const double top_y = position.y;
        const double font = layout.font_size;
        const double line_gap = layout.line_gap;
        const int text_alpha = static_cast<int>(std::round(std::clamp(disp.text_alpha, 0.0, 1.0) * 255.0));
        double y = top_y + 5.0;

        if (marker_indicator_visible_) {
            const auto bgr = statusColor(marker_color_);
            cmds.push_back({OverlayCommand::Type::Text, base_x, y, 0, 0, 0, "当前使用标点：", bgr, 1, font, text_alpha});
            cmds.push_back({OverlayCommand::Type::Circle, base_x + layout.marker_circle_offset, y + font * 9.0 / 13.0, 0, 0, 6.0, "", bgr, 2, 18, text_alpha});
        }

        const auto green = statusColor("Green");
        const auto red = statusColor("red");
        y = top_y + layout.switches_y;
        double x = base_x;
        cmds.push_back({OverlayCommand::Type::Text, x, y, 0, 0, 0, "识别", weapon_detection_enabled_ ? green : red, 1, font, text_alpha});
        x += layout.switch_stride;
        cmds.push_back({OverlayCommand::Type::Text, x, y, 0, 0, 0, "测距", display_enabled_ ? green : red, 1, font, text_alpha});
        x += layout.switch_stride;
#if PUBG_ENABLE_INPUT_CONTROL
        cmds.push_back({OverlayCommand::Type::Text, x, y, 0, 0, 0, "压枪", recoil_enabled_ ? green : red, 1, font, text_alpha});
        x += layout.switch_stride;
        const auto ai_state = aiAimHudState(ai_aim_enabled_, current_weapon_);
        const auto& ai_color = aiAimHudColorBgr(ai_state);
        cmds.push_back({OverlayCommand::Type::Text, x, y, 0, 0, 0, kAiAimHudLabel, ai_color, 1, font, text_alpha});
        x += layout.switch_stride;
#endif

        std::string_view eq_text = "装备栏关闭";
        cv::Scalar eq_color = statusColor("Blue");
        if (equipment_status_ == "opened") {
            eq_text = "武器识别中";
            eq_color = green;
        } else if (equipment_status_ == "confirming") {
            eq_text = "正在确认中";
            eq_color = statusColor("Orange");
        }
        cmds.push_back({OverlayCommand::Type::Text, x, y, 0, 0, 0, std::string(eq_text), eq_color, 1, font, text_alpha});

        y = top_y + layout.weapons_y;
        const auto white = statusColor("white");
        cmds.push_back({OverlayCommand::Type::Text, base_x, y, 0, 0, 0, weapon1_line_, white, 1, font, text_alpha});
        y += line_gap;
        cmds.push_back({OverlayCommand::Type::Text, base_x, y, 0, 0, 0, weapon2_line_, white, 1, font, text_alpha});
        y += line_gap;
        const std::string_view pose = current_stance_.empty() ? std::string_view("未知") : stanceDisplayName(current_stance_);
        const std::string_view peek = peek_direction_ == 1 ? std::string_view("左") : (peek_direction_ == 2 ? std::string_view("右") : std::string_view("???"));
        const std::string_view weapon_label = displayWeaponNameView(current_weapon_);
        std::string current_line;
        current_line.reserve(64);
        current_line += "当前: ";
        current_line.append(weapon_label.data(), weapon_label.size());
        current_line += " | ";
        current_line.append(pose.data(), pose.size());
        if (peek_direction_visible_) {
            current_line += " | ";
            current_line.append(peek.data(), peek.size());
        }
#if PUBG_ENABLE_INPUT_CONTROL
        current_line += " | ";
        current_line += ai_recognition_frequency_text_;
#endif
        cmds.push_back({OverlayCommand::Type::Text, base_x, y, 0, 0, 0,
                        std::move(current_line),
                        white, 1, font, text_alpha});

        if (!temporary_message.empty()) {
            const double box_w = 360.0;
            const double box_h = 46.0;
            const double box_x = regions_.screenWidth() / 2.0 - box_w / 2.0;
            const double box_y = regions_.screenHeight() * 0.8 - box_h;
            cmds.push_back({OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h,
                            10.0, "", temporary_message_color_bgr, 0, 18, 89});
            cmds.push_back({OverlayCommand::Type::RoundedRect, box_x, box_y, box_x + box_w, box_y + box_h,
                            10.0, "", temporary_message_color_bgr, 2, 18, 204});
            cmds.push_back({OverlayCommand::Type::TextCenter, box_x, box_y, box_x + box_w, box_y + box_h,
                            0.0, temporary_message, white, 1, 18, 255});
        }
    }
    (void)render_publication_.publishIfLatest(render_revision, [this, &cmds] {
        overlay_.setCommands(std::move(cmds));
    });
    overlay_.pumpMessages();
}

} // namespace pubg

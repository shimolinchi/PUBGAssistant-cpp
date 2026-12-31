#pragma once

#include "Config.hpp"
#include "AiAimTargetOverlay.hpp"
#include "LatestRenderPublication.hpp"
#include "OverlayWindow.hpp"
#include "RegionManager.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <thread>

namespace pubg {

// 左下角持久状态 HUD，对应 Python main.py 中 TransparentHudWindow 状态层。
// 显示标点颜色、识别/测距/压枪/AI 瞄准开关、装备栏状态、两个武器槽和当前姿势。
class StatusHud {
public:
    StatusHud(Config& config, RegionManager& regions);
    ~StatusHud();

    // 主开关状态变化时调用；“自瞄”颜色结合当前识别武器更新。
    void setSwitches(bool weapon_detection, bool display, bool recoil, bool ai_aim);
    void updateState(bool weapon_detection, bool display, bool recoil, bool ai_aim,
                     const std::string& weapon, const std::string& stance, const std::string& color,
                     int peek_direction, bool peek_visible, bool marker_visible);

    // 装备栏状态变化时调用，status 使用 opened/closed/confirming。
    void setEquipmentStatus(const std::string& status);

    // 装备栏扫描完成时调用，保存 1/2 号武器和配件显示。
    void setEquipment(const std::map<int, WeaponSlotInfo>& equipment_slots);

    // 当前手持武器和姿势变化时调用。
    void setCurrentWeapon(const std::string& weapon);
    void setStance(const std::string& stance);
    void setPeekDirection(int direction, bool visible = true);

    // 标点颜色和色盲模式变化时调用。
    void setMarkerColor(const std::string& color);
    void reloadMarkerHex();

    // 手动/自动特殊助手状态变化时调用，决定是否显示“当前使用标点”。
    void setMarkerIndicatorVisible(bool visible);

    // 屏幕中央临时提示。用于迫击炮自动瞄准失败等短消息。
    void showTemporaryMessage(const std::string& text, int duration_ms = 1500,
                              const std::string& color_hex = "#F59E0B");

    // Clear only a message owned by the named module, preserving temporary
    // messages from other assistants.
    void clearTemporaryMessageWithPrefix(const std::string& prefix);

    // One publication updates both optional outlines and actual recognition Hz.
    void setAiSnapshot(const ai_aim::AimSnapshot& snapshot,
                       bool boxes_enabled, int max_frame_age_ms);

    // 重新绘制 HUD。
    void render();

private:
    template<class T> void setAndRender(T& field, const T& value) {
        {
            std::lock_guard lock(mutex_);
            if (field == value) return;
            field = value;
        }
        render();
    }
    [[nodiscard]] std::string formatWeapon(const WeaponSlotInfo& info) const;
    [[nodiscard]] cv::Scalar statusColor(std::string_view name) const;
    void rebuildWeaponLinesLocked();
    void rebuildMarkerBgrLocked();
    void messageLoop();

    Config& config_;
    RegionManager& regions_;
    OverlayWindow overlay_;
    LatestRenderPublication render_publication_;
    std::mutex mutex_;
    std::mutex message_mutex_;
    std::condition_variable message_cv_;
    std::thread message_worker_;

    bool weapon_detection_enabled_ = true;
    bool display_enabled_ = false;
    bool recoil_enabled_ = false;
    bool ai_aim_enabled_ = false;
    bool ai_boxes_enabled_ = false;
    int ai_frame_max_age_ms_ = 80;
    std::shared_ptr<const ai_aim::DetectionFrame> ai_detection_frame_;
    std::string ai_recognition_frequency_text_ = "fps: 0.0";
    bool marker_indicator_visible_ = false;
    // All temporary-message fields below are protected by message_mutex_.
    bool message_stop_ = false;
    std::chrono::steady_clock::time_point message_deadline_{};
    std::string temporary_message_;
    cv::Scalar temporary_message_color_bgr_{11, 158, 245};
    std::string equipment_status_ = "closed";
    std::string current_weapon_;
    std::string current_stance_;
    int peek_direction_ = 0;
    bool peek_direction_visible_ = false;
    std::string marker_color_ = "Yellow";
    std::unordered_map<std::string, std::string> marker_hex_;
    std::unordered_map<std::string, cv::Scalar, RegionStringHash, std::equal_to<>> marker_bgr_;
    std::map<int, WeaponSlotInfo> equipment_;
    std::string weapon1_line_ = "武器1: 无";
    std::string weapon2_line_ = "武器2: 无";

    struct CachedDisplayNumbers {
        double font_size = 13.0;
        double line_gap = 25.0;
        double offset_x = 0.0;
        double offset_y = 0.0;
        double text_alpha = 1.0;
    };
    std::mutex display_cache_mutex_;
    bool display_cache_valid_ = false;
    std::uint64_t cached_display_revision_ = 0;
    CachedDisplayNumbers cached_display_{};
};

} // namespace pubg

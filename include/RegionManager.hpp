#pragma once

#include "Config.hpp"
#include "OverlayWindow.hpp"
#include "RegionLayout.hpp"
#include <shared_mutex>

namespace pubg {

class RegionManager final : public IRegionLayoutSource {
public:
    struct DisplayInfo {
        int left = 0;
        int top = 0;
        int width = 1920;
        int height = 1080;
        int qt_left = 0;
        int qt_top = 0;
        int qt_width = 1920;
        int qt_height = 1080;
        double device_pixel_ratio = 1.0;
        std::string name;
    };

    explicit RegionManager(Config& config, DisplayInfo display, RegionLayoutGenerator generator = legacyLayoutDefaults);

    [[nodiscard]] std::shared_ptr<const RegionLayout> layoutSnapshot() const override;
    [[nodiscard]] RegionGeometry geometry() const noexcept;
    void setLayoutGenerator(RegionLayoutGenerator generator);
    void configureAutomaticLayout(RegionLayoutGenerator generator,
        std::function<bool(bool, std::string&)> save_mode, bool enabled);
    [[nodiscard]] bool automaticLayoutAvailable() const;
    [[nodiscard]] bool automaticLayoutEnabled() const;
    [[nodiscard]] bool setAutomaticLayoutEnabled(bool enabled, std::string& error);
    [[nodiscard]] bool calibrate(const RegionCalibrator& algorithm, std::string& error);

    [[nodiscard]] std::optional<Rect> getRealRegion(const std::string& name) const;
    [[nodiscard]] double getRealScale(const std::string& name, double fallback = 0.0) const;

    [[nodiscard]] int screenWidth() const noexcept { return screen_w_; }
    [[nodiscard]] int screenHeight() const noexcept { return screen_h_; }
    [[nodiscard]] int screenLeft() const noexcept { return screen_left_; }
    [[nodiscard]] int screenTop() const noexcept { return screen_top_; }
    [[nodiscard]] int qtScreenLeft() const noexcept { return qt_screen_left_; }
    [[nodiscard]] int qtScreenTop() const noexcept { return qt_screen_top_; }
    [[nodiscard]] int qtScreenWidth() const noexcept { return qt_screen_w_; }
    [[nodiscard]] int qtScreenHeight() const noexcept { return qt_screen_h_; }
    [[nodiscard]] double devicePixelRatio() const noexcept { return device_pixel_ratio_; }

    bool setRealRegion(const std::string& name, Rect rect, std::string* error = nullptr);
    bool setRealScale(const std::string& name, double value, std::string* error = nullptr);
    bool setTargetSize(const std::string& name, RegionSize size, std::string* error = nullptr);
    bool createOverlay(OverlayWindow& overlay, const std::wstring& title, bool click_through = true,
                       bool exclude_from_capture = true) const;

private:
    Config& config_;
    RegionLayoutGenerator generator_;
    RegionLayoutGenerator automatic_generator_;
    std::function<bool(bool, std::string&)> save_automatic_mode_;
    bool automatic_enabled_ = false;
    mutable std::shared_mutex layout_mutex_;
    mutable std::shared_ptr<const RegionLayout> layout_;
    mutable std::uint64_t layout_revision_ = 0;
    mutable std::uint64_t checked_config_revision_ = 0;
    int screen_left_ = 0;
    int screen_top_ = 0;
    int screen_w_ = 1920;
    int screen_h_ = 1080;
    int qt_screen_left_ = 0;
    int qt_screen_top_ = 0;
    int qt_screen_w_ = 1920;
    int qt_screen_h_ = 1080;
    double device_pixel_ratio_ = 1.0;
};

} // namespace pubg

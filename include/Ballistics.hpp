#pragma once

#include "Interpolator.hpp"
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace pubg {

class Config;
struct BallisticsData;

// 特殊武器弹道/时间计算模块。
// 对应 Python 版 rocket/vss/crossbow/throwables/mortar 各助手中的配置曲线读取和插值计算。
class Ballistics {
public:
    // 持有 Config 引用，实时从 config.json 的 *_config 字段读取曲线。
    explicit Ballistics(Config& config);

    // 火箭筒：根据距离返回准星向下/向上标记的比例。
    // 读取 rocket_config.calib_dists 和 rocket_config.calib_ratios。
    double rocketRatio(double distance) const;

    // VSS：根据距离返回弹道下坠比例。
    // 读取 vss_config.calib_dists 和 vss_config.calib_drops_ratio。
    double vssDropRatio(double distance) const;
    [[nodiscard]] std::optional<double> vssDrop(double distance) const;

    // 十字弩：根据距离返回弹道下坠比例。
    // 读取 crossbow_config.calib_dists 和 crossbow_config.calib_drops_ratio。
    double crossbowDropRatio(double distance) const;
    [[nodiscard]] std::optional<double> crossbowDrop(double distance) const;

    // 投掷物：根据距离返回抬高比例。
    // jump_throw=false 使用普通投掷曲线；true 使用跳投曲线。
    double throwableElevationRatio(double distance, int throw_mode = 0) const;

    // 投掷物：根据距离返回捏雷/释放计时。
    // ThrowablesAssistant 会用它决定自动松开左键的时间。
    double throwableCookTime(double distance, int throw_mode = 0) const;

    // 投掷物：单次快照同时采样抬高比例与瞬爆时间，避免 100 Hz 渲染时重复加锁。
    [[nodiscard]] std::pair<double, double> throwableElevationAndCook(double distance, int throw_mode = 0) const;

    // 迫击炮：根据小地图水平距离和垂直测高比例估算真实打击距离。
    // 读取 mortar_config.a_param/b_param；这是 Python 版高低差修正的简化迁移。
    double mortarTrueDistance(double horizontal_distance, double elevation_ratio) const;

private:
    std::shared_ptr<const BallisticsData> snapshot() const;
    Config& config_;
    mutable std::mutex mutex_;
    mutable std::shared_ptr<const BallisticsData> cached_;
};

} // namespace pubg

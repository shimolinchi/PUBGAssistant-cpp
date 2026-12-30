#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace pubg {
// The host state mutex protects observation, release and commit together.
struct WeaponReading {
    std::string name;
    double score;
    std::uint64_t revision;
};

class WeaponHandoff {
public:
    WeaponReading observe(const std::string& name, double score) {
        pending_ = WeaponReading{name, score, ++revision_};
        return *pending_;
    }
    const std::optional<WeaponReading>& pending() const { return pending_; }
    bool consume(std::uint64_t revision, bool left_down = false, bool weapon_unknown = false) {
        if (!pending_ || pending_->revision != revision) return false;
        // A first confirmed weapon can restore an ongoing burst. A clear or a
        // replacement during that burst waits for release.
        if (left_down && (!weapon_unknown || pending_->name.empty())) return false;
        pending_.reset();
        return true;
    }
    void reset() { pending_.reset(); }
private:
    std::uint64_t revision_ = 0;
    std::optional<WeaponReading> pending_;
};
}

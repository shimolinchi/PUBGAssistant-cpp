#include "RecoilModel.hpp"
#if defined(_WINDOWS_) || defined(CV_VERSION) || defined(NLOHMANN_JSON_VERSION_MAJOR)
#error Recoil math must not depend on platform/image/JSON
#endif
#include "RecoilConfig.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
double legacySample(const std::vector<double>& curve, double elapsed, double step) {
    if (curve.empty()) return 0;
    if (curve.size() == 1) return curve[0];
    const double position = std::max(0.0, elapsed) / std::max(0.001, step);
    const auto index = static_cast<std::size_t>(position);
    if (index >= curve.size() - 1) return curve.back();
    return curve[index] + (curve[index + 1] - curve[index]) * (position - static_cast<double>(index));
}
}
int main(int argc, char** argv) {
    try {
        require(argc == 2, "source root required");
        nlohmann::json rc; std::ifstream(std::string(argv[1]) + "/config/recoil_settings.json") >> rc;
        const nlohmann::json document = {{"recoil_settings", rc}};
        const auto settings = pubg::parseRecoilSettings(document);
        require(settings.weapons.size() == rc.at("weapons").size(), "weapon table changed");
        std::size_t comparisons = 0;
        auto compare = [&](const pubg::RecoilCurve& curve) {
            for (int i = -2; i < 2000; ++i) {
                const double elapsed = i * 0.0137;
                require(pubg::sampleRecoilCurve(curve, elapsed, settings.curve_step) == legacySample(curve, elapsed, settings.curve_step),
                        "curve interpolation differs from legacy arithmetic");
                ++comparisons;
            }
        };
        for (auto it = rc.at("weapons").begin(); it != rc.at("weapons").end(); ++it) {
            const auto& weapon = settings.weapons.at(it.key());
            require(weapon.type == it.value().value("type", "ar") && weapon.auto_fire == it.value().value("auto_fire", false),
                    "weapon type/auto-fire policy changed");
            if (weapon.type == "sr") { require(weapon.curve.empty(), "SR acquired recoil curve"); continue; }
            const auto value = it.value().value("recoil_curve", it.value().value("base", nlohmann::json(0.0)));
            std::vector<double> expected;
            if (value.is_array()) for (const auto& point : value) expected.push_back(point.get<double>());
            else expected.push_back(value.get<double>());
            if (expected.empty()) expected.push_back(0.0);
            require(weapon.curve == expected, "saved curve values/precision changed");
            compare(weapon.curve);
        }
        for (const auto* map : {&settings.scopes, &settings.grips, &settings.muzzles, &settings.stocks})
            for (const auto& [_, curve] : *map) compare(curve);
        require(pubg::sampleRecoilCurve({2, 4}, 0.2, 0.4) == 3, "midpoint interpolation failed");
        require(pubg::sampleRecoilCurve({2}, std::numeric_limits<double>::infinity(), 0.4) == 0, "invalid elapsed reached integer conversion");
        require(pubg::sampleRecoilCurve({2, 4}, 1e300, 0.001) == 4, "large elapsed did not clamp before indexing");
        require(pubg::recoilMultiplier({}, "unknown", 0, 0.4) == 1, "missing attachment multiplier changed");
        require(pubg::canonicalRecoilAttachment("angled") == "tilted" && pubg::canonicalRecoilAttachment("vertical") == "vertical",
                "grip alias mapping changed");
        for (int mode = 0; mode < 3; ++mode) {
            auto bad = document;
            if (mode == 0) bad["recoil_settings"]["recoil_delay"] = 0;
            if (mode == 1) bad["recoil_settings"]["weapons"]["M416"]["recoil_curve"] = {1, "bad"};
            if (mode == 2) bad["recoil_settings"]["scope_multipliers"]["hip"] = std::numeric_limits<double>::quiet_NaN();
            bool rejected = false;
            try { (void)pubg::parseRecoilSettings(bad); } catch (const std::exception&) { rejected = true; }
            require(rejected, "invalid recoil candidate was accepted");
        }
        const auto& representative = settings.weapons.at("M416").curve;
        std::vector<double> old_times, new_times;
        for (int round = 0; round < 7; ++round) {
            auto measure = [&](auto sample, auto& times) {
                const auto begin = std::chrono::steady_clock::now();
                double total = 0;
                for (int i = 0; i < 200000; ++i) total += sample(representative, (i % 2000) * 0.0137, settings.curve_step);
                if (round > 0) times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
                return total;
            };
            const double before = measure(legacySample, old_times);
            const double after = measure(pubg::sampleRecoilCurve, new_times);
            require(before == after, "benchmark sample totals changed");
        }
        std::sort(old_times.begin(), old_times.end()); std::sort(new_times.begin(), new_times.end());
        std::cout << "200000 samples: legacy_p50_ms=" << old_times[3] << " validated_p50_ms=" << new_times[3] << '\n';
        std::cout << comparisons << " legacy curve comparisons, all saved weapons/multipliers, numeric boundaries and invalid candidates passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

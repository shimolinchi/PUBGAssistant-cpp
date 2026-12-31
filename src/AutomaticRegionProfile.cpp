#include "AutomaticRegionProfile.hpp"
#include "AutomaticRegionLayout.hpp"
#include "RegionManager.hpp"
#include "AtomicFile.hpp"
#include <fstream>
#include <limits>
#include <iostream>

namespace pubg {
namespace {
Json read(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read automatic layout profile");
    return Json::parse(input);
}
int number(const Json& doc, const char* key, bool rounded = true) {
    const double value = doc.at(key).get<double>();
    if (!std::isfinite(value) || value < std::numeric_limits<int>::min() + 1.0 ||
        value > std::numeric_limits<int>::max() - 1.0) throw std::invalid_argument("Invalid automatic layout number");
    return static_cast<int>(rounded ? std::round(value) : value);
}
Rect rectangle(const Json& doc) {
    return {number(doc,"left"),number(doc,"top"),number(doc,"width"),number(doc,"height")};
}
}
bool installAutomaticRegionProfile(RegionManager& regions, const std::filesystem::path& path, std::string& error) {
    error.clear();
    try {
        std::error_code exists_ec;
        if (!std::filesystem::exists(path, exists_ec)) {
            if (exists_ec) throw std::runtime_error("Cannot inspect automatic layout profile: " + exists_ec.message());
            return true;
        }
        auto document = std::make_shared<Json>(read(path));
        if (document->at("schema_version") != 1 || document->at("rules_version") != 1)
            throw std::invalid_argument("Unsupported automatic layout profile version");
        const bool enabled = document->at("enabled").get<bool>();
        AutomaticRegionLayoutOptions options;
        options.reference_geometry.desktop = rectangle(document->at("reference_desktop"));
        options.preserve_user_corrections = document->at("preserve_user_corrections").get<bool>();
        const auto& profile = document->at("reference_profile");
        if (profile.contains("region_layout_schema_version") && profile.at("region_layout_schema_version") != 1)
            throw std::invalid_argument("Unsupported reference calibration version");
        const auto& resolution = profile.at("resolution");
        if (number(resolution,"width") != options.reference_geometry.desktop.width ||
            number(resolution,"height") != options.reference_geometry.desktop.height)
            throw std::invalid_argument("Reference calibration resolution mismatch");
        for (const auto& [name, value] : profile.at("real_regions").items()) {
            const auto box = rectangle(value);
            const auto& canvas = options.reference_geometry.desktop;
            // Preserve legacy data, clipping at most two pixels of historical
            // inclusive-edge overscan in the migrated runtime copy only.
            const auto left = std::max<std::int64_t>(box.left, canvas.left);
            const auto top = std::max<std::int64_t>(box.top, canvas.top);
            const auto right = std::min<std::int64_t>(static_cast<std::int64_t>(box.left)+box.width,
                static_cast<std::int64_t>(canvas.left)+canvas.width);
            const auto bottom = std::min<std::int64_t>(static_cast<std::int64_t>(box.top)+box.height,
                static_cast<std::int64_t>(canvas.top)+canvas.height);
            const auto clipped = std::max({left-box.left, top-box.top,
                static_cast<std::int64_t>(box.left)+box.width-right,
                static_cast<std::int64_t>(box.top)+box.height-bottom});
            if (right <= left || bottom <= top || clipped > 2)
                throw std::invalid_argument("Reference region outside display: " + name);
            if (clipped > 0) std::cerr << "[automatic-regions] clipped legacy screen edge: " << name << " (" << clipped << "px)\n";
            options.user_reference.regions[name] = {static_cast<int>(left),static_cast<int>(top),
                static_cast<int>(right-left),static_cast<int>(bottom-top)};
        }
        for (const auto& [name, value] : profile.at("real_scales").items()) options.user_reference.scales[name] = value.get<double>();
        for (const auto& [name, value] : profile.at("region_scaling_settings").items())
            options.user_reference.target_sizes[name] = {number(value,"width",false),number(value,"height",false)};
        auto generator = [options](const RegionLayout&, const RegionGeometry& target) { return automaticRegionLayout(options, target); };
        // Validate before installing or publishing any runtime state.
        (void)automaticRegionLayout(options, options.reference_geometry);
        if (enabled) (void)generator({}, regions.geometry());
        auto saveMode = [path, document](bool next, std::string& failure) {
            try {
                if (read(path) != *document) { failure = "Automatic layout changed externally; restart to reload"; return false; }
                Json updated = *document;
                updated["enabled"] = next;
                detail::AtomicFile file(path);
                if (!file.stage(updated.dump(4), failure)) return false;
                if (read(path) != *document) { failure = "Automatic layout changed externally; restart to reload"; return false; }
                if (!file.commit(true, failure)) return false;
                document->swap(updated);
                return true;
            } catch (const std::exception& exception) { failure = exception.what(); return false; }
        };
        regions.configureAutomaticLayout(std::move(generator), std::move(saveMode), enabled);
        return true;
    } catch (const std::exception& exception) { error = exception.what(); return false; }
}
}

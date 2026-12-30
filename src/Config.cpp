#include "Config.hpp"
#include "AtomicFile.hpp"
#include "TextEncoding.hpp"

#include <array>
#include <fstream>
#include <iostream>
#include <system_error>

namespace pubg {

Config::Config(ResourcePaths paths) : paths_(std::move(paths)) {}

bool Config::load() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    persisted_base_valid_ = false;
    persisted_map_valid_ = false;
    persisted_recoil_valid_ = false;
    persisted_special_valid_ = false;
    revision_.fetch_add(1, std::memory_order_release);
    if (!loadJsonFile(paths_.configFile(), data_) || !data_.is_object()) {
        data_ = Json::object();
        return false;
    }
    if (!mergeSplitConfig()) {
        return false;
    }
    persisted_base_document_ = baseConfigWithoutSplitSections();
    persisted_base_valid_ = true;
    return true;
}

bool Config::loadRegionProfile(int width, int height) {
    const auto [normalized_w, normalized_h] = paths_.normalizeRegionResolution(width, height);
    return loadSelectedRegionProfile(normalized_w, normalized_h);
}

bool Config::loadSelectedRegionProfile(int normalized_w, int normalized_h) {
    if (normalized_w <= 0 || normalized_h <= 0) return false;
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    Json profile;
    const auto path = paths_.selectedRegionConfigFile(normalized_w, normalized_h);
    const bool loaded = loadOptionalJsonFile(path, profile) && profile.is_object();
    std::error_code status_error;
    const bool exists = std::filesystem::exists(path, status_error);
    if (status_error || (exists && !loaded)) return false;
    active_region_w_.store(normalized_w, std::memory_order_release);
    active_region_h_.store(normalized_h, std::memory_order_release);
    region_profile_document_ = loaded ? profile : Json::object();
    region_profile_exists_ = loaded;
    revision_.fetch_add(1, std::memory_order_release);
    if (loaded) {
        data_["real_regions"] = profile.value("real_regions", Json::object());
        data_["real_scales"] = profile.value("real_scales", Json::object());
        data_["region_scaling_settings"] = profile.value("region_scaling_settings", Json::object());
    } else {
        if (!data_.contains("real_regions") || !data_["real_regions"].is_object()) {
            data_["real_regions"] = Json::object();
        }
        if (!data_.contains("real_scales") || !data_["real_scales"].is_object()) {
            data_["real_scales"] = Json::object();
        }
        if (!data_.contains("region_scaling_settings") || !data_["region_scaling_settings"].is_object()) {
            data_["region_scaling_settings"] = Json::object();
        }
    }
    return loaded;
}

bool Config::save() {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    auto saveSectionIfDirty = [&](const std::filesystem::path& path,
                                  Json current,
                                  Json& persisted,
                                  bool& persisted_valid) {
        std::error_code ec;
        const bool exists = std::filesystem::exists(path, ec);
        if (!ec && exists && persisted_valid && current == persisted) {
            return true;
        }
        if (!saveJsonFile(path, current)) {
            persisted_valid = false;
            return false;
        }
        persisted = std::move(current);
        persisted_valid = true;
        return true;
    };
    const bool ok_main = saveSectionIfDirty(
        paths_.configFile(), baseConfigWithoutSplitSections(), persisted_base_document_, persisted_base_valid_);
    const bool ok_map = data_.contains("map_data")
        ? saveSectionIfDirty(paths_.mapDataFile(), data_["map_data"], persisted_map_document_, persisted_map_valid_)
        : true;
    const bool ok_recoil = data_.contains("recoil_settings")
        ? saveSectionIfDirty(
              paths_.recoilSettingsFile(), data_["recoil_settings"], persisted_recoil_document_, persisted_recoil_valid_)
        : true;
    const bool ok_special = saveSectionIfDirty(
        paths_.specialAssistantsFile(), specialAssistantsConfig(), persisted_special_document_, persisted_special_valid_);
    bool ok_region = true;
    if (hasActiveRegionProfile()) {
        Json profile = regionProfileConfig();
        const Json empty_obj = Json::object();
        bool changed = false;
        for (const auto* key : {"real_regions", "real_scales", "region_scaling_settings"}) {
            const auto it = region_profile_document_.find(key);
            const Json& prev = (it != region_profile_document_.end() && it->is_object()) ? *it : empty_obj;
            if (profile[key] != prev) {
                changed = true;
                break;
            }
        }
        if (changed) {
            std::string error;
            ok_region = regionProfileUnchangedOnDisk(region_profile_document_, region_profile_exists_, error) &&
                saveJsonFile(paths_.selectedRegionConfigFile(
                    active_region_w_.load(std::memory_order_relaxed),
                    active_region_h_.load(std::memory_order_relaxed)), profile);
            if (ok_region) { region_profile_document_.swap(profile); region_profile_exists_ = true; }
        }
    }
    return ok_main && ok_map && ok_recoil && ok_special && ok_region;
}

bool Config::saveRegionProfile() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    if (!hasActiveRegionProfile()) {
        return false;
    }
    Json profile = regionProfileConfig();
    std::string error;
    if (!regionProfileUnchangedOnDisk(region_profile_document_, region_profile_exists_, error)) return false;
    if (!saveJsonFile(paths_.selectedRegionConfigFile(
            active_region_w_.load(std::memory_order_relaxed),
            active_region_h_.load(std::memory_order_relaxed)), profile)) return false;
    region_profile_document_.swap(profile);
    region_profile_exists_ = true;
    return true;
}

RegionProfileSnapshot Config::regionProfileSnapshot() const {
    std::shared_lock lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    return {regionProfileConfig(), region_profile_document_, revision(), region_profile_exists_};
}

bool Config::commitRegionProfile(const Json& document, const RegionProfileSnapshot& expected,
                                 std::string& error) {
    error.clear();
    std::unique_lock lock(mutex_);
    std::lock_guard disk_lock(persistence_mutex_);
    if (!hasActiveRegionProfile() || revision() != expected.revision) {
        error = "Calibration changed; retry with the current layout";
        return false;
    }
    try {
        Json next = data_;
        for (const auto* key : {"real_regions", "real_scales", "region_scaling_settings"}) {
            if (!document.contains(key) || !document[key].is_object()) {
                error = "Invalid calibration section";
                return false;
            }
            next[key] = document[key];
        }
        Json next_document = document;
        const auto path = paths_.selectedRegionConfigFile(
            active_region_w_.load(std::memory_order_relaxed),
            active_region_h_.load(std::memory_order_relaxed));
        auto unchanged = [&] { return regionProfileUnchangedOnDisk(expected.persisted_document, expected.file_exists, error); };
        if (!unchanged()) { error = "Calibration file changed outside this editor"; return false; }
        detail::AtomicFile file(path);
        if (!file.stage(document.dump(4), error)) return false;
        if (!unchanged()) { error = "Calibration file changed outside this editor"; return false; }
        if (!file.commit(expected.file_exists, error)) return false;
        data_.swap(next);
        region_profile_document_.swap(next_document);
        region_profile_exists_ = true;
        revision_.fetch_add(1, std::memory_order_release);
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool Config::regionProfileUnchangedOnDisk(const Json& expected, bool existed, std::string& error) const {
    std::error_code status;
    const auto path = paths_.selectedRegionConfigFile(
        active_region_w_.load(std::memory_order_relaxed),
        active_region_h_.load(std::memory_order_relaxed));
    const bool exists = std::filesystem::exists(path, status);
    if (!status && exists == existed) {
        if (!exists) return true;
        Json current;
        if (loadJsonFile(path, current) && current == expected) return true;
    }
    error = "Calibration file changed outside this editor";
    return false;
}

bool Config::loadJsonFile(const std::filesystem::path& path, Json& out) const {
    std::ifstream in(path);
    if (!in) {
        std::cerr << "[config] cannot open " << utf8Path(path) << "\n";
        out = Json::object();
        return false;
    }
    try {
        out = Json::parse(in);
        return !in.bad();
    } catch (const std::exception& e) {
        std::cerr << "[config] parse failed in " << utf8Path(path) << ": " << e.what() << "\n";
        out = Json::object();
        return false;
    }
}

bool Config::loadOptionalJsonFile(const std::filesystem::path& path, Json& out) const {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        out = Json::object();
        return false;
    }
    return loadJsonFile(path, out);
}

bool Config::saveJsonFile(const std::filesystem::path& path, const Json& data) const {
    try {
        detail::AtomicFile file(path);
        std::string error;
        if (file.stage(data.dump(4), error) && file.commit(true, error)) return true;
        std::cerr << "[config] cannot save " << utf8Path(path) << ": " << error << "\n";
    } catch (const std::exception& error) {
        std::cerr << "[config] cannot save " << utf8Path(path) << ": " << error.what() << "\n";
    }
    return false;
}

bool Config::mergeSplitConfig() {
    Json split;
    auto loadSection = [&](const std::filesystem::path& path) {
        std::error_code error;
        const bool exists = std::filesystem::exists(path, error);
        split = Json{};
        if (error) return false;
        return !exists || (loadJsonFile(path, split) && split.is_object());
    };
    if (!loadSection(paths_.mapDataFile())) return false;
    if (split.is_object()) {
        persisted_map_document_ = split;
        persisted_map_valid_ = true;
        data_["map_data"] = std::move(split);
    }
    if (!loadSection(paths_.recoilSettingsFile())) return false;
    if (split.is_object()) {
        persisted_recoil_document_ = split;
        persisted_recoil_valid_ = true;
        data_["recoil_settings"] = std::move(split);
    }
    if (!loadSection(paths_.specialAssistantsFile())) return false;
    const bool had_special_file = split.is_object();
    if (had_special_file) {
        for (auto it = split.begin(); it != split.end(); ++it) {
            data_[it.key()] = it.value();
        }
        persisted_special_document_ = specialAssistantsConfig();
        persisted_special_valid_ = (persisted_special_document_ == split);
    }
    std::error_code ai_aim_error;
    if (std::filesystem::exists(paths_.aiAimSettingsFile(), ai_aim_error) && !ai_aim_error) {
        if (loadJsonFile(paths_.aiAimSettingsFile(), split)) {
            data_["ai_aim"] = std::move(split);
        } else {
            // Preserve a malformed-file signal for typed validation instead of silently
            // turning a parse error into valid defaults.
            data_["ai_aim"] = Json{};
        }
    }
    return true;
}

Json Config::baseConfigWithoutSplitSections() const {
    std::error_code ai_aim_error;
    const bool has_split_ai_aim =
        std::filesystem::exists(paths_.aiAimSettingsFile(), ai_aim_error) && !ai_aim_error;
    Json base = Json::object();
    if (!data_.is_object()) {
        return base;
    }
    for (auto it = data_.begin(); it != data_.end(); ++it) {
        const std::string& key = it.key();
        if (key == "map_data" || key == "recoil_settings" ||
            key == "real_regions" || key == "real_scales" ||
            key == "region_scaling_settings" ||
            key == "throwables_config" || key == "rocket_config" ||
            key == "vss_config" || key == "crossbow_config" ||
            key == "c4_config" || key == "mortar_config" ||
            (has_split_ai_aim && key == "ai_aim")) {
            continue;
        }
        base[key] = it.value();
    }
    return base;
}

Json Config::regionProfileConfig() const {
    Json out = region_profile_document_;
    out["resolution"] = Json{{"width", active_region_w_.load(std::memory_order_relaxed)},
                             {"height", active_region_h_.load(std::memory_order_relaxed)}};
    out["real_regions"] = data_.value("real_regions", Json::object());
    out["real_scales"] = data_.value("real_scales", Json::object());
    out["region_scaling_settings"] = data_.value("region_scaling_settings", Json::object());
    return out;
}

Json Config::specialAssistantsConfig() const {
    Json out = Json::object();
    static constexpr std::array<const char*, 6> special_keys = {
        "throwables_config",
        "rocket_config",
        "vss_config",
        "crossbow_config",
        "c4_config",
        "mortar_config",
    };
    for (const auto* key : special_keys) {
        if (data_.contains(key)) {
            out[key] = data_[key];
        }
    }
    return out;
}

std::vector<MarkerColor> Config::markerColors() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return markerColorsUnlocked();
}

std::vector<MarkerColor> Config::markerColorsUnlocked() const {
    static const std::vector<std::pair<std::string, Json>> fallback = {
        {"Yellow", Json{{"lower", {26, 150, 160}}, {"upper", {30, 255, 255}}, {"hex", "#E3D43C"}}},
        {"Orange", Json{{"lower", {10, 160, 160}}, {"upper", {14, 255, 255}}, {"hex", "#B3500D"}}},
        {"Blue", Json{{"lower", {110, 120, 160}}, {"upper", {114, 255, 255}}, {"hex", "#1A3EA3"}}},
        {"Green", Json{{"lower", {78, 150, 120}}, {"upper", {82, 255, 255}}, {"hex", "#109166"}}},
    };

    std::vector<MarkerColor> colors;
    colors.reserve(4);
    const Json* source = nullptr;
    const auto mode_it = data_.find("pnt_color_mode");
    const std::string mode = (mode_it != data_.end() && mode_it->is_string())
        ? mode_it->get<std::string>()
        : std::string("normal");
    const auto modes_it = data_.find("pnt_color_modes");
    if (modes_it != data_.end() && modes_it->is_object()) {
        const auto found_mode = modes_it->find(mode);
        if (found_mode != modes_it->end() && found_mode->is_object()) {
            source = &*found_mode;
        }
    }

    auto addColor = [&colors](const std::string& name, const Json& item) {
        const auto lower_it = item.find("lower");
        const auto upper_it = item.find("upper");
        if (lower_it == item.end() || upper_it == item.end()) {
            return;
        }
        const auto& lower = *lower_it;
        const auto& upper = *upper_it;
        if (!lower.is_array() || !upper.is_array() || lower.size() < 3 || upper.size() < 3) {
            return;
        }
        colors.push_back(MarkerColor{
            name,
            cv::Scalar(lower[0].get<int>(), lower[1].get<int>(), lower[2].get<int>()),
            cv::Scalar(upper[0].get<int>(), upper[1].get<int>(), upper[2].get<int>()),
            item.value("hex", "#FFFFFF")
        });
    };

    if (source) {
        for (auto it = source->begin(); it != source->end(); ++it) {
            addColor(it.key(), it.value());
        }
    }
    if (colors.empty()) {
        for (const auto& [name, item] : fallback) {
            addColor(name, item);
        }
    }
    return colors;
}

std::unordered_map<std::string, std::string> Config::markerHex() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::unordered_map<std::string, std::string> out;
    for (const auto& color : markerColorsUnlocked()) {
        out[color.name] = color.hex;
    }
    return out;
}

std::unordered_map<std::string, std::string> Config::hotkeys() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::unordered_map<std::string, std::string> out;
    if (!data_.contains("hotkeys") || !data_["hotkeys"].is_object()) {
        return out;
    }
    for (auto it = data_["hotkeys"].begin(); it != data_["hotkeys"].end(); ++it) {
        if (it.value().is_string()) {
            out[it.key()] = it.value().get<std::string>();
        }
    }
    return out;
}

AiAimSettings Config::aiAimSettings() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (data_.contains("ai_aim")) {
        return parseAiAimSettings(data_["ai_aim"]);
    }
    return parseAiAimSettings(Json::object());
}

bool Config::readAiAimSettingsDocument(
    AiAimSettingsDocumentSnapshot& snapshot, std::string& error) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return readAiAimSettingsDocumentUnlocked(snapshot, error);
}

bool Config::readAiAimSettingsDocumentUnlocked(
    AiAimSettingsDocumentSnapshot& snapshot, std::string& error) const {
    error.clear();
    try {
        const auto path = paths_.aiAimSettingsFile();
        std::error_code status_error;
        const bool exists = std::filesystem::exists(path, status_error);
        if (status_error) {
            error = "Cannot inspect AI settings: " + status_error.message();
            return false;
        }
        if (!exists) {
            snapshot = {data_.contains("ai_aim") ? data_["ai_aim"] : Json::object(), false};
            return true;
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            error = "Cannot read AI settings file: " + utf8Path(path);
            return false;
        }
        // Parse the entire stream, including rejecting non-whitespace trailing data.
        Json loaded = Json::parse(input);
        if (input.bad()) {
            error = "I/O error while reading AI settings file";
            return false;
        }
        snapshot = {std::move(loaded), true};
        return true;
    } catch (const std::exception& failure) {
        error = std::string("Cannot read AI settings: ") + failure.what();
        return false;
    }
}

bool Config::saveAiAimSettings(
    const Json& document, const AiAimSettingsDocumentSnapshot& expected, std::string& error) {
    error.clear();
    const auto settings = parseAiAimSettings(document);
    if (!settings.valid()) {
        error = settings.validation_error;
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    try {
        AiAimSettingsDocumentSnapshot current;
        if (!readAiAimSettingsDocumentUnlocked(current, error)) {
            return false;
        }
        if (current != expected) {
            error = "AI settings changed outside this editor; reopen the settings before saving";
            return false;
        }
        const auto current_settings = parseAiAimSettings(current.document);
        if (!current_settings.valid()) {
            error = "Existing AI settings are invalid; the editor cannot overwrite them: " +
                current_settings.validation_error;
            return false;
        }

        // Allocate the future in-memory state before writing, so allocation failures
        // cannot leave disk updated while the caller receives a save failure.
        Json saved_data = data_;
        saved_data["ai_aim"] = document;
        const std::string serialized = document.dump(4);
        // nlohmann serializes non-finite floating values as null. Reject such
        // in-memory inputs rather than successfully persisting an invalid document.
        const auto serialized_settings = parseAiAimSettings(Json::parse(serialized));
        if (!serialized_settings.valid()) {
            error = serialized_settings.validation_error;
            return false;
        }
        const auto path = paths_.aiAimSettingsFile();
        detail::AtomicFile file(path);
        if (!file.stage(serialized, error)) return false;

        // Recheck after staging the write as well; an external edit while the
        // temporary file was being written must not be silently replaced.
        if (!readAiAimSettingsDocumentUnlocked(current, error)) {
            return false;
        }
        if (current != expected) {
            error = "AI settings changed outside this editor; reopen the settings before saving";
            return false;
        }
        if (!file.commit(expected.split_file_exists, error)) return false;
        data_.swap(saved_data);
        revision_.fetch_add(1, std::memory_order_release);
        return true;
    } catch (const std::exception& failure) {
        error = std::string("Cannot save AI settings: ") + failure.what();
        return false;
    }
}

} // namespace pubg

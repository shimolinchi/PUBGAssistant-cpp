#include "Config.hpp"
#include "ScopeExit.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
std::string read(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
}

int main(int argc, char** argv) {
    try {
        require(argc == 2, "source root required");
        const auto fixture_parent = std::filesystem::weakly_canonical(std::filesystem::path(argv[1])) / ".tmp";
        const auto root = fixture_parent / ("config-persistence-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(root.parent_path() == fixture_parent, "fixture outside workspace temporary directory");
        std::filesystem::create_directories(root / "config");
        const pubg::ScopeExit cleanup([&]() noexcept {
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        });
        const auto file = root / "config/config.json";
        const std::string original = "{\"user_value\":42,\"unknown_field\":0.123456789012345}";
        { std::ofstream output(file); output << original; }
        pubg::Config config{pubg::ResourcePaths(root)};
        require(config.load(), "fixture could not load");
        config.write([](pubg::Json& data) { data["user_value"] = 99; });
#ifdef _WIN32
        // Another process may read/write the old file but disallows replacement.
        // A failed atomic commit must leave it byte-for-byte intact for retry.
        HANDLE protected_file = CreateFileW(file.c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(protected_file != INVALID_HANDLE_VALUE, "cannot protect target");
        {
            const pubg::ScopeExit close([&]() noexcept { CloseHandle(protected_file); });
            require(!config.save(), "ordinary save overwrote target instead of rejecting failed replacement");
            require(read(file) == original, "failed save destroyed original user values");
        }
#endif
        require(config.save(), "retry after unlock failed");
        auto saved = pubg::Json::parse(read(file));
        require(saved.at("user_value") == 99 && saved.at("unknown_field") == 0.123456789012345,
            "retry lost user value or unknown-field precision");

        std::atomic_bool success{true};
        std::vector<std::thread> savers;
        config.write([](pubg::Json& data) { data["large_user_data"] = std::string(100000, 'x'); });
        for (int i = 0; i < 4; ++i) {
            savers.emplace_back([&] { for (int j = 0; j < 5; ++j) if (!config.save()) success = false; });
        }
        for (auto& saver : savers) saver.join();
        require(success, "concurrent saves failed");
        saved = pubg::Json::parse(read(file));
        require(saved.at("large_user_data").get<std::string>().size() == 100000,
            "concurrent saves produced a truncated document");
        for (const auto& entry : std::filesystem::directory_iterator(root / "config"))
            require(entry.path().filename().string().find(".tmp.") == std::string::npos, "staging file leaked");
        { std::ofstream output(file); output << "{} trailing garbage"; }
        require(!config.load(), "malformed trailing content was accepted as valid configuration");
        { std::ofstream output(file); output << "{}"; }
        require(config.load(), "valid config did not recover after failed load");
        std::filesystem::create_directories(root / "config/regions");
        const auto profile = root / "config/regions/1920_1080.json";
        const pubg::Json extension = {{"layout_rules_version", 7}, {"user_notes", "preserve"}};
        { std::ofstream output(profile); output << extension; }
        require(config.loadRegionProfile(1920, 1080) && config.saveRegionProfile(), "profile round-trip failed");
        const auto reloaded = pubg::Json::parse(read(profile));
        require(reloaded.at("layout_rules_version") == 7 && reloaded.at("user_notes") == "preserve",
            "saving calibration discarded unknown profile metadata");
        { std::ofstream output(profile); output << "broken calibration"; }
        require(!config.loadRegionProfile(1920, 1080), "corrupt calibration was treated as missing");
        { std::ofstream output(root / "config/recoil_settings.json"); output << "broken recoil settings"; }
        require(!config.load(), "corrupt recoil settings silently became defaults");
        std::cout << "Atomic ordinary settings, retry, precision and concurrent saves passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#pragma once

#include "ScopeExit.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#endif

namespace pubg::detail {

// Stage completely before replacing the destination. Callers may recheck an
// editor baseline between stage() and commit(); failed writes preserve the old file.
class AtomicFile final {
public:
    explicit AtomicFile(std::filesystem::path destination) : destination_(std::move(destination)) {
        static std::atomic_uint64_t next_id{0};
        temporary_ = destination_;
        temporary_ += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
            "." + std::to_string(next_id.fetch_add(1, std::memory_order_relaxed));
    }
    ~AtomicFile() noexcept {
        if (created_) { std::error_code ignored; std::filesystem::remove(temporary_, ignored); }
    }
    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;

    bool stage(std::string_view bytes, std::string& error) {
        if (const auto parent = destination_.parent_path(); !parent.empty()) {
            std::error_code dir_error;
            std::filesystem::create_directories(parent, dir_error);
            if (dir_error) {
                error = "Cannot create settings directory: " + dir_error.message();
                return false;
            }
        }
#ifdef _WIN32
        HANDLE file = CreateFileW(temporary_.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return fail("Cannot create temporary settings", error);
        created_ = true;
        const ScopeExit close([&]() noexcept { CloseHandle(file); });
        std::size_t written = 0;
        while (written < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - written, 1024 * 1024));
            DWORD count = 0;
            if (!WriteFile(file, bytes.data() + written, chunk, &count, nullptr) || count == 0)
                return fail("Cannot write temporary settings", error);
            written += count;
        }
        if (!FlushFileBuffers(file)) return fail("Cannot flush temporary settings", error);
#else
        std::ofstream output(temporary_, std::ios::binary | std::ios::trunc);
        if (!output) { error = "Cannot create temporary settings"; return false; }
        created_ = true;
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.flush();
        output.close();
        if (!output) { error = "Cannot write temporary settings"; return false; }
#endif
        return true;
    }

    bool commit(bool replace, std::string& error) {
#ifdef _WIN32
        const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
        if (!MoveFileExW(temporary_.c_str(), destination_.c_str(), flags))
            return fail("Cannot replace settings file", error);
#else
        if (!replace) {
            // A create-only commit must not overwrite an externally created file.
            std::filesystem::create_hard_link(temporary_, destination_);
            std::filesystem::remove(temporary_);
        } else {
            std::filesystem::rename(temporary_, destination_);
        }
#endif
        created_ = false;
        return true;
    }

private:
#ifdef _WIN32
    static bool fail(const char* message, std::string& error) {
        error = std::string(message) + ": " + std::system_category().message(static_cast<int>(GetLastError()));
        return false;
    }
#endif
    std::filesystem::path destination_;
    std::filesystem::path temporary_;
    bool created_ = false;
};

} // namespace pubg::detail

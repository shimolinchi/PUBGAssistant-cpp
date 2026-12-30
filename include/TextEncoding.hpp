#pragma once
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace pubg {
// UTF-8 字符串转宽字符串。
// Win32 TextOutW/CreateWindowW 需要 wchar_t；非 Windows 下只做简单转换，便于编译检查。
inline std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
#ifdef _WIN32
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
#else
    return std::wstring(text.begin(), text.end());
#endif
}

// Convert std::filesystem::path to UTF-8 without touching the narrow Windows ACP codepage.
inline std::string utf8Path(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline bool hasExtensionIgnoreCase(const std::filesystem::path& path, std::wstring_view expected_lower_ext) {
    const std::wstring ext = path.extension().wstring();
    if (ext.size() != expected_lower_ext.size()) {
        return false;
    }
    for (std::size_t i = 0; i < ext.size(); ++i) {
        if (static_cast<wchar_t>(std::towlower(ext[i])) != expected_lower_ext[i]) {
            return false;
        }
    }
    return true;
}

} // namespace pubg

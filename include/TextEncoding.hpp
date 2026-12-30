#pragma once
#include <string>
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
inline std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
#ifdef _WIN32
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 1) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size - 1);
    return wide;
#else
    return std::wstring(text.begin(), text.end());
#endif
}

} // namespace pubg

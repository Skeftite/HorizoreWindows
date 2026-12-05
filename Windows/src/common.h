// Small things every part of the Windows app needs: the Windows headers, the core's C interface, a
// few text helpers and the constants (version, colours).
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "horizore/c_api.h"

namespace app {

/// Version of the Windows app (major.minor.fix, same rule as the Mac app)
constexpr const char* kVersion = "2.0.0";

inline std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

inline std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

/// "#RRGGBB" -> 0..1 components (grey if it can't be read)
inline void parseHexColor(const std::string& hex, float& r, float& g, float& b) {
    r = g = b = 0.86f;
    if (hex.size() != 7 || hex[0] != '#') return;
    unsigned v = 0;
    for (size_t i = 1; i < 7; i++) {
        char c = hex[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
        else return;
        v = v * 16 + d;
    }
    r = static_cast<float>((v >> 16) & 255) / 255.f;
    g = static_cast<float>((v >> 8) & 255) / 255.f;
    b = static_cast<float>(v & 255) / 255.f;
}

inline std::string toHexColor(float r, float g, float b) {
    char buf[8];
    auto byte = [](float x) { return static_cast<int>(std::lround(std::min(std::max(x, 0.f), 1.f) * 255.f)); };
    snprintf(buf, sizeof buf, "#%02X%02X%02X", byte(r), byte(g), byte(b));
    return buf;
}

/// Pixels per 96-dpi unit of the window (the core's mouse feel is tuned in Mac points)
inline float dpiScale(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? static_cast<float>(dpi) / 96.f : 1.f;
}

}  // namespace app

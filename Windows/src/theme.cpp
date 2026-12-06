#include "theme.h"

#include <dwmapi.h>
#include <uxtheme.h>

namespace app::theme {

namespace {

Mode gMode = Mode::System;
bool gDark = false;
Palette gPal{};
HBRUSH gBg = nullptr;

constexpr const wchar_t* kKey = L"Software\\Horizore";

using SetPreferredAppModeFn = int(WINAPI*)(int);
using FlushMenuThemesFn = void(WINAPI*)();

bool systemUsesDark() {
    DWORD value = 1, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
        return false;
    }
    return value == 0;
}

COLORREF systemAccent() {
    DWORD color = 0;
    BOOL opaque = FALSE;
    if (FAILED(DwmGetColorizationColor(&color, &opaque))) return RGB(0, 120, 215);
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

/// Mixes the accent a little darker so white text on it stays readable
COLORREF readableAccent(COLORREF c) {
    int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    if (luma > 150) {
        const double k = 150.0 / luma;
        r = static_cast<int>(r * k);
        g = static_cast<int>(g * k);
        b = static_cast<int>(b * k);
    }
    return RGB(r, g, b);
}

void applyAppMode() {
    // Windows 10 1903+: ordinal 135 is SetPreferredAppMode, 136 FlushMenuThemes (0 default, 1 allow dark, 2 force dark, 3 force light)
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    auto flush = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
    if (setMode) setMode(gMode == Mode::Dark ? 2 : gMode == Mode::Light ? 3 : 1);
    if (flush) flush();
}

void rebuild() {
    gDark = gMode == Mode::Dark || (gMode == Mode::System && systemUsesDark());
    const COLORREF accent = readableAccent(systemAccent());
    if (gDark) {
        gPal = {RGB(32, 32, 32),   RGB(43, 43, 43),   RGB(242, 242, 242), RGB(160, 160, 160), RGB(72, 72, 72),
                RGB(55, 55, 55),   RGB(68, 68, 68),   RGB(46, 46, 46),    accent,              RGB(255, 255, 255),
                RGB(88, 88, 88)};
    } else {
        gPal = {RGB(243, 243, 243), RGB(232, 232, 232), RGB(28, 28, 28),  RGB(100, 100, 100), RGB(205, 205, 205),
                RGB(253, 253, 253), RGB(244, 244, 244), RGB(228, 228, 228), accent,           RGB(255, 255, 255),
                RGB(200, 200, 200)};
    }
    if (gBg) DeleteObject(gBg);
    gBg = CreateSolidBrush(gPal.bg);
}

// The undocumented messages Windows sends to let a window paint its own menu bar
constexpr UINT WM_UAHDRAWMENU = 0x0091;
constexpr UINT WM_UAHDRAWMENUITEM = 0x0092;

struct UAHMENU {
    HMENU hmenu;
    HDC hdc;
    DWORD dwFlags;
};
struct UAHMENUITEMMETRICS {
    struct {
        DWORD cx, cy;
    } rgsizeBar[2];
    struct {
        DWORD cx, cy;
    } rgsizePopup[4];
};
struct UAHMENUPOPUPMETRICS {
    DWORD rgcx[4];
    DWORD fUpdateMaxWidths : 2;
};
struct UAHMENUITEM {
    int iPosition;
    UAHMENUITEMMETRICS umim;
    UAHMENUPOPUPMETRICS umpm;
};
struct UAHDRAWMENUITEM {
    DRAWITEMSTRUCT dis;
    UAHMENU um;
    UAHMENUITEM umi;
};

}  // namespace

void init() {
    gMode = static_cast<Mode>(std::min(std::max(getInt(L"Theme", 0), 0), 2));
    applyAppMode();
    rebuild();
}

bool refresh() {
    const bool before = gDark;
    applyAppMode();
    rebuild();
    return before != gDark;
}

Mode mode() { return gMode; }

void setMode(Mode m) {
    gMode = m;
    setInt(L"Theme", static_cast<int>(m));
}

bool dark() { return gDark; }
const Palette& pal() { return gPal; }
HBRUSH bgBrush() { return gBg; }

void applyToWindow(HWND top) {
    const BOOL value = gDark ? TRUE : FALSE;
    DwmSetWindowAttribute(top, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &value, sizeof value);
    DwmSetWindowAttribute(top, 19 /* the same, before Windows 10 20H1 */, &value, sizeof value);
    SetWindowPos(top, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    DrawMenuBar(top);
}

void applyToControl(HWND control) {
    SetWindowTheme(control, gDark ? L"DarkMode_CFD" : nullptr, nullptr);
}

bool handleMenuMessage(HWND hwnd, UINT msg, WPARAM, LPARAM lp, LRESULT& result) {
    if (!gDark) return false;
    if (msg == WM_UAHDRAWMENU) {
        auto* um = reinterpret_cast<UAHMENU*>(lp);
        MENUBARINFO mbi{};
        mbi.cbSize = sizeof mbi;
        if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return false;
        RECT window;
        GetWindowRect(hwnd, &window);
        RECT bar = mbi.rcBar;
        OffsetRect(&bar, -window.left, -window.top);
        FillRect(um->hdc, &bar, gBg);
        result = TRUE;
        return true;
    }
    if (msg == WM_UAHDRAWMENUITEM) {
        auto* item = reinterpret_cast<UAHDRAWMENUITEM*>(lp);
        wchar_t text[256] = {};
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof mii;
        mii.fMask = MIIM_STRING;
        mii.dwTypeData = text;
        mii.cch = 255;
        GetMenuItemInfoW(item->um.hmenu, static_cast<UINT>(item->umi.iPosition), TRUE, &mii);

        const UINT state = item->dis.itemState;
        const bool hot = (state & (ODS_HOTLIGHT | ODS_SELECTED)) != 0;
        const bool disabled = (state & (ODS_INACTIVE | ODS_DISABLED | ODS_GRAYED)) != 0;
        HBRUSH brush = CreateSolidBrush(hot ? gPal.buttonHover : gPal.bg);
        FillRect(item->um.hdc, &item->dis.rcItem, brush);
        DeleteObject(brush);
        SetBkMode(item->um.hdc, TRANSPARENT);
        SetTextColor(item->um.hdc, disabled ? gPal.textDim : gPal.text);
        DWORD flags = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
        if (state & ODS_NOACCEL) flags |= DT_HIDEPREFIX;
        DrawTextW(item->um.hdc, text, static_cast<int>(mii.cch), &item->dis.rcItem, flags);
        result = TRUE;
        return true;
    }
    return false;
}

void drawMenuBottomLine(HWND hwnd) {
    if (!gDark) return;
    MENUBARINFO mbi{};
    mbi.cbSize = sizeof mbi;
    if (!GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi)) return;
    RECT client, window;
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
    GetWindowRect(hwnd, &window);
    OffsetRect(&client, -window.left, -window.top);
    RECT line = client;
    line.bottom = line.top;
    line.top--;
    HDC dc = GetWindowDC(hwnd);
    FillRect(dc, &line, gBg);
    ReleaseDC(hwnd, dc);
}

// ---- Preferences --------------------------------------------------------------------------------------

int getInt(const wchar_t* name, int fallback) {
    DWORD value = 0, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) return fallback;
    return static_cast<int>(value);
}

void setInt(const wchar_t* name, int value) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    const DWORD v = static_cast<DWORD>(value);
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof v);
    RegCloseKey(key);
}

std::wstring getString(const wchar_t* name, const std::wstring& fallback) {
    wchar_t buf[1024] = {};
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return fallback;
    return buf;
}

void setString(const wchar_t* name, const std::wstring& value) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                   static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

}  // namespace app::theme

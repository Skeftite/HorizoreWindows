// Light / dark look of the Windows app: follows the system setting (Settings ▸ Personalization ▸ Colours), or
// stays light or dark if chosen in Horizore's Settings. Holds the colours every custom-drawn control uses, the
// dark title bar and dark menus, and the small registry store for the app's preferences.
#pragma once

#include "common.h"

namespace app::theme {

enum class Mode { System = 0, Light = 1, Dark = 2 };

struct Palette {
    COLORREF bg;           // window and panel background
    COLORREF header;       // the title strip above each view, the status bar
    COLORREF text;
    COLORREF textDim;
    COLORREF border;
    COLORREF button;
    COLORREF buttonHover;
    COLORREF buttonPressed;
    COLORREF accent;       // the system accent colour
    COLORREF accentText;   // text on the accent colour
    COLORREF track;        // empty part of a slider
};

/// Loads the saved choice and applies it. Call once at start, before any window exists.
void init();
/// Recomputes the palette (after a system colour change or a new choice). Returns true if light/dark flipped.
bool refresh();

Mode mode();
void setMode(Mode m);
bool dark();
const Palette& pal();
HBRUSH bgBrush();

/// Dark title bar and menus for a top-level window
void applyToWindow(HWND top);
/// Dark scrollbars / drop-down lists for common controls (combo boxes)
void applyToControl(HWND control);

/// Paints the menu bar in dark mode (the undocumented UAH messages). Returns true if handled.
bool handleMenuMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);
/// Removes the light line Windows leaves under a dark menu bar (call after DefWindowProc for WM_NCPAINT/NCACTIVATE)
void drawMenuBottomLine(HWND hwnd);

// ---- Preferences in HKEY_CURRENT_USER\Software\Horizore ---------------------------------------------
int getInt(const wchar_t* name, int fallback);
void setInt(const wchar_t* name, int value);
std::wstring getString(const wchar_t* name, const std::wstring& fallback = L"");
void setString(const wchar_t* name, const std::wstring& value);

}  // namespace app::theme

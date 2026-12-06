// Custom-drawn controls that follow the light / dark theme: rounded buttons and a slider with a round thumb.
#pragma once

#include "common.h"

namespace app::controls {

// Messages of the slider (class "HorizoreSlider"); it tells its parent about changes with WM_HSCROLL,
// like a trackbar does
constexpr UINT HZS_SETRANGE = WM_USER + 101;  // wParam = lowest, lParam = highest
constexpr UINT HZS_SETPOS = WM_USER + 102;    // wParam = position
constexpr UINT HZS_GETPOS = WM_USER + 103;

/// Starts GDI+ and registers the slider class. Call once.
bool registerControls(HINSTANCE instance);
void shutdown();

/// Makes a BS_OWNERDRAW button react to the pointer (hover) and mark it as the main action if `primary`
void styleButton(HWND button, bool primary = false);
/// Marks or unmarks a styled button as the main action (filled with the accent colour)
void setPrimary(HWND button, bool primary);
/// Paints a BS_OWNERDRAW button (call from WM_DRAWITEM)
void drawButton(const DRAWITEMSTRUCT* dis);

}  // namespace app::controls

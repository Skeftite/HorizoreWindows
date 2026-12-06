// The Settings window (File ▸ Settings…, Ctrl+,): General, Appearance, Updates & Version, Source Code.
// Also the update check: it reads the public `releases_windows` table of the Supabase project.
#pragma once

#include <functional>
#include <string>

#include "common.h"

namespace app::settings {

struct Context {
    HINSTANCE instance = nullptr;
    HWND owner = nullptr;
    HFONT font = nullptr;
    HFONT boldFont = nullptr;
    // What the settings can do to the main window
    std::function<void()> pickSpaceColor;
    std::function<void()> resetSpaceColor;
    std::function<void()> resetLayout;
    std::function<void()> themeChanged;  // the Appearance choice was changed
    std::function<void(const std::string& version)> updateFound;
};

/// Opens the window (or brings it to the front) on page 0 General, 1 Appearance, 2 Updates & Version, 3 Source Code
void show(const Context& context, int page = 0);
/// The window, or null when it is closed (for IsDialogMessage in the message loop)
HWND window();
/// The system colours or the Appearance choice changed: repaint with the new palette
void themeChanged();

struct UpdateInfo {
    bool ok = false;      // the answer was read
    bool newer = false;   // a published version is newer than this one
    std::string version;
    std::string notes;
    std::string url;      // download link for this PC's build (x64 or arm64)
    std::string error;
};

/// Asks Supabase for the newest published Windows release. Blocks (a second or two): call from a worker thread.
UpdateInfo checkForUpdates();

/// "x64" or "arm64": the build of this program
const char* architecture();

/// Whether to look for updates when Horizore opens and every 30 minutes (a saved preference, default on)
bool autoCheckEnabled();

}  // namespace app::settings

#include "settings.h"

#include <commctrl.h>
#include <shellapi.h>
#include <winhttp.h>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <thread>
#include <vector>

#include "controls.h"
#include "theme.h"

namespace app::settings {

namespace {

// The Supabase project of the update server. The key is the public (publishable) one, which can only read
// published releases; it is the same one the Mac app carries.
constexpr const wchar_t* kHost = L"aybcyfywjmxyydefturv.supabase.co";
constexpr const char* kPublicKey = "sb_publishable_ijdpDFeiUpkejJ77UphCjg_ir9sIPsF";
constexpr const wchar_t* kRepoUrl = L"https://github.com/Skeftite/HorizoreWindows";
constexpr const wchar_t* kReleasesUrl = L"https://github.com/Skeftite/HorizoreWindows/releases";
constexpr const wchar_t* kChangelogUrl = L"https://github.com/Skeftite/HorizoreWindows/blob/main/CHANGELOG.md";
constexpr const wchar_t* kCloneCommand = L"git clone https://github.com/Skeftite/HorizoreWindows.git";

constexpr UINT WM_APP_UPDATE_RESULT = WM_APP + 40;

// ---- Update check ---------------------------------------------------------------------------------------

std::string jsonValue(const std::string& body, const std::string& key) {
    const std::string pattern = "\"" + key + "\":";
    size_t p = body.find(pattern);
    if (p == std::string::npos) return "";
    p += pattern.size();
    while (p < body.size() && body[p] == ' ') p++;
    if (p >= body.size() || body[p] != '"') return "";
    std::string out;
    for (p++; p < body.size() && body[p] != '"'; p++) {
        if (body[p] != '\\') { out += body[p]; continue; }
        if (++p >= body.size()) break;
        switch (body[p]) {
            case 'n': out += '\n'; break;
            case 'r': break;
            case 't': out += ' '; break;
            case 'u': {
                if (p + 4 >= body.size()) break;
                unsigned cp = '?';
                try { cp = static_cast<unsigned>(std::stoul(body.substr(p + 1, 4), nullptr, 16)); } catch (...) {}
                p += 4;
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                break;
            }
            default: out += body[p]; break;
        }
    }
    return out;
}

std::string httpGet(const std::wstring& path, std::string& error) {
    std::string body;
    HINTERNET session = WinHttpOpen(L"Horizore", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { error = "No network"; return body; }
    WinHttpSetTimeouts(session, 8000, 8000, 8000, 8000);
    HINTERNET connect = WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        const std::wstring key = widen(kPublicKey);
        const std::wstring headers = L"apikey: " + key + L"\r\nAuthorization: Bearer " + key + L"\r\n";
        WinHttpAddRequestHeaders(request, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof status;
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &size, WINHTTP_NO_HEADER_INDEX);
            if (status != 200) error = "The update server answered " + std::to_string(status);
            for (;;) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(request, &available) || available == 0) break;
                std::string chunk(available, '\0');
                DWORD read = 0;
                if (!WinHttpReadData(request, &chunk[0], available, &read) || read == 0) break;
                body.append(chunk, 0, read);
            }
        } else {
            error = "Could not reach the update server";
        }
    } else {
        error = "Could not reach the update server";
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

/// The releases are named Horizore-<version>.exe (x64) and Horizore-<version>-arm64.exe; the table has one link
/// (the x64 one), so the ARM64 build derives its own from it.
std::string urlForThisBuild(const std::string& url) {
    if (std::string(architecture()) != "arm64") return url;
    const std::string ext = ".exe";
    if (url.size() > ext.size() && url.compare(url.size() - ext.size(), ext.size(), ext) == 0 && url.find("arm64") == std::string::npos) {
        return url.substr(0, url.size() - ext.size()) + "-arm64.exe";
    }
    return url;
}

// ---- The window --------------------------------------------------------------------------------------------

enum Id : int {
    ID_NAV0 = 3000,  // 3000...3003
    ID_AUTO = 3010, ID_RESETLAYOUT,
    ID_THEME, ID_SPACE, ID_SPACERESET,
    ID_CHECK, ID_DOWNLOAD, ID_CHANGELOG,
    ID_GITHUB, ID_RELEASES, ID_COPY,
    ID_LABEL_BASE = 3100  // static texts get ids from here
};

struct Item {
    HWND hwnd;
    int page;
    int x, y, w, h;
};

struct State {
    Context ctx;
    HWND hwnd = nullptr;
    int page = 0;
    std::vector<Item> items;
    HWND nav[4] = {};
    HWND resultLabel = nullptr, lastLabel = nullptr, downloadButton = nullptr, autoButton = nullptr, themeCombo = nullptr, copyButton = nullptr;
    bool checking = false;
    UpdateInfo info;
    time_t lastChecked = 0;
    bool haveInfo = false;
} gS;

float scale() { return dpiScale(gS.hwnd); }
int px(int v) { return static_cast<int>(std::lround(v * scale())); }

std::wstring osVersion() {
    wchar_t build[32] = {}, display[32] = {};
    DWORD sb = sizeof build, sd = sizeof display;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &sb);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion", RRF_RT_REG_SZ, nullptr, display, &sd);
    const int number = _wtoi(build);
    std::wstring s = number >= 22000 ? L"Windows 11" : L"Windows 10";
    if (display[0]) s += std::wstring(L" ") + display;
    if (build[0]) s += std::wstring(L" (build ") + build + L")";
    return s;
}

HWND addItem(int page, const wchar_t* cls, const wchar_t* text, DWORD style, int id, int x, int y, int w, int h, bool bold = false) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 10, 10, gS.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             gS.ctx.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? gS.ctx.boldFont : gS.ctx.font), TRUE);
    gS.items.push_back({c, page, x, y, w, h});
    return c;
}

int gLabelId = ID_LABEL_BASE;
HWND label(int page, const wchar_t* text, int x, int y, int w, int h = 18, bool bold = false) {
    return addItem(page, L"STATIC", text, SS_LEFT | SS_NOPREFIX, gLabelId++, x, y, w, h, bold);
}
HWND button(int page, const wchar_t* text, int id, int x, int y, int w, int h = 30, bool primary = false) {
    HWND b = addItem(page, L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, id, x, y, w, h);
    controls::styleButton(b, primary);
    return b;
}

std::wstring lastCheckedText() {
    if (!gS.lastChecked) return L"";
    wchar_t buf[64];
    tm local{};
    localtime_s(&local, &gS.lastChecked);
    wcsftime(buf, 64, L"Last checked %H:%M", &local);
    return buf;
}

void showResult() {
    std::wstring text;
    bool canDownload = false;
    if (gS.checking) {
        text = L"Checking…";
    } else if (!gS.haveInfo) {
        text = L"Press Check Now to look for a newer version.";
    } else if (!gS.info.ok) {
        text = widen(gS.info.error.empty() ? "Could not check for updates." : gS.info.error) + L". Are you online?";
    } else if (gS.info.newer) {
        text = L"Version " + widen(gS.info.version) + L" is available.\n\n" + widen(gS.info.notes.substr(0, 400));
        canDownload = true;
    } else {
        text = L"You have the latest version (" + widen(kVersion) + L").";
    }
    SetWindowTextW(gS.resultLabel, text.c_str());
    SetWindowTextW(gS.lastLabel, lastCheckedText().c_str());
    EnableWindow(gS.downloadButton, canDownload);
    EnableWindow(GetDlgItem(gS.hwnd, ID_CHECK), !gS.checking);
}

void layoutItems() {
    const int navW = 168;
    for (const Item& it : gS.items) {
        SetWindowPos(it.hwnd, nullptr, px(it.x), px(it.y), px(it.w), px(it.h), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    (void)navW;
}

void selectPage(int page) {
    gS.page = page;
    for (int i = 0; i < 4; i++) controls::setPrimary(gS.nav[i], i == page);
    for (const Item& it : gS.items) {
        const bool navItem = it.page < 0;
        ShowWindow(it.hwnd, navItem || it.page == page ? SW_SHOW : SW_HIDE);
    }
    InvalidateRect(gS.hwnd, nullptr, TRUE);
}

void refreshThemeWidgets() {
    theme::applyToWindow(gS.hwnd);
    theme::applyToControl(gS.themeCombo);
    InvalidateRect(gS.hwnd, nullptr, TRUE);
    for (const Item& it : gS.items) InvalidateRect(it.hwnd, nullptr, TRUE);
}

void updateAutoButton() {
    SetWindowTextW(gS.autoButton, autoCheckEnabled() ? L"Check for updates automatically: On" : L"Check for updates automatically: Off");
}

void build() {
    // Navigation (page -1: always visible)
    const wchar_t* names[4] = {L"General", L"Appearance", L"Updates & Version", L"Source Code"};
    for (int i = 0; i < 4; i++) {
        gS.nav[i] = addItem(-1, L"BUTTON", names[i], BS_OWNERDRAW | WS_TABSTOP | WS_VISIBLE, ID_NAV0 + i, 16, 16 + i * 42, 150, 34);
        controls::styleButton(gS.nav[i], false);
    }
    const int x = 196, w = 392;

    // 0 General
    label(0, L"Updates", x, 18, w, 18, true);
    gS.autoButton = button(0, L"", ID_AUTO, x, 44, 260);
    label(0, L"When Horizore opens and every 30 minutes, it looks for a newer version and tells you if there is one.", x, 82, w, 36);
    label(0, L"Layout", x, 140, w, 18, true);
    button(0, L"Default Layout", ID_RESETLAYOUT, x, 166, 160);
    label(0, L"Puts the three views back in their usual places and sizes.", x, 204, w, 20);

    // 1 Appearance
    label(1, L"App", x, 18, w, 18, true);
    label(1, L"Appearance", x, 50, 90);
    gS.themeCombo = addItem(1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_THEME, x + 100, 46, 200, 120);
    SendMessageW(gS.themeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System"));
    SendMessageW(gS.themeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Light"));
    SendMessageW(gS.themeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Dark"));
    SendMessageW(gS.themeCombo, CB_SETCURSEL, static_cast<int>(theme::mode()), 0);
    label(1, L"System follows the light or dark setting of Windows.", x, 84, w, 20);
    label(1, L"Preview", x, 132, w, 18, true);
    button(1, L"Space Colour…", ID_SPACE, x, 158, 150);
    button(1, L"Reset colour", ID_SPACERESET, x + 160, 158, 150);
    label(1, L"The colour around and between the two worlds in the Preview.", x, 196, w, 20);

    // 2 Updates & Version
    label(2, L"Version", x, 18, w, 18, true);
    label(2, (L"Horizore " + widen(kVersion) + L" (" + widen(architecture()) + L")").c_str(), x, 44, w);
    label(2, osVersion().c_str(), x, 66, w);
    button(2, L"What's new in each version", ID_CHANGELOG, x, 94, 220);
    label(2, L"Updates", x, 150, w, 18, true);
    button(2, L"Check Now", ID_CHECK, x, 176, 130, 30, true);
    gS.downloadButton = button(2, L"Download", ID_DOWNLOAD, x + 140, 176, 130);
    gS.resultLabel = label(2, L"", x, 218, w, 96);
    gS.lastLabel = label(2, L"", x, 322, w);

    // 3 Source Code
    label(3, L"GitHub", x, 18, w, 18, true);
    label(3, L"github.com/Skeftite/HorizoreWindows", x, 44, w);
    button(3, L"Open on GitHub", ID_GITHUB, x, 72, 150);
    button(3, L"All releases", ID_RELEASES, x + 160, 72, 150);
    label(3, L"Clone with git", x, 128, w, 18, true);
    label(3, kCloneCommand, x, 154, w, 36);
    gS.copyButton = button(3, L"Copy", ID_COPY, x, 196, 100);
    label(3, L"The repository has the shared C++ core and the Windows app; CMake builds it (see Windows/README.md).", x, 240, w, 40);
}

void copyToClipboard(const std::wstring& text) {
    if (!OpenClipboard(gS.hwnd)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
}

void startCheck() {
    if (gS.checking) return;
    gS.checking = true;
    showResult();
    const HWND target = gS.hwnd;
    std::thread([target] {
        auto* info = new UpdateInfo(checkForUpdates());
        if (!PostMessageW(target, WM_APP_UPDATE_RESULT, 0, reinterpret_cast<LPARAM>(info))) delete info;
    }).detach();
}

LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == IDCANCEL) { DestroyWindow(hwnd); return 0; }
            if (id >= ID_NAV0 && id < ID_NAV0 + 4) { selectPage(id - ID_NAV0); return 0; }
            if (id == ID_THEME && HIWORD(wp) == CBN_SELCHANGE) {
                theme::setMode(static_cast<theme::Mode>(SendMessageW(gS.themeCombo, CB_GETCURSEL, 0, 0)));
                theme::refresh();
                refreshThemeWidgets();
                if (gS.ctx.themeChanged) gS.ctx.themeChanged();
                return 0;
            }
            if (HIWORD(wp) != BN_CLICKED) break;
            switch (id) {
                case ID_AUTO: theme::setInt(L"AutoUpdateCheck", autoCheckEnabled() ? 0 : 1); updateAutoButton(); break;
                case ID_RESETLAYOUT: if (gS.ctx.resetLayout) gS.ctx.resetLayout(); break;
                case ID_SPACE: if (gS.ctx.pickSpaceColor) gS.ctx.pickSpaceColor(); break;
                case ID_SPACERESET: if (gS.ctx.resetSpaceColor) gS.ctx.resetSpaceColor(); break;
                case ID_CHECK: startCheck(); break;
                case ID_DOWNLOAD:
                    if (gS.haveInfo && gS.info.newer) ShellExecuteW(hwnd, L"open", widen(gS.info.url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                case ID_CHANGELOG: ShellExecuteW(hwnd, L"open", kChangelogUrl, nullptr, nullptr, SW_SHOWNORMAL); break;
                case ID_GITHUB: ShellExecuteW(hwnd, L"open", kRepoUrl, nullptr, nullptr, SW_SHOWNORMAL); break;
                case ID_RELEASES: ShellExecuteW(hwnd, L"open", kReleasesUrl, nullptr, nullptr, SW_SHOWNORMAL); break;
                case ID_COPY:
                    copyToClipboard(kCloneCommand);
                    SetWindowTextW(gS.copyButton, L"Copied");
                    break;
                default: break;
            }
            return 0;
        }
        case WM_APP_UPDATE_RESULT: {
            std::unique_ptr<UpdateInfo> info(reinterpret_cast<UpdateInfo*>(lp));
            gS.info = *info;
            gS.haveInfo = true;
            gS.checking = false;
            gS.lastChecked = time(nullptr);
            showResult();
            return 0;
        }
        case WM_DRAWITEM:
            if (wp >= static_cast<WPARAM>(ID_NAV0)) {
                controls::drawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
                return TRUE;
            }
            break;
        case WM_ERASEBKGND: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wp), &rc, theme::bgBrush());
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, theme::pal().text);
            SetBkColor(dc, theme::pal().bg);
            return reinterpret_cast<LRESULT>(theme::bgBrush());
        }
        case WM_DPICHANGED:
        case WM_SIZE:
            layoutItems();
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (gS.ctx.owner) {
                EnableWindow(gS.ctx.owner, TRUE);
                SetForegroundWindow(gS.ctx.owner);
            }
            gS.hwnd = nullptr;
            gS.items.clear();
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

const char* architecture() {
#if defined(_M_ARM64) || defined(__aarch64__)
    return "arm64";
#else
    return "x64";
#endif
}

bool autoCheckEnabled() { return theme::getInt(L"AutoUpdateCheck", 1) != 0; }

UpdateInfo checkForUpdates() {
    UpdateInfo info;
    std::string error;
    const std::string body = httpGet(L"/rest/v1/releases_windows?select=version,notes,download_url&order=published_at.desc&limit=1", error);
    if (!error.empty()) {
        info.error = error;
        return info;
    }
    info.ok = true;
    info.version = jsonValue(body, "version");
    info.notes = jsonValue(body, "notes");
    info.url = urlForThisBuild(jsonValue(body, "download_url"));
    // hz_version_compare: -1, 0, 1, or 2 if one is not a version
    info.newer = !info.version.empty() && !info.url.empty() && hz_version_compare(kVersion, info.version.c_str()) == -1;
    return info;
}

HWND window() { return gS.hwnd; }

void themeChanged() {
    if (gS.hwnd) refreshThemeWidgets();
}

void show(const Context& context, int page) {
    if (gS.hwnd) {
        selectPage(page);
        SetForegroundWindow(gS.hwnd);
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = proc;
        wc.hInstance = context.instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"HorizoreSettings";
        wc.hIcon = LoadIconW(context.instance, MAKEINTRESOURCEW(102));
        RegisterClassExW(&wc);
        registered = true;
    }
    gS.ctx = context;
    gS.items.clear();
    gLabelId = ID_LABEL_BASE;
    gS.info = {};
    gS.haveInfo = false;
    gS.checking = false;

    const float s = dpiScale(context.owner);
    RECT rc{0, 0, static_cast<LONG>(std::lround(620 * s)), static_cast<LONG>(std::lround(400 * s))};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&rc, style, FALSE, WS_EX_DLGMODALFRAME, GetDpiForWindow(context.owner));
    RECT owner;
    GetWindowRect(context.owner, &owner);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    const int x = owner.left + ((owner.right - owner.left) - w) / 2, y = owner.top + ((owner.bottom - owner.top) - h) / 2;
    gS.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"HorizoreSettings", L"Settings", style, x, y, w, h, context.owner, nullptr,
                              context.instance, nullptr);
    if (!gS.hwnd) return;
    build();
    updateAutoButton();
    showResult();
    layoutItems();
    selectPage(page);
    theme::applyToWindow(gS.hwnd);
    theme::applyToControl(gS.themeCombo);
    EnableWindow(context.owner, FALSE);
    ShowWindow(gS.hwnd, SW_SHOW);
    SetFocus(gS.nav[page]);
}

}  // namespace app::settings

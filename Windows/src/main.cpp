// Horizore for Windows: the main window. It holds the three views (POV1, Preview, POV2), the panel with
// the wormhole settings and the objects, the menus, and the project files. What Horizore does is decided
// by the shared C++ core (Core/); this file only shows it and passes input to it.

#include "common.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <cstdio>
#include <cwchar>
#include <fstream>
#include <future>
#include <memory>
#include <sstream>
#include <thread>
#include <vector>

#include "controls.h"
#include "graphics.h"
#include "pov_view.h"
#include "preview_view.h"
#include "resource.h"
#include "settings.h"
#include "theme.h"

namespace {

using namespace app;

// ---- Command ids (menus, buttons and shortcuts share them) -----------------------------------------

enum Command : int {
    IDM_OPEN = 1100, IDM_SAVE, IDM_SAVEAS, IDM_EXIT,
    IDM_ADD_CUBE, IDM_ADD_SPHERE, IDM_ADD_CYLINDER, IDM_SELECT_NEXT, IDM_DESELECT, IDM_SEND, IDM_RETURN, IDM_DUPLICATE,
    IDM_BIGGER, IDM_SMALLER, IDM_DELETE, IDM_DELETE_ALL,
    IDM_CAM_RESET, IDM_CAM_FACE, IDM_CAM_TURN, IDM_CAM_WORLD_A, IDM_CAM_WORLD_B,
    IDM_WIDER, IDM_NARROWER, IDM_LONGER, IDM_SHORTER, IDM_SHARPER, IDM_GENTLER,
    IDM_ENLARGE_POV1, IDM_ENLARGE_PREVIEW, IDM_ENLARGE_POV2, IDM_DEFAULT_ARRANGEMENT,
    IDM_HELP, IDM_ABOUT, IDM_SETTINGS,
    IDM_SHAPE_BASE = 1200,   // + shape 0...3
    IDM_LAYOUT_BASE = 1210,  // + layout 0...2
    IDM_PRESET_BASE = 1220,  // + preset index
    // Controls that are not menu items
    IDC_PRESET = 1300, IDC_SHAPE, IDC_SHARP, IDC_LENGTH, IDC_RADIUS, IDC_REACH, IDC_SPACE_COLOR, IDC_SPACE_RESET, IDC_LAYOUT,
    IDC_SHARP_LABEL, IDC_LENGTH_LABEL, IDC_RADIUS_LABEL, IDC_REACH_LABEL, IDC_SELECTION, IDC_SELECTION_POS,
    IDC_PRESET_LABEL, IDC_SHAPE_LABEL, IDC_LAYOUT_LABEL
};

constexpr UINT WM_APP_SHADERS = WM_APP + 1;
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT_PTR kPanelTimer = 2;
constexpr UINT_PTR kUpdateTimer = 3;
constexpr UINT WM_APP_UPDATE = WM_APP + 2;

struct Control {
    HWND hwnd;
    int x, y, w, h;  // logical (96-dpi) units, relative to the panel
    bool bold;
};

struct Slider {
    int id;
    int labelId;
    const char* name;
    int key;       // HZ_SHARPNESS...
    double scale;  // trackbar units per value
    double lo, hi;
};

const Slider kSliders[] = {
    {IDC_SHARP, IDC_SHARP_LABEL, "Sharpness", HZ_SHARPNESS, 1000, 0, 1},
    {IDC_LENGTH, IDC_LENGTH_LABEL, "Length", HZ_LENGTH, 10, 0, 30},
    {IDC_RADIUS, IDC_RADIUS_LABEL, "Radius", HZ_RADIUS, 100, 0.5, 4},
    {IDC_REACH, IDC_REACH_LABEL, "Reach", HZ_REACH, 1, 0, 100},
};

struct App {
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    HZModel* model = nullptr;
    PovView* pov[2] = {nullptr, nullptr};
    PreviewView* preview = nullptr;
    int activeCam = 0;

    HFONT font = nullptr;
    HFONT boldFont = nullptr;
    std::vector<Control> controls;
    HACCEL accelerators = nullptr;
    bool updating = false;

    std::wstring filePath;
    std::future<void> shaderTask;
    std::string shaderError;
    bool shadersFailed = false;

    // Layout (client pixels)
    RECT panelRect{};
    RECT statusRect{};
    RECT slotRect[3]{};
    RECT barRect[2]{};
    bool barVertical[2]{};
    int dragBar = -1;
    int dragHeader = -1;
    std::wstring lastStatus;
    std::string notifiedVersion;  // the update already announced this session
    std::wstring updateStatus;    // shown in the status bar while a newer version is available
} gApp;

// ---- Helpers ---------------------------------------------------------------------------------------

float scale() { return dpiScale(gApp.hwnd); }
int px(int logical) { return static_cast<int>(std::lround(logical * scale())); }

HWND viewWindow(int view) {
    if (view == 0) return gApp.pov[0] ? gApp.pov[0]->hwnd() : nullptr;
    if (view == 1) return gApp.preview ? gApp.preview->hwnd() : nullptr;
    return gApp.pov[1] ? gApp.pov[1]->hwnd() : nullptr;
}

void setTextIfChanged(HWND h, const std::wstring& text) {
    wchar_t current[256] = {};
    GetWindowTextW(h, current, 256);
    if (text != current) SetWindowTextW(h, text.c_str());
}

HWND ctl(int id) { return GetDlgItem(gApp.hwnd, id); }

std::string isoNow() {
    SYSTEMTIME t;
    GetSystemTime(&t);
    char buf[32];
    snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

// ---- Layout of the three views (port of MinimapGridLayout) ------------------------------------------

constexpr int kHeaderHeight = 24;
constexpr int kHandle = 12;

void computeFrames() {
    RECT rc;
    GetClientRect(gApp.hwnd, &rc);
    const int panelW = px(320), statusH = px(26);
    gApp.panelRect = {0, 0, panelW, rc.bottom - statusH};
    gApp.statusRect = {0, rc.bottom - statusH, rc.right, rc.bottom};
    const double ax = panelW, ay = 0;
    const double aw = std::max<double>(rc.right - panelW, 1), ah = std::max<double>(rc.bottom - statusH, 1);
    const double h = px(kHandle);
    const int mode = hz_get_layout(gApp.model);
    double weights[3];
    for (int i = 0; i < 3; i++) weights[i] = hz_layout_weight(gApp.model, i);
    auto set = [](RECT& r, double x, double y, double w, double hh) {
        r = {static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y)), static_cast<LONG>(std::lround(x + w)),
             static_cast<LONG>(std::lround(y + hh))};
    };

    if (mode == 1 || mode == 2) {  // side by side, stacked
        const bool horizontal = mode == 1;
        const double minimum = px(horizontal ? 180 : 130);
        const double axis = horizontal ? aw : ah;
        const double usable = std::max(axis - 2 * h, minimum * 3);
        const double total = std::max(weights[0] + weights[1] + weights[2], 0.001);
        double lengths[3], sum = 0;
        for (int i = 0; i < 3; i++) {
            lengths[i] = std::max(weights[i] / total * usable, minimum);
            sum += lengths[i];
        }
        for (double& l : lengths) l = l * usable / sum;
        double pos = 0;
        for (int i = 0; i < 3; i++) {
            if (horizontal) set(gApp.slotRect[i], ax + pos, ay, lengths[i], ah);
            else set(gApp.slotRect[i], ax, ay + pos, aw, lengths[i]);
            pos += lengths[i];
            if (i < 2) {
                if (horizontal) set(gApp.barRect[i], ax + pos, ay, h, ah);
                else set(gApp.barRect[i], ax, ay + pos, aw, h);
                gApp.barVertical[i] = horizontal;
                pos += h;
            }
        }
    } else {  // one large view on the left, the other two stacked on the right
        const double minMain = px(320), minSide = px(220);
        const double usableW = std::max(aw - h, minMain + minSide);
        const double mainW = std::min(std::max(usableW * hz_focus_main_share(gApp.model), minMain), usableW - minSide);
        const double sideW = usableW - mainW;
        const double availH = std::max(ah - h, static_cast<double>(px(260)));
        const double minPart = px(130);
        const double topH = std::min(std::max(availH * hz_focus_side_split(gApp.model), minPart), availH - minPart);
        const double bottomH = availH - topH;
        set(gApp.slotRect[0], ax, ay, mainW, ah);
        set(gApp.slotRect[1], ax + mainW + h, ay, sideW, topH);
        set(gApp.slotRect[2], ax + mainW + h, ay + topH + h, sideW, bottomH);
        set(gApp.barRect[0], ax + mainW, ay, h, ah);
        set(gApp.barRect[1], ax + mainW + h, ay + topH, sideW, h);
        gApp.barVertical[0] = true;
        gApp.barVertical[1] = false;
    }
}

void applyLayout() {
    computeFrames();
    HDWP dwp = BeginDeferWindowPos(3);
    for (int slot = 0; slot < 3; slot++) {
        HWND w = viewWindow(hz_layout_slot(gApp.model, slot));
        if (!w) continue;
        const RECT& r = gApp.slotRect[slot];
        const int header = px(kHeaderHeight);
        dwp = DeferWindowPos(dwp, w, nullptr, r.left, r.top + header, r.right - r.left, std::max<int>(r.bottom - r.top - header, 1),
                             SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (dwp) EndDeferWindowPos(dwp);
    InvalidateRect(gApp.hwnd, nullptr, FALSE);
}

// ---- The panel -------------------------------------------------------------------------------------

HWND addControl(const wchar_t* cls, const wchar_t* text, DWORD style, int id, int x, int y, int w, int h, bool bold = false) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, gApp.hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), gApp.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? gApp.boldFont : gApp.font), TRUE);
    gApp.controls.push_back({c, x, y, w, h, bold});
    return c;
}

HWND addLabel(const wchar_t* text, int id, int x, int y, int w, int h = 16, bool bold = false) {
    return addControl(L"STATIC", text, SS_LEFT | SS_NOPREFIX, id, x, y, w, h, bold);
}

HWND addButton(const wchar_t* text, int id, int x, int y, int w, int h = 28, bool primary = false) {
    HWND b = addControl(L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, id, x, y, w, h);
    controls::styleButton(b, primary);
    return b;
}

void addSlider(const Slider& s, int y) {
    addLabel(L"", s.labelId, 12, y, 296);
    HWND t = addControl(L"HorizoreSlider", L"", WS_TABSTOP, s.id, 8, y + 16, 300, 26);
    SendMessageW(t, controls::HZS_SETRANGE, static_cast<WPARAM>(std::lround(s.lo * s.scale)), static_cast<LPARAM>(std::lround(s.hi * s.scale)));
}

void placeControls() {
    HDWP dwp = BeginDeferWindowPos(static_cast<int>(gApp.controls.size()));
    for (const Control& c : gApp.controls) {
        dwp = DeferWindowPos(dwp, c.hwnd, nullptr, px(c.x), px(c.y), px(c.w), px(c.h), SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (dwp) EndDeferWindowPos(dwp);
}

void createFonts() {
    if (gApp.font) DeleteObject(gApp.font);
    if (gApp.boldFont) DeleteObject(gApp.boldFont);
    const UINT dpi = GetDpiForWindow(gApp.hwnd);
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi);
    gApp.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW bold = ncm.lfMessageFont;
    bold.lfWeight = FW_BOLD;
    gApp.boldFont = CreateFontIndirectW(&bold);
    for (const Control& c : gApp.controls) {
        SendMessageW(c.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(c.bold ? gApp.boldFont : gApp.font), TRUE);
    }
}

void createPanel() {
    int y = 8;
    addLabel(L"Wormhole Configuration", 0, 12, y, 296, 18, true);
    y += 24;

    addLabel(L"Preset", IDC_PRESET_LABEL, 12, y + 3, 60);
    HWND presets = addControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_PRESET, 76, y, 232, 200);
    SendMessageW(presets, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Choose a preset…"));
    for (int i = 0; i < hz_preset_count(); i++) SendMessageW(presets, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(hz_preset_name(i)).c_str()));
    SendMessageW(presets, CB_SETCURSEL, 0, 0);
    y += 30;

    addLabel(L"Throat shape", IDC_SHAPE_LABEL, 12, y + 3, 60);
    HWND shapes = addControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IDC_SHAPE, 76, y, 232, 200);
    for (int i = 0; i < 4; i++) SendMessageW(shapes, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(hz_shape_name(i)).c_str()));
    y += 34;

    for (const Slider& s : kSliders) {
        addSlider(s, y);
        y += 46;
    }

    addButton(L"Space Colour…", IDC_SPACE_COLOR, 12, y, 140);
    addButton(L"Reset colour", IDC_SPACE_RESET, 160, y, 148);
    y += 36;

    addLabel(L"Layout", IDC_LAYOUT_LABEL, 12, y + 3, 60);
    HWND layouts = addControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_LAYOUT, 76, y, 232, 120);
    for (int i = 0; i < 3; i++) SendMessageW(layouts, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(i == 0 ? L"Main + side" : i == 1 ? L"Side by side" : L"Stacked"));
    y += 38;

    addLabel(L"Objects", 0, 12, y, 296, 18, true);
    y += 22;
    addButton(L"Add Cube", IDM_ADD_CUBE, 12, y, 94);
    addButton(L"Add Sphere", IDM_ADD_SPHERE, 112, y, 94);
    addButton(L"Add Cylinder", IDM_ADD_CYLINDER, 212, y, 96);
    y += 32;
    addLabel(L"", IDC_SELECTION, 12, y, 296, 18, true);
    y += 20;
    addLabel(L"", IDC_SELECTION_POS, 12, y, 296, 32);
    y += 36;
    addButton(L"Send Through", IDM_SEND, 12, y, 144);
    addButton(L"Return to Start", IDM_RETURN, 164, y, 144);
    y += 30;
    addButton(L"Bigger", IDM_BIGGER, 12, y, 94);
    addButton(L"Smaller", IDM_SMALLER, 112, y, 94);
    addButton(L"Duplicate", IDM_DUPLICATE, 212, y, 96);
    y += 30;
    addButton(L"Delete", IDM_DELETE, 12, y, 144);
    addButton(L"Delete All", IDM_DELETE_ALL, 164, y, 144);
    y += 38;

    addLabel(L"Camera (the view under the pointer)", 0, 12, y, 296, 18, true);
    y += 22;
    addButton(L"Reset View", IDM_CAM_RESET, 12, y, 144);
    addButton(L"Turn Around", IDM_CAM_TURN, 164, y, 144);
    y += 30;
    addButton(L"Go to World A", IDM_CAM_WORLD_A, 12, y, 144);
    addButton(L"Go to World B", IDM_CAM_WORLD_B, 164, y, 144);
    y += 30;
    addButton(L"Help", IDM_HELP, 12, y, 144);
    addButton(L"Default Layout", IDM_DEFAULT_ARRANGEMENT, 164, y, 144);
    y += 36;
    addButton(L"Settings…", IDM_SETTINGS, 12, y, 296, 30, true);
}

std::wstring sliderText(const Slider& s, double value) {
    wchar_t buf[96];
    const std::wstring name = widen(s.name);
    if (s.key == HZ_SHARPNESS) swprintf(buf, 96, L"%ls: %d%%", name.c_str(), static_cast<int>(std::lround(value * 100)));
    else if (s.key == HZ_REACH) swprintf(buf, 96, L"%ls: %d%%", name.c_str(), static_cast<int>(std::lround(value)));
    else swprintf(buf, 96, L"%ls: %.1f", name.c_str(), value);
    return buf;
}

void refreshPanel() {
    HZModel* m = gApp.model;
    gApp.updating = true;
    for (const Slider& s : kSliders) {
        const double v = hz_get_double(m, s.key);
        HWND t = ctl(s.id);
        const int pos = static_cast<int>(std::lround(v * s.scale));
        if (static_cast<int>(SendMessageW(t, controls::HZS_GETPOS, 0, 0)) != pos) SendMessageW(t, controls::HZS_SETPOS, static_cast<WPARAM>(pos), 0);
        setTextIfChanged(ctl(s.labelId), sliderText(s, v));
    }
    if (SendMessageW(ctl(IDC_SHAPE), CB_GETCURSEL, 0, 0) != hz_get_shape(m)) SendMessageW(ctl(IDC_SHAPE), CB_SETCURSEL, hz_get_shape(m), 0);
    if (SendMessageW(ctl(IDC_LAYOUT), CB_GETCURSEL, 0, 0) != hz_get_layout(m)) SendMessageW(ctl(IDC_LAYOUT), CB_SETCURSEL, hz_get_layout(m), 0);

    // The selected object
    HZObject o{};
    const int index = hz_object_selected_index(m);
    const bool has = index >= 0 && hz_object_get(m, index, &o);
    if (has) {
        setTextIfChanged(ctl(IDC_SELECTION), widen(o.name) + (o.inOtherWorld ? L" · world B (desert)" : L" · world A (forest)"));
        wchar_t buf[128];
        swprintf(buf, 128, L"x %.1f   y %.1f   z %.1f   size %.1f", o.x, o.y, o.z, o.size);
        setTextIfChanged(ctl(IDC_SELECTION_POS), buf);
    } else {
        setTextIfChanged(ctl(IDC_SELECTION), L"Nothing selected");
        setTextIfChanged(ctl(IDC_SELECTION_POS), L"Click an object in Minimap 1 to select it.");
    }
    for (int id : {IDM_SEND, IDM_RETURN, IDM_BIGGER, IDM_SMALLER, IDM_DUPLICATE, IDM_DELETE}) {
        const bool enable = has && (id != IDM_DUPLICATE || hz_object_can_add(m));
        EnableWindow(ctl(id), enable);
    }
    for (int id : {IDM_ADD_CUBE, IDM_ADD_SPHERE, IDM_ADD_CYLINDER}) EnableWindow(ctl(id), hz_object_can_add(m));
    EnableWindow(ctl(IDM_DELETE_ALL), hz_object_count(m) > 0);
    gApp.updating = false;
}

// ---- Status bar and window title ---------------------------------------------------------------------

std::wstring statusText() {
    if (gApp.shadersFailed) return L"The ray tracer could not start: " + widen(gApp.shaderError.substr(0, 160));
    if (!povShadersReady()) return L"Preparing the ray tracer (first start takes a few seconds)…";
    HZCameraState cs{};
    hz_camera_get(gApp.model, 0, &cs);
    wchar_t buf[192];
    swprintf(buf, 192, L"v%ls (%ls)   |   Minimap 1: world %ls · %.1f from the throat   |   ", widen(kVersion).c_str(),
             widen(settings::architecture()).c_str(), cs.inOtherWorld ? L"B" : L"A", cs.distance);
    HZObject o{};
    const int index = hz_object_selected_index(gApp.model);
    std::wstring tip;
    if (index >= 0 && hz_object_get(gApp.model, index, &o)) tip = widen(o.name) + L" is selected. Drag its arrows in Minimap 1.";
    else if (hz_object_count(gApp.model) == 0) tip = L"Tip: add an object, then push it into the wormhole.";
    else tip = L"Click an object in Minimap 1 to select it. Press W to walk into the wormhole.";
    if (!gApp.updateStatus.empty()) tip = gApp.updateStatus;
    return std::wstring(buf) + tip;
}

void updateTitle() {
    std::wstring name = gApp.filePath.empty() ? L"Untitled" : gApp.filePath.substr(gApp.filePath.find_last_of(L"\\/") + 1);
    if (hz_project_has_unsaved_changes(gApp.model)) name += L" •";
    setTextIfChanged(gApp.hwnd, name + L" — Horizore");
}

// ---- Project files ---------------------------------------------------------------------------------

bool pickFile(bool save, std::wstring& path) {
    wchar_t buf[MAX_PATH * 2] = {};
    if (save && !path.empty()) wcsncpy_s(buf, path.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = gApp.hwnd;
    ofn.lpstrFilter = L"Horizore project (*.whsf)\0*.whsf\0All files\0*.*\0\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(sizeof buf / sizeof buf[0]);
    ofn.lpstrDefExt = L"whsf";
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return false;
    path = buf;
    return true;
}

bool writeProject(const std::wstring& path) {
    const std::string stamp = isoNow();
    const int needed = hz_project_to_json(gApp.model, kVersion, stamp.c_str(), nullptr, 0);
    std::string json(static_cast<size_t>(needed) + 1, '\0');
    hz_project_to_json(gApp.model, kVersion, stamp.c_str(), &json[0], static_cast<int>(json.size()));
    json.resize(static_cast<size_t>(needed));
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        MessageBoxW(gApp.hwnd, L"The file could not be written.", L"Horizore", MB_ICONERROR);
        return false;
    }
    out << json;
    out.close();
    hz_project_mark_saved(gApp.model);
    gApp.filePath = path;
    updateTitle();
    return true;
}

bool saveProjectAs() {
    std::wstring path = gApp.filePath;
    if (!pickFile(true, path)) return false;
    return writeProject(path);
}

bool saveProject() { return gApp.filePath.empty() ? saveProjectAs() : writeProject(gApp.filePath); }

/// Returns false if the user cancelled
bool confirmDiscardChanges() {
    if (!hz_project_has_unsaved_changes(gApp.model)) return true;
    const int answer = MessageBoxW(gApp.hwnd, L"Do you want to save the changes to this project?", L"Horizore",
                                   MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDCANCEL) return false;
    if (answer == IDYES) return saveProject();
    return true;
}

void openProject() {
    if (!confirmDiscardChanges()) return;
    std::wstring path;
    if (!pickFile(false, path)) return;
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    char error[512] = {};
    if (!in || !hz_project_from_json(gApp.model, text.str().c_str(), error, sizeof error)) {
        MessageBoxW(gApp.hwnd, widen(error[0] ? error : "The file could not be read.").c_str(), L"Horizore", MB_ICONWARNING);
        return;
    }
    hz_project_mark_saved(gApp.model);
    gApp.filePath = path;
    applyLayout();
    for (PovView* v : gApp.pov) if (v) v->invalidateFrame();
    refreshPanel();
    updateTitle();
}

// ---- Commands --------------------------------------------------------------------------------------

void selectNext() {
    const int n = hz_object_count(gApp.model);
    if (n == 0) return;
    hz_object_select(gApp.model, (hz_object_selected_index(gApp.model) + 1) % n);
}

void nudge(int key, double delta) { hz_set_double(gApp.model, key, hz_get_double(gApp.model, key) + delta); }

void showHelp() {
    MessageBoxW(gApp.hwnd,
                L"Horizore shows a wormhole between two worlds: A (forest) and B (desert).\n\n"
                L"Minimap 1 and 2 (POV): your eyes.\n"
                L"  • Left-drag: swing around the wormhole while looking at it\n"
                L"  • Right-drag: turn your head\n"
                L"  • W / S: walk forward / back, A / D: strafe, E / Q: up / down\n"
                L"  • Double-click: back to the start\n"
                L"  • Click an object to select it, then drag its coloured arrows to move it\n\n"
                L"Preview: the two worlds as sheets joined by the tunnel. Drag to orbit, double-click to reset.\n\n"
                L"Objects only fit through if they are no wider than the tunnel. Reach below 50% means the tunnel does not "
                L"connect the worlds yet.\n\n"
                L"Drag a view's title bar onto another to swap them; drag the dividers to resize.",
                L"How to use Horizore", MB_OK | MB_ICONINFORMATION);
}

void showAbout() {
    const std::wstring text = L"Horizore " + widen(kVersion) + L" for Windows\nShared core with the macOS app.";
    MessageBoxW(gApp.hwnd, text.c_str(), L"About Horizore", MB_OK | MB_ICONINFORMATION);
}

void pickSpaceColor() {
    static COLORREF custom[16] = {};
    float r, g, b;
    parseHexColor(hz_get_space_color(gApp.model), r, g, b);
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof cc;
    cc.hwndOwner = gApp.hwnd;
    cc.rgbResult = RGB(static_cast<int>(r * 255 + 0.5f), static_cast<int>(g * 255 + 0.5f), static_cast<int>(b * 255 + 0.5f));
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc)) return;
    hz_set_space_color(gApp.model, toHexColor(GetRValue(cc.rgbResult) / 255.f, GetGValue(cc.rgbResult) / 255.f, GetBValue(cc.rgbResult) / 255.f).c_str());
}

/// The system colours or the Appearance choice changed: repaint everything in the new palette
void onThemeChanged() {
    theme::refresh();
    theme::applyToWindow(gApp.hwnd);
    for (int id : {IDC_PRESET, IDC_SHAPE, IDC_LAYOUT}) theme::applyToControl(ctl(id));
    settings::themeChanged();
    RedrawWindow(gApp.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
    DrawMenuBar(gApp.hwnd);
}

void openSettings(int page) {
    settings::Context c;
    c.instance = gApp.instance;
    c.owner = gApp.hwnd;
    c.font = gApp.font;
    c.boldFont = gApp.boldFont;
    c.pickSpaceColor = [] { pickSpaceColor(); };
    c.resetSpaceColor = [] { hz_set_space_color(gApp.model, "#DCDEDC"); };
    c.resetLayout = [] { hz_reset_arrangement(gApp.model); applyLayout(); };
    c.themeChanged = [] { onThemeChanged(); };
    settings::show(c, page);
}

void runCommand(int id) {
    HZModel* m = gApp.model;
    const int cam = gApp.activeCam;
    if (id >= IDM_SHAPE_BASE && id < IDM_SHAPE_BASE + 4) { hz_set_shape(m, id - IDM_SHAPE_BASE); }
    else if (id >= IDM_LAYOUT_BASE && id < IDM_LAYOUT_BASE + 3) { hz_set_layout(m, id - IDM_LAYOUT_BASE); applyLayout(); }
    else if (id >= IDM_PRESET_BASE && id < IDM_PRESET_BASE + hz_preset_count()) { hz_apply_preset(m, id - IDM_PRESET_BASE); }
    else switch (id) {
        case IDM_OPEN: openProject(); break;
        case IDM_SAVE: saveProject(); break;
        case IDM_SAVEAS: saveProjectAs(); break;
        case IDM_EXIT: PostMessageW(gApp.hwnd, WM_CLOSE, 0, 0); break;
        case IDM_ADD_CUBE: hz_object_add(m, 0); break;
        case IDM_ADD_SPHERE: hz_object_add(m, 1); break;
        case IDM_ADD_CYLINDER: hz_object_add(m, 2); break;
        case IDM_SELECT_NEXT: selectNext(); break;
        case IDM_DESELECT: hz_object_select(m, -1); break;
        case IDM_SEND: hz_object_send_selected_through(m); break;
        case IDM_RETURN: hz_object_reset_selected(m); break;
        case IDM_DUPLICATE: hz_object_duplicate_selected(m); break;
        case IDM_BIGGER: hz_object_resize_selected(m, 0.2); break;
        case IDM_SMALLER: hz_object_resize_selected(m, -0.2); break;
        case IDM_DELETE: if (hz_object_selected_index(m) >= 0) hz_object_remove(m, hz_object_selected_index(m)); break;
        case IDM_DELETE_ALL: hz_object_remove_all(m); break;
        case IDM_CAM_RESET: hz_camera_reset(m, cam); break;
        case IDM_CAM_FACE: hz_camera_orbit(m, cam, 0, 0); break;
        case IDM_CAM_TURN: hz_camera_turn_around(m, cam); break;
        case IDM_CAM_WORLD_A: hz_camera_jump(m, cam, 0); break;
        case IDM_CAM_WORLD_B: hz_camera_jump(m, cam, 1); break;
        case IDM_WIDER: nudge(HZ_RADIUS, 0.25); break;
        case IDM_NARROWER: nudge(HZ_RADIUS, -0.25); break;
        case IDM_LONGER: nudge(HZ_LENGTH, 2); break;
        case IDM_SHORTER: nudge(HZ_LENGTH, -2); break;
        case IDM_SHARPER: nudge(HZ_SHARPNESS, 0.1); break;
        case IDM_GENTLER: nudge(HZ_SHARPNESS, -0.1); break;
        case IDM_ENLARGE_POV1: hz_enlarge_view(m, 0); applyLayout(); break;
        case IDM_ENLARGE_PREVIEW: hz_enlarge_view(m, 1); applyLayout(); break;
        case IDM_ENLARGE_POV2: hz_enlarge_view(m, 2); applyLayout(); break;
        case IDM_DEFAULT_ARRANGEMENT: hz_reset_arrangement(m); applyLayout(); break;
        case IDM_HELP: showHelp(); break;
        case IDM_ABOUT: showAbout(); break;
        case IDM_SETTINGS: openSettings(0); break;
        case IDC_SPACE_COLOR: pickSpaceColor(); break;
        case IDC_SPACE_RESET: hz_set_space_color(m, "#DCDEDC"); break;
        default: break;
    }
    refreshPanel();
    updateTitle();
}

// ---- Menus and shortcuts ---------------------------------------------------------------------------

HMENU createMenus() {
    HMENU bar = CreateMenu();
    auto add = [](HMENU menu, int id, const wchar_t* text) { AppendMenuW(menu, MF_STRING, id, text); };
    auto sep = [](HMENU menu) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); };

    HMENU file = CreatePopupMenu();
    add(file, IDM_OPEN, L"&Open…\tCtrl+O");
    add(file, IDM_SAVE, L"&Save\tCtrl+S");
    add(file, IDM_SAVEAS, L"Save &As…\tCtrl+Shift+S");
    sep(file);
    add(file, IDM_SETTINGS, L"Se&ttings…\tCtrl+,");
    sep(file);
    add(file, IDM_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

    HMENU object = CreatePopupMenu();
    add(object, IDM_ADD_CUBE, L"Add Cube\tCtrl+1");
    add(object, IDM_ADD_SPHERE, L"Add Sphere\tCtrl+2");
    add(object, IDM_ADD_CYLINDER, L"Add Cylinder\tCtrl+3");
    sep(object);
    add(object, IDM_SELECT_NEXT, L"Select Next\tCtrl+]");
    add(object, IDM_DESELECT, L"Deselect\tCtrl+Shift+D");
    sep(object);
    add(object, IDM_SEND, L"Send Through Wormhole\tCtrl+Enter");
    add(object, IDM_RETURN, L"Return to Start");
    add(object, IDM_DUPLICATE, L"Duplicate\tCtrl+D");
    add(object, IDM_BIGGER, L"Make Bigger\tCtrl+Alt+=");
    add(object, IDM_SMALLER, L"Make Smaller\tCtrl+Alt+-");
    sep(object);
    add(object, IDM_DELETE, L"Delete Selected\tCtrl+Delete");
    add(object, IDM_DELETE_ALL, L"Delete All Objects");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(object), L"&Object");

    HMENU camera = CreatePopupMenu();
    add(camera, IDM_CAM_RESET, L"Reset View\tCtrl+R");
    add(camera, IDM_CAM_FACE, L"Face the Wormhole\tCtrl+Alt+F");
    add(camera, IDM_CAM_TURN, L"Turn Around\tCtrl+Alt+T");
    sep(camera);
    add(camera, IDM_CAM_WORLD_A, L"Go to World A\tCtrl+Alt+A");
    add(camera, IDM_CAM_WORLD_B, L"Go to World B\tCtrl+Alt+B");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(camera), L"&Camera");

    HMENU wormhole = CreatePopupMenu();
    HMENU shapes = CreatePopupMenu();
    for (int i = 0; i < 4; i++) add(shapes, IDM_SHAPE_BASE + i, widen(hz_shape_name(i)).c_str());
    AppendMenuW(wormhole, MF_POPUP, reinterpret_cast<UINT_PTR>(shapes), L"Shape");
    HMENU presets = CreatePopupMenu();
    for (int i = 0; i < hz_preset_count(); i++) add(presets, IDM_PRESET_BASE + i, widen(hz_preset_name(i)).c_str());
    AppendMenuW(wormhole, MF_POPUP, reinterpret_cast<UINT_PTR>(presets), L"Presets");
    sep(wormhole);
    add(wormhole, IDM_WIDER, L"Wider Throat\tCtrl+Alt+]");
    add(wormhole, IDM_NARROWER, L"Narrower Throat\tCtrl+Alt+[");
    add(wormhole, IDM_LONGER, L"Longer Tunnel\tCtrl+Shift+]");
    add(wormhole, IDM_SHORTER, L"Shorter Tunnel\tCtrl+Shift+[");
    add(wormhole, IDM_SHARPER, L"Sharper\tCtrl+Alt+Shift+]");
    add(wormhole, IDM_GENTLER, L"Gentler\tCtrl+Alt+Shift+[");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(wormhole), L"&Wormhole");

    HMENU view = CreatePopupMenu();
    add(view, IDM_LAYOUT_BASE + 0, L"Layout: Main + side");
    add(view, IDM_LAYOUT_BASE + 1, L"Layout: Side by side");
    add(view, IDM_LAYOUT_BASE + 2, L"Layout: Stacked");
    sep(view);
    add(view, IDM_ENLARGE_POV1, L"Enlarge Minimap 1: POV1");
    add(view, IDM_ENLARGE_POV2, L"Enlarge Minimap 2: POV2");
    add(view, IDM_ENLARGE_PREVIEW, L"Enlarge Preview: Embedding");
    add(view, IDM_DEFAULT_ARRANGEMENT, L"Default Arrangement");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");

    HMENU help = CreatePopupMenu();
    add(help, IDM_HELP, L"Horizore Help\tF1");
    add(help, IDM_ABOUT, L"About Horizore");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");
    return bar;
}

HACCEL createAccelerators() {
    const BYTE C = FCONTROL, S = FSHIFT, A = FALT, V = FVIRTKEY;
    ACCEL table[] = {
        {static_cast<BYTE>(V | C), 'O', IDM_OPEN},
        {static_cast<BYTE>(V | C), 'S', IDM_SAVE},
        {static_cast<BYTE>(V | C | S), 'S', IDM_SAVEAS},
        {static_cast<BYTE>(V | C), '1', IDM_ADD_CUBE},
        {static_cast<BYTE>(V | C), '2', IDM_ADD_SPHERE},
        {static_cast<BYTE>(V | C), '3', IDM_ADD_CYLINDER},
        {static_cast<BYTE>(V | C), VK_OEM_6, IDM_SELECT_NEXT},
        {static_cast<BYTE>(V | C | S), 'D', IDM_DESELECT},
        {static_cast<BYTE>(V | C), VK_RETURN, IDM_SEND},
        {static_cast<BYTE>(V | C), 'D', IDM_DUPLICATE},
        {static_cast<BYTE>(V | C | A), VK_OEM_PLUS, IDM_BIGGER},
        {static_cast<BYTE>(V | C | A), VK_OEM_MINUS, IDM_SMALLER},
        {static_cast<BYTE>(V | C), VK_DELETE, IDM_DELETE},
        {static_cast<BYTE>(V | C), 'R', IDM_CAM_RESET},
        {static_cast<BYTE>(V | C | A), 'F', IDM_CAM_FACE},
        {static_cast<BYTE>(V | C | A), 'T', IDM_CAM_TURN},
        {static_cast<BYTE>(V | C | A), 'A', IDM_CAM_WORLD_A},
        {static_cast<BYTE>(V | C | A), 'B', IDM_CAM_WORLD_B},
        {static_cast<BYTE>(V | C | A), VK_OEM_6, IDM_WIDER},
        {static_cast<BYTE>(V | C | A), VK_OEM_4, IDM_NARROWER},
        {static_cast<BYTE>(V | C | S), VK_OEM_6, IDM_LONGER},
        {static_cast<BYTE>(V | C | S), VK_OEM_4, IDM_SHORTER},
        {static_cast<BYTE>(V | C | A | S), VK_OEM_6, IDM_SHARPER},
        {static_cast<BYTE>(V | C | A | S), VK_OEM_4, IDM_GENTLER},
        {static_cast<BYTE>(V | C), VK_OEM_COMMA, IDM_SETTINGS},
        {V, VK_F1, IDM_HELP},
    };
    return CreateAcceleratorTableW(table, static_cast<int>(sizeof table / sizeof table[0]));
}

// ---- Painting: dividers, view headers, status bar --------------------------------------------------

COLORREF headerColor(int view) {
    const bool d = theme::dark();
    switch (view) {
        case 0: return d ? RGB(64, 200, 235) : RGB(0, 150, 190);   // cyan
        case 1: return d ? RGB(255, 166, 60) : RGB(220, 120, 0);   // orange
        default: return d ? RGB(90, 210, 110) : RGB(40, 150, 60);  // green
    }
}

void paintMain(HDC dc) {
    RECT rc;
    GetClientRect(gApp.hwnd, &rc);
    // Everything but the children is painted here: the dividers, the headers above each view and the status bar
    const theme::Palette& pal = theme::pal();
    HBRUSH face = theme::bgBrush();
    HBRUSH headerBrush = CreateSolidBrush(pal.header);
    FillRect(dc, &rc, face);
    FillRect(dc, &gApp.statusRect, headerBrush);
    HFONT old = static_cast<HFONT>(SelectObject(dc, gApp.font));
    SetBkMode(dc, TRANSPARENT);

    const int header = px(kHeaderHeight);
    for (int slot = 0; slot < 3; slot++) {
        const int view = hz_layout_slot(gApp.model, slot);
        const RECT& r = gApp.slotRect[slot];
        RECT bar{r.left, r.top, r.right, r.top + header};
        FillRect(dc, &bar, headerBrush);
        SelectObject(dc, gApp.boldFont);
        SetTextColor(dc, headerColor(view));
        RECT title{r.left + px(8), r.top, r.right - px(8), r.top + header};
        std::wstring name = L"≡  " + widen(hz_view_title(view));
        DrawTextW(dc, name.c_str(), -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, gApp.font);
        SetTextColor(dc, pal.textDim);
        std::wstring sub = widen(hz_view_subtitle(view));
        DrawTextW(dc, sub.c_str(), -1, &title, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    for (int i = 0; i < 2; i++) {
        FillRect(dc, &gApp.barRect[i], face);
        const RECT& b = gApp.barRect[i];
        const int cx = (b.left + b.right) / 2, cy = (b.top + b.bottom) / 2;
        RECT grip = gApp.barVertical[i] ? RECT{cx - px(1), cy - px(18), cx + px(2), cy + px(18)}
                                        : RECT{cx - px(18), cy - px(1), cx + px(18), cy + px(2)};
        HBRUSH gripBrush = CreateSolidBrush(pal.track);
        FillRect(dc, &grip, gripBrush);
        DeleteObject(gripBrush);
    }

    SetTextColor(dc, pal.text);
    RECT text{gApp.statusRect.left + px(10), gApp.statusRect.top, gApp.statusRect.right - px(10), gApp.statusRect.bottom};
    const std::wstring status = statusText();
    DrawTextW(dc, status.c_str(), -1, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    gApp.lastStatus = status;
    DeleteObject(headerBrush);

    // The panel's background
    RECT panel = gApp.panelRect;
    FillRect(dc, &panel, face);
    SelectObject(dc, old);
}

double clampd(double x, double lo, double hi) { return std::min(std::max(x, lo), hi); }

int barAt(POINT p) {
    for (int i = 0; i < 2; i++) {
        if (PtInRect(&gApp.barRect[i], p)) return i;
    }
    return -1;
}

int headerAt(POINT p) {
    for (int slot = 0; slot < 3; slot++) {
        const RECT& r = gApp.slotRect[slot];
        RECT header{r.left, r.top, r.right, r.top + px(kHeaderHeight)};
        if (PtInRect(&header, p)) return slot;
    }
    return -1;
}

int slotAt(POINT p) {
    for (int slot = 0; slot < 3; slot++) {
        if (PtInRect(&gApp.slotRect[slot], p)) return slot;
    }
    return -1;
}

/// A divider was dragged to `p` (port of splitHandle in ContentView.swift)
void dragBarTo(int index, POINT p) {
    HZModel* m = gApp.model;
    const int mode = hz_get_layout(m);
    const double h = px(kHandle);
    const double areaX = gApp.panelRect.right, areaW = gApp.statusRect.right - areaX;
    const double areaH = gApp.statusRect.top;
    const double x = p.x - areaX, y = p.y;
    double weights[3];
    for (int i = 0; i < 3; i++) weights[i] = hz_layout_weight(m, i);
    double mainShare = hz_focus_main_share(m), sideSplit = hz_focus_side_split(m);

    if (mode == 0) {
        if (index == 0) mainShare = clampd((x - h / 2) / std::max(areaW - h, 1.0), 0.25, 0.85);
        else sideSplit = clampd((y - h / 2) / std::max(areaH - h, 1.0), 0.15, 0.85);
    } else {
        const bool horizontal = mode == 1;
        const double minimum = px(horizontal ? 180 : 130);
        const double position = horizontal ? x : y;
        double lengths[3];
        for (int i = 0; i < 3; i++) {
            const RECT& r = gApp.slotRect[i];
            lengths[i] = horizontal ? r.right - r.left : r.bottom - r.top;
        }
        const double start = horizontal ? gApp.slotRect[index].left - areaX : gApp.slotRect[index].top;
        const double pair = lengths[index] + lengths[index + 1];
        lengths[index] = std::min(std::max(position - h / 2 - start, minimum), pair - minimum);
        lengths[index + 1] = pair - lengths[index];
        const double total = lengths[0] + lengths[1] + lengths[2];
        for (int i = 0; i < 3; i++) weights[i] = lengths[i] / total;
    }
    hz_set_layout_weights(m, weights[0], weights[1], weights[2], mainShare, sideSplit);
    applyLayout();
}

// ---- Window procedure --------------------------------------------------------------------------------

void renderFrame() {
    if (gApp.pov[0]) gApp.pov[0]->render();
    if (gApp.pov[1]) gApp.pov[1]->render();
    if (gApp.preview) gApp.preview->render();
}

/// Looks for a newer version in the background (when Horizore opens and every 30 minutes, if allowed in Settings)
void startUpdateCheck() {
    if (!settings::autoCheckEnabled()) return;
    const HWND target = gApp.hwnd;
    std::thread([target] {
        auto* info = new settings::UpdateInfo(settings::checkForUpdates());
        if (!PostMessageW(target, WM_APP_UPDATE, 0, reinterpret_cast<LPARAM>(info))) delete info;
    }).detach();
}

/// Tells the user once per version that a newer one is available, and keeps a note in the status bar
void announceUpdate(const settings::UpdateInfo& info) {
    if (!info.ok || !info.newer) {
        gApp.updateStatus.clear();
        return;
    }
    gApp.updateStatus = L"Update available: Horizore " + widen(info.version) + L" (Settings > Updates & Version)";
    if (info.version == gApp.notifiedVersion) return;
    gApp.notifiedVersion = info.version;
    const std::wstring text = L"Horizore " + widen(info.version) + L" is available. You have " + widen(kVersion) + L".\n\n" +
                              widen(info.notes.substr(0, 600)) + L"\n\nOpen the download page?";
    if (MessageBoxW(gApp.hwnd, text.c_str(), L"Horizore update", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
        ShellExecuteW(gApp.hwnd, L"open", widen(info.url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

LRESULT CALLBACK mainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT menuResult = 0;
    if (theme::handleMenuMessage(hwnd, msg, wp, lp, menuResult)) return menuResult;
    switch (msg) {
        case WM_CREATE: {
            gApp.hwnd = hwnd;
            gApp.model = hz_model_new();
            gApp.accelerators = createAccelerators();
            SetMenu(hwnd, createMenus());
            theme::applyToWindow(hwnd);
            createPanel();
            for (int id : {IDC_PRESET, IDC_SHAPE, IDC_LAYOUT}) theme::applyToControl(ctl(id));
            createFonts();
            placeControls();

            for (int i = 0; i < 2; i++) {
                gApp.pov[i] = PovView::create(hwnd, gApp.instance, gApp.model, i);
                if (!gApp.pov[i]) continue;
                gApp.pov[i]->onActivate = [i](PovView*) { gApp.activeCam = i; };
                gApp.pov[i]->onModelChanged = [] { refreshPanel(); updateTitle(); };
            }
            gApp.preview = PreviewView::create(hwnd, gApp.instance, gApp.model);

            // The shader takes a few seconds to compile: do it away from the window so it opens at once
            gApp.shaderTask = std::async(std::launch::async, [hwnd] {
                std::string error;
                const bool ok = compilePovShaders(error);
                gApp.shaderError = error;
                PostMessageW(hwnd, WM_APP_SHADERS, ok ? 1 : 0, 0);
            });

            applyLayout();
            refreshPanel();
            updateTitle();
            SetTimer(hwnd, kFrameTimer, 16, nullptr);
            SetTimer(hwnd, kPanelTimer, 150, nullptr);
            SetTimer(hwnd, kUpdateTimer, 3000, nullptr);  // the first update check, a moment after opening
            return 0;
        }
        case WM_APP_SHADERS:
            gApp.shadersFailed = wp == 0;
            if (gApp.shadersFailed) {
                MessageBoxW(hwnd, widen("The ray-tracing shader could not be compiled:\n\n" + gApp.shaderError.substr(0, 1500)).c_str(),
                            L"Horizore", MB_ICONERROR);
            }
            InvalidateRect(hwnd, &gApp.statusRect, FALSE);
            return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                placeControls();
                applyLayout();
            }
            return 0;
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            createFonts();
            placeControls();
            applyLayout();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lp);
            info->ptMinTrackSize.x = px(1180);
            info->ptMinTrackSize.y = px(780);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            paintMain(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, theme::pal().text);
            SetBkColor(dc, theme::pal().bg);
            return reinterpret_cast<LRESULT>(theme::bgBrush());
        }
        case WM_DRAWITEM:
            controls::drawButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
            return TRUE;
        case WM_NCPAINT:
        case WM_NCACTIVATE: {
            const LRESULT r = DefWindowProcW(hwnd, msg, wp, lp);
            theme::drawMenuBottomLine(hwnd);
            return r;
        }
        case WM_SETTINGCHANGE:
            // The Windows light / dark choice changed
            if (lp && wcscmp(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0 && theme::mode() == theme::Mode::System) onThemeChanged();
            return 0;
        case 0x0320:  // WM_DWMCOLORIZATIONCOLORCHANGED: the accent colour changed
            onThemeChanged();
            return 0;
        case WM_APP_UPDATE: {
            std::unique_ptr<settings::UpdateInfo> info(reinterpret_cast<settings::UpdateInfo*>(lp));
            announceUpdate(*info);
            InvalidateRect(hwnd, &gApp.statusRect, FALSE);
            return 0;
        }
        case WM_TIMER:
            if (wp == kFrameTimer) {
                renderFrame();
            } else if (wp == kUpdateTimer) {
                SetTimer(hwnd, kUpdateTimer, 30 * 60 * 1000, nullptr);  // then every 30 minutes
                startUpdateCheck();
            } else if (wp == kPanelTimer) {
                refreshPanel();
                updateTitle();
                if (statusText() != gApp.lastStatus) InvalidateRect(hwnd, &gApp.statusRect, FALSE);
            }
            return 0;
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (gApp.updating) return 0;
            if (id == IDC_PRESET && code == CBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageW(ctl(IDC_PRESET), CB_GETCURSEL, 0, 0));
                if (sel > 0) hz_apply_preset(gApp.model, sel - 1);
                SendMessageW(ctl(IDC_PRESET), CB_SETCURSEL, 0, 0);
                refreshPanel();
            } else if (id == IDC_SHAPE && code == CBN_SELCHANGE) {
                hz_set_shape(gApp.model, static_cast<int>(SendMessageW(ctl(IDC_SHAPE), CB_GETCURSEL, 0, 0)));
                refreshPanel();
            } else if (id == IDC_LAYOUT && code == CBN_SELCHANGE) {
                hz_set_layout(gApp.model, static_cast<int>(SendMessageW(ctl(IDC_LAYOUT), CB_GETCURSEL, 0, 0)));
                applyLayout();
            } else if (code == BN_CLICKED || code == 0 || code == 1) {  // button, menu item or shortcut
                runCommand(id);
                // Give the keyboard back to the view the pointer is over, so W/A/S/D keep working
                if (gApp.pov[gApp.activeCam]) SetFocus(gApp.pov[gApp.activeCam]->hwnd());
            }
            return 0;
        }
        case WM_HSCROLL: {
            if (gApp.updating) return 0;
            HWND t = reinterpret_cast<HWND>(lp);
            for (const Slider& s : kSliders) {
                if (t != ctl(s.id)) continue;
                const double value = static_cast<double>(SendMessageW(t, controls::HZS_GETPOS, 0, 0)) / s.scale;
                hz_set_double(gApp.model, s.key, value);
                refreshPanel();
                updateTitle();
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            gApp.dragBar = barAt(p);
            gApp.dragHeader = gApp.dragBar < 0 ? headerAt(p) : -1;
            if (gApp.dragBar >= 0 || gApp.dragHeader >= 0) SetCapture(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (gApp.dragBar >= 0) dragBarTo(gApp.dragBar, p);
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (gApp.dragHeader >= 0) {
                // A header dropped on another view swaps the two
                const int target = slotAt(p);
                if (target >= 0 && target != gApp.dragHeader) {
                    hz_swap_views(gApp.model, hz_layout_slot(gApp.model, gApp.dragHeader), hz_layout_slot(gApp.model, target));
                    applyLayout();
                }
            }
            gApp.dragBar = gApp.dragHeader = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        }
        case WM_SETCURSOR: {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            const int bar = gApp.dragBar >= 0 ? gApp.dragBar : barAt(p);
            if (bar >= 0 && LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, gApp.barVertical[bar] ? IDC_SIZEWE : IDC_SIZENS));
                return TRUE;
            }
            break;
        }
        case WM_CLOSE:
            if (!confirmDiscardChanges()) return 0;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kFrameTimer);
            KillTimer(hwnd, kPanelTimer);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    gApp.instance = instance;
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    theme::init();
    if (!controls::registerControls(instance)) return 1;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = mainProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;  // the window paints its own themed background
    wc.lpszClassName = L"HorizoreMainWindow";
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    RegisterClassExW(&wc);
    if (!PovView::registerClass(instance) || !PreviewView::registerClass(instance)) return 1;

    HWND hwnd = CreateWindowExW(0, L"HorizoreMainWindow", L"Horizore", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                                CW_USEDEFAULT, 1500, 900, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (HWND dialog = settings::window(); dialog && IsDialogMessageW(dialog, &msg)) continue;
        if (gApp.accelerators && TranslateAcceleratorW(hwnd, gApp.accelerators, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (gApp.shaderTask.valid()) gApp.shaderTask.wait();
    hz_model_free(gApp.model);
    controls::shutdown();
    return static_cast<int>(msg.wParam);
}

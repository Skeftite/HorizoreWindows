#include "controls.h"

#include <commctrl.h>

#include <algorithm>

// GDI+ needs PROPID (not in the lean windows.h) and uses min and max, which NOMINMAX removed
#include <objidl.h>
using std::max;
using std::min;
#include <gdiplus.h>

#include "theme.h"

namespace app::controls {

namespace {

ULONG_PTR gGdiplusToken = 0;

Gdiplus::Color toColor(COLORREF c, BYTE alpha = 255) { return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c)); }

void roundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    const float d = r * 2;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

COLORREF mix(COLORREF a, COLORREF b, double t) {
    auto m = [&](int x, int y) { return static_cast<int>(x + (y - x) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

// ---- Buttons -----------------------------------------------------------------------------------------

constexpr const wchar_t* kHover = L"HorizoreHover";
constexpr const wchar_t* kPrimary = L"HorizorePrimary";

LRESULT CALLBACK buttonProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
        case WM_MOUSEMOVE:
            if (!GetPropW(hwnd, kHover)) {
                SetPropW(hwnd, kHover, reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            RemovePropW(hwnd, kHover);
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            RemovePropW(hwnd, kHover);
            RemovePropW(hwnd, kPrimary);
            RemoveWindowSubclass(hwnd, buttonProc, 1);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// ---- Slider ------------------------------------------------------------------------------------------

struct SliderState {
    int lo = 0, hi = 100, pos = 0;
    bool hover = false, drag = false;
};

SliderState* state(HWND h) { return reinterpret_cast<SliderState*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

float thumbRadius(HWND h) { return 8.f * dpiScale(h); }

float posToX(HWND h, const SliderState& s, float width) {
    const float m = thumbRadius(h) + 2.f;
    const float span = std::max(width - 2 * m, 1.f);
    const float t = s.hi > s.lo ? static_cast<float>(s.pos - s.lo) / static_cast<float>(s.hi - s.lo) : 0.f;
    return m + span * t;
}

int xToPos(HWND h, const SliderState& s, float width, int x) {
    const float m = thumbRadius(h) + 2.f;
    const float span = std::max(width - 2 * m, 1.f);
    const float t = std::min(std::max((static_cast<float>(x) - m) / span, 0.f), 1.f);
    return s.lo + static_cast<int>(std::lround(t * static_cast<float>(s.hi - s.lo)));
}

void notifyParent(HWND h, WORD code) {
    SendMessageW(GetParent(h), WM_HSCROLL, MAKEWPARAM(code, 0), reinterpret_cast<LPARAM>(h));
}

void paintSlider(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    const int w = rc.right, hgt = rc.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, hgt);
    HGDIOBJ old = SelectObject(mem, bmp);
    FillRect(mem, &rc, theme::bgBrush());

    SliderState* s = state(h);
    if (s) {
        const theme::Palette& p = theme::pal();
        const bool enabled = IsWindowEnabled(h) != 0;
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        const float scale = dpiScale(h);
        const float cy = static_cast<float>(hgt) / 2.f;
        const float trackH = 4.f * scale;
        const float m = thumbRadius(h) + 2.f;
        const float x0 = m, x1 = static_cast<float>(w) - m;
        const float tx = posToX(h, *s, static_cast<float>(w));

        // Empty track, then the filled part up to the thumb
        Gdiplus::GraphicsPath track;
        roundedRect(track, x0, cy - trackH / 2, std::max(x1 - x0, 1.f), trackH, trackH / 2);
        Gdiplus::SolidBrush trackBrush(toColor(p.track));
        g.FillPath(&trackBrush, &track);
        if (tx > x0) {
            Gdiplus::GraphicsPath fill;
            roundedRect(fill, x0, cy - trackH / 2, tx - x0, trackH, trackH / 2);
            Gdiplus::SolidBrush fillBrush(toColor(enabled ? p.accent : p.textDim));
            g.FillPath(&fillBrush, &fill);
        }

        // Round thumb with a soft border; a little bigger while hovered or dragged
        float r = thumbRadius(h) * (s->drag ? 1.0f : (s->hover ? 0.95f : 0.85f));
        Gdiplus::SolidBrush shadow(toColor(RGB(0, 0, 0), theme::dark() ? 90 : 40));
        g.FillEllipse(&shadow, tx - r, cy - r + 1.f * scale, 2 * r, 2 * r);
        Gdiplus::SolidBrush thumbBrush(toColor(theme::dark() ? mix(p.button, RGB(255, 255, 255), 0.55) : RGB(255, 255, 255)));
        g.FillEllipse(&thumbBrush, tx - r, cy - r, 2 * r, 2 * r);
        Gdiplus::Pen ring(toColor(enabled ? p.accent : p.border), (GetFocus() == h ? 2.5f : 1.5f) * scale);
        g.DrawEllipse(&ring, tx - r, cy - r, 2 * r, 2 * r);
    }

    BitBlt(dc, 0, 0, w, hgt, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
}

LRESULT CALLBACK sliderProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    SliderState* s = state(h);
    switch (msg) {
        case WM_NCCREATE:
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(new SliderState()));
            break;
        case WM_NCDESTROY:
            delete s;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paintSlider(h);
            return 0;
        case HZS_SETRANGE:
            if (s) {
                s->lo = static_cast<int>(wp);
                s->hi = std::max(static_cast<int>(lp), s->lo + 1);
                s->pos = std::min(std::max(s->pos, s->lo), s->hi);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case HZS_SETPOS:
            if (s && !s->drag) {
                const int pos = std::min(std::max(static_cast<int>(wp), s->lo), s->hi);
                if (pos != s->pos) {
                    s->pos = pos;
                    InvalidateRect(h, nullptr, FALSE);
                }
            }
            return 0;
        case HZS_GETPOS:
            return s ? s->pos : 0;
        case WM_ENABLE:
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_MOUSEMOVE:
            if (s) {
                RECT rc;
                GetClientRect(h, &rc);
                if (!s->hover) {
                    s->hover = true;
                    TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, h, 0};
                    TrackMouseEvent(&tme);
                    InvalidateRect(h, nullptr, FALSE);
                }
                if (s->drag) {
                    const int pos = xToPos(h, *s, static_cast<float>(rc.right), static_cast<short>(LOWORD(lp)));
                    if (pos != s->pos) {
                        s->pos = pos;
                        InvalidateRect(h, nullptr, FALSE);
                        notifyParent(h, SB_THUMBTRACK);
                    }
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            if (s) {
                s->hover = false;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (s && IsWindowEnabled(h)) {
                SetFocus(h);
                SetCapture(h);
                s->drag = true;
                RECT rc;
                GetClientRect(h, &rc);
                const int pos = xToPos(h, *s, static_cast<float>(rc.right), static_cast<short>(LOWORD(lp)));
                if (pos != s->pos) {
                    s->pos = pos;
                    notifyParent(h, SB_THUMBTRACK);
                }
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (s && s->drag) {
                s->drag = false;
                if (GetCapture() == h) ReleaseCapture();
                notifyParent(h, SB_ENDSCROLL);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (s && s->drag) {
                s->drag = false;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_KEYDOWN:
            if (s) {
                const int step = std::max((s->hi - s->lo) / 100, 1);
                int pos = s->pos;
                switch (wp) {
                    case VK_LEFT: case VK_DOWN: pos -= step; break;
                    case VK_RIGHT: case VK_UP: pos += step; break;
                    case VK_HOME: pos = s->lo; break;
                    case VK_END: pos = s->hi; break;
                    default: return DefWindowProcW(h, msg, wp, lp);
                }
                pos = std::min(std::max(pos, s->lo), s->hi);
                if (pos != s->pos) {
                    s->pos = pos;
                    InvalidateRect(h, nullptr, FALSE);
                    notifyParent(h, SB_THUMBTRACK);
                    notifyParent(h, SB_ENDSCROLL);
                }
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

bool registerControls(HINSTANCE instance) {
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gGdiplusToken, &input, nullptr) != Gdiplus::Ok) return false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = sliderProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = L"HorizoreSlider";
    return RegisterClassExW(&wc) != 0;
}

void shutdown() {
    if (gGdiplusToken) Gdiplus::GdiplusShutdown(gGdiplusToken);
    gGdiplusToken = 0;
}

void setPrimary(HWND button, bool primary) {
    if (primary) SetPropW(button, kPrimary, reinterpret_cast<HANDLE>(1));
    else RemovePropW(button, kPrimary);
    InvalidateRect(button, nullptr, FALSE);
}

void styleButton(HWND button, bool primary) {
    setPrimary(button, primary);
    SetWindowSubclass(button, buttonProc, 1, 0);
}

void drawButton(const DRAWITEMSTRUCT* dis) {
    const theme::Palette& p = theme::pal();
    HDC dc = dis->hDC;
    HWND h = dis->hwndItem;
    const RECT rc = dis->rcItem;
    FillRect(dc, &rc, theme::bgBrush());

    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool hover = GetPropW(h, kHover) != nullptr;
    const bool primary = GetPropW(h, kPrimary) != nullptr;
    const bool focus = (dis->itemState & ODS_FOCUS) != 0 && !(dis->itemState & ODS_NOFOCUSRECT);

    COLORREF fill = pressed ? p.buttonPressed : hover ? p.buttonHover : p.button;
    COLORREF border = hover || pressed ? p.accent : p.border;
    COLORREF text = p.text;
    if (primary) {
        fill = pressed ? mix(p.accent, RGB(0, 0, 0), 0.2) : hover ? mix(p.accent, RGB(255, 255, 255), 0.12) : p.accent;
        border = fill;
        text = p.accentText;
    }
    if (disabled) {
        fill = mix(p.bg, p.button, 0.5);
        border = mix(p.bg, p.border, 0.6);
        text = p.textDim;
    }

    {
        const float scale = dpiScale(h);
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        const float x = static_cast<float>(rc.left) + 0.75f, y = static_cast<float>(rc.top) + 0.75f;
        const float w = static_cast<float>(rc.right - rc.left) - 1.5f, hh = static_cast<float>(rc.bottom - rc.top) - 1.5f;
        Gdiplus::GraphicsPath path;
        roundedRect(path, x, y, w, hh, 6.f * scale);
        Gdiplus::SolidBrush brush(toColor(fill));
        g.FillPath(&brush, &path);
        Gdiplus::Pen pen(toColor(border), 1.f * scale);
        g.DrawPath(&pen, &path);
        if (focus && !disabled) {
            Gdiplus::GraphicsPath inner;
            roundedRect(inner, x + 2.5f * scale, y + 2.5f * scale, w - 5.f * scale, hh - 5.f * scale, 4.f * scale);
            Gdiplus::Pen ring(toColor(primary ? p.accentText : p.accent, 200), 1.5f * scale);
            g.DrawPath(&ring, &inner);
        }
    }

    wchar_t label[128] = {};
    GetWindowTextW(h, label, 128);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
    HGDIOBJ old = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    RECT tr = rc;
    if (pressed) OffsetRect(&tr, 0, 1);
    DrawTextW(dc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old);
}

}  // namespace app::controls

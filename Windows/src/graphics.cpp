#include "graphics.h"

#include <wrl/client.h>

#include <map>

using Microsoft::WRL::ComPtr;

namespace app::gfx {

ID2D1Factory* d2dFactory() {
    static ComPtr<ID2D1Factory> factory = [] {
        ComPtr<ID2D1Factory> f;
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, f.GetAddressOf());
        return f;
    }();
    return factory.Get();
}

IDWriteFactory* dwriteFactory() {
    static ComPtr<IDWriteFactory> factory = [] {
        ComPtr<IDWriteFactory> f;
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(f.GetAddressOf()));
        return f;
    }();
    return factory.Get();
}

IDWriteTextFormat* textFormat(float pixels, bool bold, DWRITE_TEXT_ALIGNMENT align) {
    static std::map<int, ComPtr<IDWriteTextFormat>> cache;
    const int key = static_cast<int>(pixels * 10) * 16 + (bold ? 8 : 0) + static_cast<int>(align);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second.Get();
    ComPtr<IDWriteTextFormat> format;
    dwriteFactory()->CreateTextFormat(L"Segoe UI", nullptr, bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, pixels, L"en-us", &format);
    if (format) {
        format->SetTextAlignment(align);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    cache[key] = format;
    return format.Get();
}

void drawText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const std::wstring& text, D2D1_RECT_F rect,
              IDWriteTextFormat* format, D2D1_COLOR_F color) {
    if (!format) return;
    brush->SetColor(color);
    rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, rect, brush);
}

namespace {

struct AxisStyle {
    D2D1_COLOR_F color;
    const wchar_t* label;
};

AxisStyle axisStyle(int axis) {
    switch (axis) {
        case 0: return {rgba(0.86f, 0.22f, 0.28f), L"X"};
        case 1: return {rgba(0.55f, 0.80f, 0.22f), L"Y"};
        default: return {rgba(0.24f, 0.55f, 0.95f), L"Z"};
    }
}

}  // namespace

void drawPovOverlay(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, HZModel* model, int cam,
                    const HZCameraState& state, float width, float height) {
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Move gizmo of the selected object: three arrows like Blender's
    double seg[15] = {};
    const int count = hz_camera_gizmo(model, cam, width, height, seg);
    if (count > 0) {
        for (int i = 0; i < count; i++) {
            const double* s = seg + i * 5;
            const AxisStyle style = axisStyle(static_cast<int>(s[0]));
            const float fx = static_cast<float>(s[1]), fy = static_cast<float>(s[2]);
            const float tx = static_cast<float>(s[3]), ty = static_cast<float>(s[4]);
            brush->SetColor(style.color);
            rt->DrawLine(D2D1::Point2F(fx, fy), D2D1::Point2F(tx, ty), brush, 2.5f);

            const float dx = tx - fx, dy = ty - fy;
            const float len = std::max(std::hypot(dx, dy), 1.f);
            const float ux = dx / len, uy = dy / len;
            const float head = 11.f;
            ComPtr<ID2D1PathGeometry> arrow;
            d2dFactory()->CreatePathGeometry(&arrow);
            ComPtr<ID2D1GeometrySink> sink;
            arrow->Open(&sink);
            sink->BeginFigure(D2D1::Point2F(tx + ux * head * 0.6f, ty + uy * head * 0.6f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(tx - ux * head * 0.4f - uy * head * 0.45f, ty - uy * head * 0.4f + ux * head * 0.45f));
            sink->AddLine(D2D1::Point2F(tx - ux * head * 0.4f + uy * head * 0.45f, ty - uy * head * 0.4f - ux * head * 0.45f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            rt->FillGeometry(arrow.Get(), brush);

            const float lx = tx + ux * 20.f, ly = ty + uy * 20.f;
            drawText(rt, brush, style.label, D2D1::RectF(lx - 15, ly - 10, lx + 15, ly + 10),
                     textFormat(12, true, DWRITE_TEXT_ALIGNMENT_CENTER), style.color);
        }
        brush->SetColor(rgba(1, 1, 1));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(static_cast<float>(seg[1]), static_cast<float>(seg[2])), 3.f, 3.f), brush);
    }

    // Labels, as in the Mac app
    const float pad = 8.f;
    const std::wstring title = std::wstring(cam == 0 ? L"POV1" : L"POV2") + L": WORLD " + (state.inOtherWorld ? L"B" : L"A");
    drawText(rt, brush, title, D2D1::RectF(pad, pad - 2, width / 2, pad + 14), textFormat(11, true),
             state.inOtherWorld ? rgba(1.f, 0.6f, 0.f) : rgba(0.f, 0.85f, 1.f));
    drawText(rt, brush, L"Left-drag orbit · Right-drag look · WASD move · Q/E down/up · click an object, drag its arrows",
             D2D1::RectF(width / 2, pad - 2, width - pad, pad + 14),
             textFormat(10, false, DWRITE_TEXT_ALIGNMENT_TRAILING), rgba(0.6f, 0.6f, 0.6f));

    wchar_t line[96];
    swprintf(line, 96, L"Distance from throat: %.1f", state.distance);
    drawText(rt, brush, line, D2D1::RectF(pad, height - pad - 14, width / 2, height - pad + 2), textFormat(11, false),
             rgba(0.6f, 0.6f, 0.6f));
    swprintf(line, 96, L"Ø: %.1f | Sharpness: %d%%", hz_open_radius(model), static_cast<int>(hz_get_double(model, HZ_SHARPNESS) * 100));
    drawText(rt, brush, line, D2D1::RectF(width / 2, height - pad - 14, width - pad, height - pad + 2),
             textFormat(11, false, DWRITE_TEXT_ALIGNMENT_TRAILING), rgba(0.6f, 0.6f, 0.6f));

    brush->SetColor(rgba(0.f, 0.85f, 1.f, 0.35f));
    rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f), brush, 1.f);
}

}  // namespace app::gfx

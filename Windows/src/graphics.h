// Direct2D / DirectWrite helpers shared by the POV overlay and the Preview.
#pragma once

#include "common.h"

#include <d2d1.h>
#include <dwrite.h>

#include <string>

namespace app::gfx {

ID2D1Factory* d2dFactory();
IDWriteFactory* dwriteFactory();

/// A cached Segoe UI text format (size in pixels)
IDWriteTextFormat* textFormat(float pixels, bool bold, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);

/// Draws text with its centre or edge at `rect` according to the format's alignment
void drawText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const std::wstring& text, D2D1_RECT_F rect,
              IDWriteTextFormat* format, D2D1_COLOR_F color);

inline D2D1_COLOR_F rgba(float r, float g, float b, float a = 1.f) { return D2D1::ColorF(r, g, b, a); }

/// Labels, the move gizmo of the selected object and the border, drawn on top of a POV view
void drawPovOverlay(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, HZModel* model, int cam,
                    const HZCameraState& state, float width, float height);

}  // namespace app::gfx

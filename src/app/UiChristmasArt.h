#pragma once

#include "UiResources.h"
#include <mutex>

namespace serialctl {

enum class ChristmasArt { Garland = 2020, Holly = 2021, Tree = 2022 };

inline void UiDrawChristmasArt(HDC dc, ChristmasArt art, RECT bounds, float opacity = 1.f) {
    if (IsRectEmpty(&bounds) || !RectVisible(dc, &bounds)) return;

    // The terminal rasterizer can paint the tree on its worker. GDI+ image
    // objects are shared across paints, so serialize their read access.
    static std::mutex imageMutex;
    const std::lock_guard<std::mutex> lock(imageMutex);
    static auto *garland = new UiResourceBitmap(static_cast<int>(ChristmasArt::Garland));
    static auto *holly = new UiResourceBitmap(static_cast<int>(ChristmasArt::Holly));
    static auto *tree = new UiResourceBitmap(static_cast<int>(ChristmasArt::Tree));
    auto &asset = art == ChristmasArt::Garland ? *garland : art == ChristmasArt::Holly ? *holly : *tree;
    if (!asset.bitmap) return;
    const int sourceWidth = static_cast<int>(asset.bitmap->GetWidth());
    const int sourceHeight = static_cast<int>(asset.bitmap->GetHeight());
    if (!sourceWidth || !sourceHeight) return;

    const int maxWidth = bounds.right - bounds.left, maxHeight = bounds.bottom - bounds.top;
    const int width = std::min(maxWidth, MulDiv(maxHeight, sourceWidth, sourceHeight));
    const int height = std::min(maxHeight, MulDiv(maxWidth, sourceHeight, sourceWidth));
    if (!width || !height) return;
    const Gdiplus::Rect dest(bounds.left + (maxWidth - width) / 2,
                            bounds.top + (maxHeight - height) / 2, width, height);
    Gdiplus::Graphics graphics(dc);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    Gdiplus::ImageAttributes attributes;
    Gdiplus::ColorMatrix matrix{};
    matrix.m[0][0] = matrix.m[1][1] = matrix.m[2][2] = matrix.m[4][4] = 1.f;
    matrix.m[3][3] = opacity;
    attributes.SetColorMatrix(&matrix);
    attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
    graphics.DrawImage(asset.bitmap.get(), dest, 0, 0, sourceWidth, sourceHeight, Gdiplus::UnitPixel, &attributes);
}

inline void UiDrawChristmasStar(HDC dc, int x, int y, int radius, COLORREF color) {
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float r = static_cast<float>(radius), inner = r * .22f;
    const float cx = static_cast<float>(x), cy = static_cast<float>(y);
    const Gdiplus::PointF points[] = {
        {cx, cy - r}, {cx + inner, cy - inner}, {cx + r, cy}, {cx + inner, cy + inner},
        {cx, cy + r}, {cx - inner, cy + inner}, {cx - r, cy}, {cx - inner, cy - inner},
    };
    Gdiplus::SolidBrush brush(Gdiplus::Color(GetRValue(color), GetGValue(color), GetBValue(color)));
    graphics.FillPolygon(&brush, points, static_cast<INT>(std::size(points)));
}

} // namespace serialctl

#pragma once
#include <algorithm>
#include <climits>
#include <cstdint>
#include <map>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include "UiResources.h"
namespace serialctl {
struct UiColors {
    COLORREF surface, raised, field, text, muted, border, accent, danger, window, accentSoft;
};
enum class UiThemeMode { Light, Dark, Christmas };
// Legacy controls accept a dark flag. The UI thread supplies the seasonal
// light palette; asynchronous terminal frames carry an explicit palette flag.
inline thread_local UiThemeMode UiCurrentTheme = UiThemeMode::Light;

constexpr UiThemeMode UiNextTheme(UiThemeMode mode) {
    return mode == UiThemeMode::Christmas ? UiThemeMode::Dark
        : mode == UiThemeMode::Dark ? UiThemeMode::Light : UiThemeMode::Christmas;
}
inline bool UiIsChristmas() { return UiCurrentTheme == UiThemeMode::Christmas; }
inline UiColors UiTheme(bool dark, bool christmas = UiIsChristmas()) {
    if (!dark && christmas) {
        return {RGB(255, 252, 247), RGB(238, 240, 233), RGB(255, 255, 255), RGB(37, 53, 46),
                RGB(82, 99, 90), RGB(222, 217, 204), RGB(35, 90, 71), RGB(166, 56, 68),
                RGB(246, 243, 236), RGB(228, 238, 231)};
    }
    return dark ? UiColors{RGB(36, 36, 38), RGB(44, 44, 46),  RGB(20, 20, 22),  RGB(245, 245, 247), RGB(152, 152, 157),
                           RGB(58, 58, 60), RGB(31, 79, 216), RGB(255, 69, 58), RGB(28, 28, 30),    RGB(31, 55, 80)}
                : UiColors{RGB(255, 255, 255), RGB(242, 242, 247), RGB(255, 255, 255), RGB(29, 29, 31),
                           RGB(110, 110, 115), RGB(210, 210, 215), RGB(31, 79, 216),   RGB(255, 59, 48),
                           RGB(245, 245, 247), RGB(229, 241, 255)};
}
inline int UiCapsuleRadius(const RECT& r) {return std::max(1L,std::min(r.right-r.left,r.bottom-r.top)/2);}
inline int UiCardRadius(int dpi) { return MulDiv(12, dpi, 96); }
inline int UiControlRadius(int dpi) { return MulDiv(8, dpi, 96); }
inline int UiInnerRadius(int dpi) { return MulDiv(6, dpi, 96); }
inline int UiButtonRadius(const RECT& r, bool /*capsule*/ = true, int /*dpi*/ = 96) {
    return UiCapsuleRadius(r);
}
inline bool UiIsCompactIconRect(const RECT& r, int dpi) {
    const long w = r.right - r.left, h = r.bottom - r.top;
    return w > 0 && h > 0 && w <= h + MulDiv(8, dpi, 96);
}
inline int UiButtonHorizontalPad(const RECT& r, int dpi) {
    if (UiIsCompactIconRect(r, dpi)) return 0;
    const long w = r.right - r.left, h = r.bottom - r.top;
    const int preferred = h >= MulDiv(34, dpi, 96) ? MulDiv(16, dpi, 96) : MulDiv(12, dpi, 96);
    return static_cast<int>(std::min<long>(preferred, std::max<long>(0, (w - 4) / 3)));
}
inline RECT UiCapsuleContentRect(const RECT& r, int dpi) {
    RECT out = r;
    const int padX = UiButtonHorizontalPad(r, dpi);
    out.left += padX;
    out.right -= padX;
    if (out.right < out.left) {
        const long mid = (r.left + r.right) / 2;
        out.left = mid;
        out.right = mid;
    }
    return out;
}
struct UiActionCooldownState {
    std::mutex mutex;
    std::map<std::pair<HWND, UINT_PTR>, ULONGLONG> lastTriggeredAt;
};
inline UiActionCooldownState& UiActionCooldownStore() {
    static UiActionCooldownState store;
    return store;
}
inline void UiResetActionCooldown(HWND hwnd, UINT_PTR actionId = 0) {
    if (!hwnd) return;
    auto& store = UiActionCooldownStore();
    std::lock_guard<std::mutex> lock(store.mutex);
    store.lastTriggeredAt.erase(std::make_pair(hwnd, actionId));
}
inline bool UiTryAcquireActionCooldown(HWND hwnd, UINT_PTR actionId = 0, ULONGLONG cooldownMs = 250) {
    if (!hwnd || cooldownMs == 0) return true;
    auto& store = UiActionCooldownStore();
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(store.mutex);
    if (store.lastTriggeredAt.size() > 128) {
        for (auto it = store.lastTriggeredAt.begin(); it != store.lastTriggeredAt.end(); ) {
            if (!IsWindow(it->first.first) || (now - it->second) > 60000ULL)
                it = store.lastTriggeredAt.erase(it);
            else
                ++it;
        }
    }
    const auto key = std::make_pair(hwnd, actionId);
    auto it = store.lastTriggeredAt.find(key);
    if (it != store.lastTriggeredAt.end() && (now - it->second) < cooldownMs)
        return false;
    store.lastTriggeredAt[key] = now;
    return true;
}
inline COLORREF UiAccentInset() {
    return UiIsChristmas() ? RGB(26, 71, 55) : RGB(25, 63, 175);
}
struct UiButtonColors {
    COLORREF fill, border, ink;
};
inline UiButtonColors UiButtonVisual(const UiColors &c, bool enabled, bool pressed, bool hovered,
                                     bool primary = false) {
    if (!enabled)
        return {c.raised, c.border, c.muted};
    if (pressed)
        return {primary ? UiAccentInset() : c.accent, c.accent, RGB(255, 255, 255)};
    if (primary)
        return {c.accent, c.accent, RGB(255, 255, 255)};
    return {hovered ? c.surface : c.raised, c.border, c.text};
}
inline COLORREF UiAccentInk(bool dark, bool christmas = UiIsChristmas()) {
    return dark ? RGB(101, 149, 255) : christmas ? RGB(35, 90, 71) : RGB(31, 79, 216);
}
inline COLORREF UiFocusInk(bool dark, bool inverse = false) {
    return inverse ? RGB(255, 255, 255) : UiAccentInk(dark);
}
inline void UiFocusOutline(HDC dc, RECT rect, int radius, int dpi, COLORREF color) {
    if (UiRoundedSurface(dc, rect, 0, color, radius, dpi, true)) return;
    const float w = static_cast<float>(rect.right - rect.left - 1), h = static_cast<float>(rect.bottom - rect.top - 1);
    if (w <= 0 || h <= 0) return;
    const float diameter = std::min({static_cast<float>(radius * 2), w, h});
    const float x = rect.left + .5f, y = rect.top + .5f;
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    path.AddArc(x, y, diameter, diameter, 180, 90);
    path.AddArc(x + w - diameter, y, diameter, diameter, 270, 90);
    path.AddArc(x + w - diameter, y + h - diameter, diameter, diameter, 0, 90);
    path.AddArc(x, y + h - diameter, diameter, diameter, 90, 90);
    path.CloseFigure();
    Gdiplus::Pen pen(Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color)),
                     std::max(1.f, static_cast<float>(dpi) / 96));
    graphics.DrawPath(&pen, &path);
}
inline void UiButtonKeyboardFocus(HDC dc, RECT rect, UINT state, int dpi, COLORREF color = RGB(31, 79, 216)) {
    if ((state & ODS_FOCUS) && !(state & (ODS_NOFOCUSRECT | ODS_DISABLED))) {
        // One quiet cue, not a second closed frame inside the button. Keep
        // keyboard focus visible without leaving a blue box after mouse input.
        const COLORREF neutral = color == RGB(255, 255, 255) ? color
            : UiIsChristmas() ? UiAccentInk(false)
            : color == UiAccentInk(true) ? RGB(152, 152, 157) : RGB(110, 110, 115);
        const int center = (rect.left + rect.right) / 2;
        const int half = MulDiv(6, dpi, 96), height = std::max(1, MulDiv(2, dpi, 96));
        const int bottom = rect.bottom - MulDiv(2, dpi, 96);
        UiRoundedSurface(dc, {center - half, bottom - height, center + half, bottom},
                         neutral, neutral, height / 2, dpi);
    }
}
inline COLORREF UiPanelBorder(bool dark) {
    return dark ? RGB(52, 52, 56) : UiIsChristmas() ? RGB(222, 217, 204) : RGB(229, 229, 234);
}
inline UiButtonColors UiFlatIconVisual(const UiColors &c, COLORREF base, bool enabled,
                                       bool pressed, bool hovered) {
    return {enabled && pressed ? c.border : enabled && hovered ? c.raised : base,
            base, enabled ? c.text : c.muted};
}
// AI uses the existing softer surfaces; regular terminal/dialog palettes stay independent.
inline UiColors UiAiTheme(bool dark) {
    auto c = UiTheme(dark);
    c.surface = dark ? c.raised : c.window;
    c.field = UiTheme(dark).surface;
    return c;
}
inline Gdiplus::Color UiColor(COLORREF color) {
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}
// Shared compact utility line glyphs; connection types always use ToolbarIcons.
enum class UiGlyph {
    Clock,
    Plus,
    Document,
    Trash,
    Copy,
    Paste,
    SelectAll,
    Stop,
    Run,
    Edit,
    ChevronRight,
    Diagnostics,
    ChevronDown,
    ChevronLeft,
    Refresh,
    Check,
    Folder,
    Link,
    ChevronUp,
    Command,
    Wrap,
    Pet,
    Save,
    Import,
    Export,
    SessionList,
    Send,
    Pause,
    Disconnect,
    Close,
    ArrowUp,
    Microphone,
    Reconnect,
    ParentFolder
};
inline void UiDrawGlyph(HDC dc, const RECT &bounds, COLORREF color, UiGlyph icon) {
    if (UiResourceGlyph(dc, bounds, color, static_cast<int>(icon)))
        return;
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.TranslateTransform(static_cast<float>(bounds.left), static_cast<float>(bounds.top));
    g.ScaleTransform((bounds.right - bounds.left) / 24.f, (bounds.bottom - bounds.top) / 24.f);
    Gdiplus::Pen pen(UiColor(color), 1.6f);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    auto line = [&](int a, int b, int c, int d) { g.DrawLine(&pen, a, b, c, d); };
    switch (icon) {
    case UiGlyph::Microphone:
        g.DrawEllipse(&pen, 9, 3, 6, 10);
        g.DrawArc(&pen, 6, 6, 12, 12, 0, 180);
        line(12, 18, 12, 21);
        line(9, 21, 15, 21);
        break;
    case UiGlyph::ArrowUp:
        line(12, 19, 12, 5);
        line(6, 11, 12, 5);
        line(12, 5, 18, 11);
        break;
    case UiGlyph::Pause:
        line(8, 5, 8, 19); line(16, 5, 16, 19);
        break;
    case UiGlyph::Disconnect:
        pen.SetWidth(2.4f);
        line(6, 6, 18, 18);
        line(6, 18, 18, 6);
        break;
    case UiGlyph::Reconnect:
        pen.SetWidth(3.1f);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawArc(&pen, 4.5f, 4.5f, 15.f, 15.f, 24.f, 298.f);
        g.DrawLine(&pen, 19.5f, 9.2f, 19.5f, 4.2f);
        g.DrawLine(&pen, 19.5f, 9.2f, 14.5f, 9.2f);
        break;
    case UiGlyph::ParentFolder: {
        pen.SetWidth(2.1f);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        const Gdiplus::PointF stem[3] = {{18.f, 6.f}, {18.f, 14.f}, {6.f, 14.f}};
        const Gdiplus::PointF head[3] = {{10.f, 10.f}, {6.f, 14.f}, {10.f, 18.f}};
        g.DrawLines(&pen, stem, 3);
        g.DrawLines(&pen, head, 3);
        break;
    }
    case UiGlyph::Close:
        pen.SetWidth(2.7f);
        line(6, 6, 18, 18); line(6, 18, 18, 6);
        break;
    case UiGlyph::Clock:
        g.DrawEllipse(&pen, 3, 3, 18, 18);
        line(12, 6, 12, 12);
        line(12, 12, 16, 14);
        break;
    case UiGlyph::Plus:
        line(12, 4, 12, 20);
        line(4, 12, 20, 12);
        break;
    case UiGlyph::Copy:
        g.DrawRectangle(&pen, 8, 3, 12, 15);
        line(5, 7, 4, 7);
        line(4, 7, 4, 21);
        line(4, 21, 16, 21);
        break;
    case UiGlyph::Paste:
        g.DrawRectangle(&pen, 5, 5, 14, 16);
        g.DrawRectangle(&pen, 9, 3, 6, 4);
        break;
    case UiGlyph::Trash:
        line(4, 6, 20, 6);
        line(9, 3, 15, 3);
        line(6, 6, 7, 21);
        line(7, 21, 17, 21);
        line(17, 21, 18, 6);
        line(10, 10, 10, 17);
        line(14, 10, 14, 17);
        break;
    case UiGlyph::SelectAll:
        pen.SetDashStyle(Gdiplus::DashStyleDash);
        g.DrawRectangle(&pen, 4, 4, 16, 16);
        break;
    case UiGlyph::Stop:
        g.DrawRectangle(&pen, 5, 5, 14, 14);
        break;
    case UiGlyph::Check:
        line(5, 12, 9, 16);
        line(9, 16, 19, 6);
        break;
    case UiGlyph::Wrap:
        line(4, 6, 20, 6);
        line(4, 11, 17, 11);
        line(17, 11, 20, 14);
        line(20, 14, 17, 17);
        line(17, 17, 10, 17);
        line(10, 17, 13, 14);
        line(10, 17, 13, 20);
        line(4, 17, 6, 17);
        break;
    default:
        line(6, 3, 15, 3);
        line(15, 3, 20, 8);
        line(20, 8, 20, 21);
        line(20, 21, 6, 21);
        line(6, 21, 6, 3);
        line(15, 3, 15, 8);
        line(15, 8, 20, 8);
        line(9, 12, 17, 12);
        line(9, 16, 15, 16);
        break;
    }
}
// Build a complete owner-drawn item off screen, then publish it with one blit.
// Keep the caller's logical coordinates (list rows need not start at 0,0).
// The destination DC retains its native update/visibility clip on the final blit.
class UiBufferedPaint {
  public:
    UiBufferedPaint(HDC target, const RECT &bounds) : target_(target), bounds_(bounds) {
        if (!target_)
            return;
        savedTarget_ = SaveDC(target_);
        const auto width = static_cast<long long>(bounds.right) - bounds.left;
        const auto height = static_cast<long long>(bounds.bottom) - bounds.top;
        // These painters use pixel coordinates. Preserve the original direct
        // drawing path for an unusual mapped/transformed DC or allocation failure.
        if (width <= 0 || height <= 0 || width > INT_MAX || height > INT_MAX ||
            GetMapMode(target_) != MM_TEXT || GetGraphicsMode(target_) != GM_COMPATIBLE ||
            GetLayout(target_) != 0)
            return;
        width_ = static_cast<int>(width);
        height_ = static_cast<int>(height);
        buffer_ = CreateCompatibleDC(target_);
        if (!buffer_)
            return;
        bitmap_ = CreateCompatibleBitmap(target_, width_, height_);
        if (!bitmap_)
            return;
        previousBitmap_ = SelectObject(buffer_, bitmap_);
        if (!previousBitmap_ || previousBitmap_ == HGDI_ERROR)
            return;
        if (!SetWindowOrgEx(buffer_, bounds.left, bounds.top, nullptr))
            return;
        // Preserve untouched pixels for callbacks which only draw a focus state.
        if (!BitBlt(buffer_, bounds.left, bounds.top, width_, height_,
                    target_, bounds.left, bounds.top, SRCCOPY))
            return;
        SelectObject(buffer_, GetCurrentObject(target_, OBJ_FONT));
        SelectObject(buffer_, GetCurrentObject(target_, OBJ_PEN));
        SelectObject(buffer_, GetCurrentObject(target_, OBJ_BRUSH));
        SetTextColor(buffer_, GetTextColor(target_));
        SetBkColor(buffer_, GetBkColor(target_));
        SetBkMode(buffer_, GetBkMode(target_));
        SetTextAlign(buffer_, GetTextAlign(target_));
        SetPolyFillMode(buffer_, GetPolyFillMode(target_));
        SetROP2(buffer_, GetROP2(target_));
        SetStretchBltMode(buffer_, GetStretchBltMode(target_));
        ready_ = true;
    }
    UiBufferedPaint(const UiBufferedPaint &) = delete;
    UiBufferedPaint &operator=(const UiBufferedPaint &) = delete;
    HDC Dc() const {
        return ready_ ? buffer_ : target_;
    }
    ~UiBufferedPaint() {
        if (ready_)
            BitBlt(target_, bounds_.left, bounds_.top, width_, height_,
                   buffer_, bounds_.left, bounds_.top, SRCCOPY);
        if (previousBitmap_ && previousBitmap_ != HGDI_ERROR)
            SelectObject(buffer_, previousBitmap_);
        if (bitmap_)
            DeleteObject(bitmap_);
        if (buffer_)
            DeleteDC(buffer_);
        if (savedTarget_)
            RestoreDC(target_, savedTarget_);
    }

  private:
    HDC target_ = nullptr, buffer_ = nullptr;
    RECT bounds_{};
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previousBitmap_ = nullptr;
    int savedTarget_ = 0, width_ = 0, height_ = 0;
    bool ready_ = false;
};
inline void UiBox(HDC dc, RECT rect, COLORREF fill, COLORREF border, int radius) {
    if (UiResourceBox(dc, rect, fill, border, radius))
        return;
    const float width = static_cast<float>(rect.right - rect.left - 1);
    const float height = static_cast<float>(rect.bottom - rect.top - 1);
    if (!dc || width <= 0 || height <= 0)
        return;
    // App.cpp owns GDI+ startup/shutdown. The path's 1 px stroke is entirely
    // inside the supplied bounds; callers paint the surrounding surface first.
    const float x = rect.left + 0.5f, y = rect.top + 0.5f;
    const float diameter = std::min(static_cast<float>(std::max(0, radius) * 2), std::min(width, height));
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    if (diameter > 0) {
        path.AddArc(x, y, diameter, diameter, 180, 90);
        path.AddArc(x + width - diameter, y, diameter, diameter, 270, 90);
        path.AddArc(x + width - diameter, y + height - diameter, diameter, diameter, 0, 90);
        path.AddArc(x, y + height - diameter, diameter, diameter, 90, 90);
        path.CloseFigure();
    } else
        path.AddRectangle(Gdiplus::RectF(x, y, width, height));
    Gdiplus::SolidBrush brush(UiColor(fill));
    Gdiplus::Pen pen(UiColor(border), 1.0f);
    graphics.FillPath(&brush, &path);
    graphics.DrawPath(&pen, &path);
}
inline void UiSeparator(HDC dc, int left, int right, int y, COLORREF color) {
    RECT line{left, y, right, y + 1};
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &line, brush);
    DeleteObject(brush);
}
inline void UiCardBox(HDC dc, RECT rect, COLORREF fill, COLORREF border, int radius, bool dark) {
    UiBox(dc, rect, fill, border, radius);
    if (dark && rect.right - rect.left > radius * 2 && rect.bottom - rect.top > 4) {
        const int inset = std::max(2, radius / 2);
        UiSeparator(dc, rect.left + inset, rect.right - inset, rect.top + 1, RGB(68, 68, 72));
    }
}
inline void UiDrawScrollbarThumb(HDC dc, const RECT& thumb, int dpi, const UiColors& c, bool active = false) {
    if (!dc || thumb.right <= thumb.left || thumb.bottom <= thumb.top) return;
    const COLORREF tone = active ? c.muted : c.border;
    const int radius = std::min(UiCapsuleRadius(thumb), std::max(1, MulDiv(3, dpi, 96)));
    UiBox(dc, thumb, tone, tone, radius);
}
inline void UiPolyline(HDC dc, const POINT *points, int count, COLORREF color, float width = 1.0f) {
    if (!dc || !points || count < 2)
        return;
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen pen(UiColor(color), width);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::GraphicsPath path;
    for (int i = 1; i < count; ++i)
        path.AddLine(points[i - 1].x + 0.5f, points[i - 1].y + 0.5f, points[i].x + 0.5f, points[i].y + 0.5f);
    graphics.DrawPath(&pen, &path);
}
struct UiFieldStyle {
    bool *dark;
    HFONT font;
    int dpi;
    bool ai = false;
};
inline UiColors UiFieldColors(const UiFieldStyle& style) { return style.ai ? UiAiTheme(*style.dark) : UiTheme(*style.dark); }
inline COLORREF UiControlBackdrop(HWND control, COLORREF fallback) {
    const auto value = reinterpret_cast<UINT_PTR>(GetPropW(control, L"SerialCtl.Backdrop"));
    return value ? static_cast<COLORREF>(value - 1) : fallback;
}
inline void UiSetControlBackdrop(HWND control, COLORREF color) {
    if (control)
        SetPropW(control, L"SerialCtl.Backdrop", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(color) + 1));
}
inline void UiClearControlBackdrop(HWND control) {
    if (control)
        RemovePropW(control, L"SerialCtl.Backdrop");
}
// Keep native COMBOBOX/ComboLBox windows, selection notifications, keyboard
// handling and accessibility. Only painting and the scrollbar lane are shared.
struct UiComboPopup {
    HWND combo = nullptr;
    UiFieldStyle *style = nullptr;
    bool dragging = false;
    int dragOffset = 0;
    bool ownsCapture = false;
    SIZE regionSize{};
    int regionDpi = 0;
    int wheelRemainder = 0;
};
struct UiComboScroll {
    RECT lane{}, track{}, thumb{};
    int top = 0, page = 0, maximum = 0;
};
inline bool UiComboMetrics(HWND list, const UiFieldStyle &style, UiComboScroll &scroll) {
    RECT bounds{};
    GetClientRect(list, &bounds);
    const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
    const int row = static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
    if (count <= 0 || row <= 0 || bounds.bottom <= 0)
        return false;
    const int inset = std::max(1, MulDiv(4, style.dpi, 96));
    scroll.page = std::max(1, static_cast<int>(bounds.bottom) / row);
    scroll.maximum = std::max(0, count - scroll.page);
    if (!scroll.maximum)
        return false;
    scroll.top = std::max(0, std::min(scroll.maximum, static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0))));
    scroll.lane = {bounds.right - MulDiv(16, style.dpi, 96), 1, bounds.right - 1, bounds.bottom - 1};
    scroll.track = {bounds.right - MulDiv(8, style.dpi, 96), inset,
                    bounds.right - MulDiv(3, style.dpi, 96), bounds.bottom - inset};
    const int trackHeight = std::max(1L, scroll.track.bottom - scroll.track.top);
    const int thumbHeight = std::min(trackHeight, std::max(MulDiv(24, style.dpi, 96), trackHeight * scroll.page / count));
    const int y = scroll.track.top + (trackHeight - thumbHeight) * scroll.top / scroll.maximum;
    scroll.thumb = {scroll.track.left, y, scroll.track.right, y + thumbHeight};
    return true;
}
inline LRESULT CALLBACK UiComboPopupProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
inline void UiComboRegion(HWND list, int dpi) {
    RECT bounds{};
    if (!GetWindowRect(list, &bounds)) return;
    const SIZE size{bounds.right-bounds.left,bounds.bottom-bounds.top};
    UiComboPopup *popup = nullptr;
    DWORD_PTR reference = 0;
    // SetWindowRgn sends native WINDOWPOS notifications synchronously. Record
    // the applied dimensions before calling it, so identical reentrant updates
    // return immediately while real resize/DPI changes still update the shape.
    if (GetWindowSubclass(list,UiComboPopupProc,72,&reference)) {
        popup=reinterpret_cast<UiComboPopup *>(reference);
        if (popup->regionSize.cx==size.cx && popup->regionSize.cy==size.cy && popup->regionDpi==dpi) return;
    }
    const int radius = UiControlRadius(dpi);
    HRGN region = CreateRoundRectRgn(-2,-2,size.cx+2,size.cy+2,(radius+2)*2,(radius+2)*2);
    if (!region) return;
    if (popup) { popup->regionSize=size; popup->regionDpi=dpi; }
    if (!SetWindowRgn(list,region,FALSE)) {
        DeleteObject(region);
        DWORD_PTR current=0;
        if(popup && GetWindowSubclass(list,UiComboPopupProc,72,&current) && current==reference) {
            popup->regionSize={};popup->regionDpi=0;
        }
    }
}
inline void UiPaintComboRow(HDC dc, HWND combo, int index, RECT row, bool selected,
                           const UiFieldStyle &style, const UiComboScroll *scroll = nullptr) {
    const auto colors = UiFieldColors(style);
    auto d = [&](int value) { return MulDiv(value, style.dpi, 96); };
    HBRUSH background = CreateSolidBrush(colors.field);
    FillRect(dc, &row, background);
    DeleteObject(background);
    row.left += d(2);
    row.right = scroll ? scroll->lane.left : row.right - d(2);
    if (selected) {
        RECT highlight = row;
        InflateRect(&highlight, 0, -1);
        UiBox(dc, highlight, colors.accent, colors.accent, UiInnerRadius(style.dpi));
    }
    const int length = static_cast<int>(SendMessageW(combo, CB_GETLBTEXTLEN, index, 0));
    if (length < 0 || length > 65536)
        return;
    std::vector<wchar_t> text(static_cast<size_t>(length) + 1);
    SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
    row.left += d(6);
    row.right -= d(6);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, !IsWindowEnabled(combo) ? colors.muted : selected ? RGB(255, 255, 255) : colors.text);
    DrawTextW(dc, text.data(), length, &row, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}
inline void UiPaintComboField(HWND combo, HDC target, const UiFieldStyle &style) {
    RECT bounds{};
    GetClientRect(combo, &bounds);
    if (!target || bounds.right <= 0 || bounds.bottom <= 0)
        return;
    UiBufferedPaint paint(target, bounds);
    HDC dc = paint.Dc();
    const int saved = SaveDC(dc);
    const auto colors = UiFieldColors(style);
    auto d = [&](int value) { return MulDiv(value, style.dpi, 96); };
    wchar_t parentClass[32]{};
    GetClassNameW(GetParent(combo), parentClass, 32);
    const COLORREF outsideColor = GetPropW(combo, L"SerialCtl.FieldSurface") || _wcsicmp(parentClass, L"#32770") == 0
                                      ? colors.surface
                                      : colors.field;
    HBRUSH outside = CreateSolidBrush(UiControlBackdrop(combo, GetPropW(combo, L"SerialCtl.Composer") ? colors.field : outsideColor));
    FillRect(dc, &bounds, outside);
    DeleteObject(outside);
    const bool enabled = IsWindowEnabled(combo) != FALSE;
    COMBOBOXINFO comboInfo{sizeof(comboInfo)};
    const bool editable = (GetWindowLongPtrW(combo,GWL_STYLE) & 3) == CBS_DROPDOWN && GetComboBoxInfo(combo,&comboInfo);
    const bool focused = enabled && (GetFocus() == combo || (editable && GetFocus() == comboInfo.hwndItem) || SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0));
    const COLORREF border = focused                                               ? UiAccentInk(*style.dark)
                            : enabled && GetPropW(combo, L"SerialCtl.FieldHover") ? colors.muted
                                                                                  : colors.border;
    const bool composer = GetPropW(combo, L"SerialCtl.Composer") != nullptr;
    if (!composer)
        UiBox(dc, bounds, colors.field, border, GetPropW(combo,L"SerialCtl.Capsule")?UiCapsuleRadius(bounds):UiControlRadius(style.dpi));
    else if (focused)
        UiButtonKeyboardFocus(dc, bounds, ODS_FOCUS, style.dpi, UiFocusInk(*style.dark));
    const int selected = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    std::wstring text;
    if (selected >= 0) {
        const int length = static_cast<int>(SendMessageW(combo, CB_GETLBTEXTLEN, selected, 0));
        if (length >= 0 && length < 65536) {
            std::vector<wchar_t> buffer(length + 1);
            SendMessageW(combo, CB_GETLBTEXT, selected, reinterpret_cast<LPARAM>(buffer.data()));
            text.assign(buffer.data());
        }
    }
    if (auto label = reinterpret_cast<const std::wstring *>(GetPropW(combo, L"SerialCtl.CompactLabel")))
        text = *label;
    if (editable) {
        const int length=GetWindowTextLengthW(comboInfo.hwndItem);
        text.resize(static_cast<size_t>(length)+1);
        GetWindowTextW(comboInfo.hwndItem,text.data(),length+1);text.resize(length);
    }
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0));
    if (font || style.font)
        SelectObject(dc, font ? font : style.font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? colors.text : colors.muted);
    RECT label = bounds;
    label.left += d(8);
    label.right -= d(28);
    DrawTextW(dc, text.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    const int x = bounds.right - d(14), y = bounds.bottom / 2;
    const POINT chevron[]{{x - d(4), y - d(2)}, {x, y + d(2)}, {x + d(4), y - d(2)}};
    UiDrawGlyph(dc,
                {bounds.right - d(24), (bounds.bottom - d(16)) / 2, bounds.right - d(8), (bounds.bottom + d(16)) / 2},
                colors.muted, UiGlyph::ChevronDown);
    RestoreDC(dc, saved);
}
inline void UiDrawComboItem(const DRAWITEMSTRUCT &source, const UiFieldStyle &style) {
    auto item = source;
    // Selection/focus changes can paint synchronously outside WM_PAINT. Native
    // code may already have filled the rectangular selection area. Use the same
    // field geometry on its supplied DC, preserving native clipping/printing.
    // UiFieldProc restores the full field after the native transition returns.
    if (item.itemState & ODS_COMBOBOXEDIT) {
        UiPaintComboField(item.hwndItem, item.hDC, style);
        return;
    }
    UiBufferedPaint paint(item.hDC, item.rcItem);
    item.hDC = paint.Dc();
    const int saved = SaveDC(item.hDC);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    if (font)
        SelectObject(item.hDC, font);
    COMBOBOXINFO info{sizeof(info)};
    UiComboScroll scroll;
    const bool scrolling = GetComboBoxInfo(item.hwndItem, &info) && UiComboMetrics(info.hwndList, style, scroll);
    UiPaintComboRow(item.hDC, item.hwndItem, static_cast<int>(item.itemID), item.rcItem,
                    (item.itemState & ODS_SELECTED) != 0, style, scrolling ? &scroll : nullptr);
    RestoreDC(item.hDC, saved);
}
inline void UiPaintComboPopup(HWND list, HDC target, const UiComboPopup &data) {
    RECT bounds{};
    GetClientRect(list, &bounds);
    if (!target || bounds.right <= 0 || bounds.bottom <= 0)
        return;
    auto colors = UiFieldColors(*data.style);
    auto d = [&](int value) { return MulDiv(value, data.style->dpi, 96); };
    HDC buffer = CreateCompatibleDC(target);
    HBITMAP bitmap = buffer ? CreateCompatibleBitmap(target, bounds.right, bounds.bottom) : nullptr;
    HGDIOBJ previousBitmap = bitmap ? SelectObject(buffer, bitmap) : nullptr;
    HDC dc = bitmap ? buffer : target;
    const int saved = SaveDC(dc);
    HBRUSH background = CreateSolidBrush(colors.field);
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    UiComboScroll scroll;
    const bool scrolling = UiComboMetrics(list, *data.style, scroll);
    const int count = static_cast<int>(SendMessageW(data.combo, CB_GETCOUNT, 0, 0));
    const int top = std::max(0, static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0)));
    const int selected = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(data.combo, WM_GETFONT, 0, 0));
    if (font)
        SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    for (int i = top; i < count; ++i) {
        RECT row{};
        if (SendMessageW(list, LB_GETITEMRECT, i, reinterpret_cast<LPARAM>(&row)) == LB_ERR || row.top >= bounds.bottom)
            break;
        if (row.bottom <= 0)
            continue;
        UiPaintComboRow(dc, data.combo, i, row, i == selected, *data.style, scrolling ? &scroll : nullptr);
    }
    if (scrolling)
        UiDrawScrollbarThumb(dc, scroll.thumb, data.style->dpi, colors);
    // The shared coverage stroke preserves the rows and scales with the DPI.
    UiFocusOutline(dc, bounds, UiControlRadius(data.style->dpi), data.style->dpi, colors.border);
    RestoreDC(dc, saved);
    if (bitmap) {
        BitBlt(target, 0, 0, bounds.right, bounds.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, previousBitmap);
        DeleteObject(bitmap);
    }
    if (buffer)
        DeleteDC(buffer);
}
inline LRESULT CALLBACK UiComboPopupProc(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR reference) {
    auto *data = reinterpret_cast<UiComboPopup *>(reference);
    if (message == WM_NCCALCSIZE || message == WM_NCPAINT)
        return 0;
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_PAINT || message == WM_PRINT || message == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc = message == WM_PAINT ? BeginPaint(list, &ps) : reinterpret_cast<HDC>(w);
        UiPaintComboPopup(list, dc, *data);
        if (message == WM_PAINT)
            EndPaint(list, &ps);
        return 0;
    }
    if (message == WM_STYLECHANGING && w == GWL_STYLE)
        reinterpret_cast<STYLESTRUCT *>(l)->styleNew &= ~(WS_BORDER | WS_VSCROLL | WS_HSCROLL);
    if (message == WM_WINDOWPOSCHANGING) {
        auto &position = *reinterpret_cast<WINDOWPOS *>(l);
        if (!(position.flags & SWP_NOSIZE)) {
            MONITORINFO monitor{sizeof(monitor)};
            RECT combo{}; GetWindowRect(data->combo,&combo);
            if(GetMonitorInfoW(MonitorFromWindow(data->combo,MONITOR_DEFAULTTONEAREST),&monitor)) {
                // Keep the native drop height and opening side. Expanding all
                // 500 rows and moving a native downward drop above its field
                // leaves the opening click below the list: native capture then
                // autoscrolls to the final rows before the user selects anything.
                const int below=std::max(0L,monitor.rcWork.bottom-combo.bottom);
                const int above=std::max(0L,combo.top-monitor.rcWork.top);
                RECT current{}; GetWindowRect(list,&current);
                if(position.flags&SWP_NOMOVE) { position.x=current.left; position.y=current.top; }
                const bool upward=position.y<combo.top;
                const int available=upward?above:below;
                if(available>0) {
                    position.cy=std::min(position.cy,available);
                    position.y=upward?combo.top-position.cy:combo.bottom;
                }
                position.cx=std::min(position.cx,static_cast<int>(monitor.rcWork.right-monitor.rcWork.left));
                position.x=std::clamp(position.x,static_cast<int>(monitor.rcWork.left),
                    static_cast<int>(monitor.rcWork.right)-position.cx);
                position.flags&=~SWP_NOMOVE;
            }
        }
    }
    UiComboScroll scroll;
    if (message == WM_MOUSEWHEEL && UiComboMetrics(list, *data->style, scroll)) {
        data->wheelRemainder += GET_WHEEL_DELTA_WPARAM(w);
        const int notches = data->wheelRemainder / WHEEL_DELTA;
        data->wheelRemainder %= WHEEL_DELTA;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const int rows = lines == WHEEL_PAGESCROLL ? scroll.page : static_cast<int>(std::min(lines, 100u));
        SendMessageW(list, LB_SETTOPINDEX,
                     std::max(0, std::min(scroll.maximum, scroll.top - rows * notches)), 0);
        InvalidateRect(list, nullptr, FALSE);
        UpdateWindow(list);
        return 0;
    }
    const POINT mouse{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    if ((message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) &&
        UiComboMetrics(list, *data->style, scroll) && PtInRect(&scroll.lane, mouse)) {
        data->dragging = true;
        const int y = GET_Y_LPARAM(l);
        data->dragOffset = y >= scroll.thumb.top && y < scroll.thumb.bottom
                               ? y - scroll.thumb.top
                               : (scroll.thumb.bottom - scroll.thumb.top) / 2;
        // Keep the native combo's capture: stealing it may dismiss the list.
        // UiFieldProc forwards an active drag if the combo owns capture.
        data->ownsCapture = GetCapture() == nullptr;
        if (data->ownsCapture)
            SetCapture(list);
        SendMessageW(list, WM_MOUSEMOVE, MK_LBUTTON, l);
        return 0;
    }
    if (message == WM_MOUSEMOVE && data->dragging) {
        if (UiComboMetrics(list, *data->style, scroll)) {
            const int travel = std::max(1L, scroll.track.bottom - scroll.track.top - (scroll.thumb.bottom - scroll.thumb.top));
            const int offset = std::max(0, std::min(travel, GET_Y_LPARAM(l) - data->dragOffset - static_cast<int>(scroll.track.top)));
            SendMessageW(list, LB_SETTOPINDEX, offset * scroll.maximum / travel, 0);
            InvalidateRect(list, nullptr, FALSE);
            UpdateWindow(list);
        }
        return 0;
    }
    if (message == WM_LBUTTONUP && data->dragging) {
        data->dragging = false;
        const bool release = data->ownsCapture && GetCapture() == list;
        data->ownsCapture = false;
        if (release)
            ReleaseCapture();
        return 0;
    }
    if (message == WM_CAPTURECHANGED) {
        data->dragging = false;
        data->ownsCapture = false;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(list, UiComboPopupProc, id);
        delete data;
        return DefSubclassProc(list, message, w, l);
    }
    const LRESULT result = DefSubclassProc(list, message, w, l);
    // A selection notification can close the owning dialog synchronously.
    // Never dereference its popup data after the native procedure destroyed it.
    DWORD_PTR current = 0;
    if (!GetWindowSubclass(list, UiComboPopupProc, id, &current) || current != reference)
        return result;
    if (message == WM_SIZE || message == WM_WINDOWPOSCHANGED)
        UiComboRegion(list, data->style->dpi);
    if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP ||
        message == WM_KEYDOWN || message == WM_CHAR || message == WM_VSCROLL || message == WM_MOUSEWHEEL ||
        message == LB_SETTOPINDEX || message == LB_SETCURSEL || message == LB_ADDSTRING ||
        message == LB_DELETESTRING || message == LB_RESETCONTENT || message == WM_SIZE || message == WM_SHOWWINDOW) {
        // Native ComboLBox can draw changed rows synchronously, including
        // owner-draw notifications. Replace that paint with the same palette.
        InvalidateRect(list, nullptr, FALSE);
        if (IsWindowVisible(list))
            UpdateWindow(list);
    }
    return result;
}
inline void UiPrepareComboPopup(HWND combo, UiFieldStyle *style) {
    COMBOBOXINFO info{sizeof(info)};
    if (!GetComboBoxInfo(combo, &info) || !info.hwndList)
        return;
    DWORD_PTR reference = 0;
    if (GetWindowSubclass(info.hwndList, UiComboPopupProc, 72, &reference)) {
        reinterpret_cast<UiComboPopup *>(reference)->style = style;
    } else {
        auto *data = new (std::nothrow) UiComboPopup{combo, style};
        if (!data)
            return;
        if (!SetWindowSubclass(info.hwndList, UiComboPopupProc, 72, reinterpret_cast<DWORD_PTR>(data))) {
            delete data;
            return;
        }
        SetWindowLongPtrW(info.hwndList, GWL_STYLE, GetWindowLongPtrW(info.hwndList, GWL_STYLE) & ~(WS_BORDER | WS_VSCROLL | WS_HSCROLL));
        SetWindowLongPtrW(info.hwndList, GWL_EXSTYLE, GetWindowLongPtrW(info.hwndList, GWL_EXSTYLE) & ~(WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
        SetWindowPos(info.hwndList, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    HDC dc = GetDC(combo);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0));
    HGDIOBJ previousFont = dc && font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW metrics{};
    if (dc)
        GetTextMetricsW(dc, &metrics);
    if (previousFont)
        SelectObject(dc, previousFont);
    if (dc)
        ReleaseDC(combo, dc);
    const int row = std::max(MulDiv(28, style->dpi, 96), static_cast<int>(metrics.tmHeight) + MulDiv(8, style->dpi, 96));
    if (SendMessageW(combo, CB_GETITEMHEIGHT, 0, 0) != row)
        SendMessageW(combo, CB_SETITEMHEIGHT, 0, row);
    UiComboRegion(info.hwndList, style->dpi);
}
inline void UiResizeDialog(HWND dialog, int dpi, int width, int height) {
    RECT bounds{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
    AdjustWindowRectEx(&bounds, static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_STYLE)), FALSE,
                       static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_EXSTYLE)));
    SetWindowPos(dialog, nullptr, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
inline bool UiButtonNeedsRestore(UINT message) {
    // Native BUTTON can update its state synchronously after notifying its
    // parent (which may have just changed the palette). Restore that state with
    // the complete owner painter before returning to the message loop.
    return message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE ||
           message == WM_SETTEXT || message == WM_UPDATEUISTATE || message == WM_CHANGEUISTATE ||
           message == BM_SETSTATE || message == BM_CLICK ||
           message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK ||
           message == WM_KEYDOWN || message == WM_KEYUP || message == WM_CAPTURECHANGED ||
           message == WM_CANCELMODE || message == WM_THEMECHANGED;
}
// Preserve the synchronous state repair for visible controls without painting
// every intermediate state while their dialog is still being constructed.
inline void UiRefreshControl(HWND control) {
    if (IsWindowVisible(control))
        RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    else
        InvalidateRect(control, nullptr, FALSE);
}
inline LRESULT CALLBACK UiButtonProc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (message == WM_ERASEBKGND && (GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW)
        return 1;
    if (message == WM_MOUSEMOVE && !GetPropW(h, L"SerialCtl.PowerHover")) {
        SetPropW(h, L"SerialCtl.PowerHover", reinterpret_cast<HANDLE>(1));
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        InvalidateRect(h, nullptr, FALSE);
    }
    if (message == WM_MOUSELEAVE) {
        RemovePropW(h, L"SerialCtl.PowerHover");
        InvalidateRect(h, nullptr, FALSE);
    }
    if (message == WM_NCDESTROY) {
        RemovePropW(h, L"SerialCtl.PowerHover");
        RemovePropW(h, L"SerialCtl.FlatIconVisual");
        RemoveWindowSubclass(h, UiButtonProc, id);
    }
    const auto result = DefSubclassProc(h, message, w, l);
    DWORD_PTR reference = 0;
    if (GetWindowSubclass(h, UiButtonProc, id, &reference) && UiButtonNeedsRestore(message) &&
        (GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW)
        UiRefreshControl(h);
    return result;
}
inline void UiStyleButton(HWND h) {
    SetWindowSubclass(h, UiButtonProc, 81, 0);
}
inline constexpr wchar_t UiButtonGlyphProperty[] = L"SerialCtl.ButtonGlyph";
inline constexpr wchar_t UiControlTipsProperty[] = L"SerialCtl.ControlTips";
inline constexpr wchar_t UiFlatIconProperty[] = L"SerialCtl.FlatIconVisual";
inline void UiSetFlatIconButton(HWND button) {
    if (button) SetPropW(button, UiFlatIconProperty, reinterpret_cast<HANDLE>(1));
}
inline LRESULT CALLBACK UiControlTipsProc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(h, UiControlTipsProc, id);
        RemovePropW(h, UiControlTipsProperty);
        const HWND tips = reinterpret_cast<HWND>(data);
        if (IsWindow(tips)) DestroyWindow(tips);
    }
    return DefSubclassProc(h, message, w, l);
}
inline void UiSetControlTooltip(HWND control, const wchar_t *tooltip) {
    if (!control || !IsWindow(control)) return;
    const HWND owner = GetParent(control);
    HWND tips = reinterpret_cast<HWND>(GetPropW(owner, UiControlTipsProperty));
    if (!IsWindow(tips)) {
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              owner, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!tips) return;
        if (!SetWindowSubclass(owner, UiControlTipsProc, 95, reinterpret_cast<DWORD_PTR>(tips)) ||
            !SetPropW(owner, UiControlTipsProperty, tips)) {
            RemoveWindowSubclass(owner, UiControlTipsProc, 95);
            DestroyWindow(tips);
            return;
        }
    }
    TOOLINFOW tool{sizeof(tool)};
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = owner;
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = const_cast<wchar_t *>(tooltip ? tooltip : L"");
    if (!SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)))
        SendMessageW(tips, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}
inline void UiSetButtonGlyph(HWND button, UiGlyph glyph, const wchar_t *tooltip) {
    // The native caption remains the accessible name; only its painting changes.
    SetPropW(button, UiButtonGlyphProperty, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(glyph) + 1));
    const HWND owner = GetParent(button);
    HWND tips = reinterpret_cast<HWND>(GetPropW(owner, UiControlTipsProperty));
    if (!IsWindow(tips)) {
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              owner, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!tips) return;
        if (!SetWindowSubclass(owner, UiControlTipsProc, 95, reinterpret_cast<DWORD_PTR>(tips)) ||
            !SetPropW(owner, UiControlTipsProperty, tips)) {
            RemoveWindowSubclass(owner, UiControlTipsProc, 95);
            DestroyWindow(tips);
            return;
        }
    }
    TOOLINFOW tool{sizeof(tool)};
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = owner;
    tool.uId = reinterpret_cast<UINT_PTR>(button);
    tool.lpszText = const_cast<wchar_t *>(tooltip);
    if (!SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)))
        SendMessageW(tips, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}
inline bool UiDrawButtonGlyph(HDC dc, const DRAWITEMSTRUCT &item, COLORREF ink, int dpi) {
    const auto value = reinterpret_cast<UINT_PTR>(GetPropW(item.hwndItem, UiButtonGlyphProperty));
    if (!value) return false;
    const int size = MulDiv(16, dpi, 96);
    const int x = (item.rcItem.left + item.rcItem.right - size) / 2;
    const int y = (item.rcItem.top + item.rcItem.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, ink, static_cast<UiGlyph>(value - 1));
    return true;
}
inline void UiPaintCheckBox(HWND h, HDC target, const UiFieldStyle &style) {
    RECT bounds{};
    GetClientRect(h, &bounds);
    if (!target || bounds.right <= 0 || bounds.bottom <= 0)
        return;
    const auto colors = UiFieldColors(style);
    auto d = [&](int value) { return MulDiv(value, style.dpi, 96); };
    HDC buffer = CreateCompatibleDC(target);
    HBITMAP bitmap = buffer ? CreateCompatibleBitmap(target, bounds.right, bounds.bottom) : nullptr;
    HGDIOBJ previousBitmap = bitmap ? SelectObject(buffer, bitmap) : nullptr;
    HDC dc = bitmap ? buffer : target;
    const int saved = SaveDC(dc);
    const COLORREF outside = UiControlBackdrop(h, GetPropW(h, L"SerialCtl.CheckSurface") ? colors.surface : colors.field);
    HBRUSH background = CreateSolidBrush(outside);
    FillRect(dc, &bounds, background);
    DeleteObject(background);
    const bool enabled = IsWindowEnabled(h) != FALSE;
    const auto state = SendMessageW(h, BM_GETSTATE, 0, 0);
    const auto checked = SendMessageW(h, BM_GETCHECK, 0, 0);
    const auto uiState = SendMessageW(h, WM_QUERYUISTATE, 0, 0);
    const bool focused = enabled && (state & BST_FOCUS) && !(uiState & UISF_HIDEFOCUS);
    const bool pressed = enabled && (state & BST_PUSHED);
    const bool hovered = enabled && GetPropW(h, L"SerialCtl.CheckHover");
    const int size = std::min(d(16), static_cast<int>(bounds.bottom));
    RECT mark{0, (bounds.bottom - size) / 2, size, (bounds.bottom + size) / 2};
    const COLORREF border = !enabled ? colors.border : focused ? UiAccentInk(*style.dark) : hovered ? colors.muted : colors.border;
    const COLORREF fill = !enabled ? colors.raised : pressed ? colors.accentSoft :
        checked != BST_UNCHECKED ? colors.accent : hovered ? colors.raised : colors.field;
    UiBox(dc, mark, fill, checked != BST_UNCHECKED && enabled && !pressed ? colors.accent : border, d(2));
    const COLORREF ink = enabled && !pressed ? RGB(255, 255, 255) : colors.muted;
    if (checked == BST_CHECKED) {
        UiDrawGlyph(dc, mark, ink, UiGlyph::Check);
    } else if (checked == BST_INDETERMINATE) {
        const POINT dash[]{{mark.left + d(4), mark.top + d(8)}, {mark.right - d(4), mark.top + d(8)}};
        UiPolyline(dc, dash, 2, ink, static_cast<float>(std::max(1, d(2))));
    }
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
    if (font || style.font)
        SelectObject(dc, font ? font : style.font);
    wchar_t label[512]{};
    GetWindowTextW(h, label, static_cast<int>(std::size(label)));
    RECT textBounds = bounds;
    textBounds.left = mark.right + d(8);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? colors.text : colors.muted);
    const UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
        ((uiState & UISF_HIDEACCEL) ? DT_HIDEPREFIX : 0);
    // DrawText, unlike the native disabled BUTTON painter, does not add a
    // light embossed shadow that becomes conspicuous on the dark surface.
    DrawTextW(dc, label, -1, &textBounds, format);
    if (focused) {
        RECT focus = textBounds;
        DrawTextW(dc, label, -1, &focus, DT_SINGLELINE | DT_CALCRECT |
            ((uiState & UISF_HIDEACCEL) ? DT_HIDEPREFIX : 0));
        const int height = focus.bottom - focus.top;
        focus.top = (bounds.bottom - height) / 2;
        focus.bottom = focus.top + height;
        focus.right = std::min(focus.right + d(2), bounds.right);
        InflateRect(&focus, d(2), d(2));
        UiFocusOutline(dc, focus, d(4), style.dpi, UiFocusInk(*style.dark, pressed));
    }
    RestoreDC(dc, saved);
    if (bitmap) {
        BitBlt(target, 0, 0, bounds.right, bounds.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, previousBitmap);
        DeleteObject(bitmap);
    }
    if (buffer)
        DeleteDC(buffer);
}
inline LRESULT CALLBACK UiCheckBoxProc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR reference) {
    auto *style = reinterpret_cast<UiFieldStyle *>(reference);
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_PAINT || message == WM_PRINT || message == WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc = message == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(w);
        UiPaintCheckBox(h, dc, *style);
        if (message == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    if (message == WM_MOUSEMOVE && !GetPropW(h, L"SerialCtl.CheckHover")) {
        SetPropW(h, L"SerialCtl.CheckHover", reinterpret_cast<HANDLE>(1));
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
    }
    if (message == WM_MOUSELEAVE)
        RemovePropW(h, L"SerialCtl.CheckHover");
    if (message == WM_NCDESTROY) {
        RemovePropW(h, L"SerialCtl.CheckHover");
        RemovePropW(h, L"SerialCtl.CheckSurface");
        RemoveWindowSubclass(h, UiCheckBoxProc, id);
        return DefSubclassProc(h, message, w, l);
    }
    // The native BS_AUTOCHECKBOX still owns check state, keyboard/mouse input,
    // focus, BN_CLICKED and accessibility; never toggle a second time here.
    const LRESULT result = DefSubclassProc(h, message, w, l);
    DWORD_PTR current = 0;
    if (!GetWindowSubclass(h, UiCheckBoxProc, id, &current) || current != reference)
        return result; // A native notification may have destroyed its dialog.
    if (message == BM_SETCHECK || message == BM_SETSTATE || message == BM_CLICK ||
        message == WM_ENABLE || message == WM_SETTEXT || message == WM_SETFONT ||
        message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_SIZE ||
        message == WM_MOUSEMOVE || message == WM_MOUSELEAVE || message == WM_LBUTTONDOWN ||
        message == WM_LBUTTONUP || message == WM_KEYDOWN || message == WM_KEYUP ||
        message == WM_CAPTURECHANGED || message == WM_CANCELMODE || message == WM_UPDATEUISTATE ||
        message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE)
        UiRefreshControl(h);
    return result;
}
inline void UiStyleCheckBox(HWND control, UiFieldStyle *style, bool surface) {
    if (!SetWindowSubclass(control, UiCheckBoxProc, 82, reinterpret_cast<DWORD_PTR>(style)))
        return;
    if (surface)
        SetPropW(control, L"SerialCtl.CheckSurface", reinterpret_cast<HANDLE>(1));
    else
        RemovePropW(control, L"SerialCtl.CheckSurface");
    InvalidateRect(control, nullptr, FALSE);
}
inline bool UiEditSelectAll(HWND h, UINT message, WPARAM key) {
    if (message != WM_KEYDOWN || key != 'A' || !(GetKeyState(VK_CONTROL) & 0x8000) ||
        (GetKeyState(VK_MENU) & 0x8000)) return false;
    SendMessageW(h, EM_SETSEL, 0, -1);
    return true;
}
inline int UiEditTextHeight(HWND edit, int available) {
    HDC dc = GetDC(edit);
    const auto font = reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0));
    const auto old = font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    if (old) SelectObject(dc, old);
    ReleaseDC(edit, dc);
    return std::max(1, std::min(available, static_cast<int>(metrics.tmHeight)));
}

inline LRESULT CALLBACK UiComboEditProc(HWND h,UINT message,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR) {
    if(UiEditSelectAll(h,message,w)) return 0;
    const auto result=DefSubclassProc(h,message,w,l);
    if(message==WM_SETFOCUS || message==WM_KILLFOCUS) InvalidateRect(GetParent(h),nullptr,FALSE);
    if(message==WM_NCDESTROY) RemoveWindowSubclass(h,UiComboEditProc,id);
    return result;
}
inline void UiLayoutComboEdit(HWND combo,const UiFieldStyle &style) {
    if((GetWindowLongPtrW(combo,GWL_STYLE)&3)!=CBS_DROPDOWN) return;
    if(GetPropW(combo,L"SerialCtl.ComboLayout")) return;
    COMBOBOXINFO info{sizeof(info)}; if(!GetComboBoxInfo(combo,&info) || !info.hwndItem) return;
    const auto d=[&](int n){return MulDiv(n,style.dpi,96);};
    RECT r{};GetClientRect(combo,&r);
    const auto edit=info.hwndItem;
    SetPropW(combo,L"SerialCtl.ComboLayout",reinterpret_cast<HANDLE>(1));
    const auto editStyle=GetWindowLongPtrW(edit,GWL_STYLE),extended=GetWindowLongPtrW(edit,GWL_EXSTYLE);
    const bool frameChanged=(editStyle&WS_BORDER)||(extended&WS_EX_CLIENTEDGE);
    if(frameChanged) {
        SetWindowLongPtrW(edit,GWL_STYLE,editStyle&~WS_BORDER);
        SetWindowLongPtrW(edit,GWL_EXSTYLE,extended&~WS_EX_CLIENTEDGE);
    }
    SetWindowSubclass(edit,UiComboEditProc,84,0);
    if(SendMessageW(edit,EM_GETMARGINS,0,0)) SendMessageW(edit,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
    const int height=UiEditTextHeight(edit,std::max(1L,r.bottom-d(8)));
    RECT actual{};GetWindowRect(edit,&actual);MapWindowPoints(nullptr,combo,reinterpret_cast<POINT*>(&actual),2);
    const RECT desired{d(8),std::max(0,(static_cast<int>(r.bottom)-height)/2),r.right-d(32),
        std::max(0,(static_cast<int>(r.bottom)-height)/2)+height};
    if(frameChanged || !EqualRect(&actual,&desired))
        SetWindowPos(edit,nullptr,desired.left,desired.top,std::max(1L,desired.right-desired.left),height,
            SWP_NOZORDER|SWP_NOACTIVATE|(frameChanged?SWP_FRAMECHANGED:0));
    RemovePropW(combo,L"SerialCtl.ComboLayout");
}
inline LRESULT CALLBACK UiFieldProc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR reference) {
    auto *style = reinterpret_cast<UiFieldStyle *>(reference);
    wchar_t cls[32]{};
    GetClassNameW(h, cls, 32);
    bool edit = _wcsicmp(cls, L"EDIT") == 0;
    if (edit && UiEditSelectAll(h, message, w)) return 0;
    bool hoverChanged = false;
    auto d = [style](int n) { return MulDiv(n, style->dpi, 96); };
    auto colors = UiFieldColors(*style);
    if(!edit && message==WM_CTLCOLOREDIT) {
        HDC dc=reinterpret_cast<HDC>(w); SetTextColor(dc,IsWindowEnabled(h)?colors.text:colors.muted);
        SetBkColor(dc,colors.field);SetDCBrushColor(dc,colors.field);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    if (!edit && (message == WM_NCCALCSIZE || message == WM_NCPAINT))
        return 0;
    if (!edit && message == WM_ERASEBKGND)
        return 1;
    if (!edit && (message == WM_PAINT || message == WM_PRINT || message == WM_PRINTCLIENT)) {
        UiLayoutComboEdit(h,*style);
        PAINTSTRUCT ps{};
        HDC dc = message == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(w);
        UiPaintComboField(h, dc, *style);
        if (message == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    if (!edit && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
        COMBOBOXINFO info{sizeof(info)};
        DWORD_PTR popup = 0;
        if (GetComboBoxInfo(h, &info) &&
            GetWindowSubclass(info.hwndList, UiComboPopupProc, 72, &popup) &&
            reinterpret_cast<UiComboPopup *>(popup)->dragging) {
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            MapWindowPoints(h, info.hwndList, &point, 1);
            return SendMessageW(info.hwndList, message, w, MAKELPARAM(point.x, point.y));
        }
    }
    if (!edit && message == WM_MOUSEMOVE && !GetPropW(h, L"SerialCtl.FieldHover")) {
        hoverChanged = true;
        SetPropW(h, L"SerialCtl.FieldHover", reinterpret_cast<HANDLE>(1));
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        InvalidateRect(h, nullptr, FALSE);
    }
    if (!edit && message == WM_MOUSELEAVE) {
        hoverChanged = GetPropW(h, L"SerialCtl.FieldHover") != nullptr;
        RemovePropW(h, L"SerialCtl.FieldHover");
        InvalidateRect(h, nullptr, FALSE);
    }
    if (!edit && (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_KEYDOWN ||
                 (message == CB_SHOWDROPDOWN && w)))
        UiPrepareComboPopup(h, style);
    if(!edit && message==WM_LBUTTONDOWN && (GetWindowLongPtrW(h,GWL_STYLE)&3)==CBS_DROPDOWN) {
        RECT r{};GetClientRect(h,&r);
        COMBOBOXINFO info{sizeof(info)};
        if(GET_X_LPARAM(l)>=r.right-d(32) && GetComboBoxInfo(h,&info)) {
            // Painted arrow hit area may be wider than the native one. Route
            // the press through the real button so native capture, mouse-up,
            // cancellation and selection remain one native interaction.
            const auto point=MAKELPARAM((info.rcButton.left+info.rcButton.right)/2,
                                       (info.rcButton.top+info.rcButton.bottom)/2);
            const auto result=DefSubclassProc(h,message,w,point);
            if(IsWindow(h)) RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
            return result;
        }
    }
    if (edit && message == WM_NCCALCSIZE) {
        LRESULT result = DefSubclassProc(h, message, w, l);
        RECT *rect = w ? &reinterpret_cast<NCCALCSIZE_PARAMS *>(l)->rgrc[0] : reinterpret_cast<RECT *>(l);
        rect->left += d(8);
        rect->right -= d(8);
        const int height = rect->bottom - rect->top;
        if (GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) {
            rect->top += d(4);
            rect->bottom -= d(4);
        } else {
            const int textHeight = UiEditTextHeight(h, std::max(1, height - d(8)));
            rect->top += std::max(0, (height - textHeight) / 2);
            rect->bottom = rect->top + textHeight;
        }
        return result;
    }
    wchar_t parentClass[32]{};
    GetClassNameW(GetParent(h), parentClass, 32);
    const COLORREF outsideColor = UiControlBackdrop(h,
        GetPropW(h, L"SerialCtl.FieldSurface") || _wcsicmp(parentClass, L"#32770") == 0 ? colors.surface : colors.field);
    if (edit && message == WM_PRINT) {
        HDC dc = reinterpret_cast<HDC>(w);
        int saved = SaveDC(dc);
        RECT bounds{};
        GetWindowRect(h, &bounds);
        OffsetRect(&bounds, -bounds.left, -bounds.top);
        HBRUSH outside = CreateSolidBrush(outsideColor);
        FillRect(dc, &bounds, outside);
        DeleteObject(outside);
        UiBox(dc, bounds, colors.field, GetFocus() == h ? UiAccentInk(*style->dark) : colors.border, UiControlRadius(style->dpi));
        POINT origin{};
        GetViewportOrgEx(dc, &origin);
        POINT clientOrigin{}; ClientToScreen(h,&clientOrigin);
        RECT windowBounds{}, clientBounds{};GetWindowRect(h,&windowBounds);GetClientRect(h,&clientBounds);
        SetViewportOrgEx(dc, origin.x+clientOrigin.x-windowBounds.left, origin.y+clientOrigin.y-windowBounds.top, nullptr);
        IntersectClipRect(dc,0,0,clientBounds.right,clientBounds.bottom);
        DefSubclassProc(h, WM_PRINTCLIENT, w, PRF_CLIENT | PRF_ERASEBKGND);
        RestoreDC(dc, saved);
        return 0;
    }
    if (edit && message == WM_NCPAINT) {
        HDC dc = GetWindowDC(h);
        const int saved = SaveDC(dc);
        RECT rect{};
        GetWindowRect(h, &rect);
        OffsetRect(&rect, -rect.left, -rect.top);
        POINT clientOrigin{}; ClientToScreen(h,&clientOrigin);
        RECT windowBounds{}, clientBounds{};GetWindowRect(h,&windowBounds);GetClientRect(h,&clientBounds);
        const int x=clientOrigin.x-windowBounds.left, y=clientOrigin.y-windowBounds.top;
        ExcludeClipRect(dc,x,y,x+clientBounds.right,y+clientBounds.bottom);
        HBRUSH outside = CreateSolidBrush(outsideColor);
        FillRect(dc, &rect, outside);
        DeleteObject(outside);
        const bool enabled = IsWindowEnabled(h) != FALSE;
        const bool focused = enabled && GetFocus() == h;
        const COLORREF border = focused ? UiAccentInk(*style->dark)
                                  : enabled && GetPropW(h, L"SerialCtl.FieldHover") ? colors.muted : colors.border;
        UiBox(dc, rect, colors.field, border, UiControlRadius(style->dpi));
        RestoreDC(dc, saved);
        ReleaseDC(h, dc);
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemovePropW(h, L"SerialCtl.FieldSurface");
        RemovePropW(h, L"SerialCtl.FieldHover");
        RemovePropW(h, L"SerialCtl.Backdrop");
        RemoveWindowSubclass(h, UiFieldProc, id);
        return DefSubclassProc(h, message, w, l);
    }
    LRESULT result = DefSubclassProc(h, message, w, l);
    DWORD_PTR current = 0;
    if (!GetWindowSubclass(h, UiFieldProc, id, &current) || current != reference)
        return result;
    if(!edit && (message==WM_SIZE || message==WM_SETFONT || message==WM_COMMAND || message==CB_SETITEMHEIGHT || message==WM_SETTEXT ||
        message==CB_RESETCONTENT || message==CB_SETCURSEL || message==CB_SELECTSTRING || message==CB_SHOWDROPDOWN))
        UiLayoutComboEdit(h,*style);
    // A later font/DPI update must preserve the same native geometry ordering
    // as initial construction; hidden state repairs still only invalidate.
    if (!edit && message == WM_SETFONT)
        UiPrepareComboPopup(h, style);
    if (!edit && (hoverChanged || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE ||
                  message == WM_SETFONT || message == WM_SIZE || message == WM_KEYDOWN || message == WM_KEYUP ||
                  message == WM_CHAR || message == WM_COMMAND || message == WM_MOUSEWHEEL || message==WM_SETTEXT ||
                  message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK ||
                  message == WM_CAPTURECHANGED || message == WM_CANCELMODE || message == WM_UPDATEUISTATE ||
                  message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE || message == CB_SETCURSEL ||
                  message == CB_SELECTSTRING || message == CB_SHOWDROPDOWN || message == CB_RESETCONTENT ||
                  message == CB_DELETESTRING || (message == CB_SETITEMHEIGHT && static_cast<int>(w) == -1))) {
        // Native keyboard/list notifications also redraw through GetDC. Commit
        // one complete themed field before returning, not only after focus loss.
        // During WM_INITDIALOG the parent is still hidden. Keep its fields
        // invalidated for first display rather than synchronously painting
        // every intermediate selection/size while assembling the form.
        if (IsWindowVisible(h))
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        else
            InvalidateRect(h, nullptr, FALSE);
    } else if (edit && (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE ||
                        message == WM_SETFONT || message == WM_SIZE))
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    return result;
}
inline void UiStyleField(HWND control, UiFieldStyle *style) {
    SetWindowLongPtrW(control, GWL_STYLE, GetWindowLongPtrW(control, GWL_STYLE) & ~WS_BORDER);
    SetWindowLongPtrW(control, GWL_EXSTYLE, GetWindowLongPtrW(control, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE);
    SetWindowSubclass(control, UiFieldProc, 71, reinterpret_cast<DWORD_PTR>(style));
    // The inset native edit surface cannot cover the rounded border. Paint
    // outside corners in the parent surface instead of clipping away AA pixels.
    SetWindowRgn(control, nullptr, FALSE);
    SetWindowPos(control, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    wchar_t cls[32]{};
    GetClassNameW(control, cls, 32);
    if (_wcsicmp(cls, L"COMBOBOX") == 0) {
        // Keep the native list geometry established before closed-field height
        // calibration. Delaying this until a first key/open changes the native
        // top index/hit testing at some DPI settings (including list rebuilds
        // inside CBN_SELCHANGE). Hidden painting is deferred independently.
        UiPrepareComboPopup(control, style);
        UiLayoutComboEdit(control,*style);
    }
}
} // namespace serialctl

namespace serialctl {
constexpr UINT UiFirstPaintReady = WM_APP + 190;
// Background scans and cached-list population start after the complete initial
// form has painted, not from WM_INITDIALOG or an arbitrary startup delay.
inline LRESULT CALLBACK UiFirstPaintProc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR notifyReady) {
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(h, UiFirstPaintProc, id);
        return DefSubclassProc(h, message, w, l);
    }
    const auto result = DefSubclassProc(h, message, w, l);
    if (message == WM_PAINT && IsWindow(h) && IsWindowVisible(h)) {
        RemoveWindowSubclass(h, UiFirstPaintProc, id);
        // Paint only already-invalid children. No full-window invalidation or
        // nested message pumping; controls and Cancel are ready before work.
        RedrawWindow(h, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
        if (IsWindow(h)) {
            wchar_t metrics[2]{};
            if (GetEnvironmentVariableW(L"SERIALCTL_UI_METRICS", metrics, 2))
                SetPropW(h, L"SerialCtl.DialogFirstPaint", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(GetTickCount64())));
            if (notifyReady) PostMessageW(h, UiFirstPaintReady, 0, 0);
        }
    }
    return result;
}
inline void UiRunAfterFirstPaint(HWND dialog, bool notifyReady = true) {
    // Keep the form functional even if native subclass registration fails.
    if (!SetWindowSubclass(dialog, UiFirstPaintProc, 89, notifyReady)) {
        if (notifyReady) PostMessageW(dialog, UiFirstPaintReady, 0, 0);
    } else
        // A native creation/layout call can already have validated the parent.
        // Guarantee a paint opportunity even for keyboard/programmatic opening.
        InvalidateRect(dialog, nullptr, FALSE);
}
// Restore only the owner of a modal dismissed while that modal was foreground.
// One restoration per dialog; never topmost and never from repaint/timer paths.
inline void UiEndOwnedDialog(HWND dialog, INT_PTR result) {
    HWND owner = GetWindow(dialog, GW_OWNER);
    if (owner && GetForegroundWindow() == dialog)
        SetPropW(owner, L"SerialCtl.RestoreModal", reinterpret_cast<HANDLE>(1));
    EndDialog(dialog, result);
}
class UiModalOwner {
  public:
    explicit UiModalOwner(HWND owner) : owner_(owner), focus_(GetFocus()) {
        RemovePropW(owner_, L"SerialCtl.RestoreModal");
    }
    ~UiModalOwner() {
        if (!IsWindow(owner_) || !RemovePropW(owner_, L"SerialCtl.RestoreModal"))
            return;
        SetActiveWindow(owner_);
        if (GetForegroundWindow() != owner_)
            SetForegroundWindow(owner_);
        if (IsWindow(focus_) && (focus_ == owner_ || IsChild(owner_, focus_)))
            SetFocus(focus_);
    }

  private:
    HWND owner_, focus_;
};
inline INT_PTR UiDialogBoxOwned(HINSTANCE instance, LPCWSTR resource, HWND owner, DLGPROC proc, LPARAM parameter) {
    UiModalOwner restore(owner);
    return DialogBoxParamW(instance, resource, owner, proc, parameter);
}
inline INT_PTR UiDialogBoxIndirectOwned(HINSTANCE instance, LPCDLGTEMPLATE resource, HWND owner, DLGPROC proc,
                                        LPARAM parameter) {
    UiModalOwner restore(owner);
    return DialogBoxIndirectParamW(instance, resource, owner, proc, parameter);
}
// Collect final child bounds/visibility, then commit one native layout transaction.
// If a native batch allocation fails, apply all final bounds individually.
class UiRedrawScope {
  public:
    explicit UiRedrawScope(HWND window) : window_(window), visible_((GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE) != 0) {
        if (visible_) SendMessageW(window_, WM_SETREDRAW, FALSE, 0);
    }
    ~UiRedrawScope() {
        if (!visible_ || !IsWindow(window_)) return;
        SendMessageW(window_, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    UiRedrawScope(const UiRedrawScope&) = delete;
    UiRedrawScope& operator=(const UiRedrawScope&) = delete;
  private:
    HWND window_;
    bool visible_;
};
class UiLayoutBatch {
  public:
    explicit UiLayoutBatch(bool discardOldPixels = false) : discardOldPixels_(discardOldPixels) {}
    void Move(HWND h, int x, int y, int w, int height, BOOL = FALSE) {
        auto &v = items_[h];
        v.rect = {x, y, x + w, y + height};
        v.move = true;
    }
    void Show(HWND h, int show) {
        items_[h].show = show == SW_HIDE ? 0 : 1;
    }
    void ComboVisibleHeight(HWND h, int height) {
        items_[h].comboHeight = height;
    }
    void Commit() {
        struct Move {
            HWND h;
            RECT rect;
            UINT flags;
        };
        std::vector<Move> changes;
        std::vector<std::pair<HWND, int>> combos;
        for (auto &p : items_) {
            auto h = p.first;
            auto &v = p.second;
            if (!h)
                continue;
            if (v.comboHeight >= 0)
                combos.push_back({h, v.comboHeight});
            UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE;
            bool different = false;
            if (v.move) {
                RECT r{};
                GetWindowRect(h, &r);
                MapWindowPoints(HWND_DESKTOP, GetParent(h), reinterpret_cast<POINT *>(&r), 2);
                // ComboBox window height is the closed field, while the requested
                // layout height also reserves its dropdown. Compare position/width
                // here and commit the visible height after the native move.
                if (v.comboHeight >= 0)
                    r.bottom = v.rect.bottom;
                if (!EqualRect(&r, &v.rect)) {
                    flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
                    // An owner-drawn control's rounded exterior depends on its
                    // final dimensions. Do not copy old edge pixels into the new
                    // rectangle while the full repaint is pending.
                    wchar_t className[16]{};
                    GetClassNameW(h, className, 16);
                    const auto style = GetWindowLongPtrW(h, GWL_STYLE);
                    if (discardOldPixels_ ||
                        (_wcsicmp(className, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_OWNERDRAW) ||
                        (_wcsicmp(className, L"LISTBOX") == 0 &&
                         (style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE))))
                        flags |= SWP_NOCOPYBITS;
                    different = true;
                }
            }
            bool visible = (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0;
            if (v.show >= 0 && visible != (v.show != 0)) {
                flags |= v.show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
                different = true;
            }
            if (different)
                changes.push_back({h, v.rect, flags});
        }
        items_.clear();
        HDWP batch = changes.empty() ? nullptr : BeginDeferWindowPos(static_cast<int>(changes.size()));
        for (auto &c : changes) {
            if (!batch)
                break;
            batch = DeferWindowPos(batch, c.h, nullptr, c.rect.left, c.rect.top, c.rect.right - c.rect.left,
                                   c.rect.bottom - c.rect.top, c.flags);
        }
        bool applied = batch && EndDeferWindowPos(batch);
        if (!applied)
            for (auto &c : changes)
                SetWindowPos(c.h, nullptr, c.rect.left, c.rect.top, c.rect.right - c.rect.left,
                             c.rect.bottom - c.rect.top, c.flags);
        for (auto &c : changes)
            InvalidateRect(c.h, nullptr, FALSE);
        for (auto &combo : combos) {
            // Selection-height getters/setters can account for native insets
            // differently. Calibrate against the actual window after a write;
            // never assume a fixed system border thickness across DPI/themes.
            int heightBias = 0;
            for (int attempt = 0; attempt < 3 && IsWindow(combo.first); ++attempt) {
                RECT bounds{};
                GetWindowRect(combo.first, &bounds);
                const int visible = bounds.bottom - bounds.top;
                if (visible == combo.second)
                    break;
                const auto selection = static_cast<WPARAM>(-1);
                const int current = static_cast<int>(SendMessageW(combo.first, CB_GETITEMHEIGHT, selection, 0));
                if (current == CB_ERR)
                    break;
                const int desired = std::max(1, current + combo.second - visible - heightBias);
                if (desired == current)
                    break;
                SendMessageW(combo.first, CB_SETITEMHEIGHT, selection, desired);
                const int reported = static_cast<int>(SendMessageW(combo.first, CB_GETITEMHEIGHT, selection, 0));
                if (reported != CB_ERR)
                    heightBias = reported - desired;
                InvalidateRect(combo.first, nullptr, FALSE);
            }
        }
    }
    ~UiLayoutBatch() {
        Commit();
    }

  private:
    bool discardOldPixels_;
    struct Item {
        RECT rect{};
        bool move = false;
        int comboHeight = -1;
        int show = -1;
    };
    std::map<HWND, Item> items_;
};
inline void UiPlus(HDC dc, const RECT &r, COLORREF color, int dpi) {
    int half = MulDiv(7, dpi, 96), width = std::max(1, MulDiv(2, dpi, 96));
    int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const POINT horizontal[]{{cx - half, cy}, {cx + half, cy}};
    const POINT vertical[]{{cx, cy - half}, {cx, cy + half}};
    UiPolyline(dc, horizontal, 2, color, static_cast<float>(width));
    UiPolyline(dc, vertical, 2, color, static_cast<float>(width));
}
inline void UiDrawProgressBar(HDC dc, int left, int top, int right, int dpi,
                              std::uint64_t bytes, std::uint64_t total, bool indeterminate,
                              COLORREF trackColor, COLORREF fillColor) {
    const auto d = [dpi](int n) { return MulDiv(n, dpi, 96); };
    const int bottom = top + d(6);
    const int radius = d(3);
    UiBox(dc, {left, top, right, bottom}, trackColor, trackColor, radius);
    if (total > 0 && bytes > 0) {
        const auto fraction = static_cast<long double>(std::min(bytes, total)) / total;
        const LONG fillRight = left + static_cast<LONG>((right - left) * fraction);
        if (fillRight > left) {
            UiBox(dc, {left, top, fillRight, bottom}, fillColor, fillColor, radius);
        }
    } else if (indeterminate && total == 0) {
        const int width = std::max(1, right - left);
        const int blockWidth = std::max(d(28), width / 4);
        const int travel = std::max(1, width + blockWidth);
        const int tick = static_cast<int>(bytes == 0 ? ((GetTickCount64() / 12) % travel)
                                                     : ((bytes * 13 + (GetTickCount64() / 15)) % travel)) - blockWidth;
        const int bLeft = std::clamp(left + tick, left, right);
        const int bRight = std::clamp(left + tick + blockWidth, left, right);
        if (bRight > bLeft) {
            UiBox(dc, {bLeft, top, bRight, bottom}, fillColor, fillColor, radius);
        }
    }
}
} // namespace serialctl

#include "CommandNotebook.h"
#include "UiMetrics.h"
#include "UiStyle.h"
#include "UiPopupMenu.h"
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>
namespace serialctl {
namespace {
constexpr int EditorId = 410, MoreId = 411, FirstButton = 412;
void TextAt(HDC dc, HFONT font, RECT r, const std::wstring &s, COLORREF color,
            UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &r, format);
    SelectObject(dc, old);
}
void Fill(HDC dc, RECT r, COLORREF color) {
    auto b = CreateSolidBrush(color);
    FillRect(dc, &r, b);
    DeleteObject(b);
}
} // namespace
CommandNotebook::~CommandNotebook() {
    if (surfaceBrush_) {
        DeleteObject(surfaceBrush_);
        surfaceBrush_ = nullptr;
    }
}
bool CommandNotebook::Create(HWND parent, int id) {
    static const auto rich = [] {
        wchar_t path[MAX_PATH]{};
        GetSystemDirectoryW(path, MAX_PATH);
        std::wstring dll = std::wstring(path) + L"\\msftedit.dll";
        return LoadLibraryW(dll.c_str());
    }();
    if (!rich)
        return false;
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"SerialCtlCommandNotebook";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    window_ =
        CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0,
                        0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), wc.hInstance, this);
    return window_ && editor_;
}
LRESULT CALLBACK CommandNotebook::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto self = reinterpret_cast<CommandNotebook *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<CommandNotebook *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        self->window_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->Message(m, w, l) : DefWindowProcW(h, m, w, l);
}
void CommandNotebook::Style(bool dark, int dpi, HFONT ui, HFONT mono) {
    const bool fontChanged = mono_ != mono;
    dark_ = dark;
    dpi_ = dpi;
    ui_ = ui;
    mono_ = mono;
    gutter_ = D(48);
    for (auto b : buttons_)
        SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(ui), FALSE);
    if (fontChanged)
        SendMessageW(editor_, WM_SETFONT, reinterpret_cast<WPARAM>(mono), FALSE);
    const auto c = UiTheme(dark);
    if (surfaceBrush_)
        DeleteObject(surfaceBrush_);
    surfaceBrush_ = CreateSolidBrush(c.surface);
    SendMessageW(editor_, EM_SETBKGNDCOLOR, 0, c.surface);
    ApplyTextColor();
    HDC dc = GetDC(editor_);
    auto old = SelectObject(dc, mono);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    rowHeight_ = tm.tmHeight;
    SelectObject(dc, old);
    ReleaseDC(editor_, dc);
    Layout();
    Refresh(true);
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void CommandNotebook::ApplyTextColor() {
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    cf.crTextColor = UiTheme(dark_).text;
    SendMessageW(editor_, EM_SETCHARFORMAT, 0, reinterpret_cast<LPARAM>(&cf));
}
void CommandNotebook::SetText(const std::wstring &text, bool dirty) {
    loading_ = true;
    SetWindowTextW(editor_, text.c_str());
    SendMessageW(editor_, EM_EMPTYUNDOBUFFER, 0, 0);
    loading_ = false;
    Refresh(true);
    dirty_ = dirty;
    Selection(0, 0);
    InvalidateRect(window_, nullptr, FALSE);
}
void CommandNotebook::Selection(LONG a, LONG b) {
    CHARRANGE range{a, b};
    SendMessageW(editor_, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
    Refresh();
}
size_t CommandNotebook::NativeRow(LONG position) const {
    const auto row = SendMessageW(editor_, EM_EXLINEFROMCHAR, 0, std::max(0L, position));
    return std::min(lines_.size() - 1, static_cast<size_t>(std::max<LRESULT>(0, row)));
}
std::pair<size_t, size_t> CommandNotebook::SelectedRows() const {
    return {NativeRow(selection_.cpMin),
            NativeRow(selection_.cpMin == selection_.cpMax ? selection_.cpMax : selection_.cpMax - 1)};
}
void CommandNotebook::SelectLine(size_t line) {
    const auto start = SendMessageW(editor_, EM_LINEINDEX, line, 0);
    if (start >= 0)
        Selection(static_cast<LONG>(start), static_cast<LONG>(start));
}
std::vector<std::wstring> CommandNotebook::SelectedCommands() const {
    const auto range = SelectedRows();
    std::vector<std::wstring> commands;
    for (size_t i = range.first; i <= range.second; ++i) {
        auto text = CommandLineText(text_, lines_[i]);
        if (!text.empty())
            commands.push_back(std::move(text));
    }
    return commands;
}
void CommandNotebook::State(bool writable, bool running) {
    const bool different = writable != writable_ || running != running_;
    const bool wasRunning = running_;
    writable_ = writable;
    running_ = running;
    EnableWindow(buttons_[0], running || writable);
    for (int i = 1; i < 4; ++i)
        EnableWindow(buttons_[i], !running);
    if (wasRunning != running)
        SendMessageW(editor_, EM_SETREADONLY, running, 0);
    if (wasRunning != running)
        SetWindowTextW(buttons_[0], running ? L"暂停发送" : L"运行");
    if (different) {
        InvalidateRect(window_, nullptr, FALSE);
        for (auto b : buttons_)
            InvalidateRect(b, nullptr, FALSE);
    }
}
void CommandNotebook::Refresh(bool edit) {
    if (edit) {
        GETTEXTLENGTHEX len{GTL_NUMCHARS | GTL_PRECISE, 1200};
        const auto n = SendMessageW(editor_, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&len), 0);
        std::wstring value(static_cast<size_t>(std::max<LRESULT>(0, n)) + 1, L'\0');
        GETTEXTEX get{static_cast<DWORD>(value.size() * sizeof(wchar_t)), GT_RAWTEXT, 1200, nullptr, nullptr};
        const auto count =
            SendMessageW(editor_, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&get), reinterpret_cast<LPARAM>(value.data()));
        value.resize(static_cast<size_t>(std::max<LRESULT>(0, count)));
        if (value != text_) {
            text_ = std::move(value);
            lines_ = CommandLines(text_);
            remarkColumns_.clear();
            remarkColumns_.reserve(lines_.size());
            const std::wstring_view document(text_);
            for (const auto &line : lines_)
                remarkColumns_.push_back(FindCommandRemark(document.substr(line.start, line.end - line.start)));
            InvalidateRect(editor_, nullptr, FALSE);
            if (!loading_)
                dirty_ = true;
        }
    }
    if (edit && mono_) {
        HDC dc = GetDC(editor_);
        const auto old = SelectObject(dc, mono_);
        contentWidth_ = 0;
        for (const auto &line : lines_) {
            SIZE size{};
            if (GetTextExtentPoint32W(dc, text_.data() + line.start, static_cast<int>(line.end - line.start), &size))
                contentWidth_ = std::max(contentWidth_, static_cast<int>(size.cx) + D(16));
        }
        SelectObject(dc, old);
        ReleaseDC(editor_, dc);
    }
    SendMessageW(editor_, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection_));
    RECT client{};
    GetClientRect(window_, &client);
    RECT left{0, top_, gutter_, bottom_};
    RECT horizontalLane{0, bottom_ - D(16), client.right, bottom_};
    RECT right{client.right - D(16), top_, client.right, bottom_};
    InvalidateRect(window_, &left, FALSE);
    InvalidateRect(window_, &horizontalLane, FALSE);
    InvalidateRect(window_, &right, FALSE);
    if (edit) {
        RECT title{0, 0, client.right, D(32)};
        InvalidateRect(window_, &title, FALSE);
    }
    if (changed && !loading_)
        changed();
}
void CommandNotebook::SetDeferLayout(bool defer) {
    if (deferLayout_ == defer) return;
    deferLayout_ = defer;
    if (!deferLayout_) Layout();
}

void CommandNotebook::Layout() {
    if (!editor_ || deferLayout_)
        return;
    RECT r{};
    GetClientRect(window_, &r);
    const int w = r.right;
    if (w == lastLayoutWidth_ && r.bottom == lastLayoutHeight_ && dpi_ == lastLayoutDpi_ && gutter_ == lastLayoutGutter_)
        return;
    lastLayoutWidth_ = w;
    lastLayoutHeight_ = r.bottom;
    lastLayoutDpi_ = dpi_;
    lastLayoutGutter_ = gutter_;
    const int height = D(Ui::CompactIconButtonSize), gap = D(8);
    UiLayoutBatch batch(true);
    batch.Move(more_, std::max(0, w - D(28)), D(2), D(28), D(28));
    const int width=std::max(D(28),std::min(D(64),(w-3*gap)/4));
    const int start=std::max(0,(w-width*4-gap*3)/2);
    for (int i = 0; i < 4; ++i)
        batch.Move(buttons_[i],start+i*(width+gap),D(40),width,height);
    top_ = D(80);
    bottom_ = std::max(top_ + D(24), static_cast<int>(r.bottom));
    batch.Move(editor_, gutter_, top_, std::max(1, w - gutter_ - D(16)), std::max(1, bottom_ - top_ - D(16)));
    batch.Commit();
    RECT format{};
    GetClientRect(editor_, &format);
    format.left = D(4);
    format.top = 0;
    format.right = std::max<LONG>(format.left + 1, format.right - D(4));
    SendMessageW(editor_, EM_SETRECT, 0, reinterpret_cast<LPARAM>(&format));
    InvalidateRect(window_, nullptr, FALSE);
}
void CommandNotebook::Paint(HDC dc) {
    RECT r{};
    GetClientRect(window_, &r);
    const auto c = UiTheme(dark_);
    Fill(dc, r, c.surface);
    const auto fileName = name_ + (dirty_ ? L"  •" : L"");
    SIZE extent{};
    const auto oldFont = SelectObject(dc, ui_);
    GetTextExtentPoint32W(dc, fileName.c_str(), static_cast<int>(fileName.size()), &extent);
    SelectObject(dc, oldFont);
    const int fileWidth = std::max(1, std::min<int>(r.right - D(38), extent.cx + D(48)));
    RECT file{D(2), D(2), D(2) + fileWidth, D(30)};
    fileBounds_ = file;
    UiRoundedSurface(dc, file, c.raised, c.raised, UiCapsuleRadius(file), dpi_);
    UiDrawGlyph(dc, {D(10), D(8), D(26), D(24)}, c.muted, UiGlyph::Document);
    file.left = D(32);
    file.right -= D(8);
    TextAt(dc, ui_, file, fileName, c.text);
    RECT editRect{0, top_, r.right, bottom_};
    Fill(dc, editRect, c.surface);
    POINT scroll{};
    SendMessageW(editor_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    const auto range = SelectedRows();
    const int step = std::max(1, rowHeight_);
    const size_t firstLine = static_cast<size_t>(std::max<LONG>(0, scroll.y / step));
    int y = top_ - (scroll.y % step);
    if (firstLine < lines_.size()) {
        const auto nativeStart = SendMessageW(editor_, EM_LINEINDEX, firstLine, 0);
        if (nativeStart >= 0) {
            POINTL point{};
            SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), nativeStart);
            if (firstLine > 0 && lines_[firstLine].start == lines_[firstLine].end) {
                POINTL previous{};
                const auto prev = SendMessageW(editor_, EM_LINEINDEX, firstLine - 1, 0);
                SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&previous), prev);
                if (point.y <= previous.y)
                    point.y = previous.y + step;
            }
            y = top_ + point.y;
        }
    }
    for (size_t line = firstLine; line < lines_.size(); ++line, y += step) {
        if (y >= bottom_ - D(16))
            break;
        if (y + step <= top_)
            continue;
        RECT nr{D(18), y, gutter_ - D(6), y + step};
        TextAt(dc, mono_, nr, std::to_wstring(line + 1), c.muted, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        if (line >= range.first && line <= range.second && !CommandLineText(text_, lines_[line]).empty())
            UiDrawGlyph(dc, {D(1), y + (step - D(12)) / 2, D(13), y + (step + D(12)) / 2},
                        writable_ ? UiAccentInk(dark_) : c.muted, UiGlyph::Run);
    }
    vertical_ = {};
    horizontal_ = {};
    RECT er{};
    GetClientRect(editor_, &er);
    const int fullHeight = static_cast<int>(SendMessageW(editor_, EM_GETLINECOUNT, 0, 0)) * rowHeight_,
              viewHeight = er.bottom;
    if (fullHeight > viewHeight && viewHeight > 0) {
        const int track = bottom_ - top_ - D(16), thumb = std::max(D(28), MulDiv(track, viewHeight, fullHeight));
        const int y = top_ + MulDiv(std::clamp<int>(scroll.y, 0, std::max(1, fullHeight - viewHeight)), track - thumb,
                                    std::max(1, fullHeight - viewHeight));
        vertical_ = {r.right - D(8), y, r.right - D(3), y + thumb};
        UiDrawScrollbarThumb(dc, vertical_, dpi_, c);
    }
    // RichEdit keeps native horizontal ranges even with system chrome omitted.
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMax = contentWidth_ - 1;
    info.nPage = static_cast<UINT>(er.right);
    const int fullWidth = contentWidth_;
    if (fullWidth > static_cast<int>(info.nPage) && info.nPage) {
        const int track = std::max(1, static_cast<int>(r.right) - gutter_ - D(16));
        const int thumb = std::min(track, std::max(D(28), MulDiv(track, static_cast<int>(info.nPage), fullWidth)));
        const int x = gutter_ + MulDiv(std::max<LONG>(0, scroll.x), track - thumb,
                                       std::max(1, fullWidth - static_cast<int>(info.nPage)));
        horizontal_ = {x, bottom_ - D(8), x + thumb, bottom_ - D(3)};
        UiDrawScrollbarThumb(dc, horizontal_, dpi_, c);
    }
}
void CommandNotebook::Scroll(int x, int y) {
    POINT p{std::max(0, x), std::max(0, y)};
    SendMessageW(editor_, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&p));
    InvalidateRect(editor_, nullptr, FALSE);
    Refresh();
}
void CommandNotebook::Wheel(WPARAM wParam) {
    if (!editor_) return;
    if (GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) {
        POINT current{};
        SendMessageW(editor_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&current));
        Scroll(current.x - MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), D(72), WHEEL_DELTA), current.y);
        return;
    }
    UINT lines = 3;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0)) lines = 3;
    if (lines == 0) { wheelRemainder_ = 0; return; }
    // RichEdit has no native scrollbar: move its actual scroll origin, rather
    // than forwarding WM_MOUSEWHEEL to a control with no WS_VSCROLL style.
    wheelRemainder_ += GET_WHEEL_DELTA_WPARAM(wParam);
    const int notches = wheelRemainder_ / WHEEL_DELTA;
    wheelRemainder_ %= WHEEL_DELTA;
    if (!notches) return;
    RECT view{};
    GetClientRect(editor_, &view);
    const int height = std::max(1, static_cast<int>(view.bottom - view.top));
    const long long documentHeight = static_cast<long long>(
        SendMessageW(editor_, EM_GETLINECOUNT, 0, 0)) * std::max(1, rowHeight_);
    const long long maximum = std::max(0LL, documentHeight - height);
    POINT current{};
    SendMessageW(editor_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&current));
    const long long pixelsPerNotch = lines == WHEEL_PAGESCROLL
        ? height : static_cast<long long>(std::min<UINT>(lines, 100)) * std::max(1, rowHeight_);
    const long long target = std::clamp(static_cast<long long>(current.y) - notches * pixelsPerNotch,
                                        0LL, maximum);
    Scroll(current.x, static_cast<int>(target));
}
void CommandNotebook::Menu() {
    HMENU menu = CreatePopupMenu();
    const auto colors = UiTheme(dark_);
    auto background = CreateSolidBrush(colors.surface);
    MENUINFO info{sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = background;
    SetMenuInfo(menu, &info);
    std::vector<std::wstring> labels{L"正文双击运行"};
    const unsigned values[] = {100, 500, 1500, 5000};
    for (const auto value : values)
        labels.push_back(L"发送间隔 " + std::to_wstring(value) + L" ms");
    AppendMenuW(menu, MF_OWNERDRAW | (doubleClick_ ? MF_CHECKED : 0), 1, labels[0].c_str());
    AppendMenuW(menu, MF_OWNERDRAW | MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < 4; ++i)
        AppendMenuW(menu, MF_OWNERDRAW | (interval_ == values[i] ? MF_CHECKED : 0), 10 + i, labels[i + 1].c_str());
    RECT r{};
    GetWindowRect(more_, &r);
    auto choice = UiPopupMenu::Track(menu,TPM_RETURNCMD|TPM_RIGHTALIGN,r.right,r.bottom,window_,UiFieldStyle{&dark_,ui_,dpi_});
    DestroyMenu(menu);
    DeleteObject(background);
    if (choice == 1)
        doubleClick_ = !doubleClick_;
    if (choice >= 10 && choice < 14)
        interval_ = values[choice - 10];
    if (choice && optionsChanged)
        optionsChanged();
    InvalidateRect(window_, nullptr, FALSE);
}
void CommandNotebook::SelectionInk(HDC dc) {
    const auto c = UiTheme(dark_);
    RECT client{};
    GetClientRect(editor_, &client);
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, 0, 0, client.right, client.bottom);
    auto font = SelectObject(dc, mono_);
    // Keep RichEdit in plain-text mode. Color is paint-only: no format or
    // selection mutations enter the editor's undo history or clipboard.
    SetTextColor(dc, c.muted);
    SetBkMode(dc, TRANSPARENT);
    const auto first = static_cast<size_t>(std::max<LRESULT>(0, SendMessageW(editor_, EM_GETFIRSTVISIBLELINE, 0, 0)));
    for (size_t i = first; i < lines_.size(); ++i) {
        const auto nativeStart = SendMessageW(editor_, EM_LINEINDEX, i, 0);
        if (nativeStart < 0)
            break;
        POINTL p{};
        SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&p), nativeStart);
        if (p.y >= client.bottom)
            break;
        const auto column = remarkColumns_[i];
        if (column == std::wstring_view::npos || p.y + rowHeight_ <= 0)
            continue;
        const auto &line = lines_[i];
        const auto position = [&](size_t offset) {
            POINTL point{};
            SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), nativeStart + offset - line.start);
            return point;
        };
        const auto start = position(line.start + column);
        if (start.x >= client.right)
            continue;
        // Clip at the delimiter, not the native end caret: fallback CJK
        // glyphs can extend beyond the latter. Use RichEdit's tab positions.
        const RECT box{start.x, p.y, client.right, p.y + rowHeight_};
        Fill(dc, box, c.surface);
        for (size_t begin = line.start + column; begin < line.end;) {
            if (text_[begin] == L'\t') {
                ++begin;
                continue;
            }
            const auto run = position(begin);
            if (run.x >= client.right)
                break;
            const auto limit = std::min(line.end, begin + 8191);
            auto end = begin;
            while (end < limit && text_[end] != L'\t')
                ++end;
            if (end == limit && end < line.end && IS_LOW_SURROGATE(text_[end]))
                --end;
            ExtTextOutW(dc, run.x, run.y, ETO_CLIPPED, &box, text_.data() + begin,
                        static_cast<UINT>(end - begin), nullptr);
            begin = end;
        }
    }
    SetBkColor(dc, c.accent);
    SetTextColor(dc, RGB(255, 255, 255));
    const auto range = SelectedRows();
    for (size_t i = range.first; i <= range.second; ++i) {
        const auto nativeStart = SendMessageW(editor_, EM_LINEINDEX, i, 0);
        if (nativeStart < 0)
            break;
        const size_t columnA =
            static_cast<size_t>(std::max<LRESULT>(0, static_cast<LRESULT>(selection_.cpMin) - nativeStart));
        const size_t columnB =
            static_cast<size_t>(std::max<LRESULT>(0, static_cast<LRESULT>(selection_.cpMax) - nativeStart));
        const auto a = lines_[i].start + std::min(columnA, lines_[i].end - lines_[i].start);
        const auto b = lines_[i].start + std::min(columnB, lines_[i].end - lines_[i].start);
        if (b <= a)
            continue;
        POINTL p{}, end{};
        SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&p), nativeStart + a - lines_[i].start);
        if (p.y >= client.bottom)
            break;
        if (p.y + rowHeight_ < 0)
            continue;
        SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&end), nativeStart + b - lines_[i].start);
        POINTL last{};
        SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&last), nativeStart + b - lines_[i].start - 1);
        SIZE tail{}, space{};
        GetTextExtentPoint32W(dc, text_.data() + b - 1, 1, &tail);
        GetTextExtentPoint32W(dc, L" ", 1, &space);
        end.x = std::max(end.x, last.x + tail.cx);
        if (static_cast<size_t>(selection_.cpMax) > static_cast<size_t>(nativeStart) + lines_[i].end - lines_[i].start)
            end.x += space.cx;
        RECT box{p.x, p.y, end.x, p.y + rowHeight_};
        Fill(dc, box, c.accent);
        // Native tab stops are retained; never draw a TAB as a visible glyph.
        for (size_t begin = a; begin < b;) {
            if (text_[begin] == L'\t') {
                ++begin;
                continue;
            }
            size_t finish = begin;
            while (finish < b && text_[finish] != L'\t' && finish - begin < 8192)
                ++finish;
            POINTL run{};
            SendMessageW(editor_, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&run),
                         nativeStart + begin - lines_[i].start);
            ExtTextOutW(dc, run.x, run.y, ETO_CLIPPED, &box, text_.data() + begin, static_cast<UINT>(finish - begin),
                        nullptr);
            begin = finish;
        }
    }
    SelectObject(dc, font);
    RestoreDC(dc, saved);
}
LRESULT CALLBACK CommandNotebook::ButtonProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (m == WM_RBUTTONUP && GetDlgCtrlID(h) == FirstButton && IsWindowEnabled(h)) {
        auto* self = reinterpret_cast<CommandNotebook*>(data);
        RECT bounds{};
        GetClientRect(h, &bounds);
        if (self->action && PtInRect(&bounds, {GET_X_LPARAM(l), GET_Y_LPARAM(l)})) self->action(5);
        return 0;
    }
    if (m == WM_NCDESTROY)
        RemoveWindowSubclass(h, ButtonProc, id);
    // Owner-drawn buttons must treat the second press as another ordinary
    // press/release, so rapid Run -> Stop is never swallowed by BN_DOUBLECLICKED.
    return DefSubclassProc(h, m == WM_LBUTTONDBLCLK ? WM_LBUTTONDOWN : m, w, l);
}
LRESULT CALLBACK CommandNotebook::EditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto self = reinterpret_cast<CommandNotebook *>(data);
    if (m == WM_NCDESTROY) {
        RemoveWindowSubclass(h, EditProc, id);
        return DefSubclassProc(h, m, w, l);
    }
    if (m == WM_DROPFILES) {
        SendMessageW(self->window_, m, w, l);
        return 0;
    }
    if (m == WM_MOUSEWHEEL) {
        // The document surface and its non-client gutter must scroll alike.
        // Consume the event so RichEdit cannot double-scroll it.
        self->Wheel(w);
        return 0;
    }
    if (m == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && w == 'O') {
        if (self->action)
            self->action(3);
        return 0;
    }
    if (m == WM_CHAR && w == 15)
        return 0;
    if (m == WM_CONTEXTMENU) {
        HMENU menu = CreatePopupMenu();
        const wchar_t *labels[] = {L"撤销", L"剪切", L"复制", L"粘贴", L"全选"};
        for (int i = 0; i < 5; ++i)
            AppendMenuW(menu, MF_OWNERDRAW | ((self->running_ && (i == 0 || i == 1 || i == 3)) ? MF_GRAYED : 0), i + 1,
                        labels[i]);
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (point.x == -1 && point.y == -1) {
            GetCaretPos(&point);
            ClientToScreen(h, &point);
        }
        const auto picked = UiPopupMenu::Track(menu,TPM_RETURNCMD,point.x,point.y,self->window_,UiFieldStyle{&self->dark_,self->ui_,self->dpi_});
        DestroyMenu(menu);
        const UINT messages[] = {WM_UNDO, WM_CUT, WM_COPY, WM_PASTE};
        if (picked >= 1 && picked <= 4)
            SendMessageW(h, messages[picked - 1], 0, 0);
        if (picked == 5) {
            CHARRANGE range{0, -1};
            SendMessageW(h, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        }
        return 0;
    }
    if (m == WM_KEYDOWN && w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        CHARRANGE range{0, -1};
        SendMessageW(h, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        return 0;
    }
    if ((m == WM_KEYDOWN && w == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000))) {
        if (self->action)
            self->action(1);
        return 0;
    }
    if (m == WM_CHAR && (w == L'\r' || w == L'\n') && (GetKeyState(VK_CONTROL) & 0x8000))
        return 0;
    if (m == WM_LBUTTONDBLCLK && self->doubleClick_ && !self->running_) {
        POINTL p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        const auto pos = SendMessageW(h, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&p));
        if (pos < 0) return 0;
        const auto row = self->NativeRow(static_cast<LONG>(pos));
        if (row >= self->lines_.size()) return 0;
        const auto& line = self->lines_[row];
        const auto first = self->text_.find_first_not_of(L" \t", line.start);
        if (line.start == line.end || first >= line.end) return 0;
        POINTL start{};
        SendMessageW(h, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&start), static_cast<LPARAM>(first));
        TEXTMETRICW metrics{};
        HDC dc = GetDC(h); const auto font = SelectObject(dc, self->mono_);
        GetTextMetricsW(dc, &metrics); SelectObject(dc, font); ReleaseDC(h, dc);
        if (p.y < start.y || p.y >= start.y + std::max<LONG>(1, metrics.tmHeight) ||
            p.x < start.x) return 0;
        if (self->runLine) self->runLine(row);
        return 0;
    }
    const auto result = DefSubclassProc(h, m, w, l);
    // RichEdit can restore the old default ink along with an edit from before
    // a theme change. Reapply the uniform plain-text color after native undo.
    if (((m == EM_UNDO || m == WM_UNDO || m == EM_REDO) && result) ||
        (m == WM_KEYDOWN && (w == 'Z' || w == 'Y') && (GetKeyState(VK_CONTROL) & 0x8000)) ||
        (m == WM_CHAR && (w == 0x1A || w == 0x19)))
        self->ApplyTextColor();
    if (m == WM_PAINT) {
        HDC dc = GetDC(h);
        self->SelectionInk(dc);
        ReleaseDC(h, dc);
    }
    if (m == WM_HSCROLL || m == WM_VSCROLL || m == WM_KEYUP || m == WM_LBUTTONUP)
        self->Refresh();
    return result;
}
LRESULT CommandNotebook::Message(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        if (!surfaceBrush_)
            surfaceBrush_ = CreateSolidBrush(UiTheme(dark_).surface);
        editor_ =
            CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NOOLEDRAGDROP | ES_MULTILINE | ES_AUTOVSCROLL |
                                ES_AUTOHSCROLL | ES_WANTRETURN | ES_NOHIDESEL,
                            0, 0, 0, 0, window_, reinterpret_cast<HMENU>(EditorId), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(editor_, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        SendMessageW(editor_, EM_EXLIMITTEXT, 0, 4 * 1024 * 1024);
        SendMessageW(editor_, EM_SETTARGETDEVICE, 0, 1);
        SendMessageW(editor_, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE | ENM_SCROLL);
        SetWindowSubclass(editor_, EditProc, 1, reinterpret_cast<DWORD_PTR>(this));
        DragAcceptFiles(editor_, TRUE);
        DragAcceptFiles(window_, TRUE);
        const wchar_t *labels[] = {L"运行", L"保存", L"导入", L"导出"};
        for (int i = 0; i < 4; ++i) {
            buttons_[i] =
                CreateWindowExW(0, L"BUTTON", labels[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                                window_, reinterpret_cast<HMENU>(FirstButton + i), GetModuleHandleW(nullptr), nullptr);
            UiStyleButton(buttons_[i]);
            SetWindowSubclass(buttons_[i], ButtonProc, 2, reinterpret_cast<DWORD_PTR>(this));
        }
        more_ = CreateWindowExW(0, L"BUTTON", L"更多选项", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0,
                                0, window_, reinterpret_cast<HMENU>(MoreId), GetModuleHandleW(nullptr), nullptr);
        UiStyleButton(more_);
        tooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                   CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, window_, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
        const wchar_t *tips[] = {L"运行当前行或选中行的完整命令 · Ctrl+Enter；发送期间可停止", L"保存命令笔记",
                                 L"导入 UTF-8 文本；也可直接拖入一个文件", L"导出命令笔记"};
        for (int i = 0; i < 4; ++i) {
            TOOLINFOW t{sizeof(t)};
            t.hwnd = window_;
            t.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            t.uId = reinterpret_cast<UINT_PTR>(buttons_[i]);
            t.lpszText = const_cast<wchar_t *>(tips[i]);
            SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&t));
        }
        SendMessageW(tooltip_, TTM_SETMAXTIPWIDTH, 0, D(360));

        return 0;
    }
    case WM_SIZE:
        Layout();
        return 0;
    case WM_SETFOCUS:
        SetFocus(editor_);
        return 0;
    case WM_COMMAND:
        if (reinterpret_cast<HWND>(l) == editor_ && HIWORD(w) == EN_CHANGE) {
            if (!loading_)
                Refresh(true);
            return 0;
        }
        if (LOWORD(w) >= FirstButton && LOWORD(w) < FirstButton + 4 && HIWORD(w) == BN_CLICKED) {
            if (action)
                action(LOWORD(w) - FirstButton + 1);
            return 0;
        }
        if (LOWORD(w) == MoreId && HIWORD(w) == BN_CLICKED) {
            Menu();
            return 0;
        }
        break;
    case WM_NOTIFY:
        if (reinterpret_cast<NMHDR *>(l)->hwndFrom == editor_) {
            if (reinterpret_cast<NMHDR *>(l)->code == EN_SELCHANGE) {
                Refresh();
                InvalidateRect(editor_, nullptr, FALSE);
            }
        }
        return 0;
    case WM_DROPFILES: {
        auto h = reinterpret_cast<HDROP>(w);
        std::wstring path;
        if (DragQueryFileW(h, 0xFFFFFFFF, nullptr, 0) == 1) {
            const auto len = DragQueryFileW(h, 0, nullptr, 0);
            path.resize(len + 1);
            DragQueryFileW(h, 0, path.data(), len + 1);
            path.resize(len);
        }
        DragFinish(h);
        if (!path.empty() && drop)
            drop(path);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto &item = *reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (item.CtlType != ODT_MENU)
            break;
        item.itemWidth = D(240);
        item.itemHeight = item.itemData ? D(32) : D(8);
        return TRUE;
    }
    case WM_DRAWITEM: {
        const auto &it = *reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (it.CtlType == ODT_MENU) {
            UiBufferedPaint buffer(it.hDC, it.rcItem);
            auto dc = buffer.Dc();
            const auto c = UiTheme(dark_);
            Fill(dc, it.rcItem, c.surface);
            if (!it.itemData) {
                Fill(dc,
                     {it.rcItem.left + D(12), (it.rcItem.top + it.rcItem.bottom) / 2, it.rcItem.right - D(12),
                      (it.rcItem.top + it.rcItem.bottom) / 2 + 1},
                     c.border);
                return TRUE;
            }
            const bool selected = (it.itemState & ODS_SELECTED) != 0;
            if (selected)
                UiRoundedSurface(dc, it.rcItem, c.accent, c.accent, UiControlRadius(dpi_), dpi_);
            const auto ink = (it.itemState & ODS_DISABLED) ? c.muted : selected ? RGB(255, 255, 255) : c.text;
            if (it.itemState & ODS_CHECKED)
                UiDrawGlyph(dc, {D(8), it.rcItem.top + D(8), D(24), it.rcItem.top + D(24)}, ink, UiGlyph::Check);
            RECT label = it.rcItem;
            label.left += D(36);
            label.right -= D(12);
            TextAt(dc, ui_, label, reinterpret_cast<const wchar_t *>(it.itemData), ink);
            return TRUE;
        }
        UiBufferedPaint buffered(it.hDC, it.rcItem);
        HDC dc = buffered.Dc();
        auto c = UiTheme(dark_);
        Fill(dc, it.rcItem, c.surface);
        const int i = static_cast<int>(it.CtlID) - FirstButton;
        const bool more = it.CtlID == MoreId, enabled = IsWindowEnabled(it.hwndItem) != FALSE;
        const bool pressed = (it.itemState & ODS_SELECTED) != 0;
        const bool hovered = GetPropW(it.hwndItem, L"SerialCtl.PowerHover") != nullptr;
        const bool primary = i == 0 && enabled;
        auto v = primary ? UiButtonVisual(c, true, pressed, hovered, true)
                         : UiFlatIconVisual(c, c.surface, enabled, pressed, hovered);
        if (i == 0 && running_ && enabled) { v.fill = c.danger; v.ink = RGB(255,255,255); }
        if (primary || v.fill != c.surface)
            UiRoundedSurface(dc, it.rcItem, v.fill, v.fill, UiCapsuleRadius(it.rcItem), dpi_);
        if (more) {
            TextAt(dc, ui_, it.rcItem, L"···", v.ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else {
            const int size = D(Ui::CompactGlyphSize);
            const int x = (it.rcItem.left + it.rcItem.right - size) / 2;
            const int y = (it.rcItem.top + it.rcItem.bottom - size) / 2;
            UiGlyph glyph = i == 0   ? (running_ ? UiGlyph::Pause : UiGlyph::Run)
                            : i == 1 ? UiGlyph::Save
                            : i == 2 ? UiGlyph::Import
                                     : UiGlyph::Export;
            UiDrawGlyph(dc, {x, y, x + size, y + size}, v.ink, glyph);
        }
        UiButtonKeyboardFocus(dc, it.rcItem, it.itemState, dpi_, UiFocusInk(dark_, primary));
        return TRUE;
    }
    case WM_MOUSEWHEEL:
        Wheel(w);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; PtInRect(&fileBounds_, point)) {
            if (openFile) openFile();
            return 0;
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (p.x < gutter_ && p.y >= top_ && p.y < bottom_ - D(16) && !running_) {
            SetFocus(editor_);
            POINTL text{0, p.y - top_};
            const auto pos = SendMessageW(editor_, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&text));
            const auto row = NativeRow(static_cast<LONG>(pos));
            const auto range = SelectedRows();
            if (p.x < D(16) && row >= range.first && row <= range.second &&
                !CommandLineText(text_, lines_[row]).empty()) {
                armedLine_ = static_cast<int>(row);
                SetCapture(window_);
            } else
                SelectLine(row);
            return 0;
        }
        if (PtInRect(&vertical_, p)) {
            scrollAxis_ = 2;
            scrollGrab_ = p.y - vertical_.top;
            SetCapture(window_);
            return 0;
        }
        if (PtInRect(&horizontal_, p)) {
            scrollAxis_ = 1;
            scrollGrab_ = p.x - horizontal_.left;
            SetCapture(window_);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (scrollAxis_) {
            POINT scroll{};
            SendMessageW(editor_, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
            RECT r{};
            GetClientRect(editor_, &r);
            if (scrollAxis_ == 2) {
                const int full = static_cast<int>(SendMessageW(editor_, EM_GETLINECOUNT, 0, 0)) * rowHeight_,
                          track = bottom_ - top_ - D(16) - (vertical_.bottom - vertical_.top);
                Scroll(scroll.x, MulDiv(GET_Y_LPARAM(l) - top_ - scrollGrab_,
                                        std::max(0, full - static_cast<int>(r.bottom)), std::max(1, track)));
            } else {
                SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE};
                RECT view{};
                GetClientRect(editor_, &view);
                info.nMax = contentWidth_ - 1;
                info.nPage = static_cast<UINT>(view.right);
                RECT parent{};
                GetClientRect(window_, &parent);
                const int track = parent.right - gutter_ - D(16) - (horizontal_.right - horizontal_.left);
                Scroll(MulDiv(GET_X_LPARAM(l) - gutter_ - scrollGrab_,
                              std::max(0, info.nMax + 1 - static_cast<int>(info.nPage)), std::max(1, track)),
                       scroll.y);
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (armedLine_ >= 0) {
            const int line = armedLine_;
            armedLine_ = -1;
            if (GetCapture() == window_)
                ReleaseCapture();
            POINTL p{0, GET_Y_LPARAM(l) - top_};
            const auto pos = SendMessageW(editor_, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&p));
            const auto row = NativeRow(static_cast<LONG>(pos));
            if (GET_X_LPARAM(l) >= 0 && GET_X_LPARAM(l) < D(16) && GET_Y_LPARAM(l) >= top_ &&
                GET_Y_LPARAM(l) < bottom_ - D(16) && static_cast<int>(row) == line && runLine)
                runLine(row);
            return 0;
        }
        [[fallthrough]];
    case WM_CAPTURECHANGED:
        armedLine_ = -1;
        if (scrollAxis_) {
            scrollAxis_ = 0;
            if (GetCapture() == window_)
                ReleaseCapture();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLORBTN: {
        const auto c = UiTheme(dark_);
        HDC dc = reinterpret_cast<HDC>(w);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, c.text);
        SetBkColor(dc, c.surface);
        if (!surfaceBrush_)
            surfaceBrush_ = CreateSolidBrush(c.surface);
        return reinterpret_cast<LRESULT>(surfaceBrush_);
    }
    case WM_DESTROY:
        if (surfaceBrush_) {
            DeleteObject(surfaceBrush_);
            surfaceBrush_ = nullptr;
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(window_, &ps);
        RECT r{};
        GetClientRect(window_, &r);
        {
            UiBufferedPaint buffer(dc, r);
            Paint(buffer.Dc());
        }
        EndPaint(window_, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        Paint(reinterpret_cast<HDC>(w));
        return 0;
    }
    return DefWindowProcW(window_, m, w, l);
}
} // namespace serialctl

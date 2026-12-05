#include "XferPane.h"
#include "UiMetrics.h"
#include <algorithm>
#include <commdlg.h>
#include <limits>

namespace serialctl {
namespace {
std::wstring Text(HWND h) {
    if (!h) return {};
    const int n = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
}

bool Label(HWND h, const std::wstring& value) {
    if (!h || Text(h) == value) return false;
    SetWindowTextW(h, value.c_str());
    return true;
}

int Measure(HWND h, HFONT font, const std::wstring& text, int width) {
    if (!h || text.empty()) return 0;
    HDC dc = GetDC(h);
    auto old = font ? SelectObject(dc, font) : nullptr;
    RECT r{0, 0, std::max(1, width), 0};
    DrawTextW(dc, text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    if (old) SelectObject(dc, old);
    ReleaseDC(h, dc);
    return r.bottom;
}

std::wstring FileBaseName(const std::wstring& path) {
    if (path.empty()) return {};
    const auto slash = path.find_last_of(L"/\\");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}
} // namespace

XferPane::~XferPane() {
    if (window_) DestroyWindow(window_);
    if (surface_) DeleteObject(surface_);
    if (field_) DeleteObject(field_);
}

HWND XferPane::Control(int id) const {
    return GetDlgItem(id == Start || id == Cancel ? window_ : body_, id);
}

bool XferPane::Create(HWND parent, xfer::TransferController& controller, std::function<Target()> target,
                      HFONT font, bool dark, int dpi) {
    controller_ = &controller;
    target_ = std::move(target);
    font_ = font;
    dark_ = dark;
    dpi_ = dpi;
    style_ = {&dark_, font_, dpi_, false};

    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Proc;
    wc.lpszClassName = L"SerialCtlXferPane";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    window_ = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"串口传输文件",
                              WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 100, 100,
                              parent, nullptr, wc.hInstance, this);
    if (!window_) return false;

    wc.lpfnWndProc = BodyProc;
    wc.lpszClassName = L"SerialCtlXferBody";
    RegisterClassW(&wc);

    body_ = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"传输选项",
                            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 100, 100,
                            window_, nullptr, wc.hInstance, this);
    if (!body_) return false;

    const auto add = [&](int id, const wchar_t* cls, const wchar_t* text, DWORD extra) {
        auto h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | extra,
                                 0, 0, 1, 1, id == Start || id == Cancel ? window_ : body_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), wc.hInstance, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
        if (_wcsicmp(cls, L"BUTTON") == 0) UiStyleButton(h);
        if (_wcsicmp(cls, L"EDIT") == 0 || _wcsicmp(cls, L"COMBOBOX") == 0) {
            UiStyleField(h, &style_);
            SetPropW(h, L"SerialCtl.FieldSurface", reinterpret_cast<HANDLE>(1));
        }
        if (extra & WS_TABSTOP) SetWindowSubclass(h, FocusProc, 219, reinterpret_cast<DWORD_PTR>(this));
        return h;
    };

    add(DirectionLabel, L"STATIC", L"方向", SS_EDITCONTROL | SS_NOPREFIX);
    add(ModeLabel, L"STATIC", L"协议", SS_EDITCONTROL | SS_NOPREFIX);
    for (int id : {Direction, Mode}) {
        add(id, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP);
    }
    for (const auto* s : {L"发送文件", L"接收文件"}) {
        SendMessageW(Control(Direction), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
    }
    for (const auto* s : {L"原始二进制", L"XMODEM", L"YMODEM", L"ZMODEM"}) {
        SendMessageW(Control(Mode), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
    }
    SendMessageW(Control(Direction), CB_SETCURSEL, 0, 0);
    SendMessageW(Control(Mode), CB_SETCURSEL, 2, 0);

    add(FileLabel, L"STATIC", L"发送文件", SS_EDITCONTROL | SS_NOPREFIX);
    add(File, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP);
    auto browseBtn = add(Browse, L"BUTTON", L"选择文件", BS_OWNERDRAW | WS_TABSTOP);
    UiSetFlatIconButton(browseBtn);
    UiSetButtonGlyph(browseBtn, UiGlyph::Folder, L"选择文件");

    add(LengthLabel, L"STATIC", L"接收长度", SS_EDITCONTROL | SS_NOPREFIX);
    add(Length, L"EDIT", L"0", ES_AUTOHSCROLL | ES_NUMBER | WS_TABSTOP);
    add(Count, L"STATIC", L"", SS_EDITCONTROL | SS_NOPREFIX);
    add(Status, L"STATIC", L"", SS_EDITCONTROL | SS_NOPREFIX);

    add(Start, L"BUTTON", L"开始发送", BS_OWNERDRAW | WS_TABSTOP);
    auto cancelBtn = add(Cancel, L"BUTTON", L"取消传输", BS_OWNERDRAW | WS_TABSTOP);
    UiSetButtonGlyph(cancelBtn, UiGlyph::Stop, L"停止当前传输");

    Theme(dark, dpi, font);
    Refresh();
    return true;
}

void XferPane::Theme(bool dark, int dpi, HFONT font) {
    dark_ = dark;
    dpi_ = dpi;
    font_ = font;
    style_ = {&dark_, font_, dpi_, false};
    if (surface_) DeleteObject(surface_);
    if (field_) DeleteObject(field_);
    const auto c = UiTheme(dark_);
    const COLORREF backdrop = sharedProgress_ ? c.window : c.surface;
    surface_ = CreateSolidBrush(backdrop);
    field_ = CreateSolidBrush(c.field);
    if (!window_) return;

    for (int id : {Direction, Mode, File, Browse, Length, Start, Cancel, Help, Status, Source, Count,
                   DirectionLabel, ModeLabel, FileLabel, LengthLabel, EngineStatus}) {
        auto h = Control(id);
        if (!h) continue;
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
        wchar_t cls[24]{};
        GetClassNameW(h, cls, 24);
        if (_wcsicmp(cls, L"EDIT") == 0 || _wcsicmp(cls, L"COMBOBOX") == 0) {
            UiStyleField(h, &style_);
            SetPropW(h, L"SerialCtl.FieldSurface", reinterpret_cast<HANDLE>(1));
            UiSetControlBackdrop(h, backdrop);
        }
    }
    Layout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

int XferPane::SharedContentHeight() const {
    const bool showLength = lastRender_.receive && lastRender_.protocol < 2;
    return D(160) + (showLength ? D(56) : 0) + (Text(Control(Status)).empty() ? 0 : D(22));
}

void XferPane::Layout() {
    if (!body_) return;
    RECT client{};
    GetClientRect(window_, &client);
    const int width = std::max(1L, client.right);
    const int footer = D(sharedProgress_ ? 40 : 48);
    bodyHeight_ = std::max(1, static_cast<int>(client.bottom) - footer);

    UiLayoutBatch frame(true);
    frame.Move(body_, 0, 0, width, bodyHeight_);

    const int lane = sharedProgress_ ? 0 : D(16);
    const int contentWidth = std::max(D(80), width - lane);
    const int half = std::max(1, (contentWidth - D(12)) / 2);
    const int labelPad = D(4);
    const int fieldHeight = D(28);
    const int labelGap = D(sharedProgress_ ? 2 : 4);
    const int rowGap = D(sharedProgress_ ? 6 : 10);

    const auto measureLabel = [&](int id, int w, int minH) {
        return std::max(D(minH), Measure(body_, font_, Text(Control(id)), w) + labelPad);
    };

    const int dirLabelHeight = std::max(measureLabel(DirectionLabel, half, 20),
                                        measureLabel(ModeLabel, half, 20));
    const int fileLabelHeight = measureLabel(FileLabel, contentWidth, 20);
    const int lengthLabelHeight = measureLabel(LengthLabel, contentWidth, 20);
    const int countHeight = sharedProgress_ || Text(Control(Count)).empty() ? 0 : measureLabel(Count, contentWidth, 22);
    const int statusHeight = Text(Control(Status)).empty() ? 0 :
        (sharedProgress_ ? D(22) : measureLabel(Status, contentWidth, 28));

    const int yDirLabel = D(sharedProgress_ ? 4 : 8);
    const int yDir = yDirLabel + dirLabelHeight + labelGap;
    const int yFileLabel = yDir + fieldHeight + rowGap;
    const int yFile = yFileLabel + fileLabelHeight + labelGap;
    const int yLengthLabel = yFile + fieldHeight + rowGap;
    const int yLength = yLengthLabel + lengthLabelHeight + labelGap;
    const bool showLength = lastRender_.receive && lastRender_.protocol < 2;
    progressTop_ = (showLength ? yLength : yFile) + fieldHeight + rowGap;
    const int countTop = progressTop_ + (sharedProgress_ ? 0 : D(16));
    const int statusTop = countTop + countHeight;
    contentHeight_ = statusTop + statusHeight + D(sharedProgress_ ? 4 : 16);

    offset_ = sharedProgress_ ? 0 : std::clamp(offset_, 0, std::max(0, contentHeight_ - bodyHeight_));
    if (sharedProgress_) contentHeight_ = bodyHeight_;

    UiLayoutBatch fields(true);
    const auto move = [&](int id, int x, int y, int w, int h) {
        fields.Move(Control(id), x, y - offset_, std::max(1, w), h);
    };
    move(DirectionLabel, 0, yDirLabel, half, dirLabelHeight);
    move(ModeLabel, half + D(12), yDirLabel, half, dirLabelHeight);
    move(Direction, 0, yDir, half, D(180));
    move(Mode, half + D(12), yDir, half, D(200));
    fields.ComboVisibleHeight(Control(Direction), fieldHeight);
    fields.ComboVisibleHeight(Control(Mode), fieldHeight);
    move(FileLabel, 0, yFileLabel, contentWidth, fileLabelHeight);
    move(File, 0, yFile, std::max(D(40), contentWidth - D(40)), fieldHeight);
    move(Browse, contentWidth - D(28), yFile, D(28), fieldHeight);
    move(LengthLabel, 0, yLengthLabel, contentWidth, lengthLabelHeight);
    move(Length, 0, yLength, contentWidth, fieldHeight);
    fields.Show(Control(LengthLabel), showLength ? SW_SHOW : SW_HIDE);
    fields.Show(Control(Length), showLength ? SW_SHOW : SW_HIDE);
    fields.Show(Control(Count), countHeight ? SW_SHOW : SW_HIDE);
    fields.Show(Control(Status), statusHeight ? SW_SHOW : SW_HIDE);
    move(Count, 0, countTop, contentWidth, std::max(1, countHeight));
    move(Status, 0, statusTop, contentWidth, std::max(1, statusHeight));

    const int buttonWidth = std::max(1, (width - D(12)) / 2);
    const int buttonHeight = D(sharedProgress_ ? 32 : 36);
    const int top = std::max(0, static_cast<int>(client.bottom) - buttonHeight);
    frame.Move(Control(Start), 0, top, buttonWidth, buttonHeight);
    frame.Move(Control(Cancel), buttonWidth + D(12), top, buttonWidth, buttonHeight);

    frame.Commit();
    fields.Commit();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

void XferPane::Scroll(int amount) {
    offset_ = std::clamp(offset_ + amount, 0, std::max(0, contentHeight_ - bodyHeight_));
    Layout();
}

void XferPane::Refresh() {
    if (!window_ || !controller_) return;
    if (SendMessageW(Control(Direction), CB_GETDROPPEDSTATE, 0, 0) ||
        SendMessageW(Control(Mode), CB_GETDROPPEDSTATE, 0, 0)) {
        return;
    }

    const auto target = target_();
    const auto state = controller_->State();
    if (target.id != lastSessionId_) {
        lastSessionId_ = target.id;
        localNotice_.clear();
    }

    const bool receive = SendMessageW(Control(Direction), CB_GETCURSEL, 0, 0) == 1;
    const int protocol = static_cast<int>(SendMessageW(Control(Mode), CB_GETCURSEL, 0, 0));
    const bool supported = target.connection && target.connection->IsConnected() &&
                           target.connection->SupportsTransfer() && target.unavailable.empty();
    const bool relevant = (target.id != 0) && (state.session == target.id);
    const bool targetActive = state.busy && relevant;
    targetActive_ = targetActive;
    const bool showPartial = !state.partial.empty() && relevant;

    const std::wstring fileLabelText = receive ? L"接收保存到" : L"发送文件";

    const auto note = state.busy && !relevant
        ? L"其他连接正在传输，切回任务来源可查看或停止。"
        : (!state.busy && !localNotice_.empty()
               ? localNotice_
               : (targetActive || (!state.note.empty() && relevant)
                      ? state.note
                      : L""));
    const std::wstring statusText = note + (showPartial ? L"\r\n部分文件：" + state.partial : L"");

    const auto filePath = Text(Control(File));
    std::wstring displayName;
    if (relevant && !state.peerName.empty()) {
        displayName = state.peerName;
    } else if ((targetActive || relevant) && !state.path.empty()) {
        displayName = FileBaseName(state.path);
    } else if (!filePath.empty()) {
        displayName = FileBaseName(filePath);
    }
    const std::wstring nameSuffix = displayName.empty() ? L"" : (L" · " + displayName);

    std::wstring countText;
    if (targetActive) {
        if (state.total > 0) {
            countText = L"已传 " + std::to_wstring(state.bytes) + L" / " + std::to_wstring(state.total) +
                        L" 字节" + nameSuffix;
        } else if (state.bytes == 0) {
            countText = L"等待数据…" + nameSuffix;
        } else {
            countText = L"已接收 " + std::to_wstring(state.bytes) + L" 字节（总长度未知）" + nameSuffix;
        }
    } else if (relevant) {
        if (state.success) {
            countText = L"传输完成（" + std::to_wstring(state.bytes) + L" 字节）" + nameSuffix;
        } else if (state.cancelled) {
            countText = L"传输已停止（" + std::to_wstring(state.bytes) + L" 字节）" + nameSuffix;
        } else if (state.bytes > 0) {
            countText = L"已传 " + std::to_wstring(state.bytes) + L" 字节" + nameSuffix;
        }
    }

    const int previousHeight = sharedProgress_ ? SharedContentHeight() : 0;
    bool layoutNeeded = lastRender_.receive != receive || lastRender_.protocol != protocol;
    lastRender_.receive = receive;
    lastRender_.protocol = protocol;
    layoutNeeded |= Label(Control(FileLabel), fileLabelText);
    layoutNeeded |= Label(Control(Count), countText);
    const bool statusChanged = Label(Control(Status), statusText);
    layoutNeeded |= statusChanged;
    if (sharedProgress_ && statusChanged) UiSetControlTooltip(Control(Status), statusText.c_str());

    displayBytes_ = targetActive ? state.bytes : (relevant ? state.bytes : 0);
    displayTotal_ = targetActive ? state.total : (relevant ? state.total : 0);

    if ((IsWindowEnabled(Control(File)) != FALSE) != true) EnableWindow(Control(File), TRUE);
    if (((GetWindowLongPtrW(Control(File), GWL_STYLE) & ES_READONLY) != 0) != state.busy) {
        SendMessageW(Control(File), EM_SETREADONLY, state.busy ? TRUE : FALSE, 0);
    }
    for (int id : {Direction, Mode, Browse}) {
        if ((IsWindowEnabled(Control(id)) != FALSE) != (!state.busy)) {
            EnableWindow(Control(id), !state.busy);
        }
    }
    const bool lengthEnabled = !state.busy && receive && protocol < 2;
    if ((IsWindowEnabled(Control(Length)) != FALSE) != lengthEnabled) {
        EnableWindow(Control(Length), lengthEnabled);
    }
    if (((GetWindowLongPtrW(Control(Length), GWL_STYLE) & ES_READONLY) != 0) != state.busy) {
        SendMessageW(Control(Length), EM_SETREADONLY, state.busy ? TRUE : FALSE, 0);
    }

    const bool rawFinish = targetActive && state.protocol == xfer::Protocol::Raw &&
                           state.direction == xfer::Direction::Receive &&
                           state.expectedReceiveBytes == 0 && !state.stopping && !state.finishing;
    lastRender_.rawFinish = rawFinish;
    UiGlyph startGlyph = UiGlyph::Run;
    std::wstring startTip, startText;
    if (rawFinish) {
        startGlyph = UiGlyph::Check;
        startTip = L"完成接收并保存当前已收数据";
        startText = L"完成接收";
    } else if (state.busy) {
        startGlyph = state.stopping ? UiGlyph::Stop : (receive ? UiGlyph::Import : UiGlyph::Export);
        startTip = state.stopping ? L"正在取消传输…"
                                  : (state.finishing ? L"正在保存文件…"
                                                     : (receive ? L"正在接收文件…" : L"正在发送文件…"));
        startText = state.stopping ? L"正在取消" : (state.finishing ? L"正在保存" : L"传输中");
    } else {
        startGlyph = receive ? UiGlyph::Import : UiGlyph::Export;
        startTip = receive ? L"开始接收文件" : L"开始发送文件";
        startText = receive ? L"开始接收" : L"开始发送";
    }
    Label(Control(Start), startText);
    if (lastRender_.startGlyph != startGlyph || lastRender_.startTip != startTip) {
        UiSetButtonGlyph(Control(Start), startGlyph, startTip.c_str());
        lastRender_.startGlyph = startGlyph;
        lastRender_.startTip = startTip;
    }
    const std::wstring cancelTip = L"停止当前传输并终止传输引擎";
    if (lastRender_.cancelTip != cancelTip) {
        UiSetButtonGlyph(Control(Cancel), UiGlyph::Stop, cancelTip.c_str());
        lastRender_.cancelTip = cancelTip;
    }

    const bool startEnabled = rawFinish || (!state.busy && supported && !filePath.empty());
    const bool cancelEnabled = targetActive && !state.stopping;
    if ((IsWindowEnabled(Control(Start)) != FALSE) != startEnabled) {
        EnableWindow(Control(Start), startEnabled);
    }
    if ((IsWindowEnabled(Control(Cancel)) != FALSE) != cancelEnabled) {
        EnableWindow(Control(Cancel), cancelEnabled);
    }
    lastRender_.startEnabled = startEnabled;
    lastRender_.cancelEnabled = cancelEnabled;

    if (filePath != lastRender_.filePath) {
        UiSetControlTooltip(Control(File), filePath.c_str());
        lastRender_.filePath = filePath;
    }
    if (countText != lastRender_.countText) {
        UiSetControlTooltip(Control(Count), countText.c_str());
        lastRender_.countText = countText;
    }

    if (state.busy != wasBusy_) {
        wasBusy_ = state.busy;
        if (stateChanged) stateChanged();
    }
    if (layoutNeeded) {
        Layout();
        if (sharedProgress_ && sharedLayoutChanged && previousHeight != SharedContentHeight())
            sharedLayoutChanged();
    } else if (state.busy || targetActive_ != lastRender_.busy ||
               displayBytes_ != lastRender_.bytes || displayTotal_ != lastRender_.total) {
        RECT client{};
        GetClientRect(body_, &client);
        const int right = std::max(D(16), static_cast<int>(client.right) - D(16));
        const int top = progressTop_ - offset_;
        RECT progressRect{0, top, right, top + D(8)};
        InvalidateRect(body_, &progressRect, FALSE);
    }
    lastRender_.busy = targetActive_;
    lastRender_.bytes = displayBytes_;
    lastRender_.total = displayTotal_;
    if (state.busy) SetTimer(window_, 1, 100, nullptr);
    else KillTimer(window_, 1);
}

void XferPane::BrowseFile() {
    const bool receive = SendMessageW(Control(Direction), CB_GETCURSEL, 0, 0) == 1;
    std::wstring path(32768, L'\0');
    if (receive) path.replace(0, 12, L"received.bin");
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = GetAncestor(window_, GA_ROOT);
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrFilter = L"所有文件\0*.*\0\0";
    dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_DONTADDTORECENT |
                   (receive ? 0 : OFN_FILEMUSTEXIST);
    if (receive ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) {
        SetWindowTextW(Control(File), path.c_str());
        Refresh();
    }
}

void XferPane::Begin() {
    const auto state = controller_->State();
    const auto target = target_();
    // A click queued while the button showed Finish must never start another
    // receive after the worker completes but before the next UI refresh.
    if (lastRender_.rawFinish) {
        if (state.busy && state.session == target.id && !state.stopping && !state.finishing &&
            state.protocol == xfer::Protocol::Raw && state.direction == xfer::Direction::Receive &&
            state.expectedReceiveBytes == 0) {
            controller_->FinishRawReceive();
        } else {
            Refresh();
        }
        return;
    }
    if (!UiTryAcquireActionCooldown(Control(Start), Start, 300)) return;
    if (state.busy) return;
    if (!target.unavailable.empty()) {
        localNotice_ = target.unavailable;
        Refresh();
        return;
    }

    xfer::TransferController::Request request;
    request.session = target.id;
    request.source = target.name;
    request.path = Text(Control(File));
    request.connection = target.connection;
    request.options.protocol = static_cast<xfer::Protocol>(
        std::clamp<LRESULT>(SendMessageW(Control(Mode), CB_GETCURSEL, 0, 0), 0, 3));
    request.options.direction = SendMessageW(Control(Direction), CB_GETCURSEL, 0, 0) == 1
        ? xfer::Direction::Receive : xfer::Direction::Send;
    try {
        if (request.options.direction == xfer::Direction::Receive &&
            request.options.protocol != xfer::Protocol::Ymodem &&
            request.options.protocol != xfer::Protocol::Zmodem) {
            const auto length = Text(Control(Length));
            if (length.empty() ||
                !std::all_of(length.begin(), length.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
                throw std::runtime_error("length");
            }
            request.options.expectedReceiveBytes = std::stoull(length);
            if (request.options.expectedReceiveBytes > request.options.receiveLimit) {
                throw std::runtime_error("limit");
            }
        }
    } catch (...) {
        localNotice_ = L"接收长度应为0至4GiB内的字节数";
        Refresh();
        return;
    }

    std::wstring error;
    if (!controller_->Start(std::move(request), error)) {
        localNotice_ = error;
        Refresh();
        return;
    }
    localNotice_.clear();
    Refresh();
}

void XferPane::Paint(HDC target) {
    RECT r{};
    GetClientRect(body_, &r);
    UiBufferedPaint paint(target, r);
    auto dc = paint.Dc();
    FillRect(dc, &r, surface_);
    const auto c = UiTheme(dark_);
    const int right = std::max(D(16), static_cast<int>(r.right) - D(16));
    const int top = progressTop_ - offset_;
    if (!sharedProgress_)
        UiDrawProgressBar(dc, 0, top, right, dpi_, displayBytes_, displayTotal_, targetActive_, c.raised, c.accent);
    if (contentHeight_ > bodyHeight_) {
        const int thumb = std::max(D(28), bodyHeight_ * bodyHeight_ / std::max(1, contentHeight_));
        const int y = offset_ * (bodyHeight_ - thumb) / std::max(1, contentHeight_ - bodyHeight_);
        UiDrawScrollbarThumb(dc, {r.right - D(5), y, r.right, y + thumb}, dpi_, c);
    }
}

LRESULT CALLBACK XferPane::FocusProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto* self = reinterpret_cast<XferPane*>(data);
    if (m == WM_SETFOCUS && GetParent(h) == self->body_) {
        RECT r{};
        GetWindowRect(h, &r);
        MapWindowPoints(nullptr, self->body_, reinterpret_cast<POINT*>(&r), 2);
        if (r.top < 0) self->Scroll(r.top - self->D(8));
        else if (r.bottom > self->bodyHeight_) self->Scroll(r.bottom - self->bodyHeight_ + self->D(8));
    }
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, FocusProc, id);
    return DefSubclassProc(h, m, w, l);
}

LRESULT CALLBACK XferPane::BodyProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<XferPane*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<XferPane*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(h, m, w, l);
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT) {
        PAINTSTRUCT p{};
        auto dc = BeginPaint(h, &p);
        self->Paint(dc);
        EndPaint(h, &p);
        return 0;
    }
    if (m == WM_PRINTCLIENT) {
        self->Paint(reinterpret_cast<HDC>(w));
        return 0;
    }
    if (m == WM_MOUSEWHEEL) {
        self->Scroll(-GET_WHEEL_DELTA_WPARAM(w) * self->D(48) / WHEEL_DELTA);
        return 0;
    }
    if (m == WM_LBUTTONDOWN && GET_X_LPARAM(l) >= self->D(0)) {
        RECT r{};
        GetClientRect(h, &r);
        if (GET_X_LPARAM(l) >= r.right - self->D(16) && self->contentHeight_ > self->bodyHeight_) {
            const int thumb = std::max(self->D(28), self->bodyHeight_ * self->bodyHeight_ / std::max(1, self->contentHeight_));
            const int top = self->offset_ * (self->bodyHeight_ - thumb) / std::max(1, self->contentHeight_ - self->bodyHeight_);
            self->grab_ = GET_Y_LPARAM(l) >= top && GET_Y_LPARAM(l) < top + thumb ? GET_Y_LPARAM(l) - top : thumb / 2;
            self->dragging_ = true;
            SetCapture(h);
            SendMessageW(h, WM_MOUSEMOVE, MK_LBUTTON, l);
            return 0;
        }
    }
    if (m == WM_MOUSEMOVE && self->dragging_) {
        const int thumb = std::max(self->D(28), self->bodyHeight_ * self->bodyHeight_ / std::max(1, self->contentHeight_));
        self->offset_ = std::clamp(
            (GET_Y_LPARAM(l) - self->grab_) * (self->contentHeight_ - self->bodyHeight_) /
                std::max(1, self->bodyHeight_ - thumb),
            0, std::max(0, self->contentHeight_ - self->bodyHeight_));
        self->Layout();
        return 0;
    }
    if (m == WM_LBUTTONUP || m == WM_CAPTURECHANGED || m == WM_CANCELMODE) {
        self->dragging_ = false;
        if (m != WM_CAPTURECHANGED && GetCapture() == h) ReleaseCapture();
    }
    if (m == WM_COMMAND || m == WM_DRAWITEM || m == WM_MEASUREITEM ||
        m == WM_CTLCOLORBTN || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) {
        return SendMessageW(self->window_, m, w, l);
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK XferPane::Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<XferPane*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        self = static_cast<XferPane*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(h, m, w, l);
    if (m == WM_SIZE) {
        self->Layout();
        return 0;
    }
    if (m == WM_SETFOCUS) {
        SetFocus(self->Control(File));
        return 0;
    }
    if (m == WM_SHOWWINDOW) {
        if (w) {
            self->Refresh();
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        } else if (!self->controller_->Busy()) {
            KillTimer(h, 1);
        }
        return 0;
    }
    if (m == WM_TIMER) {
        self->Refresh();
        return 0;
    }
    if (m == WM_APP + 219) {
        if (SendMessageW(self->Control(Direction), CB_GETDROPPEDSTATE, 0, 0) ||
            SendMessageW(self->Control(Mode), CB_GETDROPPEDSTATE, 0, 0)) {
            return 0;
        }
        if (self->directionChanged_) {
            self->directionChanged_ = false;
            SetWindowTextW(self->Control(File), L"");
        }
        self->localNotice_.clear();
        self->Refresh();
        return 0;
    }
    if (m == WM_ERASEBKGND) {
        RECT r{};
        GetClientRect(h, &r);
        if (self->surface_) FillRect(reinterpret_cast<HDC>(w), &r, self->surface_);
        return 1;
    }
    if (m == WM_CTLCOLORBTN || m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) {
        const auto c = UiTheme(self->dark_);
        auto dc = reinterpret_cast<HDC>(w);
        HWND controlHwnd = reinterpret_cast<HWND>(l);
        const bool isEdit = (m == WM_CTLCOLOREDIT) ||
                            (controlHwnd == self->Control(File)) ||
                            (controlHwnd == self->Control(Length));
        if (isEdit) {
            const bool enabled = IsWindowEnabled(controlHwnd) != FALSE;
            const bool readOnly = (GetWindowLongPtrW(controlHwnd, GWL_STYLE) & ES_READONLY) != 0;
            SetTextColor(dc, (!enabled || readOnly) ? c.muted : c.text);
            SetBkColor(dc, c.field);
            return reinterpret_cast<LRESULT>(self->field_);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, controlHwnd == self->Control(EngineStatus) ? c.muted : c.text);
        SetBkColor(dc, c.surface);
        return reinterpret_cast<LRESULT>(self->surface_);
    }
    if (m == WM_COMMAND) {
        const int id = LOWORD(w);
        const int note = HIWORD(w);
        if (note == BN_CLICKED) {
            if (id == Start) self->Begin();
            else if (id == Cancel) {
                const auto state = self->controller_->State();
                if (state.busy && state.session == self->target_().id) self->controller_->Cancel();
                self->Refresh();
            } else if (id == Browse) self->BrowseFile();
        } else if (note == CBN_SELENDOK || note == CBN_CLOSEUP) {
            if (id == Direction && note == CBN_SELENDOK) self->directionChanged_ = true;
            PostMessageW(h, WM_APP + 219, 0, 0);
        } else if (note == EN_CHANGE) {
            self->localNotice_.clear();
            self->Refresh();
        }
        return 0;
    }
    if (m == WM_DRAWITEM) {
        auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (item.CtlType == ODT_COMBOBOX) {
            UiDrawComboItem(item, self->style_);
            return TRUE;
        }
        if (item.CtlType == ODT_BUTTON) {
            UiBufferedPaint paint(item.hDC, item.rcItem);
            auto dc = paint.Dc();
            const auto c = UiTheme(self->dark_);
            FillRect(dc, &item.rcItem, self->surface_);
            const bool enabled = IsWindowEnabled(item.hwndItem) != FALSE;
            const bool flat = GetPropW(item.hwndItem, L"SerialCtl.FlatIconVisual") != nullptr;
            const bool pressed = (item.itemState & ODS_SELECTED) != 0;
            const bool hovered = GetPropW(item.hwndItem, L"SerialCtl.PowerHover") != nullptr;
            const COLORREF backdrop = self->sharedProgress_ ? c.window : c.surface;
            const auto v = flat ? UiFlatIconVisual(c, backdrop, enabled, pressed, hovered)
                                : UiButtonVisual(c, enabled, pressed, hovered, item.CtlID == Start);
            if (!flat || v.fill != backdrop) {
                UiBox(dc, item.rcItem, v.fill, flat ? v.fill : v.border, UiCapsuleRadius(item.rcItem));
            }
            const COLORREF ink = (item.CtlID == Cancel && enabled && !pressed) ? c.danger : v.ink;
            UiButtonKeyboardFocus(dc, item.rcItem, item.itemState, self->dpi_,
                                  flat ? UiFocusInk(self->dark_) : (item.CtlID == Start && enabled ? UiFocusInk(self->dark_, true) : ink));

            if (flat) {
                if (!UiDrawButtonGlyph(dc, item, ink, self->dpi_)) {
                    const auto old = SelectObject(dc, self->font_);
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, ink);
                    auto r = UiCapsuleContentRect(item.rcItem, self->dpi_);
                    DrawTextW(dc, Text(item.hwndItem).c_str(), -1, &r,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    SelectObject(dc, old);
                }
            } else {
                const std::wstring label = Text(item.hwndItem);
                const auto glyphProp = reinterpret_cast<UINT_PTR>(GetPropW(item.hwndItem, UiButtonGlyphProperty));
                const auto old = SelectObject(dc, self->font_);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, ink);
                auto content = UiCapsuleContentRect(item.rcItem, self->dpi_);
                const int availW = std::max(1L, content.right - content.left);
                RECT textBounds{0, 0, availW, 0};
                if (!label.empty()) {
                    DrawTextW(dc, label.c_str(), -1, &textBounds, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                }
                const int textW = label.empty() ? 0 : static_cast<int>(textBounds.right - textBounds.left);
                const int glyphSize = glyphProp ? self->D(16) : 0;
                const int gap = (glyphProp && !label.empty()) ? self->D(6) : 0;
                if (glyphProp && textW > 0 && glyphSize + gap + textW <= availW) {
                    const int totalW = glyphSize + gap + textW;
                    const int startX = content.left + (availW - totalW) / 2;
                    const int glyphTop = (content.top + content.bottom - glyphSize) / 2;
                    UiDrawGlyph(dc, {startX, glyphTop, startX + glyphSize, glyphTop + glyphSize},
                                ink, static_cast<UiGlyph>(glyphProp - 1));
                    RECT textRect{startX + glyphSize + gap, content.top, content.right, content.bottom};
                    DrawTextW(dc, label.c_str(), -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                } else if (!label.empty()) {
                    DrawTextW(dc, label.c_str(), -1, &content,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                } else if (glyphProp) {
                    UiDrawButtonGlyph(dc, item, ink, self->dpi_);
                }
                SelectObject(dc, old);
            }
            return TRUE;
        }
    }
    if (m == WM_DESTROY) {
        KillTimer(h, 1);
        return 0;
    }
    if (m == WM_NCDESTROY) {
        self->window_ = nullptr;
        self->body_ = nullptr;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace serialctl

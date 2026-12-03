#include "BoardSmokePane.h"
#include "PaintBuffer.h"
#include <commctrl.h>

namespace serialctl {
namespace {
enum ControlId { Repo = 100, Ref, StartOrStop, Logs, Report };
constexpr UINT_PTR Poll = 1;

std::wstring Text(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring value(length + 1, L'\0');
    value.resize(GetWindowTextW(control, value.data(), length + 1));
    return value;
}

void SetText(HWND control, const std::wstring& text) {
    if (Text(control) != text) SetWindowTextW(control, text.c_str());
}
} // namespace

BoardSmokePane::~BoardSmokePane() {
    if (window_) DestroyWindow(window_);
    if (configBrush_) DeleteObject(configBrush_);
    if (outputBrush_) DeleteObject(outputBrush_);
}

bool BoardSmokePane::Create(HWND parent, BoardSmokeTest& test, Start start) {
    test_ = &test;
    start_ = std::move(start);
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
    WNDCLASSW wnd{};
    wnd.hInstance = instance;
    wnd.lpfnWndProc = Proc;
    wnd.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wnd.lpszClassName = L"SerialCtl.BoardSmokePane";
    RegisterClassW(&wnd);
    window_ = CreateWindowExW(WS_EX_CONTROLPARENT, wnd.lpszClassName, L"测试",
                              WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, instance, this);
    if (!window_) return false;
    title_ = Child(L"STATIC", L"测试配置", 0, SS_LEFT);
    ai_ = Child(L"STATIC", L"AI：未连接", 0, SS_LEFT | SS_ENDELLIPSIS);
    repoLabel_ = Child(L"STATIC", L"GitLab 仓库", 0, SS_LEFT);
    repo_ = Child(L"EDIT", L"", Repo, WS_TABSTOP | ES_AUTOHSCROLL);
    SendMessageW(repo_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"https://gitlab.example.com/group/project"));
    SendMessageW(repo_, EM_SETLIMITTEXT, 2048, 0);
    refLabel_ = Child(L"STATIC", L"分支或提交", 0, SS_LEFT);
    ref_ = Child(L"EDIT", L"main", Ref, WS_TABSTOP | ES_AUTOHSCROLL);
    SendMessageW(ref_, EM_SETLIMITTEXT, 256, 0);
    serial_ = Child(L"STATIC", L"串口：未选择", 0, SS_LEFT | SS_ENDELLIPSIS);
    power_ = Child(L"STATIC", L"电源：未选择", 0, SS_LEFT | SS_ENDELLIPSIS);
    address_ = Child(L"STATIC", L"TFTP：未选择网卡", 0, SS_LEFT | SS_ENDELLIPSIS);
    hint_ = Child(L"STATIC", L"点击左侧已连接的串口和电源卡片。", 0, SS_LEFT);
    action_ = Child(L"BUTTON", L"开始测试", StartOrStop, WS_TABSTOP | BS_OWNERDRAW);
    logTab_ = Child(L"BUTTON", L"运行日志", Logs, WS_TABSTOP | BS_OWNERDRAW);
    reportTab_ = Child(L"BUTTON", L"测试报告", Report, WS_TABSTOP | BS_OWNERDRAW);
    status_ = Child(L"STATIC", L"等待开始", 0, SS_LEFT | SS_ENDELLIPSIS);
    log_ = Child(L"EDIT", L"", 0, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
    SendMessageW(log_, EM_SETLIMITTEXT, 160 * 1024, 0);
    report_ = Child(WC_LISTVIEWW, L"", 0, WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | LVS_SHOWSELALWAYS);
    ListView_SetExtendedListViewStyle(report_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const wchar_t* columns[]{L"检查项", L"预期", L"实际", L"结果"};
    for (int index = 0; index < 4; ++index) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<wchar_t*>(columns[index]);
        column.cx = 100;
        ListView_InsertColumn(report_, index, &column);
    }
    UiStyleField(repo_, &fields_);
    UiStyleField(ref_, &fields_);
    ShowReport(false);
    Refresh();
    return true;
}

HWND BoardSmokePane::Child(const wchar_t* type, const wchar_t* text, int id, DWORD style) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, window_,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
}

void BoardSmokePane::Theme(bool dark, int dpi, HFONT font, HFONT terminalFont) {
    dark_ = dark;
    dpi_ = dpi;
    font_ = font;
    terminalFont_ = terminalFont;
    fields_ = {&dark_, font_, dpi_};
    const auto colors = UiTheme(dark_);
    if (configBrush_) DeleteObject(configBrush_);
    if (outputBrush_) DeleteObject(outputBrush_);
    configBrush_ = CreateSolidBrush(colors.surface);
    outputBrush_ = CreateSolidBrush(colors.field);
    for (HWND item : {title_, ai_, repoLabel_, repo_, refLabel_, ref_, serial_, power_, address_, hint_,
                      action_, logTab_, reportTab_, status_, log_, report_}) {
        SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(item == log_ ? terminalFont_ : font_), FALSE);
        InvalidateRect(item, nullptr, TRUE);
    }
    UiSetControlBackdrop(repo_, colors.surface);
    UiSetControlBackdrop(ref_, colors.surface);
    ListView_SetBkColor(report_, colors.field);
    ListView_SetTextBkColor(report_, colors.field);
    ListView_SetTextColor(report_, colors.text);
    Layout();
    InvalidateRect(window_, nullptr, FALSE);
}

void BoardSmokePane::Targets(const std::wstring& ai, const std::wstring& serial, const std::wstring& power,
                             const std::wstring& address, bool ready) {
    SetText(ai_, L"AI：" + ai);
    SetText(serial_, L"串口：" + serial);
    SetText(power_, L"电源：" + power);
    SetText(address_, L"TFTP：" + address);
    ready_ = ready;
    Refresh();
}

void BoardSmokePane::Notice(const std::wstring& text) {
    SetText(hint_, text);
}

void BoardSmokePane::Refresh() {
    if (!window_) return;
    const auto running = test_->Running();
    if (running != wasRunning_) {
        wasRunning_ = running;
        SetText(action_, running ? L"停止测试" : L"开始测试");
        EnableWindow(repo_, !running);
        EnableWindow(ref_, !running);
    }
    EnableWindow(action_, running || ready_);
    const auto view = test_->Snapshot();
    if (revision_ == view.revision) return;
    revision_ = view.revision;
    SetText(status_, view.stage);
    if (view.log.size() < 160 * 1024 && Text(log_) != view.log) {
        SetWindowTextW(log_, view.log.c_str());
        SendMessageW(log_, EM_SETSEL, view.log.size(), view.log.size());
        SendMessageW(log_, EM_SCROLLCARET, 0, 0);
    }
    if (view.finished && !finished_) {
        finished_ = true;
        FillReport(view);
        ShowReport(true);
    } else if (!view.finished && finished_) {
        finished_ = false;
        ShowReport(false);
    }
}

void BoardSmokePane::ShowReport(bool show) {
    showingReport_ = show;
    ShowWindow(log_, show ? SW_HIDE : SW_SHOW);
    ShowWindow(report_, show ? SW_SHOW : SW_HIDE);
    EnableWindow(reportTab_, finished_);
    InvalidateRect(logTab_, nullptr, FALSE);
    InvalidateRect(reportTab_, nullptr, FALSE);
}

void BoardSmokePane::FillReport(const BoardSmokeTest::View& view) {
    SendMessageW(report_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(report_);
    const auto add = [this](const BoardSmokeTest::Result& value) {
        LVITEMW row{};
        row.mask = LVIF_TEXT;
        row.iItem = ListView_GetItemCount(report_);
        row.pszText = const_cast<wchar_t*>(value.name.c_str());
        const int index = ListView_InsertItem(report_, &row);
        ListView_SetItemText(report_, index, 1, const_cast<wchar_t*>(value.expected.c_str()));
        ListView_SetItemText(report_, index, 2, const_cast<wchar_t*>(value.actual.c_str()));
        ListView_SetItemText(report_, index, 3, const_cast<wchar_t*>(value.status.c_str()));
    };
    const std::wstring off = L"下电";
    for (const auto& result : view.results) if (result.name != off) add(result);
    for (const auto& result : view.results) if (result.name == off) add(result);
    SendMessageW(report_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(report_, nullptr, TRUE);
}

void BoardSmokePane::Layout() {
    RECT rect{};
    GetClientRect(window_, &rect);
    const int width = rect.right, height = rect.bottom;
    if (width <= 0 || height <= 0) return;
    const int gap = D(12), pad = D(16), line = D(24), fieldHeight = D(36);
    divider_ = (std::min)(D(304), (std::max)(D(172), width * 30 / 100));
    const int inputWidth = (std::max)(1, divider_ - pad * 2);
    const int right = divider_ + gap + pad;
    const int outputWidth = (std::max)(1, width - right - pad);
    auto place = [](HWND control, int x, int y, int w, int h) {
        MoveWindow(control, x, y, (std::max)(1, w), (std::max)(1, h), TRUE);
    };
    int y = pad;
    place(title_, pad, y, inputWidth, line);
    y += line + D(8);
    place(ai_, pad, y, inputWidth, line);
    y += line + gap;
    place(repoLabel_, pad, y, inputWidth, line);
    y += line;
    place(repo_, pad, y, inputWidth, fieldHeight);
    y += fieldHeight + gap;
    place(refLabel_, pad, y, inputWidth, line);
    y += line;
    place(ref_, pad, y, inputWidth, fieldHeight);
    y += fieldHeight + gap;
    for (HWND item : {serial_, power_, address_}) {
        place(item, pad, y, inputWidth, line);
        y += line + D(2);
    }
    place(hint_, pad, y + gap, inputWidth, D(72));
    place(action_, pad, (std::max)(y + D(92), height - pad - fieldHeight), inputWidth, fieldHeight);
    const int tabWidth = (std::min)(D(112), (outputWidth - gap) / 2);
    place(logTab_, right, pad, tabWidth, D(32));
    place(reportTab_, right + tabWidth + gap, pad, tabWidth, D(32));
    place(status_, right, pad + D(40), outputWidth, line);
    const int top = pad + D(70);
    place(log_, right, top, outputWidth, height - top - pad);
    place(report_, right, top, outputWidth, height - top - pad);
    auto reportWidth = (std::max)(D(260), outputWidth - D(20));
    for (int index = 0; index < 4; ++index) {
        const int ratios[]{22, 27, 39, 12};
        ListView_SetColumnWidth(report_, index, reportWidth * ratios[index] / 100);
    }
}

void BoardSmokePane::Draw(HDC dc) {
    RECT rect{};
    GetClientRect(window_, &rect);
    UiBufferedPaint paint(dc, rect);
    const auto colors = UiTheme(dark_);
    const auto brush = CreateSolidBrush(colors.window);
    FillRect(paint.Dc(), &rect, brush);
    DeleteObject(brush);
    UiCardBox(paint.Dc(), {0, 0, divider_, rect.bottom}, colors.surface, UiPanelBorder(dark_), D(12), dark_);
    UiCardBox(paint.Dc(), {divider_ + D(12), 0, rect.right, rect.bottom}, colors.field,
              UiPanelBorder(dark_), D(12), dark_);
}

void BoardSmokePane::DrawButton(const DRAWITEMSTRUCT& item) {
    const auto colors = UiTheme(dark_);
    const bool primary = item.CtlID == StartOrStop && !wasRunning_;
    const bool active = item.CtlID == static_cast<UINT>(showingReport_ ? Report : Logs);
    const auto visual = UiButtonVisual(colors, IsWindowEnabled(item.hwndItem) != FALSE,
                                       (item.itemState & ODS_SELECTED) != 0, false, primary);
    UiBufferedPaint paint(item.hDC, item.rcItem);
    HDC dc = paint.Dc();
    FillRect(dc, &item.rcItem, item.CtlID == StartOrStop ? configBrush_ : outputBrush_);
    UiBox(dc, item.rcItem, visual.fill, active ? colors.muted : visual.border, UiCapsuleRadius(item.rcItem));
    const auto oldFont = font_ ? SelectObject(dc, font_) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, wasRunning_ && item.CtlID == StartOrStop ? colors.danger : visual.ink);
    RECT content = UiCapsuleContentRect(item.rcItem, dpi_);
    const auto text = Text(item.hwndItem);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &content,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (oldFont) SelectObject(dc, oldFont);
    UiButtonKeyboardFocus(dc, item.rcItem, item.itemState, dpi_, UiFocusInk(dark_, primary));
}

LRESULT CALLBACK BoardSmokePane::Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<BoardSmokePane*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_SHOWWINDOW:
        if (wParam) { self->Refresh(); SetTimer(hwnd, Poll, 180, nullptr); }
        else KillTimer(hwnd, Poll);
        break;
    case WM_TIMER:
        if (wParam == Poll) self->Refresh();
        return 0;
    case WM_SIZE:
        self->Layout();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        self->Draw(BeginPaint(hwnd, &ps));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        const auto colors = UiTheme(self->dark_);
        const auto item = reinterpret_cast<HWND>(lParam);
        const bool output = item == self->log_ || item == self->status_;
        const auto dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, output ? colors.field : colors.surface);
        return reinterpret_cast<LRESULT>(output ? self->outputBrush_ : self->configBrush_);
    }
    case WM_DRAWITEM:
        self->DrawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    case WM_COMMAND:
        if (HIWORD(wParam) != BN_CLICKED) break;
        if (LOWORD(wParam) == StartOrStop) {
            if (self->test_->Running()) {
                self->test_->Cancel();
                self->Notice(L"正在停止，等待电源和临时资源收尾。");
            }
            else self->start_(Text(self->repo_), Text(self->ref_));
            self->Refresh();
            return 0;
        }
        if (LOWORD(wParam) == Logs || LOWORD(wParam) == Report) {
            self->ShowReport(LOWORD(wParam) == Report);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
} // namespace serialctl

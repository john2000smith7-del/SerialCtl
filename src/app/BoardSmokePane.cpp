#include "BoardSmokePane.h"
#include "UiMetrics.h"
#include "Win32Helpers.h"
#include <iomanip>
#include <sstream>

namespace serialctl {
namespace {
enum { Repo = 100, Ref, StartOrStop, TerminalTab, TestTab, CommandTab, Stages };
constexpr const wchar_t *PhaseNames[] = {L"拉取源码",     L"编译与生成测试项", L"传输并部署",
                                         L"等待板卡就绪", L"依次执行测试",     L"下电并出结果"};
std::wstring Text(HWND control) {
    std::wstring value(GetWindowTextLengthW(control) + 1, L'\0');
    value.resize(GetWindowTextW(control, value.data(), static_cast<int>(value.size())));
    return value;
}
void SetText(HWND control, const std::wstring &value) {
    if (Text(control) != value)
        SetWindowTextW(control, value.c_str());
}
std::wstring Duration(std::uint64_t ms) {
    std::wostringstream value;
    value << std::setfill(L'0') << std::setw(2) << ms / 60000 << L":" << std::setw(2) << ms / 1000 % 60;
    return value.str();
}
} // namespace

BoardSmokePane::~BoardSmokePane() {
    if (window_)
        DestroyWindow(window_);
    if (configBrush_)
        DeleteObject(configBrush_);
    if (outputBrush_)
        DeleteObject(outputBrush_);
    if (editBrush_)
        DeleteObject(editBrush_);
}

bool BoardSmokePane::Create(HWND parent, BoardSmokeTest &test, Start start, std::function<void()> changed) {
    test_ = &test;
    start_ = std::move(start);
    changed_ = std::move(changed);
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE));
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = Proc;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = L"SerialCtl.BoardSmokePane";
    RegisterClassW(&cls);
    window_ = CreateWindowExW(WS_EX_CONTROLPARENT, cls.lpszClassName, L"板卡测试工位", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0,
                              0, 0, parent, nullptr, instance, this);
    if (!window_)
        return false;
    title_ = Child(L"STATIC", L"板卡测试工位", 0, SS_LEFT);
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
    action_ = Child(L"BUTTON", L"开始测试", StartOrStop, WS_TABSTOP | BS_OWNERDRAW);
    hint_ = Child(L"STATIC", L"选择左侧串口和电源卡片", 0, SS_LEFT);
    status_ = Child(L"STATIC", L"等待开始 · 00:00 / 30:00", 0, SS_LEFT);
    stages_ = Child(L"STATIC", L"测试流水线", Stages, SS_OWNERDRAW | SS_NOTIFY | WS_TABSTOP);
    SetWindowSubclass(stages_, StageProc, 1, reinterpret_cast<DWORD_PTR>(this));
    const wchar_t *labels[]{L"终端", L"测试项", L"命令执行"};
    for (size_t i = 0; i < tabs_.size(); ++i) {
        tabs_[i] = Child(L"BUTTON", labels[i], TerminalTab + static_cast<int>(i), WS_TABSTOP | BS_OWNERDRAW);
        UiStyleButton(tabs_[i]);
    }
    evidenceHint_ = Child(L"STATIC", L"请选择左侧已连接的串口", 0, SS_LEFT | SS_ENDELLIPSIS);
    for (auto *item : {&log_, &report_}) {
        *item = Child(L"EDIT", L"", 0, WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
        SendMessageW(*item, EM_SETLIMITTEXT, 160 * 1024, 0);
        UiStyleField(*item, &fields_);
    }
    UiStyleField(repo_, &fields_);
    UiStyleField(ref_, &fields_);
    UiStyleButton(action_);
    SelectTab(0);
    Refresh();
    return true;
}

HWND BoardSmokePane::Child(const wchar_t *type, const wchar_t *text, int id, DWORD style) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 1, 1, window_,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
}

void BoardSmokePane::Theme(bool dark, int dpi, HFONT font, HFONT terminalFont) {
    dark_ = dark;
    dpi_ = dpi;
    font_ = font;
    terminalFont_ = terminalFont;
    fields_ = {&dark_, font_, dpi_};
    if (configBrush_)
        DeleteObject(configBrush_);
    if (outputBrush_)
        DeleteObject(outputBrush_);
    configBrush_ = CreateSolidBrush(UiAiTheme(dark_).surface);
    outputBrush_ = CreateSolidBrush(UiTheme(dark_).surface);
    if (editBrush_)
        DeleteObject(editBrush_);
    editBrush_ = CreateSolidBrush(UiTheme(dark_).field);
    for (HWND item = GetWindow(window_, GW_CHILD); item; item = GetWindow(item, GW_HWNDNEXT))
        SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(item == log_ ? terminalFont_ : font_), FALSE);
    for (auto item : {repo_, ref_, log_, report_})
        UiSetControlBackdrop(item, item == repo_ || item == ref_ ? UiAiTheme(dark_).surface : UiTheme(dark_).surface);
    Layout();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void BoardSmokePane::Targets(const std::wstring &ai, const std::wstring &serial, const std::wstring &power,
                             const std::wstring &address, const std::wstring &blocker) {
    SetText(ai_, L"AI：" + ai);
    SetText(serial_, L"串口：" + serial);
    SetText(power_, L"电源：" + power);
    SetText(address_, L"TFTP：" + address);
    blocker_ = blocker;
    Refresh();
}

void BoardSmokePane::Notice(const std::wstring &text) {
    notice_ = text;
    Refresh();
}

int BoardSmokePane::TerminalTop() const {
    return D(96);
}
HWND BoardSmokePane::EvidenceHandle() const {
    return evidenceHint_;
}

void BoardSmokePane::SelectTab(int tab) {
    tab_ = tab;
    ShowWindow(log_, tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(report_, tab == 1 ? SW_SHOW : SW_HIDE);
    for (auto button : tabs_)
        InvalidateRect(button, nullptr, FALSE);
    Refresh();
    if (changed_)
        changed_();
}

void BoardSmokePane::FillReport() {
    std::wstring text;
    for (const auto &row : view_.results) {
        text += row.name + L"  ·  " + BoardSmokeTest::StateText(row.state) + L"\r\n";
        text += L"指令  " + row.command + L"\r\n代码依据  " +
                (row.source.empty() ? L"等待服务器提供代码依据" : row.source) + L"\r\n预期  " + row.expected +
                L"\r\n实际回显  " + (row.actual.empty() ? L"尚无回显" : row.actual) + L"\r\n\r\n";
    }
    if (text.empty())
        text = L"检出源码后，测试项将在这里显示。";
    SetText(report_, text);
}

void BoardSmokePane::Refresh() {
    if (!window_)
        return;
    const auto previousResults = view_.resultsRevision;
    const bool updated = test_->Snapshot(view_);
    const bool running = test_->Running();
    wasRunning_ = running;
    SetText(action_, running ? L"停止测试" : L"开始测试");
    const bool valid = BoardSmokeTest::ValidSource(WideToMultiByte(Text(repo_), CP_UTF8),
                                                   WideToMultiByte(Text(ref_).empty() ? L"HEAD" : Text(ref_), CP_UTF8));
    EnableWindow(action_, running || (blocker_.empty() && valid));
    SendMessageW(repo_, EM_SETREADONLY, running, 0);
    SendMessageW(ref_, EM_SETREADONLY, running, 0);
    const auto elapsed = running && view_.startedAt ? GetTickCount64() - view_.startedAt : view_.elapsedMs;
    SetText(status_, (view_.stage.empty() ? L"等待开始" : view_.stage) + L" · " + Duration(elapsed) + L" / 30:00");
    SetText(hint_, running             ? L"P1 冒烟 · 失败或停止后进入下电收尾"
                   : !blocker_.empty() ? blocker_
                   : !valid            ? L"填写 HTTPS 仓库地址和分支或提交"
                                       : notice_);
    if (tab_ == 0)
        SetText(evidenceHint_, Text(serial_));
    else if (tab_ == 2)
        SetText(evidenceHint_, L"服务器拉取、编译、传输与升级日志");
    else {
        int passed = 0, failed = 0, pending = 0;
        for (const auto &row : view_.results) {
            if (row.state == BoardSmokeTest::State::Passed)
                ++passed;
            else if (row.state == BoardSmokeTest::State::Failed)
                ++failed;
            else
                ++pending;
        }
        SetText(evidenceHint_, std::to_wstring(passed) + L" 通过 · " + std::to_wstring(failed) + L" 失败 · " +
                                   std::to_wstring(pending) + (view_.finished ? L" 未执行" : L" 待执行"));
    }
    if (updated)
        SetText(log_, view_.log);
    for (size_t i = 0; i < view_.phases.size(); ++i) {
        if (view_.phases[i].state != BoardSmokeTest::State::Running || visiblePhase_ == i)
            continue;
        visiblePhase_ = i;
        RECT bounds{};
        GetClientRect(stages_, &bounds);
        const int top = static_cast<int>(i) * D(64), bottom = top + D(64);
        if (top < stageScroll_)
            stageScroll_ = top;
        else if (bottom > stageScroll_ + bounds.bottom)
            stageScroll_ = bottom - bounds.bottom;
    }
    if (updated || previousResults != view_.resultsRevision || Text(report_).empty())
        FillReport();
    if (updated)
        InvalidateRect(stages_, nullptr, FALSE);
    InvalidateRect(action_, nullptr, FALSE);
}

void BoardSmokePane::Layout() {
    if (!window_)
        return;
    RECT r{};
    GetClientRect(window_, &r);
    if (r.right <= 0 || r.bottom <= 0)
        return;
    const int pad = D(16), gap = D(12), line = D(24), field = D(36);
    divider_ = std::clamp<int>(centerWidth_ ? centerWidth_ : r.right / 2, D(300),
                               (std::max)(D(300), static_cast<int>(r.right) - D(290)));
    const int input = (std::max)(1, divider_ - pad * 2);
    const int right = divider_ + gap + pad, output = (std::max)(1, static_cast<int>(r.right) - right - pad);
    auto place = [](HWND h, int x, int y, int w, int height) {
        MoveWindow(h, x, y, (std::max)(1, w), (std::max)(1, height), TRUE);
    };
    int y = pad;
    place(title_, pad, y, input, line);
    y += line + D(8);
    place(ai_, pad, y, input, line);
    y += line;
    place(repoLabel_, pad, y, input, line);
    y += line;
    place(repo_, pad, y, input, field);
    y += field + D(8);
    place(refLabel_, pad, y, input, line);
    y += line;
    place(ref_, pad, y, input - D(124), field);
    place(action_, pad + input - D(112), y, D(112), field);
    y += field + D(8);
    place(hint_, pad, y, input, D(40));
    y += D(40);
    place(serial_, pad, y, input, line);
    y += line;
    place(power_, pad, y, input, line);
    y += line;
    place(address_, pad, y, input, line);
    y += line + D(8);
    place(status_, pad, y, input, D(48));
    y += D(48);
    place(stages_, pad, y, input, r.bottom - pad - y);
    const int tabWidth = (std::max)(1, (output - D(16)) / 3);
    for (size_t i = 0; i < tabs_.size(); ++i)
        place(tabs_[i], right + static_cast<int>(i) * (tabWidth + D(8)), pad, tabWidth, D(32));
    place(evidenceHint_, right, D(60), output, line);
    for (auto h : {log_, report_})
        place(h, right, TerminalTop(), output, r.bottom - TerminalTop() - pad);
    InvalidateRect(window_, nullptr, FALSE);
}

void BoardSmokePane::Draw(HDC dc) {
    RECT r{};
    GetClientRect(window_, &r);
    UiBufferedPaint paint(dc, r);
    auto colors = UiTheme(dark_);
    HBRUSH brush = CreateSolidBrush(colors.window);
    FillRect(paint.Dc(), &r, brush);
    DeleteObject(brush);
    UiCardBox(paint.Dc(), {0, 0, divider_, r.bottom}, UiAiTheme(dark_).surface, UiPanelBorder(dark_), D(12), dark_);
    UiCardBox(paint.Dc(), {divider_ + D(12), 0, r.right, r.bottom}, colors.surface, UiPanelBorder(dark_), D(12), dark_);
}

void BoardSmokePane::DrawStages(const DRAWITEMSTRUCT &item) {
    using State = BoardSmokeTest::State;
    UiBufferedPaint paint(item.hDC, item.rcItem);
    auto dc = paint.Dc();
    FillRect(dc, &item.rcItem, configBrush_);
    const auto colors = UiAiTheme(dark_);
    const auto oldFont = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    const int rowHeight = D(64), height = item.rcItem.bottom;
    const int maximum = (std::max)(0, 6 * rowHeight - height);
    stageScroll_ = std::clamp(stageScroll_, 0, maximum);
    for (size_t i = 0; i < view_.phases.size(); ++i) {
        const auto &phase = view_.phases[i];
        const int y = static_cast<int>(i) * rowHeight - stageScroll_;
        if (y + rowHeight <= 0 || y >= height)
            continue;
        const bool active = phase.state == State::Running;
        const int right = item.rcItem.right - (maximum ? D(16) : 0);
        RECT bounds{0, y, right, y + rowHeight - D(8)};
        if (active)
            UiBox(dc, bounds, colors.accentSoft, colors.accentSoft, D(8));
        SetTextColor(dc, active ? UiAccentInk(dark_) : colors.text);
        RECT label{D(8), y + D(4), right - D(76), y + D(28)};
        const auto title = std::to_wstring(i + 1) + L"  " + PhaseNames[i];
        DrawTextW(dc, title.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT state{right - D(72), y + D(4), right - D(8), y + D(28)};
        SetTextColor(dc, phase.state == State::Failed ? colors.danger : active ? UiAccentInk(dark_) : colors.muted);
        DrawTextW(dc, BoardSmokeTest::StateText(phase.state), -1, &state, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        std::wstring detail = phase.detail;
        if (i == 1 && (view_.compile.state != State::Waiting || view_.plan.state != State::Waiting))
            detail = L"编译：" + std::wstring(BoardSmokeTest::StateText(view_.compile.state)) + L" · 测试项：" +
                     BoardSmokeTest::StateText(view_.plan.state);
        RECT content{D(8), y + D(28), right - D(8), y + rowHeight - D(8)};
        SetTextColor(dc, colors.muted);
        DrawTextW(dc, detail.c_str(), -1, &content, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    if (maximum) {
        const int thumb = (std::max)(D(28), height * height / (6 * rowHeight));
        const int y = stageScroll_ * (height - thumb) / maximum;
        UiDrawScrollbarThumb(dc, {item.rcItem.right - D(6), y, item.rcItem.right - D(1), y + thumb}, dpi_, colors);
    }
    SelectObject(dc, oldFont);
}

void BoardSmokePane::DrawButton(const DRAWITEMSTRUCT &item) {
    const auto colors = UiTheme(dark_);
    const bool action = item.CtlID == StartOrStop, primary = action && !wasRunning_;
    const bool selected = item.CtlID == static_cast<UINT>(TerminalTab + tab_);
    auto visual = UiButtonVisual(colors, IsWindowEnabled(item.hwndItem) != FALSE, (item.itemState & ODS_SELECTED) != 0,
                                 GetPropW(item.hwndItem, Ui::HoverProperty) != nullptr, primary);
    UiBufferedPaint paint(item.hDC, item.rcItem);
    auto dc = paint.Dc();
    FillRect(dc, &item.rcItem, action ? configBrush_ : outputBrush_);
    UiBox(dc, item.rcItem, visual.fill, selected ? colors.muted : visual.border, UiCapsuleRadius(item.rcItem));
    const auto oldFont = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, action && wasRunning_ ? colors.danger : visual.ink);
    RECT content = UiCapsuleContentRect(item.rcItem, dpi_);
    const auto text = Text(item.hwndItem);
    DrawTextW(dc, text.c_str(), -1, &content, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    UiButtonKeyboardFocus(dc, item.rcItem, item.itemState, dpi_, UiFocusInk(dark_, primary));
}

LRESULT CALLBACK BoardSmokePane::StageProc(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto *self = reinterpret_cast<BoardSmokePane *>(data);
    if (message == WM_LBUTTONDOWN)
        SetFocus(hwnd);
    if (message == WM_GETDLGCODE)
        return DLGC_WANTARROWS;
    if (message == WM_MOUSEWHEEL)
        return SendMessageW(self->window_, message, w, l);
    if (message == WM_KEYDOWN) {
        if (w == VK_DOWN || w == VK_NEXT)
            self->stageScroll_ += self->D(w == VK_NEXT ? 192 : 64);
        else if (w == VK_UP || w == VK_PRIOR)
            self->stageScroll_ -= self->D(w == VK_PRIOR ? 192 : 64);
        else if (w == VK_HOME)
            self->stageScroll_ = 0;
        else if (w == VK_END)
            self->stageScroll_ = self->D(384);
        else
            return DefSubclassProc(hwnd, message, w, l);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, StageProc, id);
    return DefSubclassProc(hwnd, message, w, l);
}

LRESULT CALLBACK BoardSmokePane::Proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams));
        return TRUE;
    }
    auto *self = reinterpret_cast<BoardSmokePane *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(hwnd, message, w, l);
    switch (message) {
    case WM_SHOWWINDOW:
        if (w) {
            self->Refresh();
            SetTimer(hwnd, 1, 180, nullptr);
        } else
            KillTimer(hwnd, 1);
        break;
    case WM_TIMER:
        self->Refresh();
        return 0;
    case WM_SIZE:
        self->Layout();
        return 0;
    case WM_MOUSEWHEEL:
        self->stageScroll_ -= GET_WHEEL_DELTA_WPARAM(w) * self->D(64) / WHEEL_DELTA;
        InvalidateRect(self->stages_, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        self->Draw(BeginPaint(hwnd, &ps));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (item.CtlID == Stages)
            self->DrawStages(item);
        else
            self->DrawButton(item);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        const auto item = reinterpret_cast<HWND>(l);
        const bool edit = item == self->repo_ || item == self->ref_ || item == self->log_ || item == self->report_;
        const bool output = item == self->log_ || item == self->report_ || item == self->evidenceHint_;
        const auto colors = output ? UiTheme(self->dark_) : UiAiTheme(self->dark_);
        const auto dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, edit ? UiTheme(self->dark_).field : colors.surface);
        if (edit)
            return reinterpret_cast<LRESULT>(self->editBrush_);
        return reinterpret_cast<LRESULT>(output ? self->outputBrush_ : self->configBrush_);
    }
    case WM_COMMAND:
        if (HIWORD(w) == EN_CHANGE) {
            self->Refresh();
            return 0;
        }
        if (HIWORD(w) == BN_CLICKED) {
            const auto id = LOWORD(w);
            if (id == StartOrStop) {
                if (self->test_->Running()) {
                    self->test_->Cancel();
                    self->Notice(L"正在停止，等待下电和资源收尾");
                } else
                    self->start_(Text(self->repo_), Text(self->ref_));
                self->Refresh();
                return 0;
            }
            if (id >= TerminalTab && id <= CommandTab) {
                self->SelectTab(id - TerminalTab);
                return 0;
            }
        }
        break;
    case WM_NCDESTROY:
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(hwnd, message, w, l);
}
} // namespace serialctl

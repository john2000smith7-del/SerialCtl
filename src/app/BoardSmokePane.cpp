#include "BoardSmokePane.h"
#include "CommandDocument.h"
#include "UiMetrics.h"
#include "Win32Helpers.h"
#include <commdlg.h>
#include <iomanip>
#include <sstream>

namespace serialctl {
namespace {
enum { Repo = 100, Ref, StartOrStop, TerminalTab, TestTab, CommandTab, Stages, Cancel, Save, Splitter, SelectFirst,
       CaseList = SelectFirst + 4, CasePassed, CaseFailed, CasePending };
constexpr int StageHeight = 52;
constexpr int PhaseCount = static_cast<int>(BoardSmokeTest::Phase::Count);
constexpr const wchar_t *PhaseNames[] = {L"环境检查", L"拉取源码", L"编译与生成测试项", L"传输并部署",
                                         L"等待板卡就绪", L"依次执行测试",     L"下电并出结果"};
static_assert(sizeof(PhaseNames) / sizeof(PhaseNames[0]) == PhaseCount);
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
    if (dividerBrush_)
        DeleteObject(dividerBrush_);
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
    title_ = Child(L"STATIC", L"测试配置", 0, SS_LEFT);
    ai_ = Child(L"STATIC", L"构建服务器", 0, SS_LEFT | SS_ENDELLIPSIS);
    repoLabel_ = Child(L"STATIC", L"GitLab 仓库", 0, SS_LEFT);
    repo_ = Child(L"EDIT", L"", Repo, WS_TABSTOP | ES_AUTOHSCROLL);
    SendMessageW(repo_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"https://gitlab.example.com/group/project"));
    SendMessageW(repo_, EM_SETLIMITTEXT, 2048, 0);
    refLabel_ = Child(L"STATIC", L"分支或提交", 0, SS_LEFT);
    ref_ = Child(L"EDIT", L"main", Ref, WS_TABSTOP | ES_AUTOHSCROLL);
    SendMessageW(ref_, EM_SETLIMITTEXT, 256, 0);
    serial_ = Child(L"STATIC", L"串口", 0, SS_LEFT | SS_ENDELLIPSIS);
    power_ = Child(L"STATIC", L"电源通道", 0, SS_LEFT | SS_ENDELLIPSIS);
    address_ = Child(L"STATIC", L"传输网卡", 0, SS_LEFT | SS_ENDELLIPSIS);
    for (size_t i = 0; i < selectors_.size(); ++i) {
        selectors_[i] = Child(L"COMBOBOX", L"", SelectFirst + static_cast<int>(i),
                              CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP);
        UiStyleField(selectors_[i], &fields_);
        Choices(i, {}, 0);
    }
    action_ = Child(L"BUTTON", L"开始测试", StartOrStop, WS_TABSTOP | BS_OWNERDRAW);
    cancel_ = Child(L"BUTTON", L"取消测试", Cancel, WS_TABSTOP | BS_OWNERDRAW);
    UiStyleButton(cancel_);
    hint_ = Child(L"STATIC", L"", 0, SS_LEFT | SS_ENDELLIPSIS);
    status_ = Child(L"STATIC", L"", 0, SS_RIGHT | SS_ENDELLIPSIS);
    stages_ = Child(L"STATIC", L"测试流水线", Stages, SS_OWNERDRAW | SS_NOTIFY | WS_TABSTOP);
    SetWindowSubclass(stages_, StageProc, 1, reinterpret_cast<DWORD_PTR>(this));
    splitter_ = Child(L"STATIC", L"调整测试栏宽度", Splitter, SS_NOTIFY | SS_OWNERDRAW | WS_TABSTOP);
    SetWindowSubclass(splitter_, StageProc, 1, reinterpret_cast<DWORD_PTR>(this));
    const wchar_t *labels[]{L"终端", L"测试项", L"命令执行"};
    for (size_t i = 0; i < tabs_.size(); ++i) {
        tabs_[i] = Child(L"BUTTON", labels[i], TerminalTab + static_cast<int>(i), WS_TABSTOP | BS_OWNERDRAW);
        UiStyleButton(tabs_[i]);
    }
    save_ = Child(L"BUTTON", L"保存本轮日志", Save, WS_TABSTOP | BS_OWNERDRAW);
    UiStyleButton(save_);
    UiSetButtonGlyph(save_, UiGlyph::Save, L"保存本轮日志");
    evidenceHint_ = Child(L"STATIC", L"", 0, SS_LEFT | SS_ENDELLIPSIS);
    caseList_ = Child(L"LISTBOX", L"", CaseList, LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY |
                      LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP);
    for (size_t i = 0; i < caseSummary_.size(); ++i)
        caseSummary_[i] = Child(L"STATIC", L"", CasePassed + static_cast<int>(i), SS_OWNERDRAW);
    for (auto *item : {&log_, &report_}) {
        *item = Child(L"EDIT", L"", 0, WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
        SendMessageW(*item, EM_SETLIMITTEXT, 160 * 1024, 0);
        if (item == &log_) UiStyleField(*item, &fields_);
        else SendMessageW(*item, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(D(8), D(8)));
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
    configBrush_ = CreateSolidBrush(UiTheme(dark_).surface);
    outputBrush_ = CreateSolidBrush(UiTheme(dark_).surface);
    if (dividerBrush_) DeleteObject(dividerBrush_);
    dividerBrush_ = CreateSolidBrush(UiTheme(dark_).window);
    if (editBrush_)
        DeleteObject(editBrush_);
    editBrush_ = CreateSolidBrush(UiTheme(dark_).field);
    for (HWND item = GetWindow(window_, GW_CHILD); item; item = GetWindow(item, GW_HWNDNEXT))
        SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(item == log_ ? terminalFont_ : font_), FALSE);
    for (auto item : {repo_, ref_, log_, report_})
        UiSetControlBackdrop(item, UiTheme(dark_).surface);
    for (auto selector : selectors_) {
        SendMessageW(selector, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), D(26));
        SendMessageW(selector, CB_SETITEMHEIGHT, 0, D(28));
        UiSetControlBackdrop(selector, UiTheme(dark_).surface);
    }
    Layout();
    SendMessageW(caseList_, LB_SETITEMHEIGHT, 0, D(40));
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void BoardSmokePane::Targets(const std::wstring &serial, const std::wstring &blocker) {
    evidenceSerial_ = serial;
    blocker_ = blocker;
    Refresh();
}

void BoardSmokePane::Choices(size_t field, const std::vector<Choice>& options, std::uint64_t selected) {
    const auto combo = selectors_[field];
    if (choices_[field] != options || SendMessageW(combo, CB_GETCOUNT, 0, 0) == 0) {
        if (SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return;
        choices_[field] = options;
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"请选择"));
        for (const auto& option : options)
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option.second.c_str()));
    }
    int index = 0;
    for (size_t i = 0; i < choices_[field].size(); ++i)
        if (choices_[field][i].first == selected) index = static_cast<int>(i + 1);
    if (!SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) && SendMessageW(combo, CB_GETCURSEL, 0, 0) != index)
        SendMessageW(combo, CB_SETCURSEL, index, 0);
}

void BoardSmokePane::Notice(const std::wstring &text) {
    notice_ = text;
    Refresh();
}


void BoardSmokePane::SelectTab(int tab) {
    tab_ = tab;
    ShowWindow(log_, tab == 2 ? SW_SHOW : SW_HIDE);
    ShowWindow(report_, tab == 1 && !view_.results.empty() ? SW_SHOW : SW_HIDE);
    ShowWindow(caseList_, tab == 1 ? SW_SHOW : SW_HIDE);
    for (auto summary : caseSummary_) ShowWindow(summary, tab == 1 ? SW_SHOW : SW_HIDE);
    // Keep the header anchor available to the shared terminal layout.
    ShowWindow(evidenceHint_, tab == 1 ? SW_HIDE : SW_SHOW);
    for (auto button : tabs_)
        InvalidateRect(button, nullptr, FALSE);
    Refresh();
    if (changed_)
        changed_();
}

std::wstring BoardSmokePane::FormatLog(const BoardSmokeTest::View& snapshot) {
    std::wstring text = L"SerialCtl · 测试记录\r\n" + snapshot.stage + L"\r\n\r\n";
    for (size_t i = 0; i < snapshot.phases.size(); ++i) {
        const auto& phase = snapshot.phases[i];
        text += std::wstring(PhaseNames[i]) + L" · " + BoardSmokeTest::StateText(phase.state) + L" · " + phase.detail + L"\r\n";
    }
    text += L"\r\n[命令执行]\r\n" + snapshot.log + L"\r\n[串口记录]\r\n" + snapshot.terminal + L"\r\n[测试项]\r\n";
    for (const auto& row : snapshot.results)
        text += row.name + L" · " + BoardSmokeTest::StateText(row.state) + L"\r\n" + row.command + L"\r\n" + row.source +
                L"\r\n预期：" + row.expected + L"\r\n实际：" + row.actual + L"\r\n";
    return text;
}

void BoardSmokePane::SaveLog() {
    test_->Snapshot(view_);
    if (!view_.startedAt) return;
    const auto text = FormatLog(view_);
    wchar_t path[MAX_PATH] = L"SerialCtl-board-test.log";
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = GetAncestor(window_, GA_ROOT);
    dialog.lpstrFilter = L"测试日志 (*.log)\0*.log\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrDefExt = L"log";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return;
    std::wstring error;
    if (WriteCommandDocument(path, text, error)) Notice(L"本轮日志已保存");
    else Notice(L"日志保存失败");
}

void BoardSmokePane::FillReport() {
    auto selection = SendMessageW(caseList_, LB_GETCURSEL, 0, 0);
    if (SendMessageW(caseList_, LB_GETCOUNT, 0, 0) != static_cast<LRESULT>(view_.results.size())) {
        SendMessageW(caseList_, LB_RESETCONTENT, 0, 0);
        for (const auto& row : view_.results)
            SendMessageW(caseList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.name.c_str()));
    }
    if (selection < 0 || static_cast<size_t>(selection) >= view_.results.size()) selection = 0;
    if (!view_.results.empty()) SendMessageW(caseList_, LB_SETCURSEL, selection, 0);
    std::wstring text;
    if (!view_.results.empty()) {
        const auto& row = view_.results[selection];
        text += row.name + L"  ·  " + BoardSmokeTest::StateText(row.state) + L"\r\n";
        text += L"指令  " + row.command + L"\r\n代码依据  " +
                (row.source.empty() ? L"等待服务器提供代码依据" : row.source) + L"\r\n预期  " + row.expected +
                L"\r\n实际回显  " + (row.actual.empty() ? L"尚无回显" : row.actual) + L"\r\n\r\n";
    }
    SetText(report_, text);
    ShowWindow(report_, tab_ == 1 && !view_.results.empty() ? SW_SHOW : SW_HIDE);
    if (tab_ == 1) Layout();
    InvalidateRect(caseList_, nullptr, FALSE);
}

void BoardSmokePane::Refresh() {
    if (!window_)
        return;
    const auto previousResults = view_.resultsRevision;
    const auto previousRun = view_.startedAt;
    const bool updated = test_->Snapshot(view_);
    if (previousRun != view_.startedAt) {
        SendMessageW(caseList_, LB_RESETCONTENT, 0, 0);
        stageScroll_ = 0;
        visiblePhase_ = SIZE_MAX;
    }
    const bool running = test_->Running();
    using Control = BoardSmokeTest::Control;
    const auto control = test_->RunControl();
    const bool closing = control == Control::CancelRequested || control == Control::Finishing;
    SetText(action_, !running ? L"开始测试" : control == Control::Paused ? L"继续测试" :
                     control == Control::PauseRequested ? L"撤回暂停" : L"暂停测试");
    const bool valid = BoardSmokeTest::ValidSource(WideToMultiByte(Text(repo_), CP_UTF8),
                                                   WideToMultiByte(Text(ref_).empty() ? L"HEAD" : Text(ref_), CP_UTF8));
    EnableWindow(action_, running ? !closing : blocker_.empty() && valid);
    EnableWindow(cancel_, running && !closing);
    EnableWindow(save_, view_.startedAt != 0);
    for (auto selector : selectors_) EnableWindow(selector, !running);
    SendMessageW(repo_, EM_SETREADONLY, running, 0);
    SendMessageW(ref_, EM_SETREADONLY, running, 0);
    const auto elapsed = running && view_.startedAt ? GetTickCount64() - view_.startedAt : view_.elapsedMs;
    SetText(status_, view_.startedAt ? Duration(elapsed) : L"");
    const auto completed = std::count_if(view_.phases.begin(), view_.phases.end(), [](const auto& phase) {
        return phase.state == BoardSmokeTest::State::Passed;
    });
    const std::wstring progress = view_.stage + L" · " + std::to_wstring(completed) + L" / " + std::to_wstring(PhaseCount) + L" 完成";
    const auto message = running && control == Control::PauseRequested ? L"到安全节点后暂停" :
                         running && control == Control::Paused ? L"已暂停" :
                         running && control == Control::CancelRequested ? L"正在取消，等待当前操作收尾" :
                         running && control == Control::Finishing ? L"正在收尾" :
                         !notice_.empty() ? notice_ : running ? progress : view_.finished ? view_.stage : L"";
    SetText(hint_, message);
    if (tab_ == 0)
        SetText(evidenceHint_, evidenceSerial_);
    else if (tab_ == 2)
        SetText(evidenceHint_, L"");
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
        SetText(caseSummary_[0], std::to_wstring(passed) + L" 通过");
        SetText(caseSummary_[1], std::to_wstring(failed) + L" 失败");
        SetText(caseSummary_[2], std::to_wstring(pending) + (view_.finished ? L" 未执行" : L" 待执行"));
    }
    if (updated)
        SetText(log_, view_.log);
    for (size_t i = 0; i < view_.phases.size(); ++i) {
        if (view_.phases[i].state != BoardSmokeTest::State::Running || visiblePhase_ == i)
            continue;
        visiblePhase_ = i;
        RECT bounds{};
        GetClientRect(stages_, &bounds);
        const int top = static_cast<int>(i) * D(StageHeight), bottom = top + D(StageHeight);
        if (top < stageScroll_)
            stageScroll_ = top;
        else if (bottom > stageScroll_ + bounds.bottom)
            stageScroll_ = bottom - bounds.bottom;
    }
    if (updated || previousResults != view_.resultsRevision)
        FillReport();
    if (updated || previousControl_ != control)
        InvalidateRect(stages_, nullptr, FALSE);
    previousControl_ = control;
    InvalidateRect(action_, nullptr, FALSE);
}

void BoardSmokePane::Layout() {
    if (!window_)
        return;
    RECT r{};
    GetClientRect(window_, &r);
    if (r.right <= 0 || r.bottom <= 0)
        return;
    const int gap = D(12), line = D(20), field = D(32), inset = D(12);
    const int available = (std::max)(1, static_cast<int>(r.right) - gap);
    divider_ = ConstrainDivider(MulDiv(available, splitPermille_, 1000));
    const int left = 2 * inset, input = (std::max)(1, divider_ - 2 * left);
    const int rightFrame = divider_ + gap + inset, right = rightFrame + D(8);
    const int output = (std::max)(1, static_cast<int>(r.right) - right - D(20));
    auto place = [](HWND h, int x, int y, int w, int height) {
        MoveWindow(h, x, y, (std::max)(1, w), (std::max)(1, height), TRUE);
    };
    int y = left;
    place(title_, left, y, input, line);
    y += line + D(8);
    const int refWidth = (std::min)(D(112), input * 2 / 5);
    place(repoLabel_, left, y, input - refWidth - gap, line);
    place(refLabel_, left + input - refWidth, y, refWidth, line);
    y += line;
    place(repo_, left, y, input - refWidth - gap, field);
    place(ref_, left + input - refWidth, y, refWidth, field);
    y += field + D(8);
    const HWND labels[] = {ai_, serial_, power_, address_};
    const int half = (input - gap) / 2;
    for (size_t i = 0; i < selectors_.size(); ++i) {
        const int x = left + (i % 2 ? half + gap : 0);
        place(labels[i], x, y, half, line);
        place(selectors_[i], x, y + line, half, D(156));
        if (i % 2) y += line + field + D(8);
    }
    const int actionWidth = (std::min)(D(104), input / 3);
    place(action_, left, y, actionWidth, field);
    place(cancel_, left + actionWidth + D(8), y, actionWidth, field);
    place(status_, left + 2 * actionWidth + D(12), y + D(6), input - 2 * actionWidth - D(12), line);
    y += field + inset;
    configFrame_ = {inset, inset, divider_ - inset, y};
    flowFrame_ = {inset, y + D(8), divider_ - inset, r.bottom - inset};
    y += D(16);
    place(hint_, left + D(72), y, input - D(72), line);
    y += line + D(8);
    place(stages_, left, y, input, r.bottom - left - y);
    place(splitter_, divider_, 0, gap, r.bottom);
    toolsFrame_ = {rightFrame, inset, r.right - inset, D(81)};
    terminalFrame_ = {rightFrame, D(89), r.right - inset, r.bottom - inset};
    int tabX = right;
    const int tabWidths[] = {D(52), D(64), D(82)};
    for (size_t i = 0; i < tabs_.size(); ++i) {
        place(tabs_[i], tabX, D(20), tabWidths[i], D(28));
        tabX += tabWidths[i] + D(3);
    }
    place(save_, right + output - D(30), D(20), D(30), D(28));
    place(evidenceHint_, right, D(54), output, line);
    for (size_t i = 0; i < caseSummary_.size(); ++i)
        place(caseSummary_[i], right + static_cast<int>(i) * D(74), D(54), D(68), D(20));
    const int bodyTop = terminalFrame_.top;
    const int bodyHeight = (std::max)(1L, terminalFrame_.bottom - terminalFrame_.top);
    const int listHeight = view_.results.empty() ? bodyHeight :
        (std::min)(bodyHeight * 3 / 5, static_cast<int>(view_.results.size()) * D(40) + D(8));
    place(log_, rightFrame, bodyTop, terminalFrame_.right - rightFrame, bodyHeight);
    place(caseList_, right, bodyTop + D(8), output, listHeight - D(16));
    place(report_, right, bodyTop + listHeight + D(8), output, bodyHeight - listHeight - D(16));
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
    UiCardBox(paint.Dc(), {divider_ + D(12), 0, r.right, r.bottom}, UiAiTheme(dark_).surface, UiPanelBorder(dark_), D(12), dark_);
    for (const auto& frame : {configFrame_, flowFrame_, toolsFrame_})
        if (frame.bottom > frame.top && frame.right > frame.left)
            UiCardBox(paint.Dc(), frame, colors.surface, UiPanelBorder(dark_), D(8), dark_);
    if (tab_ == 1) UiBox(paint.Dc(), terminalFrame_, colors.field, colors.border, D(8));
    const auto previous = SelectObject(paint.Dc(), font_);
    SetBkMode(paint.Dc(), TRANSPARENT);
    SetTextColor(paint.Dc(), colors.text);
    RECT title{D(24), flowFrame_.top + D(8), D(96), flowFrame_.top + D(28)};
    DrawTextW(paint.Dc(), L"执行流程", -1, &title, DT_SINGLELINE | DT_VCENTER);
    SelectObject(paint.Dc(), previous);
}

void BoardSmokePane::DrawStages(const DRAWITEMSTRUCT &item) {
    using State = BoardSmokeTest::State;
    UiBufferedPaint paint(item.hDC, item.rcItem);
    auto dc = paint.Dc();
    FillRect(dc, &item.rcItem, configBrush_);
    const auto colors = UiTheme(dark_);
    const auto oldFont = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    const int rowHeight = D(StageHeight), height = item.rcItem.bottom;
    const int maximum = (std::max)(0, PhaseCount * rowHeight - height);
    stageScroll_ = std::clamp(stageScroll_, 0, maximum);
    for (size_t i = 0; i < view_.phases.size(); ++i) {
        const auto &phase = view_.phases[i];
        const int y = static_cast<int>(i) * rowHeight - stageScroll_;
        if (y + rowHeight <= 0 || y >= height)
            continue;
        const bool active = phase.state == State::Running;
        const auto control = test_->RunControl();
        const auto status = active && control == BoardSmokeTest::Control::Paused ? L"已暂停" : BoardSmokeTest::StateText(phase.state);
        const int right = item.rcItem.right - (maximum ? D(16) : 0);
        RECT bounds{0, y, right, y + rowHeight - D(8)};
        const COLORREF green = dark_ ? RGB(92, 218, 146) : RGB(25, 124, 72);
        UiBox(dc, bounds, active ? colors.accentSoft : colors.raised, active ? UiAccentInk(dark_) : colors.raised, D(8));
        RECT marker{D(8), y + D(11), D(30), y + D(33)};
        UiBox(dc, marker, active ? colors.accent : colors.raised, active ? colors.accent : colors.border, D(11));
        if (phase.state == State::Passed) UiDrawGlyph(dc, marker, green, UiGlyph::Check);
        else {
            SetTextColor(dc, active ? RGB(255, 255, 255) : colors.muted);
            const auto number = std::to_wstring(i + 1);
            DrawTextW(dc, number.c_str(), -1, &marker, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
        SetTextColor(dc, colors.text);
        const bool hasDetail = !phase.detail.empty();
        const int timeWidth = phase.elapsedMs ? D(51) : D(6);
        RECT label{D(38), y + (hasDetail ? D(3) : 0), right - timeWidth - D(53), y + (hasDetail ? D(23) : D(44))};
        const std::wstring title = PhaseNames[i];
        SIZE titleSize{};
        GetTextExtentPoint32W(dc, title.c_str(), static_cast<int>(title.size()), &titleSize);
        DrawTextW(dc, title.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT state{(std::min)(label.left + titleSize.cx + D(8), label.right + D(4)), label.top, right - timeWidth, label.bottom};
        SetTextColor(dc, phase.state == State::Failed ? colors.danger : phase.state == State::Passed ? green :
                         active ? UiAccentInk(dark_) : colors.muted);
        DrawTextW(dc, status, -1, &state, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        if (phase.elapsedMs) {
            SetTextColor(dc, colors.muted);
            RECT time{right - timeWidth, y + D(2), right - D(8), y + D(42)};
            const auto duration = Duration(phase.elapsedMs);
            DrawTextW(dc, duration.c_str(), -1, &time, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
        }
        std::wstring detail = phase.detail;
        if (i == 1 && (view_.compile.state != State::Waiting || view_.plan.state != State::Waiting))
            detail = L"编译：" + std::wstring(BoardSmokeTest::StateText(view_.compile.state)) + L" · 测试项：" +
                     BoardSmokeTest::StateText(view_.plan.state);
        RECT content{D(38), y + D(22), right - D(8), y + rowHeight - D(8)};
        SetTextColor(dc, colors.muted);
        DrawTextW(dc, detail.c_str(), -1, &content, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    if (maximum) {
        const int thumb = (std::max)(D(28), height * height / (PhaseCount * rowHeight));
        const int y = stageScroll_ * (height - thumb) / maximum;
        UiDrawScrollbarThumb(dc, {item.rcItem.right - D(6), y, item.rcItem.right - D(1), y + thumb}, dpi_, colors);
    }
    SelectObject(dc, oldFont);
}

void BoardSmokePane::DrawButton(const DRAWITEMSTRUCT &item) {
    const auto colors = UiTheme(dark_);
    const bool action = item.CtlID == StartOrStop;
    const bool selected = item.CtlID == static_cast<UINT>(TerminalTab + tab_);
    const bool primary = action || selected;
    const bool enabled = IsWindowEnabled(item.hwndItem) != FALSE;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool hovered = GetPropW(item.hwndItem, Ui::HoverProperty) != nullptr;
    const bool save = item.CtlID == Save;
    const auto visual = save ? UiFlatIconVisual(colors, colors.surface, enabled, pressed, hovered)
                             : UiButtonVisual(colors, enabled, pressed, hovered, primary);
    UiBufferedPaint paint(item.hDC, item.rcItem);
    auto dc = paint.Dc();
    FillRect(dc, &item.rcItem, outputBrush_);
    if (!save || visual.fill != colors.surface)
        UiBox(dc, item.rcItem, visual.fill, save ? visual.fill : visual.border, UiCapsuleRadius(item.rcItem));
    const auto oldFont = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, item.CtlID == Cancel && IsWindowEnabled(item.hwndItem) ? colors.danger : visual.ink);
    RECT content = item.rcItem;
    InflateRect(&content, -D(3), 0);
    const auto text = Text(item.hwndItem);
    if (action || item.CtlID == Cancel) {
        SIZE extent{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &extent);
        if (extent.cx + D(23) <= content.right - content.left) {
            const auto ink = GetTextColor(dc);
            const int x = (content.left + content.right - extent.cx - D(21)) / 2;
            const int y = (content.top + content.bottom - D(14)) / 2;
            UiDrawGlyph(dc, {x, y, x + D(14), y + D(14)}, ink,
                        action ? (text == L"暂停测试" ? UiGlyph::Pause : UiGlyph::Run) : UiGlyph::Stop);
            content.left = x + D(20);
            content.right = content.left + extent.cx + D(1);
        }
    }
    if (!UiDrawButtonGlyph(dc, item, visual.ink, dpi_))
        DrawTextW(dc, text.c_str(), -1, &content, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
    UiButtonKeyboardFocus(dc, item.rcItem, item.itemState, dpi_, UiFocusInk(dark_, primary));
}

int BoardSmokePane::ConstrainDivider(int pixels) const {
    RECT bounds{};
    GetClientRect(window_, &bounds);
    const int available = (std::max)(1, static_cast<int>(bounds.right) - DividerGap());
    const int leftMin = (std::min)(D(320), available / 2);
    const int rightMin = (std::min)(D(284), available / 2);
    return std::clamp(pixels, leftMin, available - rightMin);
}

void BoardSmokePane::MoveDivider(int pixels) {
    RECT bounds{};
    GetClientRect(window_, &bounds);
    const int available = (std::max)(1, static_cast<int>(bounds.right) - D(12));
    const auto next = std::clamp(MulDiv(pixels, 1000, available), 250, 750);
    if (next == splitPermille_) return;
    splitPermille_ = next;
    Layout();
    if (changed_) changed_();
}

LRESULT CALLBACK BoardSmokePane::StageProc(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto *self = reinterpret_cast<BoardSmokePane *>(data);
    if (hwnd == self->splitter_) {
        if (message == WM_SETCURSOR) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
        if (message == WM_LBUTTONDOWN) {
            SetFocus(hwnd);
            SetCapture(hwnd);
            self->draggingDivider_ = GetCapture() == hwnd;
            if (self->draggingDivider_) {
                self->dividerGrabX_ = GET_X_LPARAM(l);
                self->pendingDivider_ = self->divider_;
                if (self->beginDividerPreview) self->beginDividerPreview();
            }
            return 0;
        }
        if ((message == WM_MOUSEMOVE || message == WM_LBUTTONUP) && self->draggingDivider_ && GetCapture() == hwnd) {
            POINT point{GET_X_LPARAM(l), 0};
            MapWindowPoints(hwnd, self->window_, &point, 1);
            self->pendingDivider_ = self->ConstrainDivider(point.x - self->dividerGrabX_);
            if (message == WM_MOUSEMOVE) {
                if (self->updateDividerPreview) self->updateDividerPreview(self->pendingDivider_);
            } else {
                self->draggingDivider_ = false;
                ReleaseCapture();
                self->MoveDivider(self->pendingDivider_);
                if (self->endDividerPreview) self->endDividerPreview();
            }
            return 0;
        }
        if (message == WM_CAPTURECHANGED && self->draggingDivider_) {
            self->draggingDivider_ = false;
            if (self->endDividerPreview) self->endDividerPreview();
            return 0;
        }
        if (message == WM_LBUTTONDBLCLK || (message == WM_KEYDOWN && w == VK_HOME)) {
            RECT bounds{};
            GetClientRect(self->window_, &bounds);
            self->MoveDivider((bounds.right - self->D(12)) / 2);
            return 0;
        }
        if (message == WM_GETDLGCODE) return DLGC_WANTARROWS;
        if (message == WM_KEYDOWN && (w == VK_LEFT || w == VK_RIGHT)) {
            self->MoveDivider(self->divider_ + self->D(w == VK_LEFT ? -16 : 16));
            return 0;
        }
        return DefSubclassProc(hwnd, message, w, l);
    }
    if (message == WM_LBUTTONDOWN)
        SetFocus(hwnd);
    if (message == WM_GETDLGCODE)
        return DLGC_WANTARROWS;
    if (message == WM_MOUSEWHEEL)
        return SendMessageW(self->window_, message, w, l);
    if (message == WM_KEYDOWN) {
        if (w == VK_DOWN || w == VK_NEXT)
            self->stageScroll_ += self->D(StageHeight * (w == VK_NEXT ? 3 : 1));
        else if (w == VK_UP || w == VK_PRIOR)
            self->stageScroll_ -= self->D(StageHeight * (w == VK_PRIOR ? 3 : 1));
        else if (w == VK_HOME)
            self->stageScroll_ = 0;
        else if (w == VK_END)
            self->stageScroll_ = self->D(PhaseCount * StageHeight);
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
        self->stageScroll_ -= GET_WHEEL_DELTA_WPARAM(w) * self->D(StageHeight) / WHEEL_DELTA;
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
        else if (item.CtlID == CaseList || (item.CtlID >= CasePassed && item.CtlID <= CasePending)) {
            const auto colors = UiTheme(self->dark_);
            const bool list = item.CtlID == CaseList;
            UiBufferedPaint paint(item.hDC, item.rcItem);
            auto dc = paint.Dc();
            FillRect(dc, &item.rcItem, self->outputBrush_);
            RECT card = item.rcItem;
            std::wstring label;
            COLORREF ink = colors.muted;
            if (list && item.itemID < self->view_.results.size()) {
                const auto& row = self->view_.results[item.itemID];
                label = row.name + L" · " + BoardSmokeTest::StateText(row.state);
                if (row.state == BoardSmokeTest::State::Failed) ink = colors.danger;
                else if (row.state == BoardSmokeTest::State::Passed)
                    ink = self->dark_ ? RGB(92,218,146) : RGB(25,124,72);
                else if (row.state == BoardSmokeTest::State::Running) ink = UiAccentInk(self->dark_);
                InflateRect(&card, -self->D(2), -self->D(3));
            } else if (!list) {
                label = Text(item.hwndItem);
                if (item.CtlID == CaseFailed) ink = colors.danger;
                if (item.CtlID == CasePassed) ink = self->dark_ ? RGB(92,218,146) : RGB(25,124,72);
            }
            if (!label.empty()) {
                const auto fill = (item.itemState & ODS_SELECTED) ? colors.accentSoft : colors.raised;
                UiBox(dc, card, fill, colors.border, list ? self->D(8) : UiCapsuleRadius(card));
                if (list) InflateRect(&card, -self->D(9), 0);
                const auto font = SelectObject(dc, self->font_);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, ink);
                DrawTextW(dc, label.c_str(), -1, &card, (list ? DT_LEFT : DT_CENTER) |
                          DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                SelectObject(dc, font);
            }
        }
        else if (item.CtlID == Splitter) {
            FillRect(item.hDC, &item.rcItem, self->dividerBrush_);
        }
        else if (item.CtlType == ODT_COMBOBOX)
            UiDrawComboItem(item, self->fields_);
        else
            self->DrawButton(item);
        return TRUE;
    }
    case WM_CTLCOLORLISTBOX:
        if (reinterpret_cast<HWND>(l) == self->caseList_) {
            const auto colors = UiTheme(self->dark_);
            const auto dc = reinterpret_cast<HDC>(w);
            SetTextColor(dc, colors.text);
            SetBkColor(dc, colors.surface);
            return reinterpret_cast<LRESULT>(self->outputBrush_);
        }
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        const auto item = reinterpret_cast<HWND>(l);
        const bool edit = item == self->repo_ || item == self->ref_ || item == self->log_ || item == self->report_;
        const bool output = item == self->log_ || item == self->report_ || item == self->evidenceHint_;
        const auto colors = UiTheme(self->dark_);
        const auto dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, edit ? UiTheme(self->dark_).field : colors.surface);
        if (edit)
            return reinterpret_cast<LRESULT>(self->editBrush_);
        return reinterpret_cast<LRESULT>(output ? self->outputBrush_ : self->configBrush_);
    }
    case WM_COMMAND:
        if (LOWORD(w) == CaseList && HIWORD(w) == LBN_SELCHANGE) { self->FillReport(); return 0; }
        if (HIWORD(w) == CBN_SELCHANGE && LOWORD(w) >= SelectFirst && LOWORD(w) < SelectFirst + 4) {
            const size_t field = LOWORD(w) - SelectFirst;
            const auto index = SendMessageW(self->selectors_[field], CB_GETCURSEL, 0, 0);
            if (self->selectionChanged && !self->test_->Running())
                self->selectionChanged(field, index > 0 && static_cast<size_t>(index) <= self->choices_[field].size() ?
                    self->choices_[field][index - 1].first : 0);
            return 0;
        }
        if (HIWORD(w) == EN_CHANGE) {
            self->Refresh();
            return 0;
        }
        if (HIWORD(w) == BN_CLICKED) {
            const auto id = LOWORD(w);
            if (id == StartOrStop) {
                if (self->test_->Running()) {
                    self->test_->TogglePause();
                } else {
                    self->notice_.clear();
                    self->start_(Text(self->repo_), Text(self->ref_));
                }
                self->Refresh();
                return 0;
            }
            if (id == Cancel) { self->test_->RequestCancel(); self->Refresh(); return 0; }
            if (id == Save) { self->SaveLog(); return 0; }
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

#include "BoardSmokePane.h"
#include "CommandDocument.h"
#include "UiMetrics.h"
#include "UiPopupMenu.h"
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
    server_ = Child(L"EDIT", L"未连接", 0, ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP);
    UiStyleField(server_, &fields_);
    ShowWindow(server_, SW_HIDE);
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
    caseList_ = Child(L"LISTBOX", L"", CaseList, LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOTIFY |
                      LBS_NOINTEGRALHEIGHT | WS_TABSTOP);
    SetWindowSubclass(caseList_, CaseProc, 1, reinterpret_cast<DWORD_PTR>(this));
    for (size_t i = 0; i < caseSummary_.size(); ++i)
        caseSummary_[i] = Child(L"STATIC", L"", CasePassed + static_cast<int>(i), SS_OWNERDRAW);
    log_ = Child(L"EDIT", L"", 0, WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL);
    SendMessageW(log_, EM_SETLIMITTEXT, 160 * 1024, 0);
    UiStyleField(log_, &fields_);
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
    for (auto item : {repo_, ref_, server_, log_})
        UiSetControlBackdrop(item, UiTheme(dark_).surface);
    for (auto selector : selectors_) {
        SendMessageW(selector, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), D(26));
        SendMessageW(selector, CB_SETITEMHEIGHT, 0, D(28));
        UiSetControlBackdrop(selector, UiTheme(dark_).surface);
    }
    Layout();
    FillReport();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void BoardSmokePane::Targets(const std::wstring &, const std::wstring &blocker) {
    blocker_ = blocker;
    Refresh();
}

void BoardSmokePane::Choices(size_t field, const std::vector<Choice>& options, std::uint64_t selected) {
    const auto combo = selectors_[field];
    if (field == 0 && singleRun) {
        const auto item = std::find_if(options.begin(), options.end(), [selected](const Choice& c) { return c.first == selected; });
        SetText(server_, item == options.end() ? L"未连接" : item->second);
        ShowWindow(combo, SW_HIDE);
        ShowWindow(server_, SW_SHOW);
        return;
    }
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
    ShowWindow(caseList_, tab == 1 ? SW_SHOW : SW_HIDE);
    for (auto summary : caseSummary_) ShowWindow(summary, tab == 1 ? SW_SHOW : SW_HIDE);
    for (auto button : tabs_)
        InvalidateRect(button, nullptr, FALSE);
    Refresh();
    FillReport();
    Layout();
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
    for (const auto& row : snapshot.results) {
        text += row.name + L" · " + BoardSmokeTest::StateText(row.state) + L"\r\n" + row.command + L"\r\n" + row.source +
                L"\r\n预期：" + row.expected + L"\r\n实际：" + row.actual + L"\r\n";
        for (const auto& step : row.instructions)
            text += step.command + L" · " + BoardSmokeTest::StateText(step.state) + L"\r\n" + step.source +
                    L"\r\n预期：" + step.expected + L"\r\n实际：" + step.actual + L"\r\n";
    }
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

const std::vector<BoardSmokeTest::Result>& BoardSmokePane::DisplayCases() const {
    using State = BoardSmokeTest::State;
    static const std::vector<BoardSmokeTest::Result> examples{
        {L"示例 · 版本检查", {}, {}, {}, State::Waiting, {},
         {{L"读取版本", L"version", L"commit=<本轮提交>", {}, State::Waiting, {}}}},
        {L"示例 · 状态查询", {}, {}, {}, State::Waiting, {},
         {{L"读取设备状态", L"status", L"READY", {}, State::Waiting, {}},
          {L"读取配置", L"config show", L"mode=normal", {}, State::Waiting, {}}}},
    };
    return view_.results.empty() && !test_->Running() ? examples : view_.results;
}

void BoardSmokePane::FillReport() {
    const auto& cases = DisplayCases();
    const bool showingExamples = &cases != &view_.results;
    if (showingExamples != showingExamples_) expandedCase_ = SIZE_MAX;
    showingExamples_ = showingExamples;
    std::vector<std::pair<size_t, int>> rows;
    for (size_t i = 0; i < cases.size(); ++i) {
        rows.emplace_back(i, -1);
        if (expandedCase_ == i) {
            const auto count = (std::max)(size_t{1}, cases[i].instructions.size());
            for (size_t j = 0; j < count; ++j) rows.emplace_back(i, static_cast<int>(j));
        }
    }
    if (rows != caseRows_ || SendMessageW(caseList_, LB_GETCOUNT, 0, 0) != static_cast<LRESULT>(rows.size())) {
        const auto top = SendMessageW(caseList_, LB_GETTOPINDEX, 0, 0);
        SendMessageW(caseList_, WM_SETREDRAW, FALSE, 0);
        SendMessageW(caseList_, LB_RESETCONTENT, 0, 0);
        caseRows_ = std::move(rows);
        for (const auto& [index, step] : caseRows_) {
            const auto& card = cases[index];
            const auto& label = step < 0 ? card.name : (card.instructions.empty() ? card : card.instructions[step]).command;
            SendMessageW(caseList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (top >= 0 && static_cast<size_t>(top) < caseRows_.size()) SendMessageW(caseList_, LB_SETTOPINDEX, top, 0);
        SendMessageW(caseList_, WM_SETREDRAW, TRUE, 0);
    }
    int focused = -1;
    for (size_t i = 0; i < caseRows_.size(); ++i) {
        const auto [index, step] = caseRows_[i];
        const bool folding = step < 0;
        SendMessageW(caseList_, LB_SETITEMHEIGHT, i, (std::min)(255, D(folding ? 60 : 94)));
        if (folding && expandedCase_ == index) focused = static_cast<int>(i);
    }
    if (focused >= 0 && SendMessageW(caseList_, LB_GETCURSEL, 0, 0) == LB_ERR)
        SendMessageW(caseList_, LB_SETCURSEL, focused, 0);
    InvalidateRect(caseList_, nullptr, FALSE);
}

void BoardSmokePane::Refresh() {
    if (!window_)
        return;
    const auto previousResults = view_.resultsRevision;
    const auto previousRun = view_.startedAt;
    const bool updated = test_->Snapshot(view_);
    if (previousRun != view_.startedAt) {
        expandedCase_ = SIZE_MAX;
        SendMessageW(caseList_, LB_RESETCONTENT, 0, 0);
        stageScroll_ = 0;
        visiblePhase_ = SIZE_MAX;
    }
    const bool running = test_->Running();
    using Control = BoardSmokeTest::Control;
    const auto control = test_->RunControl();
    const bool closing = control == Control::CancelRequested || control == Control::Finishing;
    SetText(action_, !running ? (singleRun && !blocker_.empty() ? L"选择工序" : L"开始测试") : control == Control::Paused ? L"继续测试" :
                     control == Control::PauseRequested ? L"撤回暂停" : L"暂停测试");
    const bool valid = BoardSmokeTest::ValidSource(WideToMultiByte(Text(repo_), CP_UTF8),
                                                   WideToMultiByte(Text(ref_).empty() ? L"HEAD" : Text(ref_), CP_UTF8));
    EnableWindow(action_, running ? !closing : singleRun || (blocker_.empty() && valid));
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
                         !notice_.empty() ? notice_ : running ? progress : view_.finished ? view_.stage :
                         !blocker_.empty() ? blocker_ : !valid ? L"填写有效的仓库地址和分支或提交" : L"";
    SetText(hint_, message);
    if (tab_ == 1) {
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
        const bool planned = view_.finished && view_.stage == L"单步通过" && !view_.results.empty();
        SetText(caseSummary_[2], std::to_wstring(pending) + (view_.finished && !planned ? L" 未执行" : L" 待执行"));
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
    if (updated || previousResults != view_.resultsRevision || showingExamples_ != (&DisplayCases() != &view_.results))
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
        if (i == 0) place(server_, x, y + line, half, field);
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
    const bool wrapSummary = tab_ == 1 && output < D(522);
    toolsFrame_ = {rightFrame, inset, r.right - inset, wrapSummary ? D(84) : D(56)};
    terminalFrame_ = {rightFrame, toolsFrame_.bottom + D(8), r.right - inset, r.bottom - inset};
    int tabX = right;
    const int tabWidths[] = {D(52), D(64), D(82)};
    for (size_t i = 0; i < tabs_.size(); ++i) {
        place(tabs_[i], tabX, D(20), tabWidths[i], D(28));
        tabX += tabWidths[i] + D(3);
    }
    place(save_, right + output - D(30), D(20), D(30), D(28));
    for (size_t i = 0; i < caseSummary_.size(); ++i)
        place(caseSummary_[i], (wrapSummary ? right : right + output - D(306)) + static_cast<int>(i) * D(90),
              wrapSummary ? D(50) : D(21), D(82), D(26));
    const int bodyTop = terminalFrame_.top;
    const int bodyHeight = (std::max)(1L, terminalFrame_.bottom - terminalFrame_.top);
    place(log_, rightFrame, bodyTop, terminalFrame_.right - rightFrame, bodyHeight);
    place(caseList_, right, bodyTop + D(8), output, bodyHeight - D(16));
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
    const auto radius = UiCardRadius(dpi_);
    UiCardBox(paint.Dc(), {0, 0, divider_, r.bottom}, colors.surface, UiPanelBorder(dark_), radius, dark_);
    UiCardBox(paint.Dc(), {divider_ + DividerGap(), 0, r.right, r.bottom}, colors.surface, UiPanelBorder(dark_), radius, dark_);
    const auto dividerInk = UiPanelBorder(dark_);
    const auto line = CreateSolidBrush(dividerInk);
    const RECT configSeparator{configFrame_.left + D(12), flowFrame_.top,
                               configFrame_.right - D(12), flowFrame_.top + D(1)};
    const RECT toolSeparator{toolsFrame_.left, toolsFrame_.bottom + D(3),
                             toolsFrame_.right, toolsFrame_.bottom + D(4)};
    FillRect(paint.Dc(), &configSeparator, line);
    FillRect(paint.Dc(), &toolSeparator, line);
    DeleteObject(line);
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
        if (i == static_cast<size_t>(BoardSmokeTest::Phase::Prepare) && (view_.compile.state != State::Waiting || view_.plan.state != State::Waiting))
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
    const bool primary = action || selected || item.CtlID == IDOK;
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

void BoardSmokePane::DrawCase(const DRAWITEMSTRUCT& item) {
    UiBufferedPaint paint(item.hDC, item.rcItem);
    const auto dc = paint.Dc();
    FillRect(dc, &item.rcItem, outputBrush_);
    if (item.itemID >= caseRows_.size()) return;
    const auto [index, stepIndex] = caseRows_[item.itemID];
    const auto& cases = DisplayCases();
    if (index >= cases.size()) return;
    const auto& row = cases[index];
    const auto colors = UiTheme(dark_);
    const auto oldFont = SelectObject(dc, font_);
    SetBkMode(dc, TRANSPARENT);
    auto text = [&](const std::wstring& value, RECT bounds, COLORREF ink) {
        SetTextColor(dc, ink);
        DrawTextW(dc, value.c_str(), -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    };
    const int top = item.rcItem.top, left = item.rcItem.left + D(2), right = item.rcItem.right - D(16);
    const bool expanded = expandedCase_ == index;
    const auto statusColor = [&](BoardSmokeTest::State state) {
        using State = BoardSmokeTest::State;
        if (state == State::Failed) return colors.danger;
        if (state == State::Passed) return dark_ ? RGB(92, 218, 146) : RGB(25, 124, 72);
        if (state == State::Running) return UiAccentInk(dark_);
        return colors.muted;
    };
    if (stepIndex < 0) {
        const auto ink = expanded ? RGB(255, 255, 255) : colors.text;
        const auto fill = expanded ? colors.accent : colors.raised;
        UiBox(dc, {left, top + D(4), right, top + D(54)}, fill, fill, UiCardRadius(dpi_));
        caseIcons_.Draw(dc, ToolbarIcon::Cmd, {left + D(12), top + D(19), left + D(30), top + D(37)}, dark_ || expanded);
        text(row.name, {left + D(40), top + D(7), right - D(34), top + D(28)}, ink);
        const auto dot = expanded ? RGB(185, 210, 255) : statusColor(row.state);
        UiBox(dc, {left + D(40), top + D(35), left + D(47), top + D(42)}, dot, dot, D(4));
        const auto count = (std::max)(size_t{1}, row.instructions.size());
        const auto label = std::wstring(showingExamples_ ? L"仅供预览" : BoardSmokeTest::StateText(row.state)) +
                           L" · " + std::to_wstring(count) + L" 条指令";
        text(label, {left + D(55), top + D(28), right - D(34), top + D(49)}, expanded ? ink : colors.muted);
        UiDrawGlyph(dc, {right - D(26), top + D(20), right - D(12), top + D(34)}, ink,
                    expanded ? UiGlyph::ChevronUp : UiGlyph::ChevronDown);
    } else {
        const auto& step = row.instructions.empty() ? row : row.instructions[stepIndex];
        RECT strip{left + D(18), top, right - D(8), item.rcItem.bottom - D(5)};
        const RECT rule{strip.left, top + D(7), strip.left + D(1), strip.bottom};
        const auto separator = CreateSolidBrush(UiPanelBorder(dark_));
        FillRect(dc, &rule, separator);
        DeleteObject(separator);
        const int x = strip.left + D(14), edge = strip.right - D(12);
        text(std::to_wstring(stepIndex + 1) + L".  " + step.command,
             {x, top + D(7), edge, top + D(27)}, colors.text);
        text(L"预期   " + step.expected, {x, top + D(29), edge, top + D(47)}, colors.muted);
        text(L"回显   " + (step.actual.empty() ? L"尚无回显" : step.actual),
             {x, top + D(47), edge, top + D(65)}, colors.text);
        const auto evidence = std::wstring(showingExamples_ ? L"示例" : BoardSmokeTest::StateText(step.state)) +
                              (step.source.empty() ? L"" : L" · " + step.source);
        text(evidence, {x, top + D(65), edge, top + D(83)}, statusColor(step.state));
    }
    SelectObject(dc, oldFont);
}

LRESULT CALLBACK BoardSmokePane::CaseProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto* self = reinterpret_cast<BoardSmokePane*>(data);
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, CaseProc, id);
    if (msg == WM_MOUSEWHEEL) {
        const int top = static_cast<int>(SendMessageW(hwnd, LB_GETTOPINDEX, 0, 0));
        const int last = static_cast<int>(self->caseRows_.size()) - 1;
        if (last >= 0) SendMessageW(hwnd, LB_SETTOPINDEX, std::clamp(top - GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA * 2, 0, last), 0);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    if (msg == WM_KEYDOWN && (w == VK_RETURN || w == VK_SPACE)) {
        SendMessageW(self->window_, WM_COMMAND, MAKEWPARAM(CaseList, LBN_SELCHANGE), reinterpret_cast<LPARAM>(hwnd));
        return 0;
    }
    const auto result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_PAINT && !self->caseRows_.empty()) {
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        int total = 0, offset = 0;
        const auto top = SendMessageW(hwnd, LB_GETTOPINDEX, 0, 0);
        for (size_t i = 0; i < self->caseRows_.size(); ++i) {
            const auto height = static_cast<int>(SendMessageW(hwnd, LB_GETITEMHEIGHT, i, 0));
            total += height;
            if (static_cast<LRESULT>(i) < top) offset += height;
        }
        if (total > bounds.bottom && bounds.bottom > 0) {
            const int thumb = (std::min)(static_cast<int>(bounds.bottom), (std::max)(self->D(28), MulDiv(bounds.bottom, bounds.bottom, total)));
            const int scrollRange = total - static_cast<int>(bounds.bottom);
            const int y = MulDiv((std::min)(offset, scrollRange), bounds.bottom - thumb, scrollRange);
            const auto dc = GetDC(hwnd);
            if (dc) {
                UiDrawScrollbarThumb(dc, {bounds.right - self->D(7), y, bounds.right - self->D(2), y + thumb},
                                     self->dpi_, UiTheme(self->dark_));
                ReleaseDC(hwnd, dc);
            }
        }
    }
    return result;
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

void BoardSmokePane::EditPrompt(bool readOnly) {
    struct Template {
        DLGTEMPLATE dialog{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER, 0, 0, 0, 0, 320, 180};
        WORD menu = 0, cls = 0, title = 0;
    } resource;
    struct Context { BoardSmokePane* pane; bool readOnly; } context{this, readOnly};
    UiDialogBoxIndirectOwned(GetModuleHandleW(nullptr), &resource.dialog, GetAncestor(window_, GA_ROOT),
        [](HWND dialog, UINT msg, WPARAM w, LPARAM l) -> INT_PTR {
            auto* ctx = reinterpret_cast<Context*>(GetWindowLongPtrW(dialog, DWLP_USER));
            constexpr int editId = 100, restoreId = 101;
            if (msg == WM_INITDIALOG) {
                ctx = reinterpret_cast<Context*>(l);
                SetWindowLongPtrW(dialog, DWLP_USER, l);
                const auto phase = static_cast<BoardSmokeTest::Phase>(ctx->pane->selectedStage_);
                const bool analysis = phase == BoardSmokeTest::Phase::Prepare;
                SetWindowTextW(dialog, analysis ? (ctx->readOnly ? L"查看 AI 提示词" : L"编辑 AI 提示词") : L"查看工序规则");
                RECT bounds{};
                GetClientRect(dialog, &bounds);
                const int pad = ctx->pane->D(12), height = ctx->pane->D(30), width = ctx->pane->D(90);
                const int bottom = bounds.bottom - pad - height;
                auto child = [&](DWORD ex, const wchar_t* cls, const wchar_t* text, DWORD style,
                                 int id, int x, int y, int cx, int cy) {
                    const auto control = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                        x, y, cx, cy, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
                    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->pane->font_), TRUE);
                    return control;
                };
                static constexpr const wchar_t* rules[] = {
                    L"检查本工序所需的构建工具。整轮运行另外核对所选串口、电源和网卡。",
                    L"检出所选仓库与版本，记录实际提交。",
                    L"",
                    L"校验构建产物并按仓库配置执行部署，记录校验结果。",
                    L"等待所选板卡的启动就绪标志。",
                    L"按卡片顺序执行已配置指令，逐条核对实际回显。",
                    L"结束测试，回读并记录电源状态。"
                };
                const auto edit = child(0, L"EDIT", analysis ? ctx->pane->analysisPrompt_.c_str() : rules[ctx->pane->selectedStage_],
                    ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | (ctx->readOnly ? ES_READONLY : 0),
                    editId, pad, pad, bounds.right - 2 * pad, bottom - 2 * pad);
                SendMessageW(edit, EM_SETLIMITTEXT, 4096, 0);
                UiStyleField(edit, &ctx->pane->fields_);
                UiSetControlBackdrop(edit, UiTheme(ctx->pane->dark_).surface);
                auto button = [&](const wchar_t* text, int id, int x) {
                    UiStyleButton(child(0, L"BUTTON", text, BS_OWNERDRAW, id, x, bottom, width, height));
                };
                button(L"关闭", IDCANCEL, bounds.right - pad - width);
                if (!ctx->readOnly) {
                    button(L"保存", IDOK, bounds.right - 2 * (pad + width));
                    button(L"恢复默认", restoreId, pad);
                }
                SetFocus(edit);
                SendMessageW(edit, EM_SETSEL, 0, 0);
                return FALSE;
            }
            if (msg == WM_DRAWITEM && ctx) {
                ctx->pane->DrawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(l));
                return TRUE;
            }
            if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) { UiEndOwnedDialog(dialog, IDCANCEL); return TRUE; }
            if (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORSTATIC) {
                const auto dc = reinterpret_cast<HDC>(w);
                if (!ctx) return FALSE;
                const auto colors = UiTheme(ctx->pane->dark_);
                const bool field = reinterpret_cast<HWND>(l) == GetDlgItem(dialog, editId);
                SetTextColor(dc, colors.text);
                SetBkColor(dc, field ? colors.field : colors.surface);
                return reinterpret_cast<INT_PTR>(field ? ctx->pane->editBrush_ : ctx->pane->configBrush_);
            }
            if (msg == WM_COMMAND && ctx && !ctx->readOnly) {
                if (LOWORD(w) == restoreId) SetText(GetDlgItem(dialog, editId), BoardSmokeTest::DefaultAnalysisPrompt());
                else if (LOWORD(w) == IDOK) {
                    auto prompt = Text(GetDlgItem(dialog, editId));
                    if (prompt.find_first_not_of(L" \r\n\t") == std::wstring::npos) {
                        SetFocus(GetDlgItem(dialog, editId));
                        MessageBeep(MB_ICONWARNING);
                        return TRUE;
                    }
                    ctx->pane->analysisPrompt_ = std::move(prompt);
                    UiEndOwnedDialog(dialog, IDOK);
                } else return FALSE;
                return TRUE;
            }
            return FALSE;
        }, reinterpret_cast<LPARAM>(&context));
}

void BoardSmokePane::StageMenu(POINT point) {
    if (point.x == -1 && point.y == -1) {
        point = {D(12), (std::max)(0, selectedStage_ * D(StageHeight) - stageScroll_) + D(8)};
        ClientToScreen(stages_, &point);
    } else {
        POINT local = point;
        ScreenToClient(stages_, &local);
        if (local.y < 0 || local.y + stageScroll_ >= PhaseCount * D(StageHeight)) return;
        selectedStage_ = (local.y + stageScroll_) / D(StageHeight);
    }
    const auto phase = static_cast<BoardSmokeTest::Phase>(selectedStage_);
    const bool analysis = phase == BoardSmokeTest::Phase::Prepare;
    const bool idle = !test_->Running();
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, analysis ? L"查看 AI 提示词" : L"查看工序规则");
    if (analysis) AppendMenuW(menu, MF_STRING | (idle ? MF_ENABLED : MF_GRAYED), 2, L"编辑 AI 提示词");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (singleRun && idle && BoardSmokeTest::CanRunSingle(phase) ? MF_ENABLED : MF_GRAYED),
                3, L"单步运行");
    const auto action = UiPopupMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, window_, fields_);
    DestroyMenu(menu);
    if (action == 1 || action == 2) EditPrompt(action == 1);
    else if (action == 3 && singleRun && !test_->Running()) singleRun(Text(repo_), Text(ref_), phase);
}

void BoardSmokePane::RunMenu() {
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    using Phase = BoardSmokeTest::Phase;
    AppendMenuW(menu, MF_STRING, 1, L"检查构建环境");
    AppendMenuW(menu, MF_STRING, 2, L"拉取源码");
    AppendMenuW(menu, MF_STRING, 3, L"生成测试项");
    RECT bounds{};
    GetWindowRect(action_, &bounds);
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD, bounds.left, bounds.bottom, 0, window_, nullptr);
    DestroyMenu(menu);
    if (choice >= 1 && choice <= 3 && !test_->Running()) {
        constexpr Phase phases[]{Phase::Environment, Phase::Fetch, Phase::Prepare};
        singleRun(Text(repo_), Text(ref_), phases[choice - 1]);
    }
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
    if (message == WM_LBUTTONDOWN) {
        SetFocus(hwnd);
        self->selectedStage_ = std::clamp((GET_Y_LPARAM(l) + self->stageScroll_) / self->D(StageHeight), 0, PhaseCount - 1);
    }
    if (message == WM_CONTEXTMENU) {
        self->StageMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        return 0;
    }
    if (message == WM_RBUTTONUP) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ClientToScreen(hwnd, &point);
        self->StageMenu(point);
        return 0;
    }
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
        else if (item.CtlID == CaseList) self->DrawCase(item);
        else if (item.CtlID >= CasePassed && item.CtlID <= CasePending) {
            const auto colors = UiTheme(self->dark_);
            UiBufferedPaint paint(item.hDC, item.rcItem);
            auto dc = paint.Dc();
            FillRect(dc, &item.rcItem, self->outputBrush_);
            RECT card = item.rcItem;
            const auto label = Text(item.hwndItem);
            COLORREF ink = colors.muted;
            if (item.CtlID == CaseFailed) ink = colors.danger;
            if (item.CtlID == CasePassed) ink = self->dark_ ? RGB(92,218,146) : RGB(25,124,72);
            if (!label.empty()) {
                UiBox(dc, card, colors.raised, colors.border, UiCapsuleRadius(card));
                InflateRect(&card, -self->D(8), 0);
                const auto font = SelectObject(dc, self->font_);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, ink);
                DrawTextW(dc, label.c_str(), -1, &card, DT_CENTER |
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
        const bool edit = item == self->repo_ || item == self->ref_ || item == self->server_ || item == self->log_;
        const auto colors = UiTheme(self->dark_);
        const auto dc = reinterpret_cast<HDC>(w);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, edit ? UiTheme(self->dark_).field : colors.surface);
        if (edit)
            return reinterpret_cast<LRESULT>(self->editBrush_);
        return reinterpret_cast<LRESULT>(self->configBrush_);
    }
    case WM_COMMAND:
        if (LOWORD(w) == CaseList && HIWORD(w) == LBN_SELCHANGE) {
            const auto selected = SendMessageW(self->caseList_, LB_GETCURSEL, 0, 0);
            if (selected >= 0 && static_cast<size_t>(selected) < self->caseRows_.size()) {
                const auto [index, step] = self->caseRows_[selected];
                if (step < 0) {
                    self->expandedCase_ = self->expandedCase_ == index ? SIZE_MAX : index;
                    self->FillReport();
                }
            }
            return 0;
        }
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
                    if (self->singleRun && !self->blocker_.empty()) self->RunMenu();
                    else self->start_(Text(self->repo_), Text(self->ref_));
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

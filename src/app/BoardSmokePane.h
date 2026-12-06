#pragma once
#include "BoardSmokeTest.h"
#include "UiStyle.h"
#include "ToolbarIcons.h"

namespace serialctl {

class BoardSmokePane {
public:
    using Start = std::function<void(const std::wstring&, const std::wstring&)>;
    ~BoardSmokePane();
    bool Create(HWND parent, BoardSmokeTest& test, Start start, std::function<void()> changed = {});
    HWND Handle() const { return window_; }
    void Theme(bool dark, int dpi, HFONT font, HFONT terminalFont);
    void Targets(const std::wstring& serial, const std::wstring& blocker);
    using Choice = std::pair<std::uint64_t, std::wstring>;
    void Choices(size_t field, const std::vector<Choice>& options, std::uint64_t selected);
    std::function<void(size_t, std::uint64_t)> selectionChanged;
    std::function<void(const std::wstring&, const std::wstring&, BoardSmokeTest::Phase)> singleRun;
    const std::wstring& AnalysisPrompt() const { return analysisPrompt_; }
    bool TerminalSelected() const { return tab_ == 0; }
    RECT ContentBounds() const { return terminalFrame_; }
    int Divider() const { return divider_; }
    int DividerGap() const { return D(12); }
    std::function<void()> beginDividerPreview, endDividerPreview;
    std::function<void(int)> updateDividerPreview;
    void Notice(const std::wstring&);
    void Refresh();

private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
#endif
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK StageProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK CaseProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    HWND Child(const wchar_t* type, const wchar_t* text, int id, DWORD style);
    void Layout();
    void Draw(HDC);
    void DrawButton(const DRAWITEMSTRUCT&);
    void DrawStages(const DRAWITEMSTRUCT&);
    void DrawCase(const DRAWITEMSTRUCT&);
    void StageMenu(POINT);
    void RunMenu();
    void EditPrompt(bool readOnly);
    void SelectTab(int tab);
    void FillReport();
    const std::vector<BoardSmokeTest::Result>& DisplayCases() const;
    HWND caseList_ = nullptr;
    std::array<HWND, 3> caseSummary_{};
    void SaveLog();
    static std::wstring FormatLog(const BoardSmokeTest::View&);
    void MoveDivider(int pixels);
    int ConstrainDivider(int pixels) const;
    int D(int value) const { return MulDiv(value, dpi_, 96); }

    HWND window_ = nullptr, repo_ = nullptr, ref_ = nullptr, ai_ = nullptr, serial_ = nullptr, power_ = nullptr;
    HWND title_ = nullptr, repoLabel_ = nullptr, refLabel_ = nullptr, address_ = nullptr, hint_ = nullptr;
    HWND action_ = nullptr, status_ = nullptr, stages_ = nullptr, log_ = nullptr;
    HWND server_ = nullptr;
    ToolbarIcons caseIcons_;
    std::vector<std::pair<size_t, int>> caseRows_;
    size_t expandedCase_ = SIZE_MAX;
    std::array<HWND, 3> tabs_{};
    std::array<HWND, 4> selectors_{};
    std::array<std::vector<Choice>, 4> choices_{};
    HWND cancel_ = nullptr, save_ = nullptr, splitter_ = nullptr;
    RECT configFrame_{}, flowFrame_{}, toolsFrame_{}, terminalFrame_{};
    int splitPermille_ = 500;
    int pendingDivider_ = 0, dividerGrabX_ = 0;
    bool draggingDivider_ = false;
    HBRUSH configBrush_ = nullptr, outputBrush_ = nullptr, editBrush_ = nullptr, dividerBrush_ = nullptr;
    BoardSmokeTest* test_ = nullptr;
    Start start_;
    std::function<void()> changed_;
    UiFieldStyle fields_{&dark_, nullptr, 96};
    HFONT font_ = nullptr, terminalFont_ = nullptr;
    bool dark_ = false;
    bool showingExamples_ = false;
    BoardSmokeTest::Control previousControl_ = BoardSmokeTest::Control::Running;
    int dpi_ = 96, divider_ = 0, tab_ = 0;
    int stageScroll_ = 0;
    int selectedStage_ = 0;
    size_t visiblePhase_ = SIZE_MAX;
    std::wstring blocker_, notice_;
    std::wstring analysisPrompt_ = BoardSmokeTest::DefaultAnalysisPrompt();
    BoardSmokeTest::View view_;
};

} // namespace serialctl

#pragma once
#include "BoardSmokeTest.h"
#include "UiStyle.h"

namespace serialctl {

class BoardSmokePane {
public:
    using Start = std::function<void(const std::wstring&, const std::wstring&)>;
    ~BoardSmokePane();
    bool Create(HWND parent, BoardSmokeTest& test, Start start);
    HWND Handle() const { return window_; }
    void Theme(bool dark, int dpi, HFONT font, HFONT terminalFont);
    void Targets(const std::wstring& ai, const std::wstring& serial, const std::wstring& power,
                 const std::wstring& address, bool ready);
    void Notice(const std::wstring&);
    void Refresh();

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    HWND Child(const wchar_t* type, const wchar_t* text, int id, DWORD style);
    void Layout();
    void Draw(HDC);
    void DrawButton(const DRAWITEMSTRUCT&);
    void ShowReport(bool show);
    void FillReport(const BoardSmokeTest::View&);
    int D(int value) const { return MulDiv(value, dpi_, 96); }

    HWND window_ = nullptr, repo_ = nullptr, ref_ = nullptr, ai_ = nullptr, serial_ = nullptr, power_ = nullptr;
    HWND title_ = nullptr, repoLabel_ = nullptr, refLabel_ = nullptr, address_ = nullptr, hint_ = nullptr;
    HWND action_ = nullptr, logTab_ = nullptr, reportTab_ = nullptr, status_ = nullptr, log_ = nullptr, report_ = nullptr;
    HBRUSH configBrush_ = nullptr, outputBrush_ = nullptr;
    BoardSmokeTest* test_ = nullptr;
    Start start_;
    UiFieldStyle fields_{&dark_, nullptr, 96};
    HFONT font_ = nullptr, terminalFont_ = nullptr;
    bool dark_ = false, ready_ = false, showingReport_ = false, finished_ = false, wasRunning_ = false;
    int dpi_ = 96, divider_ = 0;
    std::uint64_t revision_ = 0;
};

} // namespace serialctl

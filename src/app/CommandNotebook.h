#pragma once
#include "CommandDocument.h"
#include <functional>
#include <richedit.h>
#include <windows.h>
namespace serialctl {
class CommandNotebook {
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
#endif
  public:
    ~CommandNotebook();
    bool Create(HWND parent, int id);
    HWND Handle() const {
        return window_;
    }
    HWND Editor() const {
        return editor_;
    }
    void Style(bool dark, int dpi, HFONT ui, HFONT mono);
    void SetText(const std::wstring &text, bool dirty = false);
    const std::wstring &Text() const {
        return text_;
    }
    void SetName(std::wstring name) {
        name_ = std::move(name);
        InvalidateRect(window_, nullptr, FALSE);
    }
    bool Dirty() const {
        return dirty_;
    }
    void Saved() {
        dirty_ = false;
        SendMessageW(editor_, EM_SETMODIFY, FALSE, 0);
        InvalidateRect(window_, nullptr, FALSE);
    }
    void State(bool writable, bool running);
    void Selection(LONG a, LONG b);
    void SelectLine(size_t line);
    std::vector<std::wstring> SelectedCommands() const;
    void SetDoubleClick(bool value) {
        doubleClick_ = value;
    }
    bool DoubleClick() const {
        return doubleClick_;
    }
    bool Repeat() const { return repeat_; }
    unsigned Interval() const {
        return interval_;
    }
    void SetInterval(unsigned v) {
        interval_ = std::clamp(v, 1u, 60000u);
    }
    void SetDeferLayout(bool defer);
    std::function<void(int)> action; // run=1, save=2, import=3, export=4
    std::function<void(size_t)> runLine;
    std::function<void(const std::wstring &)> drop;
    std::function<void()> changed, optionsChanged, openFile;

  private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK ButtonProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK EditProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    LRESULT Message(UINT, WPARAM, LPARAM);
    std::pair<size_t, size_t> SelectedRows() const;
    size_t NativeRow(LONG position) const;
    void Layout();
    void Paint(HDC);
    void ApplyTextColor();
    void Refresh(bool edit = false);
    void SelectionInk(HDC);
    void Scroll(int x, int y);
    void Wheel(WPARAM wParam);
    void Menu();
    int D(int v) const {
        return MulDiv(v, dpi_, 96);
    }
    HWND window_ = nullptr, editor_ = nullptr, buttons_[4]{}, more_ = nullptr, tooltip_ = nullptr;
    HFONT ui_ = nullptr, mono_ = nullptr;
    HBRUSH surfaceBrush_ = nullptr;
    bool dark_ = false, dirty_ = false, loading_ = false, writable_ = false, running_ = false, doubleClick_ = true;
    bool repeat_ = false; // Deliberately off for each application launch.
    bool deferLayout_ = false;
    int dpi_ = 96, rowHeight_ = 20, top_ = 80, bottom_ = 0, gutter_ = 48, scrollAxis_ = 0, scrollGrab_ = 0;
    int armedLine_ = -1;
    int contentWidth_ = 0;
    int wheelRemainder_ = 0;
    int lastLayoutWidth_ = -1, lastLayoutHeight_ = -1, lastLayoutDpi_ = 0, lastLayoutGutter_ = -1;
    unsigned interval_ = 500;
    CHARRANGE selection_{0, 0};
    std::wstring text_, name_ = L"命令笔记.txt";
    std::vector<CommandLine> lines_{{0, 0, 0}};
    std::vector<size_t> remarkColumns_{std::wstring_view::npos};
    RECT vertical_{}, horizontal_{}, fileBounds_{};
};
} // namespace serialctl

#pragma once
#include "TerminalViewportController.h"
#include "TerminalDecoder.h"
#include "TerminalSearch.h"
#include "PaintBuffer.h"
#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
namespace serialctl {
class PerformanceMetrics;
class TerminalViewport {
public:
    TerminalViewport();
    ~TerminalViewport();
    TerminalViewport(const TerminalViewport&) = delete;
    TerminalViewport& operator=(const TerminalViewport&) = delete;
    struct State : TerminalViewportController::State { TerminalDecoder decoder; };
    struct Options {
        bool dark = false, timestamps = false, liveMonitor = false, measure = false;
        int mode = -1;
        HFONT font = nullptr, smallFont = nullptr;
        PerformanceMetrics* performance = nullptr;
        std::wstring_view emptyHint{};
        bool christmas = false;
    };
    auto& Metrics() { return controller_.Metrics(); }
    const auto& Metrics() const { return controller_.Metrics(); }
    auto& Input() { return controller_.Input(); }
    const auto& Input() const { return controller_.Input(); }
    void Clear();
    // UI-thread lifecycle boundary (including a view switch with no intervening paint).
    void InvalidateRenderFrames();
    void Scroll(State& state, int lines) { controller_.Scroll(state, lines); }
    void ScrollHorizontal(State& state, int columns) { controller_.ScrollHorizontal(state, columns); }
    void ToBottom(State& state) { controller_.ToBottom(state); }
    void Select(size_t line, int column, bool extend) { controller_.Select(line, column, extend); }
    void ClearSelection() { controller_.ClearSelection(); DismissRegisterPreview(); }
    std::wstring SelectionText(const State& state, bool all) const { return controller_.SelectionText(state, all); }
    void ShowRegisterPreview(HWND, std::wstring_view selection);
    void DismissRegisterPreview(HWND window = nullptr);
    void SetSearchHighlights(const State* owner, std::shared_ptr<const std::vector<TerminalSearchMatch>> matches, int currentIndex, std::uint64_t revision);
    void ClearSearchHighlights();
    void Resize(State& state, bool wrap, bool active, int previousRows) { controller_.Resize(state, wrap, active, previousRows); }
    bool PointToCell(HWND, const State&, POINT, const Options&, size_t&, int&) const;
    void Measure(HWND, HFONT, bool timestamps);
    void Paint(HDC, HWND, State*, const Options&);
    enum class PointerResult { Unhandled, Handled, CopySelection };
    PointerResult Pointer(HWND, UINT, LPARAM, State*, const Options&);
private:
    struct FrameKey {
        const State* state = nullptr;
        HWND window = nullptr;
        std::uint64_t revision = 0, bufferGeneration = 0, screenGeneration = 0;
        int width = 0, height = 0, scroll = 0, horizontal = 0;
        TerminalViewportController::Grid grid;
        size_t anchorLine = 0, focusLine = 0;
        int anchorColumn = 0, focusColumn = 0;
        bool selection = false, newOutput = false, focused = false;
        bool dark = false, timestamps = false, liveMonitor = false, christmas = false;
        int mode = -1;
        HFONT font = nullptr, smallFont = nullptr;
        std::wstring draft;
        std::wstring emptyHint;
        size_t draftCursor = 0;
        std::uint64_t searchRevision = 0;
        bool CompatibleWith(const FrameKey&) const;
        bool operator==(const FrameKey& other) const {
            return revision == other.revision && CompatibleWith(other);
        }
    };
    std::optional<FrameKey> displayed_;
    std::vector<std::uint32_t> transferPixels_;
    struct RegisterPreview {
        std::uint32_t value;
        std::wstring selection;
    };
    std::optional<RegisterPreview> registerPreview_;
    RECT registerCardBounds_{};
    std::array<RECT, 32> registerBitBounds_{};
    const State* searchOwner_ = nullptr;
    std::shared_ptr<const std::vector<TerminalSearchMatch>> searchMatches_;
    int searchCurrentIndex_ = -1;
    std::uint64_t searchRevision_ = 0;
    TerminalViewportController controller_;
    PaintBuffer paintBuffer_;
    struct AsyncRasterizer;
    std::unique_ptr<AsyncRasterizer> rasterizer_;
    std::uint64_t paintSample_ = 0;
};
} // namespace serialctl

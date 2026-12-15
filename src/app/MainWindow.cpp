#include <future>
#include <chrono>
#include "TerminalDecoder.h"
#include "MainWindow.h"
#include "OperationAuditLogger.h"
#include "SerialShortcut.h"
#include "../power/RemotePowerProtocol.h"
#include "TerminalViewportGeometry.h"
#include "UiDialogViewport.h"
#include "UiChristmasArt.h"
#include "UiPasswordPrompt.h"
#include "SshCredentials.h"
#include "UiPopupMenu.h"
#include "RemoteWorkspaceSnapshot.h"
#include "PlatformConnection.h"
#include <ctime>

#include "CmdConnection.h"
#include "ChildProcess.h"
#include "PasswordPipe.h"
#include "PlinkConnection.h"
#include "PuttyHostKey.h"
#include "QueuedConnection.h"
#include "SerialConnection.h"
#include "SharedSerialConnection.h"
#include "TcpConnection.h"
#include "UpdateClient.h"
#include "UpdateInstaller.h"
#include "Win32Helpers.h"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <windowsx.h>
#include <ws2tcpip.h>
#include <psapi.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <new>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace serialctl {

namespace {

constexpr wchar_t WindowClassName[] = L"SerialCtlWin7NativeWindowV3";
constexpr UINT MessageData = WM_APP + 1;
constexpr UINT MessageStatus = WM_APP + 2;
constexpr UINT MessageSftp = WM_APP + 3;
constexpr UINT MessageSftpProgress = WM_APP + 4;
constexpr UINT MessageConnection = WM_APP + 5;
constexpr UINT MessageDiscovery = WM_APP + 7;
constexpr UINT MessagePowerTarget = WM_APP + 199;
constexpr UINT MessageApi = WM_APP + 8;
constexpr UINT MessageUpdate = WM_APP + 20;
constexpr int UpdateRestartWidth96 = 144;
constexpr wchar_t UpdateBusyMessage[] = L"更新已就绪；请结束当前连接或任务并保存更改，然后再次点击 Update Restart。";
constexpr UINT MessageLogExport = WM_APP + 21;
constexpr UINT MessageSessionCleanup = WM_APP + 25;
constexpr UINT MessageMcpDispatch = WM_APP + 26;
constexpr UINT MessageTerminalParse = WM_APP + 27;
constexpr UINT MessageTerminalSearchReady = WM_APP + 28;
constexpr UINT MessageTransferLayout = WM_APP + 29;
constexpr std::uint64_t kAiExecSessionId = 0x7FFFFFFFFFFFFFFEULL;

struct McpDispatchContext {
    std::string method;
    Json params;
    std::promise<Json> response;
    std::atomic<int> state{0}; // pending, executing, canceled
};

void DiscardUpdate(update::UpdateResult& result) {
    if (!result.stagingDirectory.empty()) {
        std::error_code ignored;
        std::filesystem::remove_all(result.stagingDirectory, ignored);
        result.stagingDirectory.clear();
    }
}

constexpr UINT_PTR DiscoveryTimerId = 4003;
constexpr UINT_PTR StatusTimerId = 4001;
constexpr UINT_PTR CommandTimerId = 4002;
constexpr UINT_PTR SideAnimationTimerId = 4003;
constexpr UINT_PTR LogExportTimerId = 4004;
constexpr UINT_PTR CommandDragTimerId = 4005;
constexpr UINT_PTR BootPulseTimerId = 4006;
constexpr UINT_PTR LeftAnimationTimerId = 4011;
constexpr UINT_PTR ReceivePumpTimerId = 4007;
constexpr UINT_PTR SerialScanTimerId = 4008;
constexpr UINT_PTR ShutdownTimerId = 4009;
constexpr UINT_PTR PendingConnectionTimerId = 4010;
constexpr UINT_PTR ClipboardNoticeTimerId = 4012;
constexpr UINT_PTR SettingsWriteTimerId = 4013;
constexpr UINT_PTR SessionCleanupTimerId = 4014;
constexpr UINT_PTR TerminalPaintTimerId = 4015;
constexpr UINT_PTR PowerTestIdleTimerId = 4016;
constexpr UINT_PTR TerminalSearchRefreshTimerId = 4017;
constexpr UINT_PTR SftpProgressTimerId = 4018;
constexpr UINT_PTR SharedTransferTimerId = 4019;
constexpr UINT_PTR ReconnectAllTimerId = 4020;
constexpr UINT_PTR BoardCardActionsTimerId = 4021;
constexpr ULONGLONG PowerTestIdleTimeoutMs = 30ULL * 60ULL * 1000ULL;
constexpr int IdCommandDragGhost = 9020;
constexpr std::uint32_t DefaultCommandIntervalMs = 500;
constexpr auto MaximumCommandIntervalMs = CommandMacroController::MaximumIntervalMs;
constexpr auto MaximumCommandSteps = CommandMacroController::MaximumSteps;

enum ControlId {
    IdSsh = 100,
    IdSerial,
    IdTelnet,
    IdTheme = 104,
    IdDisconnect,
    IdConnectionList,
    IdTerminal,
    IdInput,
    IdSend,
    IdLineEnding,
    IdStatus,
    IdCommandList,
    IdImport,
    IdExport,
    IdAddCommand,
    IdDeleteCommand,
    IdCommandTab,
    IdSftpTab,
    IdSftpPath,
    IdSftpList,
    IdSftpUp,
    IdSftpRefresh,
    IdSftpUpload,
    IdSftpDownload,
    IdRightPanelToggle,
    IdSftpNameHeader,
    IdSftpSizeHeader,
    IdSftpModifiedHeader,
    IdSftpTransferToggle,
    IdSftpTransferList,
    IdSftpClearTransfers,
    IdSaveCommands,
    IdCmd = 300,
    IdPower,
    IdSettings = 303,
    IdAi,
    IdSendSelectionToAi,
    IdAiWrap,
    IdPowerMonitorTarget,
    IdConnectionHeader = 309,
    IdXferTab = 310,
    IdReconnect = 311,
    IdAiCompileTab = 320,
    IdAiTerminalTab = 321,
    IdAiChangesTab = 322,
    IdAiExecCombo = 323,
    IdAiExecCopy = 324,
    IdUpdateRestart = 325,
    IdBoardSmoke = 326,
    IdSharedTransferProgress = 327,
    IdReconnectAll = 328
};

bool IsToolbarButton(int id) {
    return (id >= IdSsh && id <= IdTelnet) || id == IdCmd || id == IdPower ||
        id == IdAi || id == IdBoardSmoke || id == IdSettings;
}

enum TerminalMenuId {
    IdMenuLocalEcho = 2001,
    IdMenuTimestamp,
    IdMenuSaveLog,
    IdMenuClear,
    IdMenuCopy,
    IdMenuSelectAll,
    IdMenuPaste,
    IdMenuEncodingUtf8 = 2201,
    IdMenuEncodingGbk,
    IdMenuEncodingGb2312,
    IdMenuRawTrace,
    IdMenuEncodingCmdAuto,
    IdMenuNetworkDiagnostics,
    IdMenuCancelLogExport,
    IdMenuContinuousLog,
    IdMenuOpenLastManualLog
};

enum LineEndingMenuId {
    IdMenuEndingCr = 2101,
    IdMenuEndingLf,
    IdMenuEndingCrLf,
    IdMenuEndingNone
};

enum SettingsControlId {
    IdSettingsEcho = 2501,
    IdSettingsTimestamp,
    IdSettingsRawTrace,
    IdSettingsEncoding,
    IdSettingsEnding,
    IdSettingsExportNote,
    IdSettingsTest,
    IdSettingsTestNote,
    IdShortcutMode = 2521,
    IdShortcutReset = 2522,
    IdSettingsAuditAutoDelete = 2523,
    IdSettingsAuditExport = 2524,
    IdSettingsAuditClear = 2525,
    IdSettingsTabGeneral = 2530, IdSettingsTabKeys, IdSettingsTabMcp,
    IdShortcutNote = 2560, IdShortcutEdit = 2570, IdShortcutRecord = 2600
};

enum SftpMenuId {
    IdMenuSftpDownload = 2301,
    IdMenuSftpUpload,
    IdMenuSftpCreateDirectory,
    IdMenuSftpRename,
    IdMenuSftpDelete,
    IdMenuSftpRefresh,
    IdMenuSftpCopyPath,
    IdMenuSftpEnterDirectory,
    IdMenuSftpChangeMode,
    IdMenuSftpPath,
    IdMenuSftpFollow,
    IdMenuSftpPwd,
    IdMenuSftpHook
};

enum SftpTransferMenuId {
    IdMenuTransferCancel = 2401,
    IdMenuTransferRetry,
    IdMenuTransferClearFinished
};



void ScaleUiMetrics(HWND window) {
    HDC dc=GetDC(window); int dpi=GetDeviceCaps(dc,LOGPIXELSX); ReleaseDC(window,dc);
    if (Ui::Dpi != 96) return;
    Ui::Dpi=dpi;
    Ui::Radius=Ui::Scale(Ui::Radius);
    Ui::CardRadius=Ui::Scale(Ui::CardRadius);
    Ui::InnerRadius=Ui::Scale(Ui::InnerRadius);
    Ui::Space=Ui::Scale(Ui::Space);
    Ui::Gap=Ui::Scale(Ui::Gap);
    Ui::OverlayScrollLaneWidth=Ui::Scale(Ui::OverlayScrollLaneWidth);
    Ui::OverlayScrollThumbWidth=Ui::Scale(Ui::OverlayScrollThumbWidth);
    Ui::TerminalPadding=Ui::Scale(Ui::TerminalPadding);
    Ui::TerminalTimestampWidth=Ui::Scale(Ui::TerminalTimestampWidth);
    Ui::Section=Ui::Scale(Ui::Section);
    Ui::ToolbarHeight=Ui::Scale(Ui::ToolbarHeight);
    Ui::StandardHeight=Ui::Scale(Ui::StandardHeight);
    Ui::CompactHeight=Ui::Scale(Ui::CompactHeight);
    Ui::SegmentHeight=Ui::Scale(Ui::SegmentHeight);
    Ui::SegmentWidth=Ui::Scale(Ui::SegmentWidth);
    Ui::PanelPadding=Ui::Scale(Ui::PanelPadding);
    Ui::IconButtonSize=Ui::Scale(Ui::IconButtonSize);
    Ui::MinLeftWidth=Ui::Scale(Ui::MinLeftWidth);
    Ui::MaxLeftWidth=Ui::Scale(Ui::MaxLeftWidth);
    Ui::MinRightWidth=Ui::Scale(Ui::MinRightWidth);
    Ui::MaxRightWidth=Ui::Scale(Ui::MaxRightWidth);
    Ui::CollapsedRightWidth=Ui::Scale(Ui::CollapsedRightWidth);
    Ui::MinCenterWidth=Ui::Scale(Ui::MinCenterWidth);
    Ui::SftpTableRowHeight=Ui::Scale(Ui::SftpTableRowHeight);
    Ui::SftpTransferRowHeight=Ui::Scale(Ui::SftpTransferRowHeight);
    Ui::SftpTransferDrawerHeight=Ui::Scale(Ui::SftpTransferDrawerHeight);
    Ui::TerminalFontMinimumHeight=Ui::Scale(Ui::TerminalFontMinimumHeight);
    Ui::TerminalFontMaximumHeight=Ui::Scale(Ui::TerminalFontMaximumHeight);
}

struct MainLayoutMetrics {
    int leftWidth;
    int rightWidth;
    int rightLeft;
    int centerLeft;
    int centerRight;
    int contentBottom;
};

bool CompactNavigation(int width, int extraRightWidth) {
    int full = Ui::Gap + Ui::Scale(Ui::NavigationOpticalInset96) * 2;
    for (int item : Ui::ToolbarButtonWidths) full += Ui::Scale(item) + Ui::Space;
    return full - Ui::Space + Ui::IconButtonSize * 2 + Ui::Gap * 3 + extraRightWidth > width;
}

// Parent-window band whose card frames can differ between two animation
// frames. Moved children invalidate their own exposed parent pixels; this only
// covers rounded card edges drawn by PaintWindow. Left animation always keeps
// the left card, right animation the right card; empty means nothing moved.
RECT SidebarAnimationDirtyRect(const MainLayoutMetrics& before, const MainLayoutMetrics& after,
                               int width, int height, bool leftSide) {
    int low = width, high = 0;
    for (const auto edge : {std::make_pair(before.leftWidth, after.leftWidth),
                            std::make_pair(before.centerLeft, after.centerLeft),
                            std::make_pair(before.centerRight, after.centerRight),
                            std::make_pair(before.rightLeft, after.rightLeft)}) {
        if (edge.first == edge.second) continue;
        low = std::min({low, edge.first, edge.second});
        high = std::max({high, edge.first, edge.second});
    }
    if (low > high) return RECT{};
    const int pad = Ui::CardRadius + Ui::Gap + Ui::Scale(2);
    RECT dirty{leftSide ? 0 : std::max(0, low - pad), 0,
               leftSide ? std::min(width, high + pad) : width, height};
    return dirty;
}

RECT NavigationFrame(bool compact, int compactWidth) {
    const int inset = Ui::Scale(Ui::NavigationOpticalInset96);
    const int buttonTop = (Ui::ToolbarHeight - Ui::StandardHeight) / 2;
    int right = Ui::Gap + inset;
    for (int item : Ui::ToolbarButtonWidths) right += (compact ? compactWidth : Ui::Scale(item)) + Ui::Space;
    return {Ui::Gap, buttonTop - inset, right - Ui::Space + inset, buttonTop + Ui::StandardHeight + inset};
}

int MainCardTop() {
    // Match the horizontal card/splitter gaps, measuring from the visible outer capsule.
    const int inset = Ui::Scale(Ui::NavigationOpticalInset96);
    const int buttonTop = (Ui::ToolbarHeight - Ui::StandardHeight) / 2;
    return buttonTop + Ui::StandardHeight + inset + Ui::Gap;
}

MainLayoutMetrics GetMainLayoutMetrics(int width, int height, int preferredRightWidth, bool rightPanelCollapsed,
                                       int animationWidth = -1, bool ai = false, int preferredLeft = -1) {
    const int leftWidth = preferredLeft >= 0 ? preferredLeft : std::max(Ui::MinLeftWidth, std::min(Ui::MaxLeftWidth, width * 18 / 100));
    const int availableRight =
        std::max(Ui::MinRightWidth, width - leftWidth - Ui::Gap * 2 - (ai ? Ui::MinRightWidth : Ui::MinCenterWidth));
    const int rightWidth =
        animationWidth >= 0 ? animationWidth
        : rightPanelCollapsed
            ? Ui::CollapsedRightWidth + Ui::Gap
            : std::max(Ui::MinRightWidth,
                       std::min({ai ? availableRight : width / 2, availableRight, preferredRightWidth}));
    return {leftWidth, rightWidth, width - rightWidth, leftWidth + Ui::Gap,
        width - rightWidth - Ui::Gap, height - Ui::Gap};
}

struct CommandActionRects {
    RECT run{};
    RECT edit{};
};

CommandActionRects GetCommandActionRects(const RECT& card) {
    const int top = card.top + ((card.bottom - card.top) - Ui::IconButtonSize) / 2;
    RECT edit{card.right - Ui::Gap - Ui::IconButtonSize, top, card.right - Ui::Gap, top + Ui::IconButtonSize};
    RECT run{edit.left - Ui::Gap - Ui::IconButtonSize, top, edit.left - Ui::Gap, top + Ui::IconButtonSize};
    return {run, edit};
}

bool PointInRect(const RECT& rect, POINT point) {
    return point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom;
}

struct DiscoveryMessage {
    std::string instance;
    HWND dialog;
    unsigned generation;
    std::uint16_t port = 0;
    std::vector<std::wstring> names;
    std::wstring error;
    bool success = false;
};

struct ApiMessage { std::string method,path; Json body; std::promise<Json> result; std::atomic_int state{0}; };
using ApiRequestMessage = std::shared_ptr<ApiMessage>;

struct ConnectionMessage {
    std::uint64_t sessionId = 0;
    bool success = false;
    std::wstring error;
};

struct StatusMessage {
    std::uint64_t sessionId = 0;
    std::wstring text;
    bool isError = false;
};

struct DataMessage {
    std::uint64_t sessionId = 0;
    Bytes data;
};

using SftpMessageKind = SftpController::Kind;

struct Palette {
    COLORREF window;
    COLORREF panel;
    COLORREF panelAlt;
    COLORREF terminal;
    COLORREF border;
    COLORREF text;
    COLORREF muted;
    COLORREF accent;
    COLORREF accentSoft;
    COLORREF danger;
};

Palette Colors(bool dark) {
    const auto colors = UiTheme(dark);
    return {colors.window, colors.surface, colors.raised, colors.field,
        colors.border, colors.text, colors.muted, colors.accent, colors.accentSoft, colors.danger};
}

std::wstring CurrentTerminalTimestamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t value[24]{};
    swprintf_s(value, L"%02u:%02u:%02u.%03u",
        now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    return value;
}


void DrawRoundedBox(HDC dc, const RECT& rect, int radius, COLORREF fill, COLORREF border) {
    UiBox(dc, rect, fill, border, radius);
}



void ApplyDarkTitleBar(HWND window, bool dark) {
    // Keep the optional module and its entry point for the process lifetime.
    // Win7 may reject newer attributes; continue to tolerate those failures.
    static const HMODULE module = LoadLibraryW(L"dwmapi.dll");
    if (!module) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static const auto setAttribute =
        reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(module, "DwmSetWindowAttribute"));
    if (setAttribute) {
        const BOOL enabled = dark ? TRUE : FALSE;
        if (FAILED(setAttribute(window, 20, &enabled, sizeof(enabled))))
            setAttribute(window, 19, &enabled, sizeof(enabled));
        const COLORREF caption = dark ? RGB(24, 28, 33) : RGB(255, 255, 255);
        const COLORREF captionText = dark ? RGB(236, 240, 244) : RGB(28, 35, 43);
        const COLORREF border = dark ? RGB(54, 61, 70) : RGB(217, 224, 231);
        setAttribute(window, 35, &caption, sizeof(caption));
        setAttribute(window, 36, &captionText, sizeof(captionText));
        setAttribute(window, 34, &border, sizeof(border));
    }
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void CenterOnOwner(HWND window, HWND owner) {
    RECT ownerRect{};
    RECT windowRect{};
    if (!owner || !GetWindowRect(owner, &ownerRect) || !GetWindowRect(window, &windowRect)) return;
    const int width = windowRect.right - windowRect.left;
    const int height = windowRect.bottom - windowRect.top;
    int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
    int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitorInfo)) {
        const int workLeft = static_cast<int>(monitorInfo.rcWork.left);
        const int workTop = static_cast<int>(monitorInfo.rcWork.top);
        const int workRight = static_cast<int>(monitorInfo.rcWork.right);
        const int workBottom = static_cast<int>(monitorInfo.rcWork.bottom);
        x = std::max(workLeft, std::min(x, workRight - width));
        y = std::max(workTop, std::min(y, workBottom - height));
    }
    SetWindowPos(window, nullptr, x, y, width, height, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
}

void DrawChevronDown(HDC dc, const RECT& rect, COLORREF color) {
    const int size = Ui::Scale(16);
    const int x = (rect.left + rect.right - size) / 2, y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, color, UiGlyph::ChevronDown);
}

void DrawChevronHorizontal(HDC dc, const RECT& rect, COLORREF color, bool right) {
    const int size = Ui::Scale(16), x = (rect.left + rect.right - size) / 2, y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, color, right ? UiGlyph::ChevronRight : UiGlyph::ChevronLeft);
}

void DrawSortChevron(HDC dc, const RECT& rect, COLORREF color, bool ascending) {
    const int size = Ui::Scale(12), y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {rect.right - Ui::Scale(20), y, rect.right - Ui::Scale(20) + size, y + size}, color,
                ascending ? UiGlyph::ChevronUp : UiGlyph::ChevronDown);
}

void DrawSftpEntryIcon(HDC dc, const RECT& rect, COLORREF color, bool directory, bool symlink) {
    const int size = Ui::Scale(18), x = (rect.left + rect.right - size) / 2, y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, color,
                symlink     ? UiGlyph::Link
                : directory ? UiGlyph::Folder
                            : UiGlyph::Document);
}

void DrawPlusIcon(HDC dc, const RECT& rect, COLORREF color) {
    const int size = Ui::Scale(16);
    const int x = (rect.left + rect.right - size) / 2, y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, color, UiGlyph::Plus);
}

void DrawEditIcon(HDC dc, const RECT& rect, COLORREF color) {
    const int size = Ui::Scale(16);
    const int x = (rect.left + rect.right - size) / 2, y = (rect.top + rect.bottom - size) / 2;
    UiDrawGlyph(dc, {x, y, x + size, y + size}, color, UiGlyph::Edit);
}

void DrawStatusDot(HDC dc, const RECT& rect, COLORREF color) {
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush brush(UiColor(color));
    graphics.FillEllipse(&brush, Gdiplus::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
        static_cast<float>(rect.right - rect.left), static_cast<float>(rect.bottom - rect.top)));
}

void DrawCommandProgress(HDC dc, const RECT& rect, size_t completed, size_t total,
    COLORREF trackColor, COLORREF progressColor) {
    RECT ring = rect;
    InflateRect(&ring, -Ui::Scale(2), -Ui::Scale(2));
    const float inset = static_cast<float>(Ui::Scale(1));
    const Gdiplus::RectF bounds(ring.left + inset, ring.top + inset,
        ring.right - ring.left - 2 * inset, ring.bottom - ring.top - 2 * inset);
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen track(UiColor(trackColor), 1.0f);
    graphics.DrawEllipse(&track, bounds);
    if (total > 0 && completed > 0) {
        Gdiplus::Pen progress(UiColor(progressColor), static_cast<float>(Ui::Scale(2)));
        progress.SetStartCap(Gdiplus::LineCapRound);
        progress.SetEndCap(Gdiplus::LineCapRound);
        graphics.DrawArc(&progress, bounds, -90.0f,
            360.0f * static_cast<float>(std::min(1.0, static_cast<double>(completed) / total)));
    }
}

void DrawTextSimple(HDC dc, const std::wstring& text, RECT rect, COLORREF color, HFONT font, UINT format) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    HFONT oldFont = reinterpret_cast<HFONT>(SelectObject(dc, font));
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format);
    SelectObject(dc, oldFont);
}

std::wstring Trim(std::wstring text) {
    while (!text.empty() && iswspace(text.front())) text.erase(text.begin());
    while (!text.empty() && iswspace(text.back())) text.pop_back();
    return text;
}

DWORD ParsePositive(const std::wstring& text, DWORD fallback = 0) {
    wchar_t* end = nullptr;
    const unsigned long value = wcstoul(text.c_str(), &end, 10);
    return end && *end == L'\0' && value > 0 ? static_cast<DWORD>(value) : fallback;
}

void AddComboItems(HWND combo, std::initializer_list<const wchar_t*> items, int selection) {
    for (const wchar_t* item : items) {
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    }
    SendMessageW(combo, CB_SETCURSEL, selection, 0);
}

int CALLBACK FindUiFont(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

const wchar_t* UiFontFamily() {
    HDC dc = GetDC(nullptr);
    const wchar_t* selected = L"Segoe UI";
    for (const wchar_t* candidate : {L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimSun"}) {
        LOGFONTW query{};
        query.lfCharSet = DEFAULT_CHARSET;
        lstrcpynW(query.lfFaceName, candidate, LF_FACESIZE);
        bool found = false;
        EnumFontFamiliesExW(dc, &query, FindUiFont, reinterpret_cast<LPARAM>(&found), 0);
        if (found) { selected = candidate; break; }
    }
    ReleaseDC(nullptr, dc);
    return selected;
}

int DialogLabelHeight(HWND control) {
    HDC dc = GetDC(control);
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    HGDIOBJ previous = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
    const int length = GetWindowTextW(control, &text[0], static_cast<int>(text.size()));
    SIZE extent{};
    if (length) GetTextExtentPoint32W(dc, text.c_str(), length, &extent);
    SelectObject(dc, previous);
    ReleaseDC(control, dc);
    return std::max(static_cast<int>(metrics.tmHeight), static_cast<int>(extent.cy));
}

void FitDialogLabels(HWND dialog, bool visibleOnly = true) {
    for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        // WM_INITDIALOG runs before its parent is visible. IsWindowVisible
        // would therefore exclude every child; inspect its own style instead.
        if (visibleOnly && !(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        wchar_t name[32]{};
        GetClassNameW(child, name, static_cast<int>(std::size(name)));
        if (_wcsicmp(name, L"Static") != 0 || GetDlgCtrlID(child) == 0) continue;
        RECT rect{};
        GetWindowRect(child, &rect);
        MapWindowPoints(HWND_DESKTOP, dialog, reinterpret_cast<POINT*>(&rect), 2);
        const int currentHeight = static_cast<int>(rect.bottom - rect.top);
        const int height = std::max(currentHeight, DialogLabelHeight(child));
        if (height > currentHeight) {
            SetWindowPos(child, nullptr, rect.left, rect.top, rect.right - rect.left, height,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
}

void MoveDialogItemDlu(HWND dialog, int id, int x, int y, int width, int height) {
    RECT rect{x, y, x + width, y + height};
    MapDialogRect(dialog, &rect);
    HWND control = GetDlgItem(dialog, id);
    if (!control) return;
    const BOOL redraw = IsWindowVisible(dialog);
    HWND frame = reinterpret_cast<HWND>(GetPropW(control, Ui::FieldFrameProperty));
    const int pixelWidth = rect.right - rect.left;
    // Compact single-line fields have a logical height independent of the
    // resource template font's dialog-unit conversion on the current system.
    const int pixelHeight = frame && height <= 14 ? Ui::Scale(28)
                            : frame               ? std::max(Ui::Scale(28), static_cast<int>(rect.bottom - rect.top))
                                                  : static_cast<int>(rect.bottom - rect.top);
    if (frame) {
        MoveWindow(frame, rect.left, rect.top, pixelWidth, pixelHeight, redraw);
        const int horizontalInset = Ui::Space;
        const int verticalInset = Ui::Scale(4);
        MoveWindow(control, rect.left + horizontalInset, rect.top + verticalInset,
            std::max(1, pixelWidth - horizontalInset * 2),
            std::max(1, pixelHeight - verticalInset * 2), redraw);
        SetWindowPos(frame, control, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        MoveWindow(control, rect.left, rect.top, pixelWidth, pixelHeight, redraw);
    }
}

void ShowDialogItem(HWND dialog, int id, bool show) {
    HWND control = GetDlgItem(dialog, id);
    if (!control) return;
    const int command = show ? SW_SHOW : SW_HIDE;
    auto setVisible = [show, command](HWND target) {
        const bool visible = (GetWindowLongPtrW(target, GWL_STYLE) & WS_VISIBLE) != 0;
        if (visible != show) ShowWindow(target, command);
    };
    if (HWND frame = reinterpret_cast<HWND>(GetPropW(control, Ui::FieldFrameProperty))) {
        setVisible(frame);
    }
    setVisible(control);
}

void MatchDialogControlHeight(HWND dialog, int referenceId, int targetId) {
    HWND reference = GetDlgItem(dialog, referenceId);
    if (const auto frame = reinterpret_cast<HWND>(GetPropW(reference, Ui::FieldFrameProperty)))
        reference = frame;
    HWND target = GetDlgItem(dialog, targetId);
    if (!reference || !target) return;
    RECT referenceRect{};
    RECT targetRect{};
    GetWindowRect(reference, &referenceRect);
    GetWindowRect(target, &targetRect);
    MapWindowPoints(HWND_DESKTOP, dialog, reinterpret_cast<POINT*>(&referenceRect), 2);
    MapWindowPoints(HWND_DESKTOP, dialog, reinterpret_cast<POINT*>(&targetRect), 2);
    SetWindowPos(target, nullptr, targetRect.left, referenceRect.top,
        targetRect.right - targetRect.left, referenceRect.bottom - referenceRect.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
}

struct OverlayScrollMetrics {
    RECT lane{};
    RECT track{};
    RECT thumb{};
    int topIndex = 0;
    int pageItems = 1;
    int maxTopIndex = 0;
};

bool GetOverlayScrollMetrics(HWND list, OverlayScrollMetrics& metrics) {
    const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
    if (count <= 0) return false;
    RECT client{};
    GetClientRect(list, &client);
    const int itemHeight = std::max(1, static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0)));
    metrics.pageItems = std::max(1, static_cast<int>(client.bottom - client.top) / itemHeight);
    if (count <= metrics.pageItems) return false;
    metrics.topIndex = std::max(0, static_cast<int>(SendMessageW(list, LB_GETTOPINDEX, 0, 0)));
    metrics.maxTopIndex = std::max(1, count - metrics.pageItems);
    metrics.topIndex = std::min(metrics.topIndex, metrics.maxTopIndex);
    metrics.lane = {std::max(client.left, client.right - Ui::OverlayScrollLaneWidth),
        client.top, client.right, client.bottom};
    const int thumbInsetRight = Ui::Scale(5);
    const int thumbRight = std::max(metrics.lane.left + Ui::OverlayScrollThumbWidth,
        metrics.lane.right - thumbInsetRight);
    const int trackPadY = Ui::Scale(8);
    const int trackTop = std::min(static_cast<int>(client.bottom), static_cast<int>(client.top) + trackPadY);
    const int trackBottom = std::max(trackTop + 1, static_cast<int>(client.bottom) - trackPadY);
    metrics.track = {thumbRight - Ui::OverlayScrollThumbWidth, trackTop, thumbRight, trackBottom};
    const int trackHeight = std::max(1, static_cast<int>(metrics.track.bottom - metrics.track.top));
    const int thumbHeight = std::min(trackHeight,
        std::max(Ui::Scale(24), trackHeight * metrics.pageItems / count));
    const int travel = std::max(0, trackHeight - thumbHeight);
    const int thumbTop = metrics.track.top +
        (travel == 0 ? 0 : travel * metrics.topIndex / metrics.maxTopIndex);
    metrics.thumb = {metrics.track.left, thumbTop, metrics.track.right, thumbTop + thumbHeight};
    return true;
}

void DrawOverlayScrollbar(HWND list, bool darkMode) {
    OverlayScrollMetrics metrics;
    if (!GetOverlayScrollMetrics(list, metrics)) return;

    HDC dc = GetDC(list);
    if (!dc) return;

    wchar_t className[32]{};
    GetClassNameW(list, className, static_cast<int>(std::size(className)));
    const bool comboDropList = _wcsicmp(className, L"ComboLBox") == 0;
    const Palette colors = Colors(darkMode);
    HBRUSH laneBrush = CreateSolidBrush(comboDropList ? colors.terminal : colors.panel);
    FillRect(dc, &metrics.lane, laneBrush);
    DeleteObject(laneBrush);
    UiDrawScrollbarThumb(dc, metrics.thumb, Ui::Dpi, UiTheme(darkMode));
    ReleaseDC(list, dc);
}

void ResizeDialogClientDlu(HWND dialog, int width, int height) {
    RECT rect{0, 0, width, height};
    MapDialogRect(dialog, &rect);
    AdjustWindowRectEx(&rect, static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_STYLE)), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(dialog, GWL_EXSTYLE)));
    SetWindowPos(dialog, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? std::wstring() : path.substr(0, separator);
}

std::wstring LocalFileNameOf(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? path : path.substr(separator + 1);
}

std::wstring JoinLocalPath(const std::wstring& directory, const std::wstring& name) {
    if (directory.empty()) return name;
    if (directory.back() == L'\\' || directory.back() == L'/') return directory + name;
    return directory + L"\\" + name;
}

bool IsExistingDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

UiSettingsWriter::Entry ManualLogPathEntry(const std::wstring& path) {
    // Legacy settings.ini may be ANSI. An ASCII JSON array preserves Unicode
    // on any system code page and prevents INI from stripping JSON quotes.
    auto entry = Json::array({WideToMultiByte(path, CP_UTF8)}).dump(-1, ' ', true);
    return {L"Logs", L"LastManualSavePath", std::wstring(entry.begin(), entry.end())};
}

struct ShellApartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ShellApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

template<class T> struct ShellPtr {
    T* value = nullptr;
    ~ShellPtr() { if (value) value->Release(); }
};

// SetFolder explicitly selects the directory on Win7 even if another common
// dialog has since used a different location. Once shown, do not reopen on cancel.
bool ShowLogSaveInFolder(HWND owner, const std::wstring& folder, const wchar_t* name, std::wstring& destination) {
    ShellApartment apartment;
    if (FAILED(apartment.result)) return false;
    ShellPtr<IFileSaveDialog> dialog;
    ShellPtr<IShellItem> item;
    if (FAILED(CoCreateInstance(__uuidof(FileSaveDialog), nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&dialog.value))) ||
        FAILED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item.value)))) return false;
    const COMDLG_FILTERSPEC filters[] = {{L"日志文件 (*.log)", L"*.log"},
        {L"文本文件 (*.txt)", L"*.txt"}, {L"所有文件 (*.*)", L"*.*"}};
    DWORD options = 0;
    if (FAILED(dialog.value->GetOptions(&options)) || FAILED(dialog.value->SetOptions(
            options | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM)) ||
        FAILED(dialog.value->SetFileTypes(static_cast<UINT>(std::size(filters)), filters)) ||
        FAILED(dialog.value->SetDefaultExtension(L"log")) || FAILED(dialog.value->SetFileName(name)) ||
        FAILED(dialog.value->SetFolder(item.value))) return false;
    if (SUCCEEDED(dialog.value->Show(owner))) {
        ShellPtr<IShellItem> selected;
        PWSTR path = nullptr;
        if (SUCCEEDED(dialog.value->GetResult(&selected.value)) &&
            SUCCEEDED(selected.value->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> ownedPath(path, &CoTaskMemFree);
            destination = path;
        }
    }
    return true;
}

bool ExistingLocalPathsReferToSameFile(
    const std::wstring& left, const std::wstring& right) {
    if (CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL)
        return true;
    HANDLE leftFile = CreateFileW(left.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (leftFile == INVALID_HANDLE_VALUE) return false;
    HANDLE rightFile = CreateFileW(right.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (rightFile == INVALID_HANDLE_VALUE) {
        CloseHandle(leftFile);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION leftInfo{};
    BY_HANDLE_FILE_INFORMATION rightInfo{};
    const bool same = GetFileInformationByHandle(leftFile, &leftInfo) &&
        GetFileInformationByHandle(rightFile, &rightInfo) &&
        leftInfo.dwVolumeSerialNumber == rightInfo.dwVolumeSerialNumber &&
        leftInfo.nFileIndexHigh == rightInfo.nFileIndexHigh &&
        leftInfo.nFileIndexLow == rightInfo.nFileIndexLow;
    CloseHandle(rightFile);
    CloseHandle(leftFile);
    return same;
}

bool IsSafeAutomaticLocalFileName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L".." ||
        name.back() == L'.' || name.back() == L' ') return false;
    for (wchar_t character : name) {
        if (character < 32 || wcschr(L"<>:\"/\\|?*", character)) return false;
    }
    std::wstring base = name.substr(0, name.find(L'.'));
    std::transform(base.begin(), base.end(), base.begin(), [](wchar_t character) {
        return static_cast<wchar_t>(towupper(character));
    });
    if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL") return false;
    if (base.size() == 4 && (base.rfind(L"COM", 0) == 0 || base.rfind(L"LPT", 0) == 0) &&
        base[3] >= L'1' && base[3] <= L'9') return false;
    return true;
}



std::wstring FileSizeText(std::uint64_t size) {
    wchar_t value[32]{};
    if (size >= 1024ULL * 1024ULL * 1024ULL) {
        swprintf_s(value, L"%.1f GB", static_cast<double>(size) / (1024.0 * 1024.0 * 1024.0));
        return value;
    }
    if (size >= 1024ULL * 1024ULL) {
        swprintf_s(value, L"%.1f MB", static_cast<double>(size) / (1024.0 * 1024.0));
        return value;
    }
    if (size >= 1024ULL) {
        swprintf_s(value, L"%.1f KB", static_cast<double>(size) / 1024.0);
        return value;
    }
    return std::to_wstring(size) + L" B";
}

std::wstring QuoteShellArgument(const std::wstring& value) {
    std::wstring quoted = L"'";
    for (wchar_t character : value) {
        if (character == L'\'') quoted += L"'\\''";
        else quoted.push_back(character);
    }
    quoted += L"'";
    return quoted;
}

bool SetClipboardText(HWND owner, const std::wstring& text) {
    if (text.empty() || !OpenClipboard(owner)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool success = false;
    if (memory) {
        void* destination = GlobalLock(memory);
        if (destination) {
            memcpy(destination, text.c_str(), bytes);
            GlobalUnlock(memory);
            success = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            if (!success) GlobalFree(memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
    return success;
}

std::wstring TransferRateText(std::uint64_t bytesPerSecond, std::uint32_t remainingSeconds) {
    if (bytesPerSecond == 0) return {};
    std::wstring value = FileSizeText(bytesPerSecond) + L"/s";
    if (remainingSeconds > 0) {
        const std::uint32_t minutes = remainingSeconds / 60;
        const std::uint32_t seconds = remainingSeconds % 60;
        value += L" · ";
        if (minutes > 0) value += std::to_wstring(minutes) + L" 分 ";
        value += std::to_wstring(seconds) + L" 秒";
    }
    return value;
}
} // namespace

MainWindow::MainWindow()
    : terminalParser_(std::clamp(std::thread::hardware_concurrency(), 2u, 8u)) {
    terminalParser_.SetPublish([this](std::unique_ptr<TerminalParseScheduler::Update> update) {
        if (!update || !update->context) return;
        auto context = update->context;
        if (!TerminalParseScheduler::StageCoalescedUpdate(context, std::move(update))) return;
        const HWND target = receiveWindow_.load(std::memory_order_acquire);
        auto holder = std::make_unique<std::shared_ptr<TerminalParseScheduler::Context>>(context);
        if (!target || closing_.load(std::memory_order_acquire) ||
            !PostMessageW(target, MessageTerminalParse, 0, reinterpret_cast<LPARAM>(holder.get()))) {
            TerminalParseScheduler::TakeCoalescedUpdate(context);
            return;
        }
        holder.release();
    });
}

bool MainWindow::Create(HINSTANCE instance, int showCommand) {
    instance_ = instance;
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = WindowClassName;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    HDC desktop = GetDC(nullptr); int dpi=GetDeviceCaps(desktop,LOGPIXELSX);ReleaseDC(nullptr,desktop);
    int width = std::min(MulDiv(1300,dpi,96),static_cast<int>(work.right-work.left));
    int height = std::min(MulDiv(760,dpi,96),static_cast<int>(work.bottom-work.top));
    window_ = CreateWindowExW(0, WindowClassName, L"SerialCtl", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,width,height,
        nullptr,nullptr,instance,this);
    if (!window_) return false;
    receiveWindow_.store(window_, std::memory_order_release);
    ApplyDarkTitleBar(window_, darkMode_);
    ShowWindow(window_, showCommand);
    UpdateWindow(window_);
    if (UiIsChristmas()) aiPet_.StartChristmasOpening();
    return true;
}

MainWindow::~MainWindow() {
    RequestShutdown();
    if (shutdownThread_.joinable()) {
        shutdownThread_.join();
        shutdownComplete_ = true;
    }
    if (!shutdownComplete_) {
        WaitForShutdown();
        shutdownComplete_ = true;
    }
    EndFrozenSplitterDrag();
    if (window_ && IsWindow(window_)) FinishShutdown();
    else { StopStartupUpdate(); StopLogExport(); }
}

void MainWindow::RequestShutdown() {
    if (closing_.exchange(true)) return;
    boardSmokeTest_.Cancel();
    // Prevent a producer that passed its initial closing check from posting to
    // an HWND after destruction.  Closing the dispatcher also wakes no new
    // work and releases queued buffers before transport joins begin.
    receiveWindow_.store(nullptr, std::memory_order_release);
    receiveDispatcher_.Close();
    // Signal every independent worker before waiting for any one of them.
    discoveryCancel_ = true;
    discoveryDialog_ = nullptr;
    ++discoveryGeneration_;
    updateCancel_ = true;
    connectionCancel_ = true;
    if (pendingSession_ && pendingSession_->connection) pendingSession_->connection->CancelStart();
    for (const auto& session : sessions_)
        if (session->mode == 1 && session->connection) session->connection->RequestStop();
    if (pendingSession_ && pendingSession_->boot) pendingSession_->boot->Cancel();
    for (const auto &session : sessions_) if (session->boot) session->boot->Cancel();
    StopCommandSequence(CommandSequenceEnd::Silent);
    if (localWorkspace_) localWorkspace_->CancelAllExecs();
    if (aiExecParser_) terminalParser_.Cancel(aiExecParser_);
    for (auto& card : aiCards_) {
        if (!card) continue;
        if (card->localWorkspace) card->localWorkspace->CancelAllExecs();
        if (card->pane) card->pane->BeginShutdown();
        if (card->loopbackMcpServer) {
            card->loopbackMcpServer->Stop();
            card->loopbackMcpServer.reset();
        }
        card->loopbackMcpDispatcher.reset();
    }
    powerPane_.BeginShutdown();
    powerService_.RequestShutdown();
    StopEmbeddedMcpServer();
    mcpStopping_.store(true);
    StopMcpIpc();
    apiServer_.RequestStop();
    sftp_.ClearCallbacks();
    sftp_.CancelIo();
    xfer_.Cancel();
    if (logExportJob_) logExportJob_->cancel.store(true);
    if (logExportThread_.joinable())
        CancelSynchronousIo(reinterpret_cast<HANDLE>(logExportThread_.native_handle()));
    if (window_) {
        for (const auto timer : {ReceivePumpTimerId, BootPulseTimerId, LeftAnimationTimerId, LogExportTimerId,
                                  CommandTimerId, PendingConnectionTimerId, SessionCleanupTimerId, TerminalPaintTimerId,
                                  TerminalSearchRefreshTimerId}) KillTimer(window_, timer);
        terminalSearchWorker_.Stop();
    }
    aiPet_.Shutdown();
}

void MainWindow::WaitForShutdown() {
    // MainWindow, its session models and HWND stay alive until this returns.
    // No worker retains a reference to a UI state that can be destroyed early.
    if (tftpServer_) tftpServer_->Stop();
    connectionCleanup_.Drain();
    for (const auto &session : sessions_) {
        if (session->serialCleanup) session->serialCleanup->Drain();
        if (session->connection) session->connection->Stop();
    }
    apiServer_.Stop(); // Serial Stop cancels any in-flight remote transfer write first.
    boardSmokeTest_.Join();
    xfer_.Shutdown();
    if (connectionThread_.joinable()) connectionThread_.join();
    if (pendingSession_) {
        if (pendingSession_->connection) pendingSession_->connection->Stop();
    }
    terminalParser_.Stop();
    for (const auto &session : sessions_)
        if (session->logger) session->logger->Stop();
    if (pendingSession_ && pendingSession_->logger) pendingSession_->logger->Stop();
    sftp_.Join();
    for (auto& card : aiCards_) {
        if (!card) continue;
        if (card->pane) card->pane->WaitForShutdown();
        if (card->localWorkspace) {
            card->localWorkspace->CancelAllExecs();
            card->localWorkspace.reset();
        }
    }
    if (localWorkspace_) {
        localWorkspace_->CancelAllExecs();
        localWorkspace_.reset();
    }
    aiRemoteFsWorker_.Drain();
    powerService_.Shutdown();
    powerPane_.WaitForBackground();
    if (updateThread_.joinable()) updateThread_.join();
    if (discoveryThread_.joinable()) discoveryThread_.join();
    if (serialPortScanThread_.joinable()) serialPortScanThread_.join();
    JoinLogExport();
    connectionCleanup_.Drain();
    // The closing window does not consume export completion messages. A
    // worker that already replaced the destination still counts as a save.
    if (logExportJob_ && logExportJob_->SavedManualSessionLog() && !uiSettingsPath_.empty()) {
        uiSettingsWriter_.Stop(UiSettingsWriter::Snapshot{
            uiSettingsPath_, {ManualLogPathEntry(logExportJob_->destination)}});
    } else {
        uiSettingsWriter_.Stop();
    }
}

void MainWindow::FinishShutdown() {
    if (shutdownThread_.joinable()) {
        if (WaitForSingleObject(reinterpret_cast<HANDLE>(shutdownThread_.native_handle()), 0) == WAIT_TIMEOUT)
            return;
        shutdownThread_.join();
    }
    shutdownComplete_ = true;
    KillTimer(window_, ShutdownTimerId);
    DrainShutdownMessages();
    DestroyWindow(window_);
}

void MainWindow::DrainShutdownMessages() {
    StopStartupUpdate();
    StopLogExport();
    MSG pending{};
    while (PeekMessageW(&pending, window_, MessageApi, MessageApi, PM_REMOVE)) delete reinterpret_cast<ApiRequestMessage*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageDiscovery, MessageDiscovery, PM_REMOVE)) delete reinterpret_cast<DiscoveryMessage*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageConnection, MessageConnection, PM_REMOVE)) delete reinterpret_cast<ConnectionMessage*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageData, MessageData, PM_REMOVE)) delete reinterpret_cast<DataMessage*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageStatus, MessageStatus, PM_REMOVE)) delete reinterpret_cast<StatusMessage*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageTerminalParse, MessageTerminalParse, PM_REMOVE))
        delete reinterpret_cast<std::shared_ptr<TerminalParseScheduler::Context>*>(pending.lParam);
    while (PeekMessageW(&pending, window_, MessageMcpDispatch, MessageMcpDispatch, PM_REMOVE)) {
        std::unique_ptr<std::shared_ptr<McpDispatchContext>> holder(
            reinterpret_cast<std::shared_ptr<McpDispatchContext>*>(pending.lParam));
        if (holder && *holder) {
            int expected = 0;
            if ((*holder)->state.compare_exchange_strong(expected, 1))
                (*holder)->response.set_value(Json{{"error", "Application shutting down"}});
        }
    }
    while (PeekMessageW(&pending, window_, MessageSftp, MessageSftp, PM_REMOVE)) {}
    while (PeekMessageW(&pending, window_, MessageSftpProgress, MessageSftpProgress, PM_REMOVE)) {}
}

void MainWindow::StartStartupUpdate() {
#ifdef SERIALCTL_AI_TESTING
    if (!fixtureConfigDirectory_.empty()) return;
#endif
    if (updateThread_.joinable() || readyUpdate_ || closing_.load()) return;
    std::vector<wchar_t> path(32768);
    const DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!size || size >= path.size()) return;
    const std::filesystem::path executable(std::wstring(path.data(), size));
    updateCancel_.store(false);
    try {
        updateThread_ = std::thread([this, executable] {
            auto result = std::make_unique<update::UpdateResult>([&] {
#ifndef SERIALCTL_UPDATE_TESTING
                auto hasEnv = [](const wchar_t* name) {
                    wchar_t buf[32]{};
                    return GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf))) > 0;
                };
                if (!hasEnv(L"SERIALCTL_NO_UPDATE_JITTER") && !hasEnv(L"CI") &&
                    !hasEnv(L"GITHUB_ACTIONS") && !hasEnv(L"SERIALCTL_EVIDENCE_DIR")) {
                    const std::uint64_t seed = GetTickCount64() ^ (static_cast<std::uint64_t>(GetCurrentProcessId()) * 0x9e3779b97f4a7c15ULL);
                    const std::uint64_t jitterMs = seed % 15001ULL;
                    const ULONGLONG wakeAt = GetTickCount64() + jitterMs;
                    while (!updateCancel_.load() && GetTickCount64() < wakeAt)
                        Sleep(50);
                }
                if (updateCancel_.load()) {
                    update::UpdateResult cancelled{};
                    cancelled.status = update::UpdateStatus::Cancelled;
                    cancelled.message = L"更新检查已取消";
                    return cancelled;
                }
#endif
                return update::CheckAndStage(executable, SERIALCTL_APP_VERSION, updateCancel_);
            }());
            if (!updateCancel_.load() &&
                PostMessageW(window_, MessageUpdate, 0, reinterpret_cast<LPARAM>(result.get())))
                result.release();
            else
                DiscardUpdate(*result);
        });
    } catch (const std::exception&) {
        AppendStatus(L"无法启动自动更新检查，继续使用当前版本。", true);
    }
}

void MainWindow::StopStartupUpdate() {
    updateCancel_.store(true);
    if (updateThread_.joinable()) updateThread_.join();
    MSG pending{};
    while (window_ && PeekMessageW(&pending, window_, MessageUpdate, MessageUpdate, PM_REMOVE)) {
        std::unique_ptr<update::UpdateResult> result(reinterpret_cast<update::UpdateResult*>(pending.lParam));
        if (result) DiscardUpdate(*result);
    }
    if (readyUpdate_) {
        DiscardUpdate(*readyUpdate_);
        readyUpdate_.reset();
    }
}

bool MainWindow::CanInstallStartupUpdate() const {
    // PowerPageOpened also excludes a queued connect/task that has not yet
    // appeared in the service snapshot. A modal owner and mouse capture exclude
    // edits and ongoing gestures.
    const auto tftpState = tftpServer_ ? tftpServer_->QueryActivity().state : TftpActivityState::Stopped;
    return !closing_.load() && !boardSmokeTest_.Running() && !logExportJob_ && !connectionCleanup_.Busy() && std::none_of(sessions_.begin(),sessions_.end(),[](const auto& s){return !s->disconnected||s->disconnecting;}) &&
           !pendingSession_ && !powerPageOpened_ && !powerVisible_ && !AnyAiBusy() && aiCards_.empty() &&
           !disconnectAllPending_ && !disconnectAllInProgress_ && !macro_.Dirty() && !notebook_.Dirty() && macro_.RunningIndex() < 0 &&
           !sftp_.Busy() && !sftp_.ActiveTransfer() && !xfer_.Busy() &&
           tftpState != TftpActivityState::Active && tftpState != TftpActivityState::Unknown &&
           !windowResizing_ && !rightPanelDragging_ && !leftPanelDragging_ && !rightPanelAnimating_ && !leftPanelAnimating_ &&
           draggingCommandIndex_ < 0 && !sftpColumnDragging_ && !GetCapture() &&
           IsWindowEnabled(window_);
}

void MainWindow::RefreshStartupUpdateAction() {
    RECT client{};
    GetClientRect(window_, &client);
    LayoutControls(client.right, client.bottom);
    client.bottom = Ui::ToolbarHeight;
    RedrawWindow(window_, &client, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void MainWindow::InstallStartupUpdate() {
    if (!readyUpdate_) return;
    if (!CanInstallStartupUpdate()) {
        const auto tftpState = tftpServer_ ? tftpServer_->QueryActivity().state : TftpActivityState::Stopped;
        const wchar_t* reason = (tftpState == TftpActivityState::Active || tftpState == TftpActivityState::Unknown)
            ? L"TFTP 正在传输或状态未知，已保留更新，请等待传输完成或停止 TFTP 服务后再试。"
            : UpdateBusyMessage;
        AppendStatus(reason, false);
        if (!IsWindowVisible(status_) && statusTip_) {
            TOOLINFOW tool{sizeof(tool)};
            tool.hwnd = window_;
            tool.uId = IdUpdateRestart;
            RECT anchor{};
            if (GetWindowRect(updateRestartButton_, &anchor) && SetTimer(window_, StatusTimerId, 3500, nullptr)) {
                SendMessageW(statusTip_, TTM_TRACKPOSITION, 0, MAKELPARAM(anchor.left, anchor.bottom));
                SendMessageW(statusTip_, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
            }
        }
        return;
    }

    // Consume this action before starting the installer; only a busy click
    // retains the staged result. Successful launch transfers stage ownership.
    auto result = std::move(readyUpdate_);
    HideStartupUpdateTip();
    std::wstring error;
    if (update::LaunchUpdateWorker(result->stagingDirectory, SERIALCTL_APP_VERSION, error)) {
        SendMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }
    DiscardUpdate(*result);
    RefreshStartupUpdateAction();
    AppendStatus(L"更新安装未启动，继续使用当前版本：" + error, true);
}

void MainWindow::HideStartupUpdateTip() {
    TOOLINFOW tool{sizeof(tool)};
    tool.hwnd = window_;
    tool.uId = IdUpdateRestart;
    if (statusTip_) SendMessageW(statusTip_, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
}

LRESULT CALLBACK MainWindow::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<MainWindow*>(create->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    return self ? self->HandleMessage(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::TerminalSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    if (message == WM_GETDLGCODE) {
        return DLGC_WANTARROWS | DLGC_WANTCHARS | DLGC_WANTTAB | DLGC_WANTALLKEYS;
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_SIZE) {
        self->terminalSearchBar_.Layout();
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        self->PaintTerminal(dc);
        EndPaint(window, &paint);
        return 0;
    }
    if (self->powerVisible_ && !self->ActiveTerminalViewState()) {
        switch (message) {
        case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_CHAR: case WM_SYSCHAR:
        case WM_PASTE: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_CONTEXTMENU:
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
            return 0;
        }
    }
    if (message == WM_KILLFOCUS || message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL ||
        message == WM_RBUTTONUP || message == WM_PASTE || message == WM_CHAR || message == WM_SYSCHAR ||
        (message == WM_SHOWWINDOW && !wParam))
        self->terminalViewport_.DismissRegisterPreview(window);
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_RBUTTONUP) {
        SetFocus(window);
        if (self->ShowingAiExecTerminal()) {
            if (self->HasTerminalSelection())
                self->CopyTerminalSelection(false);
            return 0;
        }
        self->PasteToTerminal();
        // Consume the mouse release: DefWindowProc would generate a second
        // WM_CONTEXTMENU. Mouse context messages never submit another paste.
        return 0;
    } else if (message == WM_KEYUP && (wParam == VK_APPS || wParam == VK_F10)) {
        // The context-menu key was handled on key-down. Its native key-up
        // must not reopen the modal after the user has just dismissed it.
        return 0;
    } else if (message == WM_CONTEXTMENU) {
        if (GET_X_LPARAM(lParam) == -1 && GET_Y_LPARAM(lParam) == -1 && !self->ShowingAiExecTerminal())
            self->ShowSettings();
        return 0;
    } else if (message == WM_COPY) {
        self->CopyTerminalSelection(false);
        return 0;
    }
    if (message == WM_CHAR) {
        if (self->ShowingAiExecTerminal()) return 0;
        if (self->boardSmokeVisible_ && !self->TerminalInputSession()) return 0;
        // TranslateMessage may post ETX even after Ctrl+C key-down was handled
        // for copy/interrupt; never deliver a second, accidental CMD interrupt.
        if (!self->boardSmokeVisible_ && self->selectedMode_ == 4 && wParam == 3) return 0;
        const auto character = static_cast<wchar_t>(wParam);
        if (character >= 0xD800 && character <= 0xDBFF) {
            self->pendingHighSurrogate_ = character;
            return 0;
        }
        if (character >= 0xDC00 && character <= 0xDFFF) {
            const wchar_t high = self->pendingHighSurrogate_;
            self->pendingHighSurrogate_ = 0;
            if (high >= 0xD800 && high <= 0xDBFF)
                self->SendTerminalText(std::wstring{high, character});
            return 0; // Reject an isolated low surrogate, never send a replacement '?'.
        }
        self->pendingHighSurrogate_ = 0;
        self->SendTerminalCharacter(character);
        return 0;
    }
    if (message == WM_SYSCHAR) {
        if (self->ShowingAiExecTerminal()) return 0;
        if (auto* session = self->TerminalInputSession(); session && session->connection && session->connection->IsConnected()) {
            const wchar_t character = static_cast<wchar_t>(wParam);
            const std::wstring text = std::wstring(1, 0x1b) + character;
            const auto encoded = self->EncodeTerminalText(text, self->TerminalInputCodePage(*session), session->mode);
            if (!encoded.empty())
                self->SendBytesToSession(*session, Bytes(encoded.begin(), encoded.end()), false);
        }
        return 0;
    }
    if (message == WM_PASTE) {
        if (self->ShowingAiExecTerminal()) return 0;
        self->PasteToTerminal();
        return 0;
    }
    if (message == WM_KEYDOWN) {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (control && !shift && !alt && (wParam == L'F' || wParam == L'f')) {
            self->OpenTerminalSearch();
            return 0;
        }
        if (self->ShowingAiExecTerminal()) {
            if (control && (wParam == L'C' || wParam == L'c')) {
                if (self->HasTerminalSelection())
                    self->CopyTerminalSelection(false);
                else
                    self->CopyAiExecOutput();
                return 0;
            }
            if (control && (wParam == L'A' || wParam == L'a')) {
                self->CopyTerminalSelection(true);
                return 0;
            }
            const int rows = std::max(1, self->terminalViewport_.Metrics().rows - 1);
            if (wParam == VK_PRIOR || wParam == VK_UP)
                self->ScrollTerminal(wParam == VK_UP ? 1 : rows);
            else if (wParam == VK_NEXT || wParam == VK_DOWN)
                self->ScrollTerminal(wParam == VK_DOWN ? -1 : -rows);
            else if (wParam == VK_HOME) {
                if (auto* state = self->ActiveTerminalViewState()) {
                    state->terminalScrollOffset = std::max(0,
                        static_cast<int>(state->terminal.DisplayLineCount()) - self->terminalViewport_.Metrics().rows);
                    InvalidateRect(window, nullptr, FALSE);
                }
            } else if (wParam == VK_END)
                self->ScrollTerminalToBottom();
            return 0;
        }
        auto* session = self->TerminalInputSession();
        const int mode = self->boardSmokeVisible_ ? (session ? session->mode : -1) : self->selectedMode_;
        if (session && wParam == VK_F2 && !shift && !control && !alt && self->serialF2CustomEnabled_ &&
            (mode == 1 || mode == 3)) {
            // Preserve automatic firmware-interrupt F2: this handles only a physical
            // terminal key press. Suppress auto-repeat to avoid duplicate commands.
            if (!(lParam & (1LL << 30))) {
                const auto command = SerialF2Payload();
                const auto ending = self->boardSmokeVisible_ ? LineEnding(session->lineEndingIndex) : self->SelectedLineEnding();
                const auto encodedEnding = self->EncodeTerminalText(ending.empty() ? L"\r" : ending,
                                                                   self->TerminalInputCodePage(*session), mode);
                Bytes payload(command.begin(), command.end());
                payload.insert(payload.end(), encodedEnding.begin(), encodedEnding.end());
                self->SendBytesToSession(*session, payload, self->localEchoEnabled_);
            }
            return 0;
        }
        if (wParam == VK_APPS || (shift && wParam == VK_F10)) {
            if (!(lParam & (1LL << 30))) self->ShowSettings();
            return 0;
        }
        if ((control && shift && wParam == L'V') || (shift && wParam == VK_INSERT)) {
            self->PasteToTerminal();
            return 0;
        }
        if (control && !shift && wParam == L'C' && self->HasTerminalSelection()) {
            self->CopyTerminalSelection(false);
            return 0;
        }
        self->terminalViewport_.DismissRegisterPreview(window);
        if (control && !shift && !alt && wParam == L'C' && mode == 4) {
            // Ctrl+C is a single interrupt request; key auto-repeat must not
            // interrupt the next command if the shortcut is held down.
            if (!(lParam & (1LL << 30))) self->SendTerminalCharacter(3);
            return 0;
        }
        auto* history = self->boardSmokeVisible_ ? self->ActiveTerminalViewState() : self->activeSession_;
        const bool localHistory = !history || !history->terminal.AlternateScreen();
        if (shift && localHistory && wParam == VK_PRIOR) {
            self->ScrollTerminal(std::max(1, self->terminalViewport_.Metrics().rows - 1));
            return 0;
        }
        if (shift && localHistory && wParam == VK_NEXT) {
            self->ScrollTerminal(-std::max(1, self->terminalViewport_.Metrics().rows - 1));
            return 0;
        }
        if (shift && localHistory && wParam == VK_HOME) {
            if (history) {
                const int maximum = std::max(0,
                    static_cast<int>(history->terminal.DisplayLineCount()) -
                        self->terminalViewport_.Metrics().rows);
                history->terminalScrollOffset = maximum;
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        if (shift && localHistory && wParam == VK_END) {
            self->ScrollTerminalToBottom();
            return 0;
        }
        if (wParam == VK_UP || wParam == VK_DOWN || wParam == VK_LEFT || wParam == VK_RIGHT ||
            wParam == VK_HOME || wParam == VK_END || wParam == VK_INSERT ||
            wParam == VK_DELETE || wParam == VK_PRIOR || wParam == VK_NEXT ||
            wParam == VK_ESCAPE || (wParam >= VK_F1 && wParam <= VK_F12) ||
            (wParam == VK_TAB && shift)) {
            self->SendTerminalKey(wParam, shift, control, alt);
            return 0;
        }
    }
    if (message == WM_MOUSEWHEEL) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const UINT keys = GET_KEYSTATE_WPARAM(wParam);
        if ((keys & MK_SHIFT) && !(keys & MK_CONTROL)) {
            SendMessageW(window, WM_MOUSEHWHEEL, MAKEWPARAM(keys, static_cast<WORD>(-delta)), lParam);
            return 0;
        }
        auto* session = self->TerminalInputSession();
        if (!self->ShowingAiExecTerminal() && session && session->mode != 4) {
            auto &model = session->terminal;
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window, &point);
            const int column = std::clamp<int>((point.x - Ui::TerminalPadding) / std::max(1, self->terminalViewport_.Metrics().cellWidth), 0, model.Columns() - 1);
            const int row = std::clamp<int>((point.y - Ui::TerminalPadding) / std::max(1, self->terminalViewport_.Metrics().lineHeight), 0, model.Rows() - 1);
            const unsigned modifiers = ((keys & MK_SHIFT) ? 1u : 0u) | ((GetKeyState(VK_MENU) & 0x8000) ? 2u : 0u) |
                ((keys & MK_CONTROL) ? 4u : 0u);
            const auto sequence = model.WheelSequence(delta > 0, column, row, modifiers);
            if (!sequence.empty()) {
                for (int count = std::clamp(std::abs(delta) / WHEEL_DELTA, 1, 8); count > 0; --count)
                    self->SendBytesToSession(*session, Bytes(sequence.begin(), sequence.end()), false);
                return 0;
            }
        }
        if ((keys & MK_CONTROL) != 0) {
            self->terminalViewport_.Input().zoomWheelRemainder += delta;
            const int steps = self->terminalViewport_.Input().zoomWheelRemainder / WHEEL_DELTA;
            self->terminalViewport_.Input().zoomWheelRemainder %= WHEEL_DELTA;
            if (steps != 0) self->ZoomTerminalFont(steps);
        } else {
            self->terminalViewport_.Input().wheelRemainder += delta;
            const int steps = self->terminalViewport_.Input().wheelRemainder / WHEEL_DELTA;
            self->terminalViewport_.Input().wheelRemainder %= WHEEL_DELTA;
            if (steps != 0) self->ScrollTerminal(steps * 3);
        }
        return 0;
    }
    if (message == WM_MOUSEHWHEEL) {
        self->terminalViewport_.Input().horizontalWheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = self->terminalViewport_.Input().horizontalWheelRemainder / WHEEL_DELTA;
        self->terminalViewport_.Input().horizontalWheelRemainder %= WHEEL_DELTA;
        if (steps != 0) self->ScrollTerminalHorizontal(steps * 4);
        return 0;
    }
    const auto pointer = self->terminalViewport_.Pointer(window, message, lParam, self->ActiveTerminalViewState(), self->TerminalViewportOptions());
    if (pointer != TerminalViewport::PointerResult::Unhandled) {
        if (pointer == TerminalViewport::PointerResult::CopySelection) self->CopyTerminalSelection(false, true);
        return 0;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, TerminalSubclassProc, subclassId);
    return DefSubclassProc(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::ButtonSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    // DrawOwnerItem paints the whole button, including its rounded exterior.
    // Native erasure would expose COLOR_BTNFACE before that themed paint runs.
    if (message == WM_ERASEBKGND &&
        (GetWindowLongPtrW(window, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW)
        return 1;
    // Owner-drawn buttons otherwise turn the second press into BN_DOUBLECLICKED.
    // Keep this toggle's normal release/cancel semantics for rapid reversal.
    if ((GetDlgCtrlID(window) == IdRightPanelToggle || GetDlgCtrlID(window) == IdConnectionHeader) && message == WM_LBUTTONDBLCLK)
        message = WM_LBUTTONDOWN;
    if (message == WM_MOUSEMOVE && !GetPropW(window, Ui::HoverProperty)) {
        SetPropW(window, Ui::HoverProperty, reinterpret_cast<HANDLE>(1));
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
        TrackMouseEvent(&tracking);
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_MOUSELEAVE) {
        RemovePropW(window, Ui::HoverProperty);
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        InvalidateRect(window, nullptr, FALSE);
        auto* self = reinterpret_cast<MainWindow*>(referenceData);
        if (self && GetParent(window) == self->window_ && IsToolbarButton(GetDlgCtrlID(window))) {
            RECT toolbar{};
            GetClientRect(self->window_, &toolbar);
            toolbar.bottom = Ui::ToolbarHeight;
            InvalidateRect(self->window_, &toolbar, FALSE);
        }
    } else if (message == WM_NCDESTROY) {
        RemovePropW(window, Ui::HoverProperty);
        RemovePropW(window, UiFlatIconProperty);
        RemoveWindowSubclass(window, ButtonSubclassProc, subclassId);
    }
    const auto result = DefSubclassProc(window, message, wParam, lParam);
    DWORD_PTR current = 0;
    if (GetWindowSubclass(window, ButtonSubclassProc, subclassId, &current) && current == referenceData &&
        UiButtonNeedsRestore(message) &&
        (GetWindowLongPtrW(window, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW)
        UiRefreshControl(window);
    return result;
}

void MainWindow::PrepareDialogEditField(HWND dialog, HWND edit, MainWindow* self) {
    const BOOL redraw = IsWindowVisible(dialog);
    const LONG_PTR style = GetWindowLongPtrW(edit, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_BORDER);
    const LONG_PTR exStyle = GetWindowLongPtrW(edit, GWL_EXSTYLE) &
        ~static_cast<LONG_PTR>(WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
    SetWindowLongPtrW(edit, GWL_STYLE, style);
    SetWindowLongPtrW(edit, GWL_EXSTYLE, exStyle);
    SetWindowRgn(edit, nullptr, redraw);

    RECT rect{};
    GetWindowRect(edit, &rect);
    MapWindowPoints(HWND_DESKTOP, dialog, reinterpret_cast<POINT*>(&rect), 2);
    HWND frame = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        dialog, nullptr, self->instance_, nullptr);
    if (!frame) return;
    SetPropW(edit, Ui::FieldFrameProperty, frame);
    SetPropW(frame, Ui::FieldEditProperty, edit);
    SetWindowSubclass(frame, DialogFieldFrameSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));

    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    const int textHeight = UiEditTextHeight(edit, std::max(1, height - Ui::Scale(8)));
    const bool multiline = (style & ES_MULTILINE) != 0;
    MoveWindow(edit, rect.left + Ui::Space, rect.top + (multiline ? Ui::Scale(4) : (height - textHeight) / 2),
               std::max(1, width - Ui::Space * 2), multiline ? std::max(1, height - Ui::Scale(8)) : textHeight, redraw);
    SetWindowPos(frame, edit, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(edit, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

LRESULT CALLBACK MainWindow::DialogFieldFrameSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    HWND edit = reinterpret_cast<HWND>(GetPropW(window, Ui::FieldEditProperty));
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_LBUTTONDOWN) {
        if (edit && IsWindowEnabled(edit)) SetFocus(edit);
        return 0;
    }
    if (message == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
        return TRUE;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const Palette colors = Colors(self->darkMode_);
        const bool enabled = edit && IsWindowEnabled(edit);
        FillRect(dc, &client, self->panelBrush_);
        DrawRoundedBox(dc, client, Ui::Radius,
            enabled ? colors.terminal : colors.panel,
            edit && GetFocus() == edit ? UiAccentInk(self->darkMode_) : colors.border);
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemovePropW(window, Ui::FieldEditProperty);
        RemoveWindowSubclass(window, DialogFieldFrameSubclassProc, subclassId);
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::DialogControlSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR) {
    if (UiEditSelectAll(window, message, wParam)) return 0;
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        HWND frame = reinterpret_cast<HWND>(GetPropW(window, Ui::FieldFrameProperty));
        InvalidateRect(frame ? frame : window, nullptr, TRUE);
        return result;
    }
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (message == WM_NCDESTROY) {
        RemovePropW(window, Ui::FieldFrameProperty);
        RemoveWindowSubclass(window, DialogControlSubclassProc, subclassId);
    }
    return result;
}

LRESULT CALLBACK MainWindow::CommandDragGhostProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<MainWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT && self) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        DRAWITEMSTRUCT item{};
        item.CtlID = IdCommandDragGhost;
        item.hwndItem = window;
        item.hDC = dc;
        GetClientRect(window, &item.rcItem);
        self->DrawOwnerItem(item);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::CommandListSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    if (message == WM_ERASEBKGND && self->draggingCommandIndex_ >= 0) return 1;
    if (message == WM_DRAWITEM && reinterpret_cast<DRAWITEMSTRUCT*>(lParam)->CtlID == IdCommandDragGhost) {
        self->DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_DROPFILES) {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
        std::wstring path;
        if (count == 1) {
            const UINT size = DragQueryFileW(drop, 0, nullptr, 0);
            if (size && size <= 32767) { path.resize(size + 1); DragQueryFileW(drop, 0, path.data(), size + 1); path.resize(size); }
        }
        DragFinish(drop);
        if (!path.empty()) self->ImportCommandFile(path);
        else self->AppendStatus(L"请一次拖入一个命令 TXT 文件", true);
        return 0;
    }
    if (message == WM_TIMER && wParam == CommandDragTimerId && self->draggingCommandIndex_ >= 0) {
        POINT point{}; GetCursorPos(&point); ScreenToClient(window, &point);
        self->UpdateCommandDrag(point, true);
        return 0;
    }
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE &&
        (self->draggingCommandIndex_ >= 0 || self->pendingCommandDragIndex_ >= 0)) {
        self->EndCommandDrag(false);
        return 0;
    }
    if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE) {
        self->EndCommandDrag(false);
        self->armedCommandIndex_ = -1;
        self->armedCommandAction_ = 0;
        self->pressedCommandIndex_ = -1;
        self->pressedCommandAction_ = 0;
        if (message == WM_CANCELMODE && GetCapture() == window) ReleaseCapture();
        InvalidateRect(window, nullptr, FALSE);
    }
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_SPACE || wParam == VK_F2)) {
        const auto index = SendMessageW(window, LB_GETCURSEL, 0, 0);
        if (index != LB_ERR && self->macro_.RunningIndex() < 0) {
            if (wParam == VK_F2) self->EditCommand(static_cast<size_t>(index));
            else if (!(lParam & (1LL << 30))) self->SendCommand(static_cast<size_t>(index));
        }
        return 0;
    }
    if (message == WM_LBUTTONUP && self->armedCommandIndex_ >= 0) {
        const int index = self->armedCommandIndex_, action = self->armedCommandAction_;
        self->armedCommandIndex_ = -1;
        self->armedCommandAction_ = 0;
        self->pressedCommandIndex_ = -1;
        self->pressedCommandAction_ = 0;
        if (GetCapture() == window) ReleaseCapture();
        RECT item{}, client{};
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        GetClientRect(window, &client);
        bool inside = PointInRect(client, point) && index < static_cast<int>(self->macro_.Items().size()) &&
                      SendMessageW(window, LB_GETITEMRECT, index, reinterpret_cast<LPARAM>(&item)) != LB_ERR;
        if (inside) {
            OverlayScrollMetrics scroll;
            RECT card{item.left, item.top + Ui::Scale(4), item.right -
                (GetOverlayScrollMetrics(window, scroll) ? Ui::OverlayScrollLaneWidth : 0), item.bottom - Ui::Scale(4)};
            const auto actions = GetCommandActionRects(card);
            inside = PointInRect(action == 1 ? actions.run : actions.edit, point);
        }
        InvalidateRect(window, nullptr, FALSE);
        if (inside && self->macro_.RunningIndex() < 0) {
            if (action == 1) self->SendCommand(static_cast<size_t>(index));
            else self->EditCommand(static_cast<size_t>(index));
        }
        return 0;
    }
    if (message == WM_LBUTTONUP) {
        self->pressedCommandIndex_ = -1;
        self->pressedCommandAction_ = 0;
        InvalidateRect(window, nullptr, FALSE);
    }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT client{};
        GetClientRect(window, &client);
        OverlayScrollMetrics scrollMetrics;
        if (GetOverlayScrollMetrics(window, scrollMetrics) &&
            point.x >= client.right - Ui::OverlayScrollLaneWidth)
            return DefSubclassProc(window, message, wParam, lParam);
        const DWORD hit = static_cast<DWORD>(SendMessageW(window, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y)));
        if (!HIWORD(hit) && LOWORD(hit) < self->macro_.Items().size()) {
            const int index = static_cast<int>(LOWORD(hit));
            RECT itemRect{};
            SendMessageW(window, LB_GETITEMRECT, index, reinterpret_cast<LPARAM>(&itemRect));
            const int cardRight = itemRect.right - (GetOverlayScrollMetrics(window, scrollMetrics) ?
                Ui::OverlayScrollLaneWidth : 0);
            RECT card{itemRect.left, itemRect.top + Ui::Scale(4), cardRight, itemRect.bottom - Ui::Scale(4)};
            const CommandActionRects actions = GetCommandActionRects(card);
            SetFocus(window);
            SendMessageW(window, LB_SETCURSEL, index, 0);
            self->UpdateCommandActions();
            self->pressedCommandIndex_ = index;
            self->pressedCommandAction_ = PointInRect(actions.run, point)    ? 1
                                          : PointInRect(actions.edit, point) ? 2
                                                                             : 0;
            TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
            TrackMouseEvent(&tracking);
            RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            if (PointInRect(actions.run, point)) {
                if (self->macro_.RunningIndex() == index) {
                    // Stopping further submissions is a safety action and is
                    // never delayed by the Run repeat guard or mouse capture.
                    self->StopCommandSequence(CommandSequenceEnd::UserStopped);
                    return 0;
                }
                const bool writable = self->connection_ && self->connection_->IsConnected();
                if (writable && self->macro_.RunningIndex() < 0) {
                    self->armedCommandIndex_ = index;
                    self->armedCommandAction_ = 1;
                    SetCapture(window);
                }
                return 0;
            }
            // A rapid Run -> Stop click arrives as WM_LBUTTONDBLCLK. Handle
            // the action above, but preserve the list's row double-click Run
            // shortcut everywhere outside that button.
            if (message == WM_LBUTTONDBLCLK)
                return DefSubclassProc(window, message, wParam, lParam);
            if (PointInRect(actions.edit, point)) {
                if (self->macro_.RunningIndex() < 0) {
                    self->armedCommandIndex_ = index;
                    self->armedCommandAction_ = 2;
                    SetCapture(window);
                }
                return 0;
            }
            if (PointInRect(card, point) && self->macro_.RunningIndex() < 0) {
                self->pendingCommandDragIndex_ = index;
                self->commandDragOrigin_ = point;
                self->commandDragGrab_ = {point.x - itemRect.left, point.y - itemRect.top};
                SetCapture(window);
                return 0;
            }
        }
    } else if (message == WM_MOUSEMOVE) {
        if (self->pendingCommandDragIndex_ >= 0 && self->draggingCommandIndex_ < 0) {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (std::abs(point.x - self->commandDragOrigin_.x) >= std::max(1, GetSystemMetrics(SM_CXDRAG) / 2) ||
                std::abs(point.y - self->commandDragOrigin_.y) >= std::max(1, GetSystemMetrics(SM_CYDRAG) / 2)) {
                WNDCLASSW wc{};
                wc.lpfnWndProc = CommandDragGhostProc;
                wc.hInstance = self->instance_;
                wc.lpszClassName = L"SerialCtlCommandDragGhost";
                wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
                RegisterClassW(&wc);
                RECT client{}, item{};
                GetClientRect(window, &client);
                SendMessageW(window, LB_GETITEMRECT, self->pendingCommandDragIndex_, reinterpret_cast<LPARAM>(&item));
                self->draggingCommandIndex_ = self->pendingCommandDragIndex_;
                self->pendingCommandDragIndex_ = -1;
                self->commandDropIndex_ = self->draggingCommandIndex_;
                self->commandInsertIndex_ = self->draggingCommandIndex_;
                self->commandDragInside_ = true;
                self->commandDragGhost_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                    wc.lpszClassName, L"", WS_POPUP, 0, 0, client.right, item.bottom - item.top,
                    self->window_, nullptr, self->instance_, self);
                if (!self->commandDragGhost_) { self->EndCommandDrag(false); return 0; }
                OverlayScrollMetrics metrics;
                const int inset = GetOverlayScrollMetrics(window, metrics) ? Ui::OverlayScrollLaneWidth : 0;
                SetWindowRgn(self->commandDragGhost_, CreateRoundRectRgn(0, Ui::Gap / 2,
                    client.right - inset, item.bottom - item.top - Ui::Gap / 2,
                    Ui::CardRadius * 2, Ui::CardRadius * 2), FALSE);
                SetTimer(window, CommandDragTimerId, 160, nullptr);
                self->UpdateCommandDrag(point, false);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        if (self->draggingCommandIndex_ >= 0) {
            self->UpdateCommandDrag({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}, false);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return 0;
        }
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const DWORD hit = static_cast<DWORD>(SendMessageW(window, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y)));
        int hoverIndex = -1;
        int hoverAction = 0;
        if (!HIWORD(hit) && LOWORD(hit) < self->macro_.Items().size()) {
            RECT itemRect{};
            OverlayScrollMetrics metrics;
            SendMessageW(window, LB_GETITEMRECT, LOWORD(hit), reinterpret_cast<LPARAM>(&itemRect));
            const int cardRight = itemRect.right - (GetOverlayScrollMetrics(window, metrics) ?
                Ui::OverlayScrollLaneWidth : 0);
            RECT card{itemRect.left, itemRect.top + Ui::Scale(4), cardRight, itemRect.bottom - Ui::Scale(4)};
            const CommandActionRects actions = GetCommandActionRects(card);
            if (PointInRect(actions.run, point)) { hoverIndex = LOWORD(hit); hoverAction = 1; }
            else if (PointInRect(actions.edit, point)) { hoverIndex = LOWORD(hit); hoverAction = 2; }
        }
        if (hoverIndex != self->hoveredCommandIndex_ || hoverAction != self->hoveredCommandAction_) {
            self->hoveredCommandIndex_ = hoverIndex;
            self->hoveredCommandAction_ = hoverAction;
            InvalidateRect(window, nullptr, FALSE);
        }
        if (self->armedCommandIndex_ >= 0) {
            const bool inside = hoverIndex == self->armedCommandIndex_ && hoverAction == self->armedCommandAction_;
            self->pressedCommandIndex_ = inside ? self->armedCommandIndex_ : -1;
            self->pressedCommandAction_ = inside ? self->armedCommandAction_ : 0;
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
        TrackMouseEvent(&tracking);
    } else if (message == WM_MOUSELEAVE) {
        self->pressedCommandIndex_ = -1;
        self->pressedCommandAction_ = 0;
        self->hoveredCommandIndex_ = -1;
        self->hoveredCommandAction_ = 0;
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_LBUTTONUP && self->draggingCommandIndex_ >= 0) {
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT client{}; GetClientRect(window, &client);
        self->UpdateCommandDrag(point, false);
        self->EndCommandDrag(PointInRect(client, point));
        return 0;
    } else if (message == WM_LBUTTONUP && self->pendingCommandDragIndex_ >= 0) {
        self->EndCommandDrag(false);
        return 0;
    } else if (message == WM_CAPTURECHANGED) {
        self->EndCommandDrag(false);
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, CommandListSubclassProc, subclassId);
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::OverlayListSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    LRESULT prevKeyTop = 0;
    LRESULT prevKeySel = LB_ERR;
    if (message == WM_KEYDOWN) {
        prevKeyTop = SendMessageW(window, LB_GETTOPINDEX, 0, 0);
        prevKeySel = SendMessageW(window, LB_GETCURSEL, 0, 0);
    }
    if (message == WM_MOUSEWHEEL) {
        OverlayScrollMetrics metrics;
        if (GetOverlayScrollMetrics(window, metrics)) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const int notches = std::max(1, std::abs(delta) / WHEEL_DELTA);
            const int direction = delta > 0 ? -1 : 1;
            const int target = std::max(0, std::min(metrics.maxTopIndex,
                metrics.topIndex + direction * notches * 3));
            if (target != metrics.topIndex) {
                SendMessageW(window, LB_SETTOPINDEX, target, 0);
                InvalidateRect(window, nullptr, FALSE);
                UpdateWindow(window);
            }
            return 0;
        }
    } else if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        OverlayScrollMetrics metrics;
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (GetOverlayScrollMetrics(window, metrics) &&
            point.x >= metrics.lane.left) {
            SetFocus(window);
            if (point.y >= metrics.thumb.top && point.y < metrics.thumb.bottom) {
                self->scrollingList_ = window;
                self->scrollingThumbOffset_ = point.y - metrics.thumb.top;
                SetCapture(window);
            } else {
                const int direction = point.y < metrics.thumb.top ? -1 : 1;
                const int target = std::max(0, std::min(metrics.maxTopIndex,
                    metrics.topIndex + direction * metrics.pageItems));
                SendMessageW(window, LB_SETTOPINDEX, target, 0);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
    } else if (message == WM_MOUSEMOVE && self->scrollingList_ == window) {
        OverlayScrollMetrics metrics;
        if (GetOverlayScrollMetrics(window, metrics)) {
            const int trackHeight = metrics.track.bottom - metrics.track.top;
            const int thumbHeight = metrics.thumb.bottom - metrics.thumb.top;
            const int travel = std::max(1, trackHeight - thumbHeight);
            const int trackTop = static_cast<int>(metrics.track.top);
            const int lastThumbTop = static_cast<int>(metrics.track.bottom) - thumbHeight;
            const int desiredTop = std::max(trackTop,
                std::min(lastThumbTop, GET_Y_LPARAM(lParam) - self->scrollingThumbOffset_));
            const int target = std::max(0, std::min(metrics.maxTopIndex,
                (desiredTop - trackTop) * metrics.maxTopIndex / travel));
            if (target != metrics.topIndex) {
                SendMessageW(window, LB_SETTOPINDEX, target, 0);
                InvalidateRect(window, nullptr, FALSE);
                UpdateWindow(window);
            }
        }
        return 0;
    } else if (message == WM_LBUTTONUP && self->scrollingList_ == window) {
        self->scrollingList_ = nullptr;
        self->scrollingThumbOffset_ = 0;
        if (GetCapture() == window) ReleaseCapture();
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    } else if (message == WM_CAPTURECHANGED && self->scrollingList_ == window) {
        self->scrollingList_ = nullptr;
        self->scrollingThumbOffset_ = 0;
    } else if (message == WM_CONTEXTMENU && window == self->connectionList_) {
        POINT screenPoint{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int itemIndex = -1;
        if (screenPoint.x == -1 && screenPoint.y == -1) {
            itemIndex = static_cast<int>(SendMessageW(window, LB_GETCURSEL, 0, 0));
            RECT itemRect{};
            if (itemIndex >= 0 && SendMessageW(window, LB_GETITEMRECT, static_cast<WPARAM>(itemIndex),
                                               reinterpret_cast<LPARAM>(&itemRect)) != LB_ERR) {
                screenPoint = {(itemRect.left + itemRect.right) / 2, (itemRect.top + itemRect.bottom) / 2};
                ClientToScreen(window, &screenPoint);
            } else {
                RECT rect{};
                GetWindowRect(window, &rect);
                screenPoint = {rect.left + Ui::Section, rect.top + Ui::Section};
            }
        } else {
            POINT clientPoint = screenPoint;
            ScreenToClient(window, &clientPoint);
            const DWORD hit = static_cast<DWORD>(SendMessageW(window, LB_ITEMFROMPOINT, 0,
                                                              MAKELPARAM(clientPoint.x, clientPoint.y)));
            if (!HIWORD(hit)) {
                itemIndex = static_cast<int>(LOWORD(hit));
            }
        }
        if (itemIndex >= 0 && static_cast<size_t>(itemIndex) < self->connectionListItems_.size() &&
            itemIndex < SendMessageW(window, LB_GETCOUNT, 0, 0)) {
            RECT row{};
            POINT hit = screenPoint;
            ScreenToClient(window, &hit);
            OverlayScrollMetrics metrics;
            const bool inScrollLane = GetOverlayScrollMetrics(window, metrics) && hit.x >= metrics.lane.left;
            if (!inScrollLane &&
                SendMessageW(window, LB_GETITEMRECT, itemIndex, reinterpret_cast<LPARAM>(&row)) != LB_ERR &&
                PtInRect(&row, hit)) {
                const auto item = self->connectionListItems_[itemIndex];
                self->ShowCardContextMenu(item, screenPoint);
            }
        }
        return 0;
    }

    // Native listbox selection notifications occur inside this dispatch. Scope
    // input origin to it instead of remembering the last key across mouse input.
    const bool keyboardInput = window == self->connectionList_ &&
        (message == WM_KEYDOWN || message == WM_CHAR);
    const bool previousKeyboardInput = self->connectionListKeyboardInput_;
    if (keyboardInput) self->connectionListKeyboardInput_ = true;
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    self->connectionListKeyboardInput_ = previousKeyboardInput;
    if (message == WM_NCDESTROY) {
        RemovePropW(window, L"OverlayScrollVisible");
    } else if (message == WM_PAINT) {
        DrawOverlayScrollbar(window, self->darkMode_);
        if (window == self->connectionList_ && UiIsChristmas() && !self->leftPanelCollapsed_) {
            RECT client{}, lastRow{};
            GetClientRect(window, &client);
            const int count = static_cast<int>(SendMessageW(window, LB_GETCOUNT, 0, 0));
            if (count > 0) SendMessageW(window, LB_GETITEMRECT, count - 1, reinterpret_cast<LPARAM>(&lastRow));
            const int width = Ui::Scale(48), height = Ui::Scale(26);
            const int bottom = client.bottom - Ui::Gap, left = Ui::Gap;
            if (left + width + Ui::Gap <= client.right && bottom - height >= lastRow.bottom + Ui::Gap) {
                if (HDC dc = GetDC(window)) {
                    UiDrawChristmasArt(dc, ChristmasArt::Holly, {left, bottom - height, left + width, bottom}, .82f);
                    ReleaseDC(window, dc);
                }
            }
        }
    } else if (message == LB_SETTOPINDEX ||
               (message == WM_KEYDOWN &&
                (SendMessageW(window, LB_GETTOPINDEX, 0, 0) != prevKeyTop ||
                 SendMessageW(window, LB_GETCURSEL, 0, 0) != prevKeySel))) {
        OverlayScrollMetrics metrics;
        const bool hasScroll = GetOverlayScrollMetrics(window, metrics);
        const bool hadScroll = GetPropW(window, L"OverlayScrollVisible") != nullptr;
        if (hasScroll != hadScroll) {
            SetPropW(window, L"OverlayScrollVisible", hasScroll ? reinterpret_cast<HANDLE>(1) : nullptr);
            InvalidateRect(window, nullptr, TRUE);
        } else {
            InvalidateRect(window, nullptr, FALSE);
        }
    } else if (message == WM_SIZE || message == LB_ADDSTRING || message == LB_DELETESTRING || message == LB_RESETCONTENT) {
        OverlayScrollMetrics metrics;
        const bool hasScroll = GetOverlayScrollMetrics(window, metrics);
        const bool hadScroll = GetPropW(window, L"OverlayScrollVisible") != nullptr;
        if (hasScroll != hadScroll || message == LB_ADDSTRING || message == LB_DELETESTRING || message == LB_RESETCONTENT) {
            SetPropW(window, L"OverlayScrollVisible", hasScroll ? reinterpret_cast<HANDLE>(1) : nullptr);
            InvalidateRect(window, nullptr, TRUE);
        } else {
            InvalidateRect(window, nullptr, FALSE);
        }
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(window, OverlayListSubclassProc, subclassId);
    return result;
}

LRESULT CALLBACK MainWindow::SftpListSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    if (message == WM_MOUSEMOVE && window == self->sftpList_ && self->sftpTooltip_) {
        const DWORD hit = static_cast<DWORD>(SendMessageW(window, LB_ITEMFROMPOINT, 0, lParam));
        std::wstring text;
        if (!HIWORD(hit) && LOWORD(hit) < self->sftp_.Entries().size()) text = self->sftp_.Entries()[LOWORD(hit)].name;
        if (text != self->sftpHoverText_) {
            self->sftpHoverText_ = std::move(text);
            TOOLINFOW tool{sizeof(tool)}; tool.hwnd = window; tool.uId = reinterpret_cast<UINT_PTR>(window);
            tool.lpszText = const_cast<wchar_t*>(self->sftpHoverText_.c_str());
            SendMessageW(self->sftpTooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
    if (message == WM_DROPFILES && window == self->sftpList_) {
        self->HandleSftpDrop(reinterpret_cast<HDROP>(wParam));
        return 0;
    }
    if (message == WM_CONTEXTMENU) {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (point.x == -1 && point.y == -1) {
            const LRESULT caret = SendMessageW(window, LB_GETCARETINDEX, 0, 0);
            RECT itemRect{};
            if (caret != LB_ERR && SendMessageW(window, LB_GETITEMRECT,
                    static_cast<WPARAM>(caret), reinterpret_cast<LPARAM>(&itemRect)) != LB_ERR) {
                point = {itemRect.left + Ui::Section,
                    (itemRect.top + itemRect.bottom) / 2};
                ClientToScreen(window, &point);
            } else {
                RECT rect{};
                GetWindowRect(window, &rect);
                point = {rect.left + Ui::Section, rect.top + Ui::Section};
            }
        }
        if (window == self->sftpList_) self->ShowSftpContextMenu(point);
        else if (window == self->sftpTransferList_) self->ShowSftpTransferContextMenu(point);
        return 0;
    }
    if (message == WM_KEYDOWN && wParam == 'L' && (GetKeyState(VK_CONTROL) & 0x8000)) { self->EditSftpPath(); return 0; }
    if (message == WM_KEYDOWN && wParam == VK_DELETE && window == self->sftpList_) {
        self->DeleteSelectedSftpEntries();
        return 0;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(window, SftpListSubclassProc, subclassId);
    return DefSubclassProc(window, message, wParam, lParam);
}

LRESULT CALLBACK MainWindow::SftpPathSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR referenceData) {
    auto* self = reinterpret_cast<MainWindow*>(referenceData);
    constexpr UINT_PTR breadcrumbTimer = 1;
    if (message == WM_LBUTTONDBLCLK) {
        KillTimer(window, breadcrumbTimer);
        self->EditSftpPath();
        return 0;
    }
    if (message == WM_CTLCOLOREDIT)
        return SendMessageW(self->window_, message, wParam, lParam);
    if (message == WM_SIZE && self->sftpPathEdit_)
        MoveWindow(self->sftpPathEdit_, 0, 0, LOWORD(lParam), HIWORD(lParam), FALSE);
    if (message == WM_SHOWWINDOW && !wParam) {
        KillTimer(window, breadcrumbTimer);
        self->FinishSftpPathEdit(false);
    }
    if (message == WM_TIMER && wParam == breadcrumbTimer) {
        KillTimer(window, breadcrumbTimer);
        if (IsWindowVisible(window) && !self->sftpPathEditSession_)
            self->NavigateSftpBreadcrumb(self->sftpPathClick_);
        return 0;
    }
    if (message == WM_CONTEXTMENU) { self->ShowSftpContextMenu({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}); return 0; }
    if (message == WM_LBUTTONUP) {
        if (!self->sftpPathEditSession_) {
            self->sftpPathClick_ = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            SetTimer(window, breadcrumbTimer, GetDoubleClickTime(), nullptr);
        }
        return 0;
    }
    if (message == WM_MOUSEMOVE) {
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hovered = -1;
        for (size_t index = 0; index < self->sftpBreadcrumbHits_.size(); ++index) {
            if (PointInRect(self->sftpBreadcrumbHits_[index].rect, point)) {
                hovered = static_cast<int>(index);
                break;
            }
        }
        if (hovered != self->hoveredSftpBreadcrumb_) {
            self->hoveredSftpBreadcrumb_ = hovered;
            InvalidateRect(window, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0};
        TrackMouseEvent(&tracking);
    } else if (message == WM_MOUSELEAVE) {
        self->hoveredSftpBreadcrumb_ = -1;
        InvalidateRect(window, nullptr, FALSE);
    } else if (message == WM_SETCURSOR && self->hoveredSftpBreadcrumb_ >= 0) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, SftpPathSubclassProc, subclassId);
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

bool MainWindow::PreTranslate(MSG& message) {
    if (message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN ||
        message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN ||
        message.message == WM_MBUTTONDOWN || message.message == WM_MOUSEWHEEL) {
        const DWORD nowTick = GetTickCount();
        const DWORD rawDelta = nowTick - message.time;
        const DWORD elapsedMs = rawDelta < 0x80000000u ? rawDelta : 0u;
        performanceMetrics_.Record(PerformanceMetrics::Timing::UiResponse,
            static_cast<std::uint64_t>(elapsedMs) * 1000);
    }
    if (message.message == WM_MOUSEWHEEL && !GetCapture() &&
        (message.hwnd == window_ || IsChild(window_, message.hwnd))) {
        const POINT screenPt{GET_X_LPARAM(message.lParam), GET_Y_LPARAM(message.lParam)};
        const HWND hovered = WindowFromPoint(screenPt);
        if (hovered && hovered != message.hwnd && IsWindowVisible(hovered) && IsWindowEnabled(hovered) &&
            (hovered == connectionList_ || hovered == commandList_ || hovered == sftpList_ ||
             hovered == sftpTransferList_ || hovered == terminal_)) {
            SendMessageW(hovered, message.message, message.wParam, message.lParam);
            return true;
        }
    }
    const unsigned paneChord = shortcuts::KeyDown(message.message) ? shortcuts::Current(static_cast<unsigned>(message.wParam)) : 0;
    if (paneChord && (paneChord == shortcutBindings_[shortcuts::NextPane] || paneChord == shortcutBindings_[shortcuts::PreviousPane])) {
        HWND activeAiHandle = ActiveAiPane() ? ActiveAiPane()->Handle() : nullptr;
        std::vector<HWND> panes{connectionList_, boardSmokeVisible_ ? boardSmokePane_.Handle() :
                                aiVisible_ ? activeAiHandle : powerVisible_ ? powerPane_.Handle() : terminal_,
                                LiveMonitorPage() ? terminal_ : tftpPanelVisible_ ? tftpPane_.Handle() : xferPanelVisible_ ? xferPane_.Handle() : sftpPanelVisible_ ? sftpList_ : commandList_};
        panes.erase(std::remove_if(panes.begin(), panes.end(), [](HWND h) {
            return !h || !IsWindowVisible(h) || !IsWindowEnabled(h);
        }), panes.end());
        if (!panes.empty()) {
            const auto current = std::find_if(panes.begin(), panes.end(), [&](HWND h) {
                return h == message.hwnd || IsChild(h, message.hwnd);
            });
            const int step = paneChord == shortcutBindings_[shortcuts::PreviousPane] ? -1 : 1;
            const int index = current == panes.end() ? 0 :
                (static_cast<int>(current - panes.begin()) + step + static_cast<int>(panes.size())) % panes.size();
            HWND next = panes[static_cast<size_t>(index)];
            if (next == activeAiHandle || next == powerPane_.Handle() || next == boardSmokePane_.Handle()) {
                if (HWND child = GetNextDlgTabItem(next, nullptr, FALSE)) next = child;
            }
            SetFocus(next);
        }
        return true;
    }
    if (aiVisible_ && ActiveAiPane() && ActiveAiPane()->PreTranslate(message)) return true;
    // Claim the queued key before TranslateMessage can create WM_CHAR/WM_SYSCHAR.
    if (shortcuts::KeyDown(message.message) && GetFocus() == message.hwnd) {
        const auto chord = shortcuts::Current(static_cast<unsigned>(message.wParam));
        const bool editor = message.hwnd == notebook_.Editor();
        const bool interactive = message.hwnd == terminal_ && !ShowingAiExecTerminal();
        auto matches = [&](shortcuts::Action action) { return shortcutBindings_[action] == chord; };
        const auto first = shortcuts::FirstPress(message.lParam);
        if (editor) {
            const std::pair<shortcuts::Action, UINT> commands[] = {{shortcuts::Copy, WM_COPY},
                {shortcuts::PasteEditor, WM_PASTE}, {shortcuts::Cut, WM_CUT}, {shortcuts::Undo, WM_UNDO}, {shortcuts::Redo, EM_REDO}};
            for (const auto& [action, command] : commands) if (matches(action)) {
                if (first) SendMessageW(message.hwnd, command, 0, 0);
                return true;
            }
            if (matches(shortcuts::SelectAll) || matches(shortcuts::Import) || matches(shortcuts::Run)) {
                if (first) {
                    if (matches(shortcuts::SelectAll)) notebook_.Selection(0, -1);
                    else if (notebook_.action) notebook_.action(matches(shortcuts::Import) ? 3 : 1);
                }
                return true;
            }
        }
        if (message.hwnd == sftpList_ || message.hwnd == sftpTransferList_) {
            if (matches(shortcuts::SftpPath) || chord == shortcuts::Defaults[shortcuts::SftpPath]) {
                if (first && matches(shortcuts::SftpPath)) EditSftpPath();
                return true;
            }
            if (message.hwnd == sftpList_ && (matches(shortcuts::SftpDelete) || chord == shortcuts::Defaults[shortcuts::SftpDelete])) {
                if (first && matches(shortcuts::SftpDelete)) DeleteSelectedSftpEntries();
                return true;
            }
        }
        if (message.hwnd == terminal_) {
            if (matches(shortcuts::Find)) { if (first) OpenTerminalSearch(); return true; }
            if (matches(shortcuts::PasteTerminal) || matches(shortcuts::PasteAlternate)) {
                if (first && interactive) PasteToTerminal();
                return true;
            }
            if (matches(shortcuts::Copy)) {
                if (first) {
                    if (HasTerminalSelection()) CopyTerminalSelection(false);
                    else if (!interactive) CopyAiExecOutput();
                    else SendTerminalCharacter(3);
                }
                return true;
            }
            if (matches(shortcuts::SendToAi)) {
                if (first && HasTerminalSelection() && activeSession_) {
                    auto selection = TerminalSelectionText(false);
                    const auto id = "session-" + std::to_string(activeSession_->id);
                    ShowAiPage(false);
                    if (auto* pane = ActiveAiPane()) pane->AttachSelection(selection, id);
                }
                return true;
            }
        }
        if ((editor || interactive) && matches(shortcuts::Save)) {
            if (shortcuts::FirstPress(message.lParam)) {
                if (editor && notebook_.action) notebook_.action(2);
                else if (interactive) ExecuteTerminalAction(IdMenuSaveLog);
            }
            return true;
        }
        if (editor) {
            for (const auto action : {shortcuts::Copy, shortcuts::PasteEditor, shortcuts::Cut, shortcuts::Undo,
                                      shortcuts::Redo, shortcuts::SelectAll, shortcuts::Import, shortcuts::Run})
                if (chord == shortcuts::Defaults[action]) return true;
        }
        if (interactive && matches(shortcuts::ClearScreen)) {
            if (shortcuts::FirstPress(message.lParam)) QueueTerminalScreenClear();
            return true;
        }
        if (interactive && matches(shortcuts::Timestamp)) {
            if (shortcuts::FirstPress(message.lParam)) {
                ExecuteTerminalAction(IdMenuTimestamp);
                SaveUiState();
            }
            return true;
        }
        if (interactive && matches(shortcuts::OpenLastLog)) {
            if (shortcuts::FirstPress(message.lParam)) OpenLastManualLog(window_);
            return true;
        }
        if (message.hwnd == terminal_) {
            for (const auto action : {shortcuts::Find, shortcuts::PasteTerminal, shortcuts::PasteAlternate,
                                      shortcuts::Copy, shortcuts::SendToAi})
                if (chord == shortcuts::Defaults[action]) return true;
        }
    }
    if (terminalSearchBar_.Visible() &&
        (message.hwnd == terminalSearchBar_.Handle() || IsChild(terminalSearchBar_.Handle(), message.hwnd))) {
        if (message.message == WM_KEYDOWN) {
            if (message.wParam == VK_ESCAPE) {
                CloseTerminalSearch(true);
                return true;
            }
            if (shortcuts::Current(static_cast<unsigned>(message.wParam)) == shortcutBindings_[shortcuts::Find]) {
                OpenTerminalSearch();
                return true;
            }
        }
        return message.message == WM_KEYDOWN && message.wParam == VK_TAB && IsDialogMessageW(window_, &message);
    }
    if (message.hwnd != terminal_) { return message.message == WM_KEYDOWN && message.wParam == VK_TAB && IsDialogMessageW(window_, &message); }
    if (message.message != WM_KEYDOWN) return false;
    const WPARAM key = message.wParam;
    if (key == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) && (GetKeyState(VK_SHIFT) & 0x8000) && HasTerminalSelection() && activeSession_) {
        auto selection = TerminalSelectionText(false);
        const auto id = "session-" + std::to_string(activeSession_->id);
        ShowAiPage(false);
        if (auto* pane = ActiveAiPane()) pane->AttachSelection(selection, id);
        return true;
    }
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if ((key == 'F' || key == 'f') && ctrl && !shift && !(GetKeyState(VK_MENU) & 0x8000)) {
        OpenTerminalSearch();
        return true;
    }
    const bool claimed = (ctrl && shift && key == 'V') ||
        (ctrl && key == 'C' && HasTerminalSelection() && (!shift || ShowingAiExecTerminal())) || (shift && key == VK_INSERT) ||
        key == VK_ESCAPE || (key == VK_TAB && shift) ||
        key == VK_UP || key == VK_DOWN || key == VK_LEFT || key == VK_RIGHT ||
        key == VK_HOME || key == VK_END || key == VK_INSERT || key == VK_DELETE ||
        key == VK_PRIOR || key == VK_NEXT || (key >= VK_F1 && key <= VK_F12);
    if (claimed) { DispatchMessageW(&message); return true; }
    return false;
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (closing_) {
        // During shutdown only drain owned messages and poll the cleanup
        // thread. Do not let queued input or timers mutate session models.
        if (message == WM_CLOSE) return 0;
        if (message == WM_TIMER) {
            if (wParam == ShutdownTimerId) FinishShutdown();
            return 0;
        }
        if (message != WM_DESTROY && message != WM_NCDESTROY && message != MessageApi &&
            message != MessageUpdate && message != MessageConnection && message != MessageDiscovery &&
            message != MessageData && message != MessageStatus &&
            message != MessageTerminalParse && message != MessageMcpDispatch)
            return DefWindowProcW(window_, message, wParam, lParam);
    }
    switch (message) {
    case WM_NOTIFY: {
        const auto header = reinterpret_cast<NMHDR*>(lParam);
        if (header && header->hwndFrom == navigationTooltip_ && header->code == TTN_GETDISPINFOW) {
            const HWND control = reinterpret_cast<HWND>(header->idFrom);
            if (control == addCommandButton_) {
                reinterpret_cast<NMTTDISPINFOW*>(header)->lpszText = const_cast<wchar_t*>(L"添加命令");
                return 0;
            }
            if (control == aiCompileTabButton_) {
                navigationTipText_ = L"命令执行：实时编译与 AI 终端命令输出";
            } else if (control == aiTerminalTabButton_) {
                navigationTipText_ = L"终端：查看关联或其它已连接实时终端";
            } else if (control == aiChangesTabButton_) {
                navigationTipText_ = L"修改：查看 AI 修改的文件与 Diff";
            } else if (control == aiExecCopyButton_) {
                navigationTipText_ = L"复制当前全部命令输出";
            } else if (control == aiExecCombo_) {
                navigationTipText_ = L"AI 执行的终端命令列表";
                if (const auto* card = ActiveAiCard()) {
                    for (const auto& entry : card->execHistory) {
                        if (entry.execId == card->execSelectedId) {
                            auto cmdWide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(entry.command.data()), entry.command.size(), CP_UTF8);
                            if (!cmdWide.empty()) navigationTipText_ = std::move(cmdWide);
                            break;
                        }
                    }
                }
            } else {
                navigationTipText_ = control == connectionHeader_
                    ? L"连接列表" : ControlText(control);
            }
            reinterpret_cast<NMTTDISPINFOW*>(lParam)->lpszText = navigationTipText_.data();
            return 0;
        }
        break;
    }
    case AiPetActivityChanged:
        UpdateAiPetActivity();
        return 0;
    case AiPetPreferencesChanged: {
        petSettings_ = aiPet_.Preferences();
        SaveUiState();
        RECT client{}; GetClientRect(window_, &client);
        LayoutControls(client.right, client.bottom);
        return 0;
    }
    case AiPetMenuRequested: {
        RECT anchor{};
        GetWindowRect(reinterpret_cast<HWND>(lParam), &anchor);
        aiPet_.ShowMenu({anchor.left, anchor.bottom + Ui::Space});
        return 0;
    }
    case AiStateChanged: {
        const auto cid = static_cast<std::uint64_t>(wParam);
        if (auto* card = FindAiCard(cid)) {
            if (card->pane) {
                const bool running = card->pane->TaskRunning();
                if (running) {
                    card->wasTaskRunning = true;
                    card->unreadComplete = false;
                    card->unreadError = false;
                } else if (card->wasTaskRunning) {
                    card->wasTaskRunning = false;
                    if (!aiVisible_ || card->id != activeAiCardId_) {
                        if (card->pane->CompanionActivity() == pet::Activity::Failed)
                            card->unreadError = true;
                        else
                            card->unreadComplete = true;
                    }
                }
            }
        }
        RefreshConnectionList();
        if (aiVisible_) RefreshPowerTargets();
        return 0;
    }
    case MessageUpdate: {
        std::unique_ptr<update::UpdateResult> result(reinterpret_cast<update::UpdateResult*>(lParam));
        if (!result) return 0;
        if (closing_.load()) { DiscardUpdate(*result); return 0; }
        if (updateThread_.joinable()) updateThread_.join();
        if (result->status == update::UpdateStatus::Ready && !readyUpdate_ && updateRestartButton_) {
            readyUpdate_ = std::move(result);
            RefreshStartupUpdateAction();
        } else {
            if (result->status == update::UpdateStatus::Failed) AppendStatus(result->message, true);
            DiscardUpdate(*result);
        }
        return 0;
    }
    case PowerStateChanged: {
        TouchPowerTestActivity();
        const auto powerState = powerPane_.ViewState();
        std::wstring warning;
        if (powerState.value("unconfirmedPowerOff", false)) {
            warning = L"警告：电源输出未知";
            for (const auto &channel : powerState.value("unconfirmedPowerOffChannels", Json::array()))
                warning += L" CH" + std::to_wstring(channel.get<int>());
            warning += L"，请人工核查。";
        } else if (powerState.value("remoteLost", false)) {
            warning = L"远程电源连接已断开。";
            const auto error = powerState.value("error", std::string());
            warning += MultiByteToWide(reinterpret_cast<const std::uint8_t *>(error.data()), error.size(), CP_UTF8);
        }
        if (warning != powerAlert_) {
            powerAlert_ = std::move(warning);
            RefreshStatusDisplay();
        }
        if (!powerDisconnectActionId_.empty()) {
            auto action = powerService_.Action(powerDisconnectActionId_);
            auto state = action.value("state", std::string());
            if (state == "completed" || state == "failed" || state == "canceled") {
                if (state != "completed") AppendStatus(L"电源断开操作失败或已取消，请查看电源操作记录。", true);
                powerDisconnectActionId_.clear();
                if (std::exchange(closePowerCardAfterDisconnect_, false) && state == "completed" &&
                    !powerPane_.HasConnection()) ClosePowerCard();
            }
        }
        if (disconnectAllPending_ && !powerState.value("connected", false) && powerDisconnectActionId_.empty()) {
            disconnectAllPending_ = false;
            RefreshConnectionActions();
            RECT r{};
            GetClientRect(window_, &r);
            LayoutControls(r.right, r.bottom);
        }
        RefreshConnectionList();
        return 0;
    }
    case MessageApi: {
        std::unique_ptr<ApiRequestMessage> pointer(reinterpret_cast<ApiRequestMessage*>(lParam));
        auto request=*pointer; int expected=0;
        if (request->state.compare_exchange_strong(expected,1)) {
            try { request->result.set_value(ExecuteApiRequest(request->method,request->path,request->body)); }
            catch (...) { request->result.set_value({{"error","API operation failed"}}); }
        }
        return 0;
    }
    case WM_CREATE: {
        wchar_t measure[2]{};
        measurePaint_ = GetEnvironmentVariableW(L"SERIALCTL_UI_METRICS", measure, 2) > 0;
        ScaleUiMetrics(window_);
        const bool useChristmasDefaults = LoadUiState();
        CreateControls();
        LoadCommands();
        RefreshCommandList();
        RefreshConnectionList();
        ApplyTheme();
        if (useChristmasDefaults) SaveUiState();
    }
        sessionService_.ObserveInputWithCodePage([this](const std::string &id, const Bytes &bytes,
                                                       const std::string &source, unsigned codePage) {
            // Accepted input is queued for publication before the writer wakes,
            // preserving input/output event order without waiting for fan-out.
            apiServer_.EnqueuePublish(id, bytes, source.c_str(), "input", codePage);
            QueueReceived({std::stoull(id.substr(8)), bytes, codePage, source, 0});
        });
        sessionService_.ObserveTransfer([this](const std::string& id,const std::string& owner,const Bytes& bytes) {
            apiServer_.EnqueuePublish(id,bytes,owner.c_str(),"xfer_output");
        });
#ifdef SERIALCTL_AI_TESTING
        if (!fixtureConfigDirectory_.empty()) return 0;
#endif
        {
            wchar_t bind[64]{}, allowed[4096]{}, shareToken[512]{};
            const auto bindLength = GetPrivateProfileStringW(L"SerialShare", L"BindIp", L"0.0.0.0",
                bind, static_cast<DWORD>(std::size(bind)), uiSettingsPath_.c_str());
            const auto listLength = GetPrivateProfileStringW(L"SerialShare", L"AllowedClients", L"",
                allowed, static_cast<DWORD>(std::size(allowed)), uiSettingsPath_.c_str());
            const bool shareReadOnly = GetPrivateProfileIntW(L"SerialShare", L"ReadOnly", 0, uiSettingsPath_.c_str()) != 0;
            const auto tokenLen = GetPrivateProfileStringW(L"SerialShare", L"AccessToken", L"",
                shareToken, static_cast<DWORD>(std::size(shareToken)), uiSettingsPath_.c_str());
            std::vector<std::string> clients;
            std::wstring error;
            if (!bindLength || bindLength >= std::size(bind) - 1 || listLength >= std::size(allowed) - 1 ||
                tokenLen >= std::size(shareToken) - 1)
                error = L"串口共享配置的绑定地址、令牌或客户端列表无效";
            std::wistringstream entries(allowed);
            for (std::wstring entry; error.empty() && std::getline(entries, entry, L',');) {
                auto address = WideToMultiByte(Trim(std::move(entry)), CP_UTF8);
                IN_ADDR parsed{};
                if (InetPtonA(AF_INET, address.c_str(), &parsed) != 1 || parsed.s_addr == INADDR_ANY)
                    error = L"串口共享 AllowedClients 必须是逗号分隔的 IPv4 地址";
                else clients.push_back(std::move(address));
            }
            if (error.empty()) {
                apiServer_.SetReadOnly(shareReadOnly);
                apiServer_.SetAccessToken(tokenLen > 0 ? WideToMultiByte(std::wstring(shareToken, tokenLen), CP_UTF8) : std::string{});
                apiServer_.Start([this](const auto& method, const auto& path, const auto& body) {
                    return ApiRequest(method, path, body);
                }, error, 7000, 7015, WideToMultiByte(bind, CP_UTF8), clients);
            }
            if (!error.empty()) AppendStatus(error, true);
            else AppendStatus(L"WebSocket " + std::wstring(bind) + L":" + std::to_wstring(apiServer_.Port()) +
                (shareReadOnly ? L" · 只读共享" : L" · 读写共享") +
                (tokenLen > 0 ? L" · 已启用口令保护" : L"") +
                (clients.empty() ? L" · 无来源限制" : L" · 允许来源 " + std::wstring(allowed)) +
                L" · 在线客户端 " + std::to_wstring(apiServer_.ClientCount()), false);
        }
        return 0;
    case MessagePowerTarget:
        if (!wParam) {
            if (aiVisible_) {
                if (auto* card = ActiveAiCard()) {
                    card->previewSessionId = pendingPowerMonitorSession_;
                    aiPreviewSessionId_ = pendingPowerMonitorSession_;
                    if (card->pane) {
                        if (!card->pane->TaskRunning()) card->pane->SelectTarget(pendingPowerMonitorSession_);
                        if (card->pane->TaskRunning()) card->userOverrodeRightViewInTurn = true;
                    }
                    card->sidebarTab = AiSidebarTab::Terminal;
                    aiSidebarTab_ = AiSidebarTab::Terminal;
                }
                SyncAiTerminal();
            } else {
                powerMonitorSession_ = pendingPowerMonitorSession_;
                SyncPowerTerminal();
            }
        }
        RefreshPowerTargets();
        return 0;
    case AiTargetChanged:
        if (!wParam || static_cast<std::uint64_t>(wParam) == activeAiCardId_) {
            SyncAiTargetBinding();
            if (aiVisible_) SyncAiTerminal();
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        windowResizing_ = true;
        return 0;
    case WM_EXITSIZEMOVE: {
        // Commit the final client geometry while terminal reflow is still
        // deferred. The last sizing notification can trail the native border.
        RECT client{};
        GetClientRect(window_, &client);
        windowResizing_ = true;
        LayoutControls(client.right, client.bottom);
        windowResizing_ = false;
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        UpdateTerminalDimensions();
        return 0;
    }
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) return 0;
        KillTimer(window_,SideAnimationTimerId);rightPanelAnimating_=false;rightPanelAnimatedWidth_=-1;
        KillTimer(window_,LeftAnimationTimerId);leftPanelAnimating_=false;leftPanelAnimatedWidth_=-1;
        RECT client{};
        GetClientRect(window_, &client);
        EndFrozenSplitterDrag();
        LayoutControls(client.right, client.bottom);
        RedrawWindow(window_, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ALLCHILDREN | (windowResizing_ ? 0u : RDW_UPDATENOW));
        return 0;
    }
    case WM_SETCURSOR:
        if(!leftPanelCollapsed_ && !leftPanelAnimating_ && LOWORD(lParam)==HTCLIENT) {
            POINT p{};GetCursorPos(&p);ScreenToClient(window_,&p);
            if(p.y>=MainCardTop() && p.x>=LeftWidth() && p.x<LeftWidth()+Ui::Gap) {SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return TRUE;}
        }
        if (!SidebarCollapsed() && LOWORD(lParam) == HTCLIENT) {
            POINT point{};
            GetCursorPos(&point);
            ScreenToClient(window_, &point);
            RECT client{};
            GetClientRect(window_, &client);
            const MainLayoutMetrics layout = GetMainLayoutMetrics(
                client.right, client.bottom, SidebarWidth(), SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
            if (point.x >= layout.centerRight && point.x < layout.rightLeft) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN:
        if(!leftPanelCollapsed_ && !leftPanelAnimating_ && GET_Y_LPARAM(lParam)>=MainCardTop() && GET_X_LPARAM(lParam)>=LeftWidth() && GET_X_LPARAM(lParam)<LeftWidth()+Ui::Gap) {
            leftPanelDragging_=true;BeginFrozenSplitterDrag();SetCapture(window_);return 0;
        }
        if (!SidebarCollapsed()) {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT client{};
            GetClientRect(window_, &client);
            const MainLayoutMetrics layout = GetMainLayoutMetrics(
                client.right, client.bottom, SidebarWidth(), SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
            if (point.x >= layout.centerRight && point.x < layout.rightLeft) {
                rightPanelDragging_ = true;
                BeginFrozenSplitterDrag();
                SetCapture(window_);
                return 0;
            }
        }
        break;
    case WM_LBUTTONDBLCLK:
        if(!leftPanelCollapsed_ && GET_Y_LPARAM(lParam)>=MainCardTop() && GET_X_LPARAM(lParam)>=LeftWidth() && GET_X_LPARAM(lParam)<LeftWidth()+Ui::Gap) {
            leftPanelWidth_=Ui::MinLeftWidth;SaveUiState();RECT r{};GetClientRect(window_,&r);LayoutControls(r.right,r.bottom);RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);return 0;
        }
        if (!SidebarCollapsed()) {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT client{};
            GetClientRect(window_, &client);
            const MainLayoutMetrics layout = GetMainLayoutMetrics(
                client.right, client.bottom, SidebarWidth(), SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
            if (point.x >= layout.centerRight && point.x < layout.rightLeft) {
                if (LiveMonitorPage())
                    (powerVisible_ ? powerMonitorRatio_ : aiMonitorRatio_) = 500;
                else
                    rightPanelWidth_ = Ui::Scale(360);
                LayoutControls(client.right, client.bottom);
                RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
                return 0;
            }
        }
        break;
    case WM_MOUSEMOVE:
        if(leftPanelDragging_ && GetCapture()==window_) {
            const int nextLeft = std::clamp(GET_X_LPARAM(lParam),Ui::MinLeftWidth,Ui::Scale(Ui::MaxResizableLeftWidth96));
            if (nextLeft != leftPanelWidth_) {
                leftPanelWidth_ = nextLeft;
                if (dragFrozenOverlay_ && IsWindowVisible(dragFrozenOverlay_)) {
                    InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
                    UpdateWindow(dragFrozenOverlay_);
                }
            }
            return 0;
        }
        if (rightPanelDragging_ && GetCapture() == window_) {
            RECT client{};
            GetClientRect(window_, &client);
            const int newWidth =
                std::max(Ui::MinRightWidth, std::min(LiveMonitorPage() ? static_cast<int>(client.right) : static_cast<int>(client.right) / 2,
                                                     static_cast<int>(client.right) - GET_X_LPARAM(lParam)));
            if (newWidth != SidebarWidth()) {
                if (LiveMonitorPage()) {
                    const int left =
                        LeftWidth();
                    (powerVisible_ ? powerMonitorRatio_ : aiMonitorRatio_) =
                        std::clamp(MulDiv(newWidth - Ui::Gap, 1000,
                                          std::max(1, static_cast<int>(client.right) - left - Ui::Gap * 3)),
                                   200, 800);
                } else
                    rightPanelWidth_ = newWidth;
                if (dragFrozenOverlay_ && IsWindowVisible(dragFrozenOverlay_)) {
                    InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
                    UpdateWindow(dragFrozenOverlay_);
                }
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if(leftPanelDragging_) {leftPanelDragging_=false;if(GetCapture()==window_)ReleaseCapture();EndFrozenSplitterDrag();RECT r{};GetClientRect(window_,&r);LayoutControls(r.right,r.bottom);RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);SaveUiState();UpdateTerminalDimensions();return 0;}
        if (rightPanelDragging_) {
            rightPanelDragging_ = false;
            if (GetCapture() == window_) ReleaseCapture();
            EndFrozenSplitterDrag();
            RECT r{}; GetClientRect(window_, &r);
            LayoutControls(r.right, r.bottom);
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            UpdateTerminalDimensions();
            SaveUiState();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (leftPanelDragging_ || rightPanelDragging_) {
            leftPanelDragging_ = false;
            rightPanelDragging_ = false;
            EndFrozenSplitterDrag();
            RECT r{}; GetClientRect(window_, &r);
            LayoutControls(r.right, r.bottom);
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            UpdateTerminalDimensions();
        }
        break;
    case MessageLogExport:
        PollLogExport();
        return 0;
    case WM_TIMER:
        if (wParam == ReconnectAllTimerId) { ContinueReconnectAll(); return 0; }
        if (wParam == SharedTransferTimerId) {
            if (IsWindowVisible(sharedTransferProgress_)) InvalidateRect(sharedTransferProgress_, nullptr, FALSE);
            return 0;
        }
        if (wParam == SftpProgressTimerId) {
            if (sftpTransferList_ && IsWindowVisible(sftpTransferList_))
                InvalidateRect(sftpTransferList_, nullptr, FALSE);
            return 0;
        }
        if (uiSettingsWriter_.TakeFailure()) AppendStatus(L"连接保持可用，但本地设置或历史保存失败，请检查配置目录权限。",true);
        if(wParam==SettingsWriteTimerId) return 0;
        if(wParam==SessionCleanupTimerId) { PollSessionCleanup(); return 0; }
        if(wParam==ClipboardNoticeTimerId) {KillTimer(window_,ClipboardNoticeTimerId);clipboardNotice_.clear();RefreshStatusDisplay();return 0;}
        if (wParam == PendingConnectionTimerId) {
            FinishPendingConnection();
            return 0;
        }
        if (wParam == TerminalPaintTimerId) {
            KillTimer(window_, TerminalPaintTimerId);
            if (terminalPaintPending_) {
                terminalPaintPending_ = false;
                lastTerminalPaintTick_ = GetTickCount64();
                InvalidateRect(terminal_, nullptr, FALSE);
            }
            return 0;
        }
        if (wParam == TerminalSearchRefreshTimerId) {
            KillTimer(window_, TerminalSearchRefreshTimerId);
            terminalSearchRefreshPending_ = false;
            if (terminalSearchBar_.Visible()) {
                RefreshTerminalSearch(false);
            }
            return 0;
        }
        if (wParam == ReceivePumpTimerId) {
            KillTimer(window_, ReceivePumpTimerId);
            return HandleMessage(MessageData, 0, 0);
        }
        if (wParam == BootPulseTimerId) {
            bool active = false;
            for (const auto &session : sessions_) {
                active = AiDeviceBridge::Pulse(*session, session->connection, GetTickCount64()) || active;
            }
            if (!active) KillTimer(window_, BootPulseTimerId);
            return 0;
        }
        if (wParam == LogExportTimerId) { PollLogExport(); return 0; }
        if (wParam == BoardCardActionsTimerId) {
            if (!boardSmokeTest_.Running()) {
                KillTimer(window_, BoardCardActionsTimerId);
                RefreshConnectionActions();
            }
            return 0;
        }
        if (wParam == PowerTestIdleTimerId) {
            KillTimer(window_, PowerTestIdleTimerId);
            return 0;
        }
        if(wParam==LeftAnimationTimerId || wParam==SideAnimationTimerId) {
            // WM_TIMER is synthesized only when no posted message (including
            // terminal receive notifications) is waiting, so terminal output
            // keeps priority. Progress is time based: under load frames are
            // dropped and the animation still finishes on schedule.
            const bool leftSide = wParam==LeftAnimationTimerId;
            if(leftSide ? !leftPanelAnimating_ : !rightPanelAnimating_) return 0; // A canceled timer may already have a queued message.
            const ULONGLONG started = leftSide ? leftPanelAnimationAt_ : rightPanelAnimationAt_;
            const double t=std::min(1.0,static_cast<double>(GetTickCount64()-started)/200.0);
            const double ease=1-(1-t)*(1-t)*(1-t);
            const int from = leftSide ? leftPanelAnimationFrom_ : rightPanelAnimationFrom_;
            const int to = leftSide ? leftPanelAnimationTo_ : rightPanelAnimationTo_;
            const int next = from+static_cast<int>((to-from)*ease);
            int& animated = leftSide ? leftPanelAnimatedWidth_ : rightPanelAnimatedWidth_;
            const bool done = t>=1;
            // Skip relayout and repaint when this tick does not move any pixel.
            if(!done && next==animated) return 0;
            RECT rect{};GetClientRect(window_,&rect);
            const bool collapsedBefore = SidebarCollapsed();
            const auto before = GetMainLayoutMetrics(rect.right, rect.bottom, SidebarWidth(), collapsedBefore,
                                                     rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
            animated = next;
            if(!done && dragFrozenOverlay_ && IsWindowVisible(dragFrozenOverlay_)) {
                InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
                UpdateWindow(dragFrozenOverlay_);
                return 0;
            }
            if(done) {
                KillTimer(window_, static_cast<UINT_PTR>(wParam));
                (leftSide ? leftPanelAnimating_ : rightPanelAnimating_) = false;
                animated = -1;
                EndFrozenSplitterDrag();
            }
            LayoutControls(rect.right,rect.bottom);
            const bool collapsedAfter = SidebarCollapsed();
            if(done || collapsedBefore != collapsedAfter) {
                // Final frame restores controls and separators hidden during the
                // animation; repaint the whole parent once as before.
                InvalidateRect(window_,nullptr,FALSE);
                if (done) UpdateTerminalDimensions();
            } else {
                const auto after = GetMainLayoutMetrics(rect.right, rect.bottom, SidebarWidth(), collapsedAfter,
                                                        rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
                const RECT dirty = SidebarAnimationDirtyRect(before, after, rect.right, rect.bottom, leftSide);
                if(!IsRectEmpty(&dirty)) InvalidateRect(window_,&dirty,FALSE);
            }
            return 0;
        }
        if (wParam == StatusTimerId) {
            KillTimer(window_, StatusTimerId);
            AppendStatus(L"", false);
            return 0;
        }
        if (wParam == CommandTimerId) {
            KillTimer(window_, CommandTimerId);
            SendNextCommandStep();
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST),&monitor);
        info->ptMinTrackSize.x = std::min(Ui::Scale(1300),static_cast<int>(monitor.rcWork.right-monitor.rcWork.left));
        info->ptMinTrackSize.y = std::min(Ui::Scale(736),static_cast<int>(monitor.rcWork.bottom-monitor.rcWork.top));
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        const bool redraw = GetUpdateRect(window_, nullptr, FALSE) != FALSE;
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window_, &paint);
        if (redraw) {
            RECT rect{};GetClientRect(window_,&rect);
            HDC memory = windowPaintBuffer_.Get(dc, rect.right, rect.bottom, Ui::Dpi);
            // Repaint and present only the invalid rectangle. Sidebar animation
            // frames invalidate a narrow band, so redrawing and blitting the full
            // client area on every frame is unnecessary work. Pixels outside the
            // clip stay untouched in the retained buffer and are never presented.
            RECT dirty{};
            if (!IntersectRect(&dirty, &paint.rcPaint, &rect)) dirty = rect;
            if (memory) {
                const int state = SaveDC(memory);
                IntersectClipRect(memory, dirty.left, dirty.top, dirty.right, dirty.bottom);
                PaintWindow(memory);
                BitBlt(dc, dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top,
                       memory, dirty.left, dirty.top, SRCCOPY);
                RestoreDC(memory, state);
            }
            else PaintWindow(dc);
        }
        EndPaint(window_, &paint);
        // WM_PAINT is dispatched after queued user input. Continue a sustained
        // receive stream here instead of adding a 10 ms timer per data slice or
        // posting an endless chain of higher-priority application messages.
        if (receiveContinuation_ && !closing_) {
            receiveContinuation_ = false;
            HandleMessage(MessageData, 0, 0);
        }
        return 0;
    }
    case WM_DRAWITEM:
        DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure->CtlType == ODT_MENU) {
            HDC dc = GetDC(window_);
            HFONT old = reinterpret_cast<HFONT>(SelectObject(dc, uiFont_));
            SIZE extent{};
            const auto* label = reinterpret_cast<const wchar_t*>(measure->itemData);
            if (label) GetTextExtentPoint32W(dc, label, static_cast<int>(wcslen(label)), &extent);
            SelectObject(dc, old); ReleaseDC(window_, dc);
            measure->itemWidth = std::max(208L, extent.cx + 60);
            measure->itemHeight = measure->itemData == 0 ? Ui::Scale(9) : Ui::Scale(32);
            return TRUE;
        }
        if (measure->CtlType == ODT_COMBOBOX) {
            measure->itemHeight = Ui::Scale(28);
            return TRUE;
        }
        measure->itemHeight =
            measure->CtlID == IdCommandList
                ? Ui::Scale(66)
                : (measure->CtlID == IdSftpList
                       ? Ui::SftpTableRowHeight
                       : (measure->CtlID == IdSftpTransferList ? Ui::SftpTransferRowHeight : Ui::Scale(60)));
        return TRUE;
    }
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wParam) == terminal_) {
            if (GET_X_LPARAM(lParam) == -1 && GET_Y_LPARAM(lParam) == -1)
                ShowSettings();
            return 0;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == IdDisconnectAll && HIWORD(wParam) == BN_CLICKED && boardSmokeTest_.Running()) {
            AppendStatus(L"板卡测试正在使用连接，请先结束测试。", true);
            return 0;
        }
        if(LOWORD(wParam)==IdConnectionHeader && HIWORD(wParam)==BN_CLICKED) { SetLeftPanelCollapsed(!leftPanelCollapsed_); return 0; }
        if (LOWORD(wParam)==IdPowerMonitorTarget) {
            const int note=HIWORD(wParam);
            if(note==CBN_CLOSEUP) { PostMessageW(window_,MessagePowerTarget,1,0); return 0; }
            if(note==CBN_SELENDOK || (note==CBN_SELCHANGE && !SendMessageW(powerMonitorTarget_,CB_GETDROPPEDSTATE,0,0))) {
                const int selected=static_cast<int>(SendMessageW(powerMonitorTarget_,CB_GETCURSEL,0,0));
                pendingPowerMonitorSession_=selected>0 && static_cast<size_t>(selected)<=powerMonitorIds_.size() ? powerMonitorIds_[selected-1] : std::string();
                PostMessageW(window_,MessagePowerTarget,0,0);
            }
            return 0;
        }
        if (LOWORD(wParam) == IdAiExecCombo) {
            const int note = HIWORD(wParam);
            if (note == CBN_SELENDOK || (note == CBN_SELCHANGE && !SendMessageW(aiExecCombo_, CB_GETDROPPEDSTATE, 0, 0))) {
                const int selected = static_cast<int>(SendMessageW(aiExecCombo_, CB_GETCURSEL, 0, 0));
                if (const auto* card = ActiveAiCard();
                    card && selected >= 0 && static_cast<size_t>(selected) < card->execHistory.size()) {
                    const size_t entryIndex = card->execHistory.size() - 1 - static_cast<size_t>(selected);
                    FocusAiExecInSidebar(card->id, card->execHistory[entryIndex].execId);
                }
            }
            return 0;
        }
        if (reinterpret_cast<HWND>(lParam) == aiTerminalHeader_) return 0;
        if (LOWORD(wParam) == IdBoardSmoke && HIWORD(wParam) == BN_CLICKED) { ShowBoardSmokePage(); return 0; }
        if (LOWORD(wParam) == IdAi && HIWORD(wParam) == BN_CLICKED) { OpenNewAiCard(); return 0; }
        if (LOWORD(wParam) == IdCmd && HIWORD(wParam) == BN_CLICKED) {
            if (pendingSession_) { AppendStatus(L"请等待当前连接完成", true); return 0; }
            if (connectionThread_.joinable()) connectionThread_.join();
            pendingMode_ = 4; powerVisible_ = false; ConnectFromDialog(); return 0;
        }
        if (LOWORD(wParam) == IdPower && HIWORD(wParam) == BN_CLICKED) {
            ShowPowerPage(); return 0;
        } {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        if (notification == BN_CLICKED) {
            if (id >= IdSsh && id <= IdTelnet) {
                OpenConnectionDialog(id - IdSsh);
            }
            else if (id == IdTheme) {
                SetThemeMode(UiNextTheme(UiCurrentTheme));
                ApplyTheme();
                SaveUiState();
            }
            else if (id == IdSettings) ShowSettings();
            else if (id == IdUpdateRestart && reinterpret_cast<HWND>(lParam) == updateRestartButton_)
                InstallStartupUpdate();
            else if (id == IdDisconnect || id == IdReconnect) {
                const HWND button = id == IdDisconnect ? disconnectButton_ : reconnectButton_;
                if (reinterpret_cast<HWND>(lParam) != button || !IsWindowVisible(button) || !IsWindowEnabled(button)) return 0;
                const auto card = HeaderCard();
                if (!card) return 0;
                const auto action = id == IdReconnect ? CardAction::Reconnect : HeaderDisconnectAction(*card);
                if (!CanUseCardAction(*card, action)) return 0;
                // Disconnect must respond immediately, but a second click must not close the stopped card.
                if (action == CardAction::Disconnect) UiResetActionCooldown(button, id);
                if (!UiTryAcquireActionCooldown(button, id, 250)) return 0;
                RunCardAction(*card, action);
            }
            else if (id == IdDisconnectAll) {
                reconnectAllActive_ = false;
                KillTimer(window_, ReconnectAllTimerId);
                const bool live = pendingSession_ || AnyAiConnected() || powerPane_.HasConnection() ||
                    std::any_of(sessions_.begin(), sessions_.end(), [](const auto& s) { return !s->disconnected; });
                if (!live && !UiTryAcquireActionCooldown(disconnectAllButton_ ? disconnectAllButton_ : window_, IdDisconnectAll, 250)) return 0;
                if (live && !ConfirmActiveTransfers(L"断开全部连接", false)) return 0;
                DisconnectAll();
            }
            else if (id == IdReconnectAll) {
                if (boardSmokeTest_.Running() || reconnectAllActive_ || pendingSession_ || connectionCleanup_.Busy()) return 0;
                if (macro_.Running()) { AppendStatus(L"请先停止正在执行的命令，再全部重连。", true); return 0; }
                reconnectAllSessions_.clear();
                for (const auto& session : sessions_)
                    if (session && session->disconnected && !session->disconnecting) reconnectAllSessions_.push_back(session->id);
                reconnectAllPower_ = powerPageOpened_ && !powerPane_.HasConnection();
                reconnectAllActive_ = true;
                AppendStatus(L"正在逐个重新连接断开的卡片。", false);
                SetTimer(window_, ReconnectAllTimerId, 100, nullptr);
                RefreshConnectionActions();
            }
            else if (id == IdSaveCommands) SaveCommands();
            else if (id == IdImport) ImportCommands();
            else if (id == IdExport) ExportCommands();
            else if (id == IdAddCommand) AddCommand();
            else if (id == IdDeleteCommand) DeleteSelectedCommand();
            else if (id == IdCommandTab) ShowSftpPanel(false);
            else if (id == IdXferTab) ShowXferPanel();
            else if (id == IdSharedTransferProgress) {
                if (sftpPanelVisible_) {
                    sftpTransferExpanded_ = !sftpTransferExpanded_;
                    RECT client{}; GetClientRect(window_, &client);
                    LayoutControls(client.right, client.bottom);
                } else {
                    const auto count = tftpPane_.Transfers().size() + (xfer_.Busy() ? 1u : 0u);
                    transferProgressSelection_ = count ? (transferProgressSelection_ + 1) % count : 0;
                }
                InvalidateRect(sharedTransferProgress_, nullptr, FALSE);
            }
            else if (id == IdSftpTab) {
                if (activeSession_ && selectedMode_ == 0 && connection_ && connection_->IsAuthenticated() &&
                    activeSession_->username.empty()) {
                    std::wstring enteredUser;
                    if (PromptSftpValue(L"补充 SFTP 用户名",
                                        L"当前 SSH 会话未保存用户名，请输入用于 SFTP 的用户名：",
                                        L"", SftpInputPurpose::Name, enteredUser, window_) &&
                        !enteredUser.empty()) {
                        activeSession_->username = enteredUser;
                        pendingUsername_ = enteredUser;
                    }
                }
                ShowSftpPanel(true);
                RefreshSftpList();
                RefreshSftp();
            } else if (id == IdAiCompileTab) {
                SelectAiSidebarTab(AiSidebarTab::Compile, true);
            } else if (id == IdAiTerminalTab) {
                SelectAiSidebarTab(AiSidebarTab::Terminal, true);
            } else if (id == IdAiChangesTab) {
                SelectAiSidebarTab(AiSidebarTab::Changes, true);
            } else if (id == IdAiExecCopy) {
                CopyAiExecOutput();
            } else if (id == IdAiWrap) {
                auto &wrap = powerVisible_ ? powerMonitorWrap_ : aiMonitorWrap_;
                wrap = !wrap;
                if (aiVisible_ && aiChangesPane_.Handle()) aiChangesPane_.SetWrap(wrap);
                UpdateTerminalDimensions();
                SaveUiState();
                RECT r{};
                GetClientRect(window_, &r);
                LayoutControls(r.right, r.bottom);
            } else if (id == IdRightPanelToggle) {
                const bool nextCollapsed = !(powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_);
                if (aiVisible_ && nextCollapsed) {
                    if (auto* card = ActiveAiCard(); card && card->pane && card->pane->TaskRunning()) {
                        card->userOverrodeRightViewInTurn = true;
                    }
                }
                SetRightPanelCollapsed(nextCollapsed);
            } else if (id == IdSftpNameHeader) SetSftpSort(SftpSortColumn::Name);
            else if (id == IdSftpSizeHeader) SetSftpSort(SftpSortColumn::Size);
            else if (id == IdSftpModifiedHeader) SetSftpSort(SftpSortColumn::Modified);
            else if (id == IdSftpTransferToggle) {
                sftpTransferExpanded_ = !sftpTransferExpanded_;
                RECT client{}; GetClientRect(window_, &client);
                LayoutControls(client.right, client.bottom);
                RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            else if (id == IdSftpClearTransfers) ClearFinishedSftpTransfers();
            else if (id == IdSftpUp) RefreshSftp(ParentSftpRemotePath(sftp_.Directory()));
            else if (id == IdSftpRefresh) RefreshSftp(sftp_.Directory());
            else if (id == IdSftpUpload) UploadSftp();
            else if (id == IdSftpDownload) DownloadSftp();
            return 0;
        }
        if (id == IdCommandList && notification == LBN_DBLCLK) {
            const LRESULT selected = SendMessageW(commandList_, LB_GETCURSEL, 0, 0);
            if (connection_ && selected != LB_ERR && macro_.RunningIndex() < 0)
                SendCommand(static_cast<size_t>(selected));
            return 0;
        }
        if (id == IdCommandList && notification == LBN_SELCHANGE) {
            UpdateCommandActions();
            return 0;
        }
        if (id == IdConnectionList && notification == LBN_SELCHANGE) {
            const LRESULT selected = SendMessageW(connectionList_, LB_GETCURSEL, 0, 0);
            if (selected != LB_ERR && static_cast<size_t>(selected) < connectionListItems_.size()) {
                const auto& item = connectionListItems_[static_cast<size_t>(selected)];
                if (item.kind == NavItemKind::AiCard || item.kind == NavItemKind::Board) {
                    SelectAiCard(item.id, false);
                } else if (item.kind == NavItemKind::Power) {
                    ShowPowerPage();
                } else {
                    for (size_t i = 0; i < sessions_.size(); ++i) {
                        if (sessions_[i]->id == item.id) {
                            SwitchSession(i, connectionListKeyboardInput_ ? SessionFocus::Preserve : SessionFocus::Terminal);
                            break;
                        }
                    }
                }
            }
            return 0;
        }
        if (id == IdSftpList && notification == LBN_DBLCLK) {
            const LRESULT selected = SendMessageW(sftpList_, LB_GETCARETINDEX, 0, 0);
            if (selected != LB_ERR) NavigateSftp(static_cast<size_t>(selected));
            return 0;
        }
        if (id == IdSftpList && notification == LBN_SELCHANGE) {
            SetSftpBusy(sftp_.Busy());
            return 0;
        }
        break;
    }
    case MessageData: {
        if (closing_) return 0;
        if (!receiveDispatcher_.BeginDrain()) return 0;
        const auto receiveSliceDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
        constexpr size_t ReceiveSliceBytes = 1024 * 1024;
        size_t handledBytes = 0;
        const auto overflow = receiveDispatcher_.TakeOverflow();
        auto items = receiveDispatcher_.PopBatch(activeSession_ ? activeSession_->id : 0, 128, std::chrono::milliseconds(1));
        size_t handledItems = 0;
        for (; handledItems < items.size(); ++handledItems) {
            auto& item = items[handledItems];
            const auto itemBytes = item.data.size();
            if (item.localEcho) {
                AppendLocalEcho(item);
            } else if (pendingSession_ && item.sessionId == pendingSession_->id) {
                if (cancelledConnectionPending_) {
                    // A canceled startup replay belongs to the old connection.
                } else if (pendingConnectionBytes_ + item.data.size() <= 4 * 1024 * 1024) {
                    pendingConnectionBytes_ += item.data.size();
                    pendingConnectionData_.push_back(std::move(item));
                } else {
                    connectionCancel_ = true;
                    pendingSession_->connection->CancelStart();
                }
            } else if (item.clearScreen) {
                if (auto* session = FindSession(item.sessionId)) {
                    if (!session->terminalParser)
                        session->terminalParser = CreateTerminalParser(*session);
                    const auto seq = terminalParser_.Clear(session->terminalParser,
                        TerminalParseScheduler::ClearMode::Screen);
                    session->terminalMinimumSequence = (std::max)(session->terminalMinimumSequence, seq);
                    if (session->pendingScreenClears) --session->pendingScreenClears;
                }
            } else if (item.IsDeviceOutput()) {
                AppendData(item.sessionId, std::move(item.data), item.codePage, item.arrival);
            } else {
                AppendInput(item);
            }
            handledBytes += itemBytes;
            if (handledItems + 1 < items.size() &&
                (handledBytes >= ReceiveSliceBytes || std::chrono::steady_clock::now() >= receiveSliceDeadline)) {
                ++handledItems;
                break;
            }
        }
        if (handledItems < items.size()) {
            std::vector<ReceivedItem> remaining;
            remaining.reserve(items.size() - handledItems);
            for (; handledItems < items.size(); ++handledItems)
                remaining.push_back(std::move(items[handledItems]));
            bool ignored = false;
            receiveDispatcher_.PrependBatch(std::move(remaining), ignored);
        }
        {
            if (receiveDispatcher_.FinishDrain()) {
                if (IsWindowVisible(window_) && !IsIconic(window_)) {
                    // Request a normal low-priority paint opportunity without
                    // invalidating/repainting the whole main-window chrome for
                    // every terminal receive slice. Terminal output paints below.
                    receiveContinuation_ = RedrawWindow(window_, nullptr, nullptr, RDW_INTERNALPAINT) != FALSE;
                } else
                    receiveContinuation_ = false;
                if (!receiveContinuation_ && SetTimer(window_, ReceivePumpTimerId, 10, nullptr) == 0)
                    PostReceiveNotification();
            }
        }
        for (auto id : overflow) {
            SessionState* session = FindSession(id);
            const std::wstring failure = L"接收数据超过缓冲上限；存在数据缺口，正在断开连接。";
            if (session && !session->disconnecting && !session->disconnected) {
                PostStatus(id, failure, true);
                BeginDisconnect(*session, failure);
            } else if (pendingSession_ && pendingSession_->id == id && !cancelledConnectionPending_) {
                CancelPendingConnection();
                AppendStatus(failure, true);
            }
        }
        return 0;
    }
    case MessageTerminalParse: {
        std::unique_ptr<std::shared_ptr<TerminalParseScheduler::Context>> holder(
            reinterpret_cast<std::shared_ptr<TerminalParseScheduler::Context>*>(lParam));
        if (holder && *holder) {
            if (auto update = TerminalParseScheduler::TakeCoalescedUpdate(*holder))
                CompleteTerminalParse(std::move(update));
        }
        return 0;
    }
    case MessageTerminalSearchReady:
        ApplyTerminalSearchResult();
        return 0;
    case MessageSessionCleanup:
        if(!closing_) PollSessionCleanup();
        return 0;
    case MessageMcpDispatch: {
        std::unique_ptr<std::shared_ptr<McpDispatchContext>> holder(
            reinterpret_cast<std::shared_ptr<McpDispatchContext>*>(lParam));
        if (holder && *holder) {
            auto ctx = *holder;
            int expected = 0;
            if (ctx->state.compare_exchange_strong(expected, 1)) {
                if (closing_.load()) {
                    ctx->response.set_value(Json{{"error", "Application shutting down"}});
                } else {
                    try { ctx->response.set_value(McpExecute(ctx->method, ctx->params)); }
                    catch (const std::exception&) { ctx->response.set_value(Json{{"error", "MCP execution failed"}}); }
                }
            }
        }
        return 0;
    }
    case MessageStatus: {
        std::unique_ptr<StatusMessage> status(reinterpret_cast<StatusMessage*>(lParam));
        if (closing_) return 0;
        if (status) {
            SessionState* session = FindSession(status->sessionId);
            if (!session && (!pendingSession_ || pendingSession_->id != status->sessionId ||
                             cancelledConnectionPending_)) return 0;
            if (session && (session->disconnected || session->disconnecting)) return 0;
            if (session && session->connection && !session->connection->IsConnected())
                BeginDisconnect(*session, status->isError ? status->text : std::wstring{});
            const auto displayText = session && !session->disconnectCommandOutcome.empty()
                ? session->disconnectCommandOutcome + L"\n" + status->text : status->text;
            const bool messageIsError = status->isError || (session && !session->disconnectCommandOutcome.empty());
            auto* aiSession = session ? session : pendingSession_ && pendingSession_->id == status->sessionId ? pendingSession_.get() : nullptr;
            if (aiSession && *ai::TerminalKind(aiSession->mode)) {
                if (status->isError || status->text.find(L"HISTORY_GAP") != std::wstring::npos)
                    aiSession->aiTransportNotice = WideToMultiByte(status->text.substr(0, 512), CP_UTF8);
                if (status->text.find(L"HISTORY_GAP") != std::wstring::npos) aiSession->aiTruncated = true;
            }
            if (session) {
                const bool sshJustAuthenticated = session->mode == 0 && status->text == L"SSH 已登录";
                if (sshJustAuthenticated)
                    OperationAuditLogger::Instance().Record("MANUAL", "session.connect", "session-" + std::to_string(session->id),
                                                            WideToMultiByte(session->name, CP_UTF8));
                if (!session->connection || !session->connection->IsConnected())
                    AiDeviceRequest("release", {{"sessionId", "session-" + std::to_string(session->id)}});
                session->lastStatus = displayText;
                session->lastStatusIsError = messageIsError;
                session->unreadStatus = session != activeSession_;
                GetLocalTime(&session->statusTime);
                if (sshJustAuthenticated && !closing_) {
                    const bool isVisible = session == activeSession_ && !boardSmokeVisible_ && !aiVisible_ && !powerVisible_;
                    if (isVisible) {
                        const bool wantsSftp = session->sidebarTab == SessionSidebarTab::Default ||
                                               session->sidebarTab == SessionSidebarTab::Sftp;
                        if (wantsSftp) {
                            const bool hasCreds = !session->host.empty() && !session->username.empty() &&
                                                  SftpClient::IsAvailable();
                            if (hasCreds) {
                                restoringSidebarTab_ = true;
                                ShowSftpPanel(true);
                                restoringSidebarTab_ = false;
                                RefreshSftpList();
                                if (session->sftpInitialLoad != SftpInitialLoadState::Loaded) {
                                    if (!sftp_.Busy()) RefreshSftp();
                                    else session->sftpInitialLoad = SftpInitialLoadState::Pending;
                                }
                            } else if (session->username.empty() && session->sidebarTab == SessionSidebarTab::Default) {
                                AppendStatus(L"SSH 已登录；未保存用户名，SFTP 需补充用户名（点击 SFTP 标签可输入）。", false);
                            }
                        }
                    } else if ((session->sidebarTab == SessionSidebarTab::Default ||
                                session->sidebarTab == SessionSidebarTab::Sftp) &&
                               session->sftpInitialLoad == SftpInitialLoadState::NotStarted) {
                        session->sftpInitialLoad = SftpInitialLoadState::Pending;
                    }
                }
            }
            if (session && session == activeSession_) {
                SetConnectedUi(connection_ && connection_->IsConnected());
                if (macro_.RunningIndex() >= 0 && (!connection_ || !connection_->IsConnected()))
                    StopCommandSequence(CommandSequenceEnd::Interrupted, status->text);
                else
                    AppendStatus(displayText, messageIsError);
            } else if (session && session->logger) {
                session->logger->WriteStatus(status->text);
            }
            RefreshConnectionList();
        }
        return 0;
    }
    case MessageTransferLayout: {
        if (!closing_ && IsWindowVisible(xferPane_.Handle())) {
            RECT client{};
            GetClientRect(window_, &client);
            LayoutControls(client.right, client.bottom);
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case MessageDiscovery: {
        std::unique_ptr<DiscoveryMessage> result(reinterpret_cast<DiscoveryMessage*>(lParam));
        if (closing_ || pendingMode_ != 3 || !result || result->dialog != discoveryDialog_ ||
            result->generation != discoveryGeneration_ || !IsWindow(result->dialog)) return 0;
        HWND ports = GetDlgItem(result->dialog, IDC_SERIAL);
        SendMessageW(ports, CB_RESETCONTENT, 0, 0);
        for (const auto& name : result->names) SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        discoveredRemoteSerialCount_ = result->success ? result->names.size() : 0;
        if (!result->success) SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"未发现可连接的串口"));
        SendMessageW(ports, CB_SETCURSEL, 0, 0);
        UpdateSerialPortSelector(result->dialog, true);
        pendingRemoteInstance_ = result->success ? result->instance : std::string();
        discoveredSerialPort_ = result->success ? result->port : 0;
        SetDlgItemTextW(result->dialog, IDC_DIALOG_ERROR,
                        result->success ? L""
                                          : result->error.c_str());
        EnableWindow(GetDlgItem(result->dialog, IDOK), result->success);
        EnableWindow(GetDlgItem(result->dialog, IDC_REMOTE_SERIAL_CONNECT_ALL),
                     !aiRemoteConnect_ && discoveredRemoteSerialCount_ > 0);
        InvalidateRect(result->dialog, nullptr, TRUE); return 0;
    }
    case MessageConnection: {
        std::unique_ptr<ConnectionMessage> result(reinterpret_cast<ConnectionMessage*>(lParam));
        if (closing_ || !result || !pendingSession_ || result->sessionId != pendingSession_->id) return 0;
        if (!cancelledConnectionPending_) {
            connectionResultReady_ = true;
            connectionResultSuccess_ = result->success;
            connectionResultError_ = std::move(result->error);
        }
        FinishPendingConnection();
        return 0;
    }
    case MessageSftp:
        HandleSftpMessage(lParam);
        return 0;
    case MessageSftpProgress:
        HandleSftpProgress(lParam);
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX: {
        const Palette colors = Colors(darkMode_);
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, colors.text);
        if (control == commandHint_) {
            SetTextColor(dc, colors.muted); SetBkColor(dc, colors.window); return reinterpret_cast<LRESULT>(windowBrush_);
        }
        if (control == themeButton_ || control == settingsButton_ || control == updateRestartButton_) {
            SetBkColor(dc, colors.window);
            return reinterpret_cast<LRESULT>(windowBrush_);
        }
        if (control == rightPanelToggleButton_ || control == aiWrapButton_ || control == aiTerminalTabButton_ ||
            control == aiChangesTabButton_ || control == aiCompileTabButton_) {
            const COLORREF outside = LiveMonitorPage()
                ? (aiVisible_
                    ? (SidebarCollapsed() ? (darkMode_ ? colors.terminal : colors.window) : colors.panel)
                    : colors.terminal)
                : colors.panel;
            SetBkColor(dc, outside);
            return reinterpret_cast<LRESULT>(
                outside == colors.terminal ? terminalBrush_ : outside == colors.window ? windowBrush_ : panelBrush_);
        }
        if (control == aiExecCopyButton_) {
            SetBkColor(dc, colors.panel);
            return reinterpret_cast<LRESULT>(panelBrush_);
        }
        if (control == terminal_ || control == aiTerminalHeader_ || control == sftpList_) {
            SetBkColor(dc, colors.terminal);
            return reinterpret_cast<LRESULT>(terminalBrush_);
        }
        if (control == connectionHeader_ || control == sftpPath_) {
            SetBkColor(dc, colors.panel);
            return reinterpret_cast<LRESULT>(panelBrush_);
        }
        SetBkColor(dc, colors.panel);
        return reinterpret_cast<LRESULT>(panelBrush_);
    }
    case WM_CLOSE:
        if (boardSmokeTest_.Running()) {
            boardSmokeTest_.Cancel();
            AppendStatus(L"正在停止板卡测试并确认下电，收尾后可关闭程序。", false);
            return 0;
        }
        if (!ConfirmActiveTransfers(L"退出程序", false)) return 0;
        if (macro_.Dirty() || notebook_.Dirty()) {
            const int choice = MessageBoxW(window_, L"命令笔记尚未保存。是否保存后退出？", L"保存命令", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (choice == IDCANCEL || (choice == IDYES && !SaveCommands())) return 0;
        }
        SaveUiState();
        RequestShutdown();
        ShowWindow(window_, SW_HIDE);
        try { shutdownThread_ = std::thread([this] { WaitForShutdown(); }); }
        catch (...) { WaitForShutdown(); shutdownComplete_ = true; FinishShutdown(); return 0; }
        // Poll a signaled thread handle; never join a still-running worker on
        // the UI thread. A timer failure falls back to owned synchronous cleanup.
        if (!SetTimer(window_, ShutdownTimerId, 10, nullptr)) {
            shutdownThread_.join();
            shutdownComplete_ = true;
            FinishShutdown();
        }
        return 0;
    case WM_DESTROY:
        // Covers external DestroyWindow and startup failure as well as WM_CLOSE.
        // Child HWNDs cannot be destroyed while callbacks can still reach them.
        if (!shutdownComplete_) {
            RequestShutdown();
            if (shutdownThread_.joinable()) shutdownThread_.join();
            else WaitForShutdown();
            shutdownComplete_ = true;
            DrainShutdownMessages();
        }
        aiPet_.Shutdown();
        if (uiFont_) DeleteObject(uiFont_);
        if (smallFont_) DeleteObject(smallFont_);
        if (titleFont_) DeleteObject(titleFont_);
        if (terminalFont_) DeleteObject(terminalFont_);
        if (windowBrush_) DeleteObject(windowBrush_);
        if (panelBrush_) DeleteObject(panelBrush_);
        if (terminalBrush_) DeleteObject(terminalBrush_);
        return 0;
    case WM_NCDESTROY:
        // Post WM_QUIT after child window teardown (e.g. RichEdit/IME) so a
        // nested PeekMessage during DestroyWindow cannot consume WM_QUIT.
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

HWND MainWindow::CreateChild(const wchar_t* type, const wchar_t* text, DWORD style, int id) {
    if (_wcsicmp(type, L"BUTTON") == 0) style |= WS_TABSTOP;
    HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        0, 0, 100, 24, window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    if (_wcsicmp(type, L"BUTTON") == 0)
        SetWindowSubclass(control, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    return control;
}

void MainWindow::CreateControls() {
    ScaleUiMetrics(window_);
    terminalFontHeight_=Ui::Scale(terminalFontHeight_);
    const wchar_t* uiFace = UiFontFamily();
    uiFont_ = CreateFontW(-Ui::Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    smallFont_ = CreateFontW(-Ui::Scale(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    dialogFieldStyle_.font = uiFont_;
    dialogFieldStyle_.dpi = Ui::Dpi;
    titleFont_ = CreateFontW(-Ui::Scale(18), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, uiFace);
    terminalFont_ = CreateFontW(-terminalFontHeight_, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

    const wchar_t* toolbarText[] = {L"SSH", L"串口", L"Telnet"};
    static_assert(std::size(toolbarText) + 4 == std::size(Ui::ToolbarButtonWidths));
    for (int id = IdSsh; id <= IdTelnet; ++id) {
        toolbarButtons_.push_back(CreateChild(L"BUTTON", toolbarText[id - IdSsh], BS_OWNERDRAW, id));
    }
    cmdButton_ = CreateChild(L"BUTTON", L"CMD", BS_OWNERDRAW, IdCmd);
    powerButton_ = CreateChild(L"BUTTON", L"电源", BS_OWNERDRAW, IdPower);
    toolbarButtons_.push_back(cmdButton_); toolbarButtons_.push_back(powerButton_);
    aiButton_ = CreateChild(L"BUTTON", L"AI", BS_OWNERDRAW, IdAi);
    toolbarButtons_.push_back(aiButton_);
    toolbarButtons_.push_back(CreateChild(L"BUTTON", L"测试", BS_OWNERDRAW, IdBoardSmoke));
    settingsButton_ = CreateChild(L"BUTTON", L"设置", BS_OWNERDRAW, IdSettings);
    updateRestartButton_ = CreateChild(L"BUTTON", L"Update Restart", BS_OWNERDRAW, IdUpdateRestart);
    ShowWindow(updateRestartButton_, SW_HIDE);
    themeButton_ = CreateChild(L"BUTTON", L"浅色", BS_OWNERDRAW, IdTheme);
    navigationTooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window_, nullptr, instance_, nullptr);
    auto addTip = [this](HWND control) {
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = window_;
        tool.uId = reinterpret_cast<UINT_PTR>(control);
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(navigationTooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    };
    for (auto button : toolbarButtons_) addTip(button);
    addTip(settingsButton_);
    addTip(themeButton_);
    disconnectButton_ = CreateChild(L"BUTTON", L"断开", BS_OWNERDRAW, IdDisconnect);
    reconnectButton_ = CreateChild(L"BUTTON", L"重连", BS_OWNERDRAW, IdReconnect);
    UiSetButtonGlyph(disconnectButton_, UiGlyph::Disconnect, L"断开连接");
    UiSetButtonGlyph(reconnectButton_, UiGlyph::Reconnect, L"重新连接");
    addTip(disconnectButton_); addTip(reconnectButton_);

    connectionHeader_ = CreateChild(L"BUTTON", leftPanelCollapsed_ ? L"展开连接栏" : L"收起连接栏", BS_OWNERDRAW, IdConnectionHeader);
    addTip(connectionHeader_);
    SendMessageW(connectionHeader_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);
    disconnectAllButton_ = CreateChild(L"BUTTON", L"全部断开", BS_OWNERDRAW, IdDisconnectAll);
    connectionList_ = CreateChild(L"LISTBOX", L"", LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY, IdConnectionList);

    SetWindowSubclass(connectionList_, OverlayListSubclassProc, 2, reinterpret_cast<DWORD_PTR>(this));
    aiTerminalHeader_ = CreateChild(L"STATIC", L"终端实时输出", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOTIFY, 305);
    addTip(aiTerminalHeader_);
    powerMonitorTarget_ = CreateChild(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        IdPowerMonitorTarget);
    UiStyleField(powerMonitorTarget_, &dialogFieldStyle_);
    addTip(powerMonitorTarget_);
    aiTerminalTabButton_ = CreateChild(L"BUTTON", L"终端", BS_OWNERDRAW, IdAiTerminalTab);
    SendMessageW(aiTerminalTabButton_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    addTip(aiTerminalTabButton_);
    aiChangesTabButton_ = CreateChild(L"BUTTON", L"修改", BS_OWNERDRAW, IdAiChangesTab);
    SendMessageW(aiChangesTabButton_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    addTip(aiChangesTabButton_);
    aiCompileTabButton_ = CreateChild(L"BUTTON", L"命令执行", BS_OWNERDRAW, IdAiCompileTab);
    SendMessageW(aiCompileTabButton_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    addTip(aiCompileTabButton_);
    aiExecCombo_ = CreateChild(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        IdAiExecCombo);
    SendMessageW(aiExecCombo_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
    UiStyleField(aiExecCombo_, &dialogFieldStyle_);
    addTip(aiExecCombo_);
    aiExecCopyButton_ = CreateChild(L"BUTTON", L"复制", BS_OWNERDRAW, IdAiExecCopy);
    UiSetFlatIconButton(aiExecCopyButton_);
    UiSetButtonGlyph(aiExecCopyButton_, UiGlyph::Copy, L"复制全部输出");
    addTip(aiExecCopyButton_);
    aiChangesPane_.Create(window_, smallFont_, darkMode_, Ui::Dpi);
    aiChangesPane_.SetGitWorkspace(localWorkspace_);
    aiChangesPane_.SetWrap(aiMonitorWrap_);
    aiChangesPane_.SetCopyCallback([this](const std::wstring& text, const wchar_t* notice) {
        CopyTextToClipboard(window_, text, notice ? notice : L"已复制");
    });
    terminal_ = CreateChild(L"STATIC", L"终端", SS_NOTIFY | WS_TABSTOP | WS_CLIPCHILDREN, IdTerminal);
    SendMessageW(terminal_, WM_SETFONT, reinterpret_cast<WPARAM>(terminalFont_), TRUE);
    SetWindowSubclass(terminal_, TerminalSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    terminalSearchBar_.Create(terminal_, instance_, TerminalSearchBar::Callbacks{
        [this](const std::wstring& query) {
            terminalSearchQuery_ = query;
            RefreshTerminalSearch(true);
        },
        [this](int delta) {
            StepTerminalSearch(delta);
        },
        [this]() {
            CloseTerminalSearch(true);
        }
    });
    terminalSearchBar_.Theme(darkMode_, Ui::Dpi, smallFont_);
    terminalSearchWorker_.Start([this] {
        if (window_) PostMessageW(window_, MessageTerminalSearchReady, 0, 0);
    });

    aiPet_.Create(window_, uiFont_, darkMode_, petSettings_);
    powerPane_.Create(window_, uiFont_, darkMode_, &powerService_);
    if (boardSmokePane_.Create(window_, boardSmokeTest_, [this](const std::wstring& repo, const std::wstring& ref) {
            StartBoardSmokeTest(repo, ref);
        }, [this] {
            if (!boardSmokeVisible_) return;
            RECT bounds{};
            GetClientRect(window_, &bounds);
            LayoutControls(bounds.right, bounds.bottom);
            SyncTerminalVisibility();
        }))
        boardSmokePane_.Theme(darkMode_, Ui::Dpi, uiFont_, terminalFont_);
    boardSmokePane_.beginDividerPreview = [this] {
        if (!boardSmokeVisible_) return;
        GetWindowRect(boardSmokePane_.Handle(), &boardDragPane_);
        MapWindowPoints(HWND_DESKTOP, window_, reinterpret_cast<POINT*>(&boardDragPane_), 2);
        boardDragStartDivider_ = boardSmokePane_.Divider();
        BeginFrozenSplitterDrag(false);
        if (!dragSnapshotDc_ || !dragSnapshotBmp_ || !dragFrozenOverlay_) return;
        boardDragDivider_ = boardDragStartDivider_;
        SetWindowRgn(dragFrozenOverlay_, nullptr, FALSE);
        SetWindowPos(dragFrozenOverlay_, HWND_TOP, 0, dragSnapshotTop_, dragSnapshotWidth_, dragSnapshotHeight_,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE);
        InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
    };
    boardSmokePane_.updateDividerPreview = [this](int divider) {
        if (boardDragDivider_ < 0 || boardDragDivider_ == divider) return;
        boardDragDivider_ = divider;
        InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
    };
    boardSmokePane_.endDividerPreview = [this] { EndFrozenSplitterDrag(); };
    boardSmokePane_.singleRun = [this](const std::wstring& repo, const std::wstring& ref, BoardSmokeTest::Phase phase) {
        StartBoardSmokeTest(repo, ref, phase);
    };
    boardSmokePane_.selectionChanged = [this](size_t field, std::uint64_t id) {
        if (!boardSmokeVisible_ || boardSmokeTest_.Running()) return;
        switch (field) {
        case 0: boardSmokeAiId_ = id; break;
        case 1: boardSmokeSerialId_ = id; break;
        case 2:
            boardSmokeChannel_ = id <= 3 ? static_cast<int>(id) : 0;
            boardSmokePowerId_ = boardSmokeChannel_ ? powerService_.State().value("connectionId", std::string()) : std::string();
            break;
        case 3:
            boardSmokeAddress_ = id && id <= boardSmokeAddresses_.size() ? boardSmokeAddresses_[id - 1] : std::string();
            break;
        }
        boardSmokePane_.Notice(L"");
        RefreshBoardSmokeTargets();
        SyncTerminalVisibility();
        InvalidateRect(terminal_, nullptr, FALSE);
        InvalidateRect(connectionList_, nullptr, FALSE);
    };
    powerPane_.SetKeywordTarget([this](const PowerKeywordConfig &config) { return CreatePowerKeywordRun(config); });
    powerPane_.SetLogExportHandler([this](bool csv, const std::wstring &path, SessionLogger::ExportPoint point) {
        const auto slash = point.root.find_last_of(L"\\/");
        const auto name = point.root.substr(slash == std::wstring::npos ? 0 : slash + 1);
        const auto source = (csv ? std::wstring(L"电源测量 CSV · ") : std::wstring(L"电源日志 · ")) + name;
        StartLogExport(source, path, point.bytes,
            [service = &powerService_, csv, path, point = std::move(point)](
                std::wstring &error, const std::atomic<bool> *cancel, const SessionLogger::ExportProgress &progress) {
                return service->ExportLog(csv, path, point, error, cancel, progress);
            });
    });
    status_ = CreateChild(L"STATIC", L"", SS_LEFT, IdStatus);
    SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
    ShowWindow(status_, SW_HIDE);
    statusTip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, window_, nullptr, instance_, nullptr);
    TOOLINFOW statusTool{sizeof(statusTool)};
    statusTool.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    statusTool.hwnd = window_; statusTool.uId = reinterpret_cast<UINT_PTR>(status_);
    statusTool.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(statusTip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&statusTool));
    TOOLINFOW updateTip{sizeof(updateTip)};
    updateTip.uFlags = TTF_TRACK | TTF_ABSOLUTE;
    updateTip.hwnd = window_;
    updateTip.uId = IdUpdateRestart;
    updateTip.lpszText = const_cast<wchar_t*>(UpdateBusyMessage);
    SendMessageW(statusTip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&updateTip));
    SendMessageW(statusTip_, TTM_SETMAXTIPWIDTH, 0, Ui::Scale(400));

    commandHeader_ = CreateChild(L"BUTTON", L"命令", BS_OWNERDRAW, IdCommandTab);
    sftpTabButton_ = CreateChild(L"BUTTON", L"SFTP", BS_OWNERDRAW, IdSftpTab);
    xferTabButton_ = CreateChild(L"BUTTON",L"传输",BS_OWNERDRAW,IdXferTab);
    {TOOLINFOW tip{sizeof(tip)};tip.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tip.hwnd=window_;
     tip.uId=reinterpret_cast<UINT_PTR>(xferTabButton_);tip.lpszText=const_cast<wchar_t*>(L"TFTP 和串口传输");
     SendMessageW(navigationTooltip_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tip));}
    xferPane_.UseSharedProgress();
    if(!xferPane_.Create(window_,xfer_,[this]{return XferTarget();},smallFont_,darkMode_,Ui::Dpi))
        throw std::runtime_error("Cannot create serial transfer pane");
    xferPane_.stateChanged=[this]{if(!closing_)UpdateCommandActions();};
    xferPane_.sharedLayoutChanged = [this] {
        if (!closing_) PostMessageW(window_, MessageTransferLayout, 0, 0);
    };
    sharedTransferProgress_ = CreateChild(L"BUTTON", L"传输进度", BS_OWNERDRAW | WS_TABSTOP, IdSharedTransferProgress);
    {TOOLINFOW tip{sizeof(tip)};tip.uFlags=TTF_IDISHWND|TTF_SUBCLASS;tip.hwnd=window_;
     tip.uId=reinterpret_cast<UINT_PTR>(sharedTransferProgress_);tip.lpszText=const_cast<wchar_t*>(L"点击切换正在传输的任务");
     SendMessageW(navigationTooltip_,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tip));}
    tftpServer_ = std::make_shared<TftpServer>();
    tftpPane_.UseSharedProgress();
    if(!tftpPane_.Create(window_,tftpServer_,smallFont_,darkMode_,Ui::Dpi))
        throw std::runtime_error("Cannot create TFTP pane");
    tftpPane_.stateChanged=[this]{
        if(!closing_) {
            UpdateCommandActions();
            SaveUiState();
        }
    };
    LoadTftpState();
    rightPanelToggleButton_ = CreateChild(L"BUTTON",
        rightPanelCollapsed_ ? L"展开侧栏" : L"折叠侧栏", BS_OWNERDRAW, IdRightPanelToggle);
    if (!notebook_.Create(window_, IdCommandList)) throw std::runtime_error("Cannot create command text editor");
    commandList_ = notebook_.Handle();
    notebook_.action = [this](int action) {
        if (action == 1 || action == 5) {
            if (macro_.Running()) StopCommandSequence(CommandSequenceEnd::UserStopped);
            else RunNotebook(notebook_.SelectedCommands(), action == 5);
        } else if (action == 2) SaveCommands();
        else if (action == 3) ImportCommands();
        else if (action == 4) ExportCommands();
    };
    notebook_.runLine = [this](size_t row) {
        const auto lines = CommandLines(notebook_.Text());
        if (row >= lines.size() || macro_.Running()) return;
        notebook_.SelectLine(row);
        auto command = CommandLineText(notebook_.Text(), lines[row]);
        if (!command.empty()) RunNotebook({std::move(command)});
    };
    notebook_.drop = [this](const std::wstring& path) { ImportCommandFile(path); };
    notebook_.openFile = [this] {
        const auto path = commandSourcePath_.empty() ? NotebookPath() : commandSourcePath_;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            MessageBoxW(window_, L"文件不存在，请先保存或导入文件。", L"命令笔记", MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            MessageBoxW(window_, L"无法打开命令文件。", L"命令笔记", MB_OK | MB_ICONERROR);
    };
    notebook_.optionsChanged = [this] { SaveUiState(); };
    notebook_.Style(darkMode_, Ui::Dpi, smallFont_, terminalFont_);
    commandHint_ = CreateChild(L"STATIC", L"", SS_CENTER, 308);
    SendMessageW(commandHint_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), FALSE);
    notebook_.SetDoubleClick(GetPrivateProfileIntW(L"Commands", L"DoubleClickRun", 1, uiSettingsPath_.c_str()) != 0);
    notebook_.SetInterval(GetPrivateProfileIntW(L"Commands", L"IntervalMs", 500, uiSettingsPath_.c_str()));
    sftpPath_ = CreateChild(L"STATIC", L".", SS_OWNERDRAW | SS_NOTIFY | WS_CLIPCHILDREN, IdSftpPath);
    SendMessageW(sftpPath_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), TRUE);
    SetWindowSubclass(sftpPath_, SftpPathSubclassProc, 3, reinterpret_cast<DWORD_PTR>(this));
    sftpNameHeader_ = CreateChild(L"BUTTON", L"名称", BS_OWNERDRAW, IdSftpNameHeader);
    sftpSizeHeader_ = CreateChild(L"BUTTON", L"大小", BS_OWNERDRAW, IdSftpSizeHeader);
    sftpModifiedHeader_ = CreateChild(L"BUTTON", L"修改时间", BS_OWNERDRAW, IdSftpModifiedHeader);
    for (HWND header : {sftpNameHeader_, sftpSizeHeader_}) SetWindowSubclass(header, SftpHeaderSubclassProc, 4, reinterpret_cast<DWORD_PTR>(this));
    sftpList_ = CreateChild(L"LISTBOX", L"", LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT |
        LBS_NOTIFY | LBS_EXTENDEDSEL, IdSftpList);
    SetWindowSubclass(sftpList_, OverlayListSubclassProc, 2, reinterpret_cast<DWORD_PTR>(this));
    SetWindowSubclass(sftpList_, SftpListSubclassProc, 3, reinterpret_cast<DWORD_PTR>(this));
    DragAcceptFiles(sftpList_, TRUE);
    sftpTooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window_, nullptr, instance_, nullptr);
    if (sftpTooltip_) {
        TOOLINFOW tool{sizeof(tool)}; tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS; tool.hwnd = sftpList_;
        tool.uId = reinterpret_cast<UINT_PTR>(sftpList_); tool.lpszText = const_cast<wchar_t*>(L"");
        SendMessageW(sftpTooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(sftpTooltip_, TTM_SETMAXTIPWIDTH, 0, Ui::MaxRightWidth);
    }
    sftpTransferToggleButton_ = CreateChild(L"BUTTON", L"传输", BS_OWNERDRAW, IdSftpTransferToggle);
    sftpTransferList_ = CreateChild(L"LISTBOX", L"", LBS_OWNERDRAWFIXED |
        LBS_NOINTEGRALHEIGHT | LBS_NOTIFY, IdSftpTransferList);
    SetWindowSubclass(sftpTransferList_, OverlayListSubclassProc, 2, reinterpret_cast<DWORD_PTR>(this));
    SetWindowSubclass(sftpTransferList_, SftpListSubclassProc, 3, reinterpret_cast<DWORD_PTR>(this));
    sftpClearTransfersButton_ = CreateChild(L"BUTTON", L"清理", BS_OWNERDRAW, IdSftpClearTransfers);
    sftpUpButton_ = CreateChild(L"BUTTON", L"上级", BS_OWNERDRAW, IdSftpUp);
    sftpRefreshButton_ = CreateChild(L"BUTTON", L"刷新", BS_OWNERDRAW, IdSftpRefresh);
    UiSetButtonGlyph(sftpRefreshButton_, UiGlyph::Refresh, L"刷新目录");
    sftpUploadButton_ = CreateChild(L"BUTTON", L"上传", BS_OWNERDRAW, IdSftpUpload);
    sftpDownloadButton_ = CreateChild(L"BUTTON", L"下载", BS_OWNERDRAW, IdSftpDownload);
    UiSetButtonGlyph(sftpUpButton_, UiGlyph::ChevronUp, L"上级目录");
    UiSetButtonGlyph(sftpUploadButton_, UiGlyph::Export, L"上传文件");
    UiSetButtonGlyph(sftpDownloadButton_, UiGlyph::Import, L"下载文件");
    UiSetButtonGlyph(sftpClearTransfersButton_, UiGlyph::Trash, L"清理已结束记录");
    for (HWND btn : {sftpUpButton_, sftpRefreshButton_, sftpUploadButton_, sftpDownloadButton_, sftpClearTransfersButton_}) {
        UiSetFlatIconButton(btn);
    }
    RefreshSftpTransferList();
    ShowSftpPanel(false);
    SetConnectedUi(false);
    // ShowWindow makes children hit-testable before its initial WM_SIZE has
    // finished. Commit the real geometry while the parent is still hidden so
    // an immediate first click cannot target the 100x24 creation rectangles.
    RECT client{};
    GetClientRect(window_, &client);
    LayoutControls(client.right, client.bottom);
    sftp_.SetCallbacks([target = window_] { PostMessageW(target, MessageSftp, 0, 0); },
                       [target = window_] { PostMessageW(target, MessageSftpProgress, 0, 0); });

#ifdef SERIALCTL_AI_TESTING
    if (!fixtureConfigDirectory_.empty()) return;
#endif
    StartMcpIpc();
    if (mcpEnabled_) {
        StartEmbeddedMcpServer();
    }
}

void MainWindow::LayoutControls(int width, int height) {
    const HWND terminalParent = boardSmokeVisible_ ? boardSmokePane_.Handle() : window_;
    if (terminal_ && terminalParent && GetParent(terminal_) != terminalParent)
        SetParent(terminal_, terminalParent);
    statusHeight_=Ui::Scale(Ui::StatusViewportHeight96);
    UiLayoutBatch batch;
    if (width <= 0 || height <= 0) return;
    rightPanelAutoCollapsed_ = width < LeftWidth() + Ui::MinRightWidth +
                                           (LiveMonitorPage() ? Ui::MinRightWidth : Ui::MinCenterWidth) + Ui::Gap * 3;
    const int toolbarButtonTop = (Ui::ToolbarHeight - Ui::StandardHeight) / 2;
    const int updateWidth = Ui::Scale(UpdateRestartWidth96);
    const int updateReserve = readyUpdate_ ? updateWidth + Ui::Gap : 0;
    compactNavigation_ = CompactNavigation(width, updateReserve);
    const int utilityTop = (Ui::ToolbarHeight - Ui::IconButtonSize) / 2;
    const int themeLeft = width - Ui::Gap - Ui::IconButtonSize;
    const int settingsLeft = themeLeft - Ui::Gap - Ui::IconButtonSize;
    const int inset = Ui::Scale(Ui::NavigationOpticalInset96);
    const int navCount = static_cast<int>(std::size(Ui::ToolbarButtonWidths));
    const int compactBudget = settingsLeft - updateReserve - Ui::Gap * 2 - inset * 2 - Ui::Space * (navCount - 1);
    compactNavigationWidth_ = std::clamp(compactBudget / navCount, 1, Ui::Scale(48));
    int x = Ui::Gap + inset;
    for (size_t index = 0; index < toolbarButtons_.size(); ++index) {
        const int buttonWidth = compactNavigation_ ? compactNavigationWidth_ : Ui::Scale(Ui::ToolbarButtonWidths[index]);
        batch.Move(toolbarButtons_[index], x, toolbarButtonTop, buttonWidth, Ui::StandardHeight,
                   TRUE);
        x += buttonWidth + Ui::Space;
    }
    batch.Move(settingsButton_, settingsLeft, utilityTop, Ui::IconButtonSize, Ui::IconButtonSize, TRUE);
    batch.Move(themeButton_, themeLeft, utilityTop, Ui::IconButtonSize, Ui::IconButtonSize, TRUE);
    if (readyUpdate_)
        batch.Move(updateRestartButton_, settingsLeft - Ui::Gap - updateWidth, utilityTop,
                   updateWidth, Ui::IconButtonSize, TRUE);
    batch.Show(updateRestartButton_, readyUpdate_ ? SW_SHOWNA : SW_HIDE);

    const int hintLeft = x + Ui::Gap;
    const int hintWidth = settingsLeft - Ui::Gap - hintLeft;
    batch.Move(commandHint_, hintLeft, toolbarButtonTop, std::max(1, hintWidth), Ui::StandardHeight, TRUE);
    batch.Show(commandHint_,SW_HIDE);

    const MainLayoutMetrics layout =
        GetMainLayoutMetrics(width, height, SidebarWidth(), SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
    const int cardTop = MainCardTop();
    const int centerCardBottom = layout.contentBottom;
    const int sideCardBottom = height - Ui::Gap;
    const int leftInnerLeft = Ui::Gap + Ui::PanelPadding;
    const int leftInnerRight = layout.leftWidth - Ui::PanelPadding;
    const int headerTop = cardTop + Ui::PanelPadding;
    const int leftListTop = headerTop + Ui::StandardHeight + 4;
    const int rightListTop = headerTop + Ui::StandardHeight + 4;

    batch.Move(connectionHeader_, Ui::Gap + (Ui::CollapsedRightWidth - Ui::IconButtonSize) / 2, headerTop + Ui::Scale(2),
               Ui::IconButtonSize, Ui::IconButtonSize, TRUE);
    batch.Move(disconnectButton_, leftInnerRight - Ui::CompactHeight * 2 - Ui::Space, headerTop, Ui::CompactHeight, Ui::CompactHeight, TRUE);
    batch.Move(reconnectButton_, leftInnerRight - Ui::CompactHeight, headerTop, Ui::CompactHeight, Ui::CompactHeight, TRUE);
    const int batchTop = sideCardBottom - Ui::PanelPadding - Ui::CompactHeight;
    batch.Move(disconnectAllButton_, leftInnerLeft, batchTop, leftInnerRight - leftInnerLeft, Ui::CompactHeight, TRUE);
    const int statusBlock = statusHeight_ ? (statusHeight_ + Ui::Space + Ui::Scale(Ui::StatusHeaderHeight96) + Ui::Space) : Ui::Space;
    const int connectionHeight = std::max(Ui::Scale(20), batchTop - statusBlock - leftListTop);
    const int desiredPetHeight = aiPet_.DesiredHeight();
    const int petHeight = !leftPanelCollapsed_ && !leftPanelAnimating_ && !aiPet_.Desktop() && aiVisible_ && desiredPetHeight &&
        connectionHeight >= Ui::Scale(120) + desiredPetHeight + Ui::Space ? desiredPetHeight : 0;
    batch.Move(connectionList_, leftInnerLeft, leftListTop, leftInnerRight - leftInnerLeft,
               connectionHeight - (petHeight ? petHeight + Ui::Space : 0), TRUE);
    if (aiPet_.Handle() && !aiPet_.Desktop()) {
        batch.Move(aiPet_.Handle(), leftInnerLeft, leftListTop + connectionHeight - petHeight,
                   leftInnerRight - leftInnerLeft, std::max(1, petHeight), TRUE);
        batch.Show(aiPet_.Handle(), petHeight ? SW_SHOW : SW_HIDE);
    }

    const bool monitor = LiveMonitorPage() && !SidebarCollapsed();
    const int monitorStart = layout.rightLeft + Ui::PanelPadding;
    const int monitorInnerWidth = width - Ui::Gap - layout.rightLeft - Ui::PanelPadding * 2;
    const int topCardPadX = Ui::Scale(8);
    const int topCardPadY = Ui::Scale(6);
    const int aiHeaderRowTop = headerTop + topCardPadY;
    const int aiHeaderSepY = aiHeaderRowTop + Ui::SegmentHeight + topCardPadY;
    const int aiSelectorTop = aiHeaderSepY + Ui::Scale(7);
    const int aiCard1Bottom = aiSelectorTop + Ui::CompactHeight + topCardPadY;
    const int aiChangesTop = aiHeaderSepY + Ui::Scale(1);
    const int aiToggleLeft = monitorStart + monitorInnerWidth - topCardPadX - Ui::IconButtonSize;
    const int wrapWidth = aiVisible_
        ? (monitorInnerWidth >= Ui::Scale(400) ? Ui::Scale(88) : Ui::CompactHeight)
        : (monitorInnerWidth < Ui::Scale(80 + 12 + 96 + 48) ? Ui::CompactHeight : Ui::Scale(96));
    const int wrapLeft = aiVisible_
        ? (aiToggleLeft - Ui::Space - wrapWidth)
        : (width - Ui::Gap - Ui::PanelPadding - Ui::CollapsedRightWidth - wrapWidth);
    if (!aiWrapButton_) {
        aiWrapButton_ = CreateWindowExW(0, L"BUTTON", L"长行查看", WS_CHILD | BS_OWNERDRAW | WS_TABSTOP, 0, 0, 0, 0,
                                        window_, reinterpret_cast<HMENU>(IdAiWrap), instance_, nullptr);
        SendMessageW(aiWrapButton_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), FALSE);
        SetWindowSubclass(aiWrapButton_, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = window_;
        tool.uId = reinterpret_cast<UINT_PTR>(aiWrapButton_);
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(navigationTooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
    const wchar_t* wrapText = (powerVisible_ ? powerMonitorWrap_ : aiMonitorWrap_) ? L"自动折行" : L"长行查看";
    wchar_t currentWrapText[16]{};
    GetWindowTextW(aiWrapButton_, currentWrapText, 16);
    // WM_SETTEXT repaints the button; animation frames call this layout often.
    if (wcscmp(currentWrapText, wrapText) != 0) SetWindowTextW(aiWrapButton_, wrapText);
    batch.Move(aiWrapButton_, wrapLeft, aiVisible_ ? aiHeaderRowTop : (headerTop + 2), wrapWidth, Ui::CompactHeight, TRUE);
    batch.Show(aiWrapButton_, monitor ? SW_SHOW : SW_HIDE);

    const bool monitorHeading = powerVisible_ && monitorInnerWidth >= Ui::Scale(460);
    const Palette themeColors = Colors(darkMode_);
    const int monitorBodyTop = headerTop + Ui::StandardHeight + Ui::Space;
    const int monitorBodyHeight = std::max(Ui::Scale(48), sideCardBottom - Ui::PanelPadding - monitorBodyTop);
    const int aiChangesHeight = std::max(Ui::Scale(48), sideCardBottom - Ui::PanelPadding - aiChangesTop);
    const int aiStripBottom = aiCard1Bottom + Ui::Space;
    const int aiBodyTerminalHeight = std::max(Ui::Scale(48), sideCardBottom - Ui::PanelPadding - aiStripBottom);
    const bool aiCompileVisible = aiVisible_ && monitor && aiSidebarTab_ == AiSidebarTab::Compile;
    const bool aiTerminalVisible = aiVisible_ && monitor && aiSidebarTab_ == AiSidebarTab::Terminal;
    const bool aiChangesVisible = aiVisible_ && monitor && aiSidebarTab_ == AiSidebarTab::Changes;

    if (monitor && powerVisible_) {
        UiSetControlBackdrop(powerMonitorTarget_, themeColors.terminal);
        if (monitorHeading) batch.Move(aiTerminalHeader_, monitorStart, headerTop + 2, Ui::Scale(84), Ui::CompactHeight, TRUE);
        const int left = monitorStart + (monitorHeading ? Ui::Scale(96) : 0);
        batch.Move(powerMonitorTarget_, left, headerTop + 2, std::max(Ui::Scale(48), wrapLeft - Ui::Gap - left), Ui::Scale(220), TRUE);
        batch.ComboVisibleHeight(powerMonitorTarget_, Ui::CompactHeight);
    } else if (monitor && aiVisible_) {
        const COLORREF selectorBg = themeColors.panel;
        UiSetControlBackdrop(powerMonitorTarget_, selectorBg);
        UiSetControlBackdrop(aiExecCombo_, selectorBg);

        const int tabStart = monitorStart + topCardPadX;
        const int aiTabGap = Ui::Space;
        const int aiTabBudget = std::max(0, wrapLeft - Ui::Space - tabStart - aiTabGap * 2);
        const int tabPadX = Ui::Scale(12);
        auto measureTabWidth = [&](HWND btn, int minW) {
            const std::wstring text = ControlText(btn);
            int textW = 0;
            if (HDC dc = GetDC(window_)) {
                HGDIOBJ old = uiFont_ ? SelectObject(dc, uiFont_) : nullptr;
                SIZE sz{};
                if (!text.empty() && GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz))
                    textW = sz.cx;
                if (old) SelectObject(dc, old);
                ReleaseDC(window_, dc);
            }
            return std::max(minW, textW + tabPadX * 2);
        };
        int terminalWidth = measureTabWidth(aiTerminalTabButton_, Ui::Scale(58));
        int changesWidth = measureTabWidth(aiChangesTabButton_, Ui::Scale(58));
        int compileWidth = measureTabWidth(aiCompileTabButton_, Ui::Scale(58));
        const int totalDesired = terminalWidth + changesWidth + compileWidth;
        if (totalDesired > aiTabBudget && totalDesired > 0) {
            terminalWidth = std::max(Ui::Scale(36), MulDiv(terminalWidth, aiTabBudget, totalDesired));
            changesWidth = std::max(Ui::Scale(36), MulDiv(changesWidth, aiTabBudget, totalDesired));
            compileWidth = std::max(Ui::Scale(36), aiTabBudget - terminalWidth - changesWidth);
        }
        batch.Move(aiTerminalTabButton_, tabStart, aiHeaderRowTop, terminalWidth, Ui::SegmentHeight, TRUE);
        batch.Move(aiChangesTabButton_, tabStart + terminalWidth + aiTabGap, aiHeaderRowTop, changesWidth, Ui::SegmentHeight, TRUE);
        batch.Move(aiCompileTabButton_, tabStart + terminalWidth + aiTabGap + changesWidth + aiTabGap, aiHeaderRowTop,
                   compileWidth, Ui::SegmentHeight, TRUE);

        if (aiCompileVisible) {
            const int copySize = Ui::CompactHeight;
            const int comboWidth = std::max(Ui::Scale(64), monitorInnerWidth - topCardPadX * 2 - copySize - Ui::Space);
            batch.Move(aiExecCombo_, tabStart, aiSelectorTop, comboWidth, Ui::Scale(220), TRUE);
            batch.ComboVisibleHeight(aiExecCombo_, Ui::CompactHeight);
            batch.Move(aiExecCopyButton_, tabStart + comboWidth + Ui::Space, aiSelectorTop,
                       copySize, Ui::CompactHeight, TRUE);
        } else if (aiTerminalVisible) {
            batch.Move(powerMonitorTarget_, tabStart, aiSelectorTop,
                       std::max(Ui::Scale(64), monitorInnerWidth - topCardPadX * 2), Ui::Scale(220), TRUE);
            batch.ComboVisibleHeight(powerMonitorTarget_, Ui::CompactHeight);
        } else if (aiChangesVisible && aiChangesPane_.Handle()) {
            batch.Move(aiChangesPane_.Handle(), monitorStart, aiChangesTop, std::max(Ui::Scale(80), monitorInnerWidth), aiChangesHeight, TRUE);
        }
    }

    if (!boardSmokeVisible_ && monitor && powerVisible_) {
        batch.Move(terminal_, monitorStart, monitorBodyTop,
            std::max(Ui::Scale(80), monitorInnerWidth), monitorBodyHeight, TRUE);
    } else if (!boardSmokeVisible_ && monitor && (aiCompileVisible || aiTerminalVisible)) {
        batch.Move(terminal_, monitorStart, aiStripBottom,
            std::max(Ui::Scale(80), monitorInnerWidth), aiBodyTerminalHeight, TRUE);
    } else if (!boardSmokeVisible_ && !LiveMonitorPage()) {
        batch.Move(terminal_, layout.centerLeft + Ui::PanelPadding, cardTop + Ui::PanelPadding,
            layout.centerRight - layout.centerLeft - Ui::PanelPadding * 2,
            centerCardBottom - cardTop - Ui::PanelPadding * 2, TRUE);
    }
    batch.Show(powerMonitorTarget_, (powerVisible_ && monitor) || aiTerminalVisible ? SW_SHOW : SW_HIDE);
    batch.Show(aiTerminalHeader_, monitor && monitorHeading ? SW_SHOW : SW_HIDE);

    batch.Move(powerPane_.Handle(), layout.centerLeft + Ui::PanelPadding, cardTop + Ui::PanelPadding,
               layout.centerRight - layout.centerLeft - Ui::PanelPadding * 2,
               centerCardBottom - cardTop - Ui::PanelPadding * 2, TRUE);
    for (auto& card : aiCards_) {
        if (!card || !card->pane || !card->pane->Handle()) continue;
        const bool isActiveCard = aiVisible_ && !boardSmokeVisible_ && !card->boardSmoke && card->id == activeAiCardId_;
        if (isActiveCard) {
            batch.Move(card->pane->Handle(), layout.centerLeft + Ui::PanelPadding, cardTop + Ui::PanelPadding,
                       layout.centerRight - layout.centerLeft - Ui::PanelPadding * 2,
                       centerCardBottom - cardTop - Ui::PanelPadding * 2, TRUE);
            card->pane->SetComposerWidth(Ui::Scale(Ui::AiComposerMaxWidth96));
        }
        batch.Show(card->pane->Handle(), isActiveCard ? SW_SHOW : SW_HIDE);
    }
    const bool showTerminal = !LiveMonitorPage()
        ? true
        : (monitor && (aiVisible_
            ? (aiSidebarTab_ == AiSidebarTab::Compile || aiSidebarTab_ == AiSidebarTab::Terminal)
            : powerVisible_));
    if (!boardSmokeVisible_) batch.Show(terminal_, showTerminal ? SW_SHOW : SW_HIDE);
    if (boardSmokePane_.Handle()) {
        if (boardSmokeVisible_)
            batch.Move(boardSmokePane_.Handle(), layout.centerLeft, cardTop, width - Ui::Gap - layout.centerLeft,
                       sideCardBottom - cardTop, TRUE);
        batch.Show(boardSmokePane_.Handle(), boardSmokeVisible_ ? SW_SHOW : SW_HIDE);
    }
    batch.Show(powerPane_.Handle(), powerVisible_ ? SW_SHOW : SW_HIDE);
    batch.Show(reconnectButton_, !leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);
    batch.Show(disconnectButton_, !leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);
    for (HWND control : {connectionList_, disconnectAllButton_})
        batch.Show(control, !leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);
    batch.Show(status_,!leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);
    EnableWindow(rightPanelToggleButton_, TRUE);
    const int rightLeft = layout.rightLeft;
    const int rightInnerLeft = rightLeft + Ui::PanelPadding;
    const int actualRightInnerRight = width - Ui::Gap - Ui::PanelPadding;
    const int rightInnerRight = SidebarCollapsed()
        ? rightInnerLeft + Ui::MinRightWidth - Ui::PanelPadding * 2
        : actualRightInnerRight;
    // The final rail is fixed at the right edge. Keep its button stationary even
    // while the rest of the sidebar moves, avoiding missed releases and trails.
    const int rightRailMargin = (Ui::CollapsedRightWidth - Ui::IconButtonSize) / 2;
    const int railToggleLeft = width - Ui::Gap - Ui::CollapsedRightWidth + rightRailMargin;
    const bool aiExpandedToggle = monitor && aiVisible_;
    const int toggleLeft = aiExpandedToggle ? aiToggleLeft : railToggleLeft;
    const int toggleTop = aiExpandedToggle ? aiHeaderRowTop : (headerTop + 2);
    batch.Move(rightPanelToggleButton_, toggleLeft, toggleTop, Ui::IconButtonSize, Ui::IconButtonSize, TRUE);
    const int tabGap = Ui::Space;
    const int tabRightLimit = SidebarCollapsed()
        ? (rightLeft + Ui::MinRightWidth - rightRailMargin - Ui::IconButtonSize - rightRailMargin)
        : (toggleLeft - rightRailMargin);
    const int tabAreaWidth = std::max(0, tabRightLimit - rightInnerLeft);
    const int tabWidth = std::max(Ui::Scale(36), std::min(Ui::SegmentWidth, (tabAreaWidth - tabGap * 2) / 3));
    batch.Move(commandHeader_, rightInnerLeft, headerTop + Ui::Scale(2), tabWidth, Ui::SegmentHeight, TRUE);
    batch.Move(sftpTabButton_, rightInnerLeft + tabWidth + tabGap, headerTop + Ui::Scale(2), tabWidth,
               Ui::SegmentHeight, TRUE);
    batch.Move(xferTabButton_, rightInnerLeft + (tabWidth + tabGap) * 2, headerTop + Ui::Scale(2), tabWidth, Ui::SegmentHeight, TRUE);
    const int footerTop = sideCardBottom - Ui::PanelPadding - Ui::CompactHeight;
    notebook_.SetDeferLayout(rightPanelAnimating_ || leftPanelAnimating_ || rightPanelDragging_ || leftPanelDragging_ || windowResizing_);
    batch.Move(commandList_, rightInnerLeft, rightListTop, rightInnerRight - rightInnerLeft,
               std::max(Ui::Scale(160), sideCardBottom - Ui::PanelPadding - rightListTop), TRUE);
    const int transferBottom = sideCardBottom - Ui::PanelPadding;
    const int progressHeight = Ui::Scale(38);
    const int transferGap = tabGap;
    const int transferInset = Ui::Scale(12);
    const int sectionHeader = transferInset + Ui::Scale(18);
    const int transferTop = headerTop + Ui::Scale(2) + Ui::SegmentHeight + transferGap;
    const int sectionSpace = std::max(2, transferBottom - transferTop - progressHeight - 2 * transferGap);
    const int serialHeight = std::min(xferPane_.SharedContentHeight() + sectionHeader + transferInset,
                                      std::max(1, sectionSpace - Ui::Scale(95)));
    const int tftpHeight = std::min(Ui::Scale(328), sectionSpace - serialHeight);
    transferTftpFrame_ = {rightInnerLeft, transferTop, rightInnerRight, transferTop + tftpHeight};
    transferSerialFrame_ = {rightInnerLeft, transferTftpFrame_.bottom + transferGap, rightInnerRight,
                            transferTftpFrame_.bottom + transferGap + serialHeight};
    const int paneWidth = std::max(1, rightInnerRight - rightInnerLeft - 2 * transferInset);
    batch.Move(tftpPane_.Handle(), rightInnerLeft + transferInset, transferTop + sectionHeader,
               paneWidth, std::max(1, tftpHeight - sectionHeader - transferInset), TRUE);
    batch.Move(xferPane_.Handle(), rightInnerLeft + transferInset, transferSerialFrame_.top + sectionHeader,
               paneWidth, std::max(1, static_cast<int>(transferSerialFrame_.bottom - transferSerialFrame_.top) - sectionHeader - transferInset), TRUE);
    const int sftpContentWidth = std::max(1, rightInnerRight - rightInnerLeft);
    batch.Move(sftpPath_, rightInnerLeft, rightListTop, sftpContentWidth, Ui::CompactHeight, TRUE);
    const int sftpHeaderTop = rightListTop + Ui::CompactHeight + Ui::Space;
    int nameWidth, sizeWidth, modifiedWidth;
    SftpColumnWidths(sftpContentWidth - Ui::OverlayScrollLaneWidth, nameWidth, sizeWidth, modifiedWidth);
    batch.Move(sftpNameHeader_, rightInnerLeft, sftpHeaderTop, nameWidth, Ui::CompactHeight, TRUE);
    batch.Move(sftpSizeHeader_, rightInnerLeft + nameWidth, sftpHeaderTop, sizeWidth, Ui::CompactHeight, TRUE);
    batch.Move(sftpModifiedHeader_, rightInnerLeft + nameWidth + sizeWidth, sftpHeaderTop, modifiedWidth,
               Ui::CompactHeight, TRUE);
    const int sftpListTop = sftpHeaderTop + Ui::CompactHeight + Ui::Scale(2);
    const int transferListHeight = sftpTransferExpanded_ ? Ui::SftpTransferDrawerHeight : 0;
    const int transferHeaderTop = footerTop - Ui::Gap - progressHeight;
    const int transferListTop = transferHeaderTop - (sftpTransferExpanded_ ? Ui::Gap + transferListHeight : 0);
    const int sftpListBottom = transferListTop - Ui::Gap;
    batch.Move(sharedTransferProgress_, rightInnerLeft,
               sftpPanelVisible_ ? transferHeaderTop : transferBottom - progressHeight,
               rightInnerRight - rightInnerLeft, progressHeight, TRUE);
    const int sftpInset = Ui::Scale(2);
    batch.Move(sftpList_, rightInnerLeft + sftpInset, sftpListTop + sftpInset,
               std::max(1, sftpContentWidth - sftpInset * 2),
               std::max(Ui::SftpTableRowHeight, sftpListBottom - sftpListTop - sftpInset * 2), TRUE);
    const int clearWidth = 64;
    batch.Move(sftpTransferToggleButton_, rightInnerLeft, transferHeaderTop,
               std::max(80, sftpContentWidth - clearWidth - Ui::Space), Ui::CompactHeight, TRUE);
    batch.Move(sftpClearTransfersButton_, rightInnerRight - clearWidth, transferHeaderTop, clearWidth,
               Ui::CompactHeight, TRUE);
    batch.Move(sftpTransferList_, rightInnerLeft, transferListTop, sftpContentWidth,
               transferListHeight, TRUE);
    const int sftpAvailable = rightInnerRight - rightInnerLeft - Ui::Gap * 3;
    int sftpIndex = 0;
    for (HWND button : {sftpUpButton_, sftpRefreshButton_, sftpUploadButton_, sftpDownloadButton_}) {
        const int footerX = rightInnerLeft + sftpAvailable * sftpIndex / 4 + Ui::Gap * sftpIndex;
        const int end = rightInnerLeft + sftpAvailable * (sftpIndex + 1) / 4 + Ui::Gap * sftpIndex;
        batch.Move(button, footerX, footerTop, end - footerX, Ui::CompactHeight, TRUE);
        ++sftpIndex;
    }

    batch.Move(status_, leftInnerLeft,
               sideCardBottom - Ui::PanelPadding - Ui::CompactHeight - Ui::Space - statusHeight_,
               leftInnerRight - leftInnerLeft, statusHeight_, TRUE);
    // Visibility and final geometry must be committed together. Showing a child
    // here with ShowWindow would expose its old bounds before the batch applies.
    QueueSidebarVisibility(batch, sftpContentWidth);
    batch.Commit();
    if (boardSmokeVisible_) {
        const auto content = boardSmokePane_.ContentBounds();
        SetWindowPos(terminal_, HWND_TOP, content.left, content.top,
                     std::max(1L, content.right - content.left), std::max(1L, content.bottom - content.top),
                     SWP_NOACTIVATE);
        ShowWindow(terminal_, boardSmokePane_.TerminalSelected() ? SW_SHOW : SW_HIDE);
    }
    RECT anchor{}; GetWindowRect(status_,&anchor); aiPet_.InitialAnchor(anchor);
    aiPet_.Present(aiVisible_, petHeight != 0);
    UpdateTerminalDimensions();
}

void MainWindow::PaintWindow(HDC dc) {
    RECT client{};
    GetClientRect(window_, &client);
    const Palette colors = Colors(darkMode_);
    // WM_PAINT clips to the invalid rectangle. Skip rounded-box geometry that
    // lies completely outside it; GDI would discard those pixels anyway.
    RECT clip = client;
    const int clipKind = GetClipBox(dc, &clip);
    if (clipKind == NULLREGION) return;
    if (clipKind == ERROR) clip = client;
    FillRect(dc, &clip, windowBrush_);
    const RECT toolbar = NavigationFrame(compactNavigation_, compactNavigationWidth_);
    if (RectVisible(dc, &toolbar))
        DrawRoundedBox(dc, toolbar, UiCapsuleRadius(toolbar), colors.panel, UiPanelBorder(darkMode_));
    if (UiIsChristmas() && !IsWindowVisible(commandHint_)) {
        const int settingsLeft = client.right - Ui::Gap * 2 - Ui::IconButtonSize * 2;
        const int updateReserve = readyUpdate_ ? Ui::Scale(UpdateRestartWidth96) + Ui::Gap : 0;
        const int left = toolbar.right + Ui::Gap;
        const int right = settingsLeft - updateReserve - Ui::Gap;
        if (right - left >= Ui::Scale(84)) {
            const auto top = (toolbar.top + toolbar.bottom - Ui::Scale(38)) / 2;
            UiDrawChristmasArt(dc, ChristmasArt::Garland,
                {left, top, std::min<long>(right, left + Ui::Scale(246)), top + Ui::Scale(38)});
            if (right - left >= Ui::Scale(316))
                UiDrawChristmasArt(dc, ChristmasArt::Holly,
                    {right - Ui::Scale(39), top + Ui::Scale(9), right, top + Ui::Scale(29)});
        }
    }

    const MainLayoutMetrics layout = GetMainLayoutMetrics(client.right, client.bottom, SidebarWidth(),
                                                          SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
    const int cardTop = MainCardTop();
    RECT leftCard{Ui::Gap, cardTop, layout.leftWidth, client.bottom - Ui::Gap};
    RECT terminalFrame{layout.centerLeft, cardTop,
        layout.centerRight, layout.contentBottom};
    RECT rightCard{layout.rightLeft, cardTop,
        client.right - Ui::Gap, client.bottom - Ui::Gap};
    const auto visible = [dc](RECT box) { InflateRect(&box, 2, 2); return RectVisible(dc, &box) != FALSE; };
    if (visible(leftCard)) UiCardBox(dc, leftCard, colors.panel, UiPanelBorder(darkMode_), Ui::CardRadius, darkMode_);
    if(!leftPanelCollapsed_ && !leftPanelAnimating_) {
        const int line = leftCard.bottom - Ui::PanelPadding - Ui::CompactHeight - Ui::Space - statusHeight_ -
            Ui::Scale(Ui::StatusHeaderHeight96 / 2);
        UiSeparator(dc,leftCard.left+Ui::PanelPadding,leftCard.right-Ui::PanelPadding,line,colors.border);
    }
    if (visible(terminalFrame))
        UiCardBox(dc, terminalFrame, LiveMonitorPage() ? UiAiTheme(darkMode_).surface : colors.terminal, UiPanelBorder(darkMode_), Ui::CardRadius, darkMode_);
    if (visible(rightCard))
        UiCardBox(dc, rightCard,
                  aiVisible_ ? (darkMode_ ? colors.terminal : colors.window) : powerVisible_ ? colors.terminal : colors.panel,
                  UiPanelBorder(darkMode_), Ui::CardRadius, darkMode_);
    if (!boardSmokeVisible_ && !LiveMonitorPage() && !SidebarCollapsed() &&
        (tftpPanelVisible_ || xferPanelVisible_)) {
        const auto drawSection = [&](RECT frame, const wchar_t* title) {
            if (IsRectEmpty(&frame) || !visible(frame)) return;
            UiCardBox(dc, frame, UiTheme(darkMode_).window, colors.border, Ui::CardRadius, darkMode_);
            frame.left += Ui::Scale(12);
            frame.right -= Ui::Scale(12);
            frame.top += Ui::Scale(12);
            frame.bottom = frame.top + Ui::Scale(18);
            DrawTextSimple(dc, title, frame, colors.text, smallFont_, DT_LEFT | DT_SINGLELINE);
        };
        drawSection(transferTftpFrame_, L"TFTP");
        drawSection(transferSerialFrame_, L"串口传输");
    }
    if (LiveMonitorPage() && !SidebarCollapsed()) {
        if (aiVisible_) {
            const int topCardPadX = Ui::Scale(8);
            const int topCardPadY = Ui::Scale(6);
            const int card1Top = cardTop + Ui::PanelPadding;
            const int headerRowTop = card1Top + topCardPadY;
            const int headerSepY = headerRowTop + Ui::SegmentHeight + topCardPadY;
            const int selectorTop = headerSepY + Ui::Scale(7);
            int card1Bottom = selectorTop + Ui::CompactHeight + topCardPadY;
            if (aiSidebarTab_ == AiSidebarTab::Changes && aiChangesPane_.Handle())
                card1Bottom = headerSepY + Ui::Scale(1) + aiChangesPane_.TopCardHeight();
            RECT topCard{rightCard.left + Ui::PanelPadding, card1Top, rightCard.right - Ui::PanelPadding, card1Bottom};
            if (topCard.right > topCard.left && topCard.bottom > topCard.top && visible(topCard)) {
                DrawRoundedBox(dc, topCard, Ui::Scale(8), colors.panel, colors.border);
                UiSeparator(dc, topCard.left + topCardPadX, topCard.right - topCardPadX, headerSepY, colors.border);
            }
        } else {
            UiSeparator(dc, rightCard.left + Ui::PanelPadding, rightCard.right - Ui::PanelPadding,
                        cardTop + Ui::PanelPadding + Ui::StandardHeight + Ui::Scale(2), colors.border);
        }
    } else if (!LiveMonitorPage() && !SidebarCollapsed() && sftpPanelVisible_ && sftpList_ && IsWindowVisible(sftpList_)) {
        RECT sftpFrame{};
        GetWindowRect(sftpList_, &sftpFrame);
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&sftpFrame), 2);
        InflateRect(&sftpFrame, Ui::Scale(2), Ui::Scale(2));
        if (visible(sftpFrame))
            DrawRoundedBox(dc, sftpFrame, Ui::Scale(8), colors.terminal, colors.border);
    }
}

LRESULT CALLBACK MainWindow::FrozenDragOverlayProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                                    UINT_PTR id, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, FrozenDragOverlayProc, id);
        return DefSubclassProc(window, message, wParam, lParam);
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        return TRUE;
    }
    if (message == WM_PAINT && self) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        self->PaintFrozenDragOverlay(dc);
        EndPaint(window, &paint);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void MainWindow::BeginFrozenSplitterDrag(bool showOverlay) {
    EndFrozenSplitterDrag();
    if (!window_ || !IsWindowVisible(window_)) return;
    RECT client{};
    GetClientRect(window_, &client);
    const int cardTop = MainCardTop();
    const int w = client.right;
    const int h = client.bottom - cardTop;
    if (w <= 0 || h <= 0) return;

    const MainLayoutMetrics startLayout = GetMainLayoutMetrics(client.right, client.bottom, SidebarWidth(),
        SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
    dragOrigLeftWidth_ = startLayout.leftWidth;
    dragOrigCenterLeft_ = startLayout.centerLeft;
    dragOrigCenterRight_ = startLayout.centerRight;
    dragOrigRightLeft_ = startLayout.rightLeft;
    dragSnapshotTop_ = cardTop;
    dragSnapshotWidth_ = w;
    dragSnapshotHeight_ = h;

    POINT origin{0, cardTop};
    ClientToScreen(window_, &origin);
    HDC screenDc = GetDC(nullptr);
    if (screenDc) {
        dragSnapshotDc_ = CreateCompatibleDC(screenDc);
        dragSnapshotBmp_ = CreateCompatibleBitmap(screenDc, w, h);
        if (dragSnapshotDc_ && dragSnapshotBmp_) {
            dragSnapshotOldBmp_ = SelectObject(dragSnapshotDc_, dragSnapshotBmp_);
            BitBlt(dragSnapshotDc_, 0, 0, w, h, screenDc, origin.x, origin.y, SRCCOPY);
        }
        ReleaseDC(nullptr, screenDc);
    }
    if (!dragFrozenOverlay_) {
        dragFrozenOverlay_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_CLIPSIBLINGS,
            0, cardTop, w, h, window_, nullptr, instance_, nullptr);
        if (dragFrozenOverlay_)
            SetWindowSubclass(dragFrozenOverlay_, FrozenDragOverlayProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    if (dragFrozenOverlay_ && showOverlay) {
        // Keep the real sidebar buttons visible and clickable during a reversal.
        // Clipping the overlay preserves the buttons' existing focus order.
        HRGN overlayRegion = CreateRectRgn(0, 0, w, h);
        if (!overlayRegion) return;
        for (HWND toggle : {connectionHeader_, rightPanelToggleButton_}) {
            RECT bounds{};
            if (!IsWindowVisible(toggle) || !GetWindowRect(toggle, &bounds)) continue;
            OffsetRect(&bounds, -origin.x, -origin.y);
            HRGN toggleRegion = CreateRectRgnIndirect(&bounds);
            const int result = toggleRegion ? CombineRgn(overlayRegion, overlayRegion, toggleRegion, RGN_DIFF) : ERROR;
            if (toggleRegion) DeleteObject(toggleRegion);
            if (result == ERROR) {
                DeleteObject(overlayRegion);
                return;
            }
        }
        if (!SetWindowRgn(dragFrozenOverlay_, overlayRegion, FALSE)) {
            DeleteObject(overlayRegion);
            return;
        }
        SetWindowPos(dragFrozenOverlay_, HWND_TOP, 0, cardTop, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
        InvalidateRect(dragFrozenOverlay_, nullptr, FALSE);
        UpdateWindow(dragFrozenOverlay_);
    }
}

void MainWindow::EndFrozenSplitterDrag() {
    boardDragDivider_ = -1;
    if (dragFrozenOverlay_ && IsWindow(dragFrozenOverlay_))
        ShowWindow(dragFrozenOverlay_, SW_HIDE);
    if (dragSnapshotOldBmp_ && dragSnapshotDc_) SelectObject(dragSnapshotDc_, dragSnapshotOldBmp_);
    if (dragSnapshotBmp_) DeleteObject(dragSnapshotBmp_);
    if (dragSnapshotDc_) DeleteDC(dragSnapshotDc_);
    dragSnapshotOldBmp_ = nullptr;
    dragSnapshotBmp_ = nullptr;
    dragSnapshotDc_ = nullptr;
    dragSnapshotWidth_ = 0;
    dragSnapshotHeight_ = 0;
}

void MainWindow::PaintFrozenDragOverlay(HDC dc) {
    RECT overlay{};
    GetClientRect(dragFrozenOverlay_, &overlay);
    if (overlay.right <= 0 || overlay.bottom <= 0) return;
    UiBufferedPaint buffered(dc, overlay);
    HDC buf = buffered.Dc();
    const Palette colors = Colors(darkMode_);
    FillRect(buf, &overlay, windowBrush_);

    const int fullHeight = dragSnapshotTop_ + overlay.bottom;
    const MainLayoutMetrics cur = GetMainLayoutMetrics(overlay.right, fullHeight, SidebarWidth(),
        SidebarCollapsed(), rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
    const int inset = Ui::Scale(2);

    auto drawCardSnapshot = [&](RECT box, int origLeft, int origRight, COLORREF fillColor, bool anchorRight) {
        DrawRoundedBox(buf, box, Ui::CardRadius, fillColor, UiPanelBorder(darkMode_));
        if (!dragSnapshotDc_) return;
        const int curInnerW = static_cast<int>(box.right - box.left) - inset * 2;
        const int origInnerW = (origRight - origLeft) - inset * 2;
        const int copyW = std::min(curInnerW, origInnerW);
        const int copyH = std::min(static_cast<int>(box.bottom - box.top) - inset * 2,
                                   dragSnapshotHeight_ - static_cast<int>(box.top) - inset * 2);
        if (copyW > 0 && copyH > 0) {
            const int dstX = anchorRight ? static_cast<int>(box.right) - inset - copyW : static_cast<int>(box.left) + inset;
            const int srcX = anchorRight ? origRight - inset - copyW : origLeft + inset;
            BitBlt(buf, dstX, box.top + inset, copyW, copyH,
                   dragSnapshotDc_, srcX, box.top + inset, SRCCOPY);
        }
    };

    const int bottom = overlay.bottom - Ui::Gap;
    const RECT leftCard{Ui::Gap, 0, cur.leftWidth, bottom};
    drawCardSnapshot(leftCard, Ui::Gap, dragOrigLeftWidth_, colors.panel, false);

    if (boardDragDivider_ >= 0) {
        const auto& pane = boardDragPane_;
        const int divider = pane.left + boardDragDivider_;
        const int original = pane.left + boardDragStartDivider_;
        const int gap = boardSmokePane_.DividerGap();
        const int top = pane.top - dragSnapshotTop_;
        const int paneBottom = pane.bottom - dragSnapshotTop_;
        const auto fill = UiAiTheme(darkMode_).surface;
        drawCardSnapshot({pane.left, top, divider, paneBottom}, pane.left, original, fill, false);
        drawCardSnapshot({divider + gap, top, pane.right, paneBottom}, original + gap, pane.right, fill, true);
        return;
    }

    const RECT centerCard{cur.centerLeft, 0, cur.centerRight, cur.contentBottom - dragSnapshotTop_};
    drawCardSnapshot(centerCard, dragOrigCenterLeft_, dragOrigCenterRight_,
                     LiveMonitorPage() ? UiAiTheme(darkMode_).surface : colors.terminal,
                     leftPanelDragging_ || leftPanelAnimating_);

    if (cur.rightLeft < overlay.right - Ui::Gap) {
        const RECT rightCard{cur.rightLeft, 0, overlay.right - Ui::Gap, bottom};
        drawCardSnapshot(rightCard, dragOrigRightLeft_, dragSnapshotWidth_ - Ui::Gap,
                         aiVisible_ ? (darkMode_ ? colors.terminal : colors.window) : powerVisible_ ? colors.terminal : colors.panel,
                         true);
    }
}

void MainWindow::DrawOwnerItem(const DRAWITEMSTRUCT& source) {
    if (source.CtlID == IdCommandDragGhost && draggingCommandIndex_ >= 0) {
        DRAWITEMSTRUCT ghost = source;
        ghost.CtlType = ODT_LISTBOX;
        ghost.CtlID = IdCommandList;
        ghost.hwndItem = commandList_;
        ghost.itemID = static_cast<UINT>(draggingCommandIndex_);
        ghost.itemState = 0;
        ghost.itemData = ~ULONG_PTR(0);
        DrawOwnerItem(ghost);
        return;
    }
    if (source.CtlType == ODT_COMBOBOX) {
        UiDrawComboItem(source, dialogFieldStyle_);
        return;
    }
    auto item = source;
    if (item.itemID == static_cast<UINT>(-1) && item.CtlType != ODT_BUTTON &&
        item.CtlType != ODT_COMBOBOX && item.CtlType != ODT_MENU && item.hwndItem != connectionHeader_) return;
    UiBufferedPaint paint(item.hDC, item.rcItem);
    item.hDC = paint.Dc();
    const Palette colors = Colors(darkMode_);
    HDC dc = item.hDC;
    RECT rect = item.rcItem;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;

    if (item.CtlType == ODT_MENU) {
        HBRUSH background = CreateSolidBrush(colors.panel);
        FillRect(dc, &rect, background);
        DeleteObject(background);
        if (item.itemData == 0) {
            HPEN separator = CreatePen(PS_SOLID, 1, colors.border);
            HPEN oldSeparator = reinterpret_cast<HPEN>(SelectObject(dc, separator));
            const int y = (rect.top + rect.bottom) / 2;
            MoveToEx(dc, rect.left + 12, y, nullptr);
            LineTo(dc, rect.right - 12, y);
            SelectObject(dc, oldSeparator);
            DeleteObject(separator);
            return;
        }
        if (selected) {
            RECT highlight = rect;
            InflateRect(&highlight, -3, -2);
            DrawRoundedBox(dc, highlight, Ui::Radius, colors.accent, colors.accent);
        }
        const bool checked = (item.itemState & ODS_CHECKED) != 0 || (item.itemID == IdMenuLocalEcho && localEchoEnabled_) ||
            (item.itemID == IdMenuTimestamp && timestampEnabled_) ||
            (item.itemID == IdMenuEncodingUtf8 && selectedCodePage_ == CP_UTF8) ||
            (item.itemID == IdMenuEncodingGbk && selectedCodePage_ == 936) ||
            (item.itemID == IdMenuEncodingGb2312 && selectedCodePage_ == 20936) ||
            (item.itemID >= IdMenuEndingCr && item.itemID <= IdMenuEndingNone &&
                static_cast<int>(item.itemID - IdMenuEndingCr) == lineEndingIndex_);
        RECT check{rect.left + 10, rect.top, rect.left + 34, rect.bottom};
        if (checked)
            DrawTextSimple(dc, L"✓", check, colors.accent, uiFont_, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT textRect{rect.left + 38, rect.top, rect.right - 12, rect.bottom};
        const auto* label = reinterpret_cast<const wchar_t*>(item.itemData);
        const COLORREF menuText = item.itemID == IdMenuSftpDelete ? colors.danger : colors.text;
        DrawTextSimple(dc, label ? label : L"", textRect,
                       (item.itemState & ODS_DISABLED) ? colors.muted
                       : selected                      ? RGB(255, 255, 255)
                                                       : menuText,
                       uiFont_, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    if (item.CtlID == IdSharedTransferProgress) {
        HBRUSH outsideBrush = CreateSolidBrush(colors.panel);
        FillRect(dc, &rect, outsideBrush);
        DeleteObject(outsideBrush);
        const auto serial = xfer_.State();
        const auto& tftp = tftpPane_.Transfers();
        if (sftpPanelVisible_) {
            const auto& transfers = sftp_.Transfers();
            auto selected = std::find_if(transfers.begin(), transfers.end(), [](const auto& task) {
                return task.state == SftpTransferState::Running;
            });
            if (selected == transfers.end() && !transfers.empty()) selected = transfers.end() - 1;
            std::wstring label = L"传输进度";
            int percent = -1;
            bool running = false;
            COLORREF ink = colors.text;
            if (selected != transfers.end()) {
                label = (selected->direction == SftpTransferDirection::Upload ? L"上传 · " : L"下载 · ") + selected->name;
                running = selected->state == SftpTransferState::Running;
                percent = selected->state == SftpTransferState::Completed ? 100 : selected->percent;
                if (selected->state == SftpTransferState::Failed) { label = L"失败 · " + label; ink = colors.danger; }
                else if (selected->state == SftpTransferState::Canceled) label = L"已取消 · " + label;
                else if (selected->state == SftpTransferState::Queued) label = L"等待中 · " + label;
                else if (percent >= 0) label = std::to_wstring(percent) + L"% · " + label;
            }
            RECT caption{rect.left + Ui::Scale(8), rect.top, rect.right - Ui::Scale(8), rect.bottom - Ui::Scale(12)};
            DrawTextSimple(dc, label, caption, ink, smallFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            UiDrawProgressBar(dc, caption.left, rect.bottom - Ui::Scale(9), caption.right, Ui::Dpi,
                              static_cast<uint64_t>(std::clamp(percent, 0, 100)), percent >= 0 ? 100 : 0,
                              running, colors.border, ink == colors.danger ? colors.danger : colors.accent);
            UiButtonKeyboardFocus(dc, rect, item.itemState, Ui::Dpi, UiFocusInk(darkMode_));
            return;
        }
        const size_t count = tftp.size() + (serial.busy ? 1 : 0);
        const size_t selected = count ? transferProgressSelection_ % count : 0;
        std::wstring label = L"传输进度";
        uint64_t bytes = 0, total = 0;
        if (selected < tftp.size()) {
            const auto& task = tftp[selected];
            label = L"TFTP";
            if (!task.tftpName.empty()) {
                label += L" · " + MultiByteToWide(reinterpret_cast<const uint8_t*>(task.tftpName.data()),
                                                   task.tftpName.size(), CP_UTF8);
            }
            bytes = task.sentBytes;
            total = task.totalBytes;
        } else if (serial.busy || serial.success) {
            label = L"串口传输";
            bytes = serial.bytes;
            total = serial.total;
            if (!serial.busy && serial.success) total = bytes = std::max<uint64_t>(1, bytes);
        }
        if (count > 1) label = std::to_wstring(selected + 1) + L" / " + std::to_wstring(count) + L" · " + label;
        if (total > 0) label = std::to_wstring(static_cast<unsigned>(100.0 * std::min(bytes, total) / total)) + L"% · " + label;
        else if (count) label += L" · " + std::to_wstring(bytes) + L" 字节";
        RECT caption{rect.left + Ui::Scale(8), rect.top, rect.right - Ui::Scale(8), rect.bottom - Ui::Scale(12)};
        DrawTextSimple(dc, label, caption, colors.text, smallFont_, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        UiDrawProgressBar(dc, caption.left, rect.bottom - Ui::Scale(9), caption.right, Ui::Dpi,
                          bytes, total, count != 0, colors.border, colors.accent);
        UiButtonKeyboardFocus(dc, rect, item.itemState, Ui::Dpi, UiFocusInk(darkMode_));
        return;
    }
    if (item.CtlType == ODT_STATIC && item.CtlID == IdSftpPath) {
        HBRUSH outsideBrush = CreateSolidBrush(colors.panel);
        FillRect(dc, &rect, outsideBrush);
        DeleteObject(outsideBrush);
        DrawRoundedBox(dc, rect, Ui::Radius, colors.terminal, colors.border);
        sftpBreadcrumbHits_.clear();
        const std::wstring visibleText = ControlText(item.hwndItem);
        if (visibleText != sftp_.Directory() || sftp_.Directory().empty()) {
            RECT textRect = rect;
            textRect.left += 10;
            textRect.right -= 10;
            DrawTextSimple(dc, visibleText, textRect, colors.muted, smallFont_,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
            return;
        }
        const std::vector<SftpBreadcrumb> crumbs = BuildSftpBreadcrumbs(sftp_.Directory());
        HFONT oldFont = reinterpret_cast<HFONT>(SelectObject(dc, smallFont_));
        std::vector<int> widths;
        int totalWidth = 0;
        for (const SftpBreadcrumb& crumb : crumbs) {
            SIZE size{};
            GetTextExtentPoint32W(dc, crumb.label.c_str(), static_cast<int>(crumb.label.size()), &size);
            widths.push_back(size.cx + Ui::Section);
            totalWidth += size.cx + Ui::Section;
        }
        SelectObject(dc, oldFont);
        const int available = std::max(1,
            static_cast<int>(rect.right - rect.left) - 20);
        std::vector<int> display;
        if (totalWidth <= available || crumbs.size() <= 2) {
            for (size_t index = 0; index < crumbs.size(); ++index)
                display.push_back(static_cast<int>(index));
        } else {
            display.push_back(0);
            display.push_back(-1);
            int used = widths.front() + 32;
            std::vector<int> suffix;
            for (int index = static_cast<int>(crumbs.size()) - 1; index > 0; --index) {
                if (used + widths[static_cast<size_t>(index)] > available && !suffix.empty()) break;
                suffix.push_back(index);
                used += widths[static_cast<size_t>(index)];
            }
            std::reverse(suffix.begin(), suffix.end());
            display.insert(display.end(), suffix.begin(), suffix.end());
        }
        int x = rect.left + 10;
        for (size_t displayIndex = 0; displayIndex < display.size() && x < rect.right - 10; ++displayIndex) {
            const int crumbIndex = display[displayIndex];
            const int width = crumbIndex < 0 ? 24 : widths[static_cast<size_t>(crumbIndex)];
            RECT labelRect{x, rect.top,
                std::min(static_cast<int>(rect.right) - 10, x + width), rect.bottom};
            if (crumbIndex < 0) {
                DrawTextSimple(dc, L"…", labelRect, colors.muted, smallFont_,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            } else {
                SftpBreadcrumbHit hit{labelRect, crumbs[static_cast<size_t>(crumbIndex)].path};
                sftpBreadcrumbHits_.push_back(hit);
                const bool hovered = hoveredSftpBreadcrumb_ ==
                    static_cast<int>(sftpBreadcrumbHits_.size()) - 1;
                DrawTextSimple(dc, crumbs[static_cast<size_t>(crumbIndex)].label, labelRect,
                    hovered ? UiAccentInk(darkMode_) : colors.text, smallFont_,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            x = labelRect.right;
            if (displayIndex + 1 < display.size()) {
                RECT chevron{x, rect.top,
                    std::min(static_cast<int>(rect.right) - 10, x + Ui::Space), rect.bottom};
                DrawChevronHorizontal(dc, chevron, colors.muted, true);
                x = chevron.right;
            }
        }
        return;
    }

    if (item.CtlID >= IdShortcutRecord && item.CtlID < IdShortcutRecord + shortcuts::Count &&
        (item.CtlType == ODT_STATIC || item.CtlType == ODT_BUTTON)) {
        HBRUSH outsideBrush = CreateSolidBrush(colors.panel);
        FillRect(dc, &rect, outsideBrush);
        DeleteObject(outsideBrush);
        const bool recording = GetPropW(item.hwndItem, L"SerialCtl.ShortcutRecording") != nullptr;
        DrawRoundedBox(dc, rect, Ui::Radius, colors.terminal, recording ? colors.accent : colors.border);
        RECT textRect = rect;
        textRect.left += Ui::Scale(8);
        textRect.right -= Ui::Scale(8);
        const std::wstring text = ControlText(item.hwndItem);
        const COLORREF ink = recording ? UiAccentInk(darkMode_) : (text == L"未设置" ? colors.muted : colors.text);
        DrawTextSimple(dc, text, textRect, ink, uiFont_,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        UiButtonKeyboardFocus(dc, rect, item.itemState, Ui::Dpi, UiFocusInk(darkMode_));
        return;
    }

    if (item.CtlType == ODT_BUTTON) {
        const int id = static_cast<int>(item.CtlID);
        const bool enabled = IsWindowEnabled(item.hwndItem) != FALSE;
        const bool hovered = GetPropW(item.hwndItem, Ui::HoverProperty) != nullptr;
        COLORREF outside = (id == IdTheme || id == IdSettings || id == IdUpdateRestart) ? colors.window : colors.panel;
        if (LiveMonitorPage() && (id == IdAiWrap || id == IdRightPanelToggle ||
                id == IdAiCompileTab || id == IdAiTerminalTab || id == IdAiChangesTab)) {
            outside = aiVisible_
                ? (SidebarCollapsed() ? (darkMode_ ? colors.terminal : colors.window) : colors.panel)
                : colors.terminal;
        }
        if (id == IdAiExecCopy)
            outside = colors.panel;
        if (id == IdCommandTab || id == IdSftpTab || id == IdXferTab) outside = colors.panel;
        if (IsToolbarButton(id) && id != IdSettings) outside = colors.panel;
        HBRUSH outsideBrush = CreateSolidBrush(outside);
        FillRect(dc, &rect, outsideBrush);
        DeleteObject(outsideBrush);
        if (IsToolbarButton(id) && id != IdSettings) {
            // Restore the NavigationFrame capsule backdrop (with windowBrush_ outside its
            // curved corners) uniformly for navigation items so mode changes or partial
            // repaints never expose square panel patches.
            FillRect(dc, &rect, windowBrush_);
            RECT frame = NavigationFrame(compactNavigation_, compactNavigationWidth_);
            POINT origin{}; MapWindowPoints(item.hwndItem, window_, &origin, 1);
            OffsetRect(&frame, -origin.x, -origin.y);
            DrawRoundedBox(dc, frame, UiCapsuleRadius(frame), colors.panel, UiPanelBorder(darkMode_));
            const bool down = pressed && enabled;
            const bool inverse = darkMode_ || down;
            const COLORREF ink = !enabled ? colors.muted : down ? RGB(255, 255, 255) : colors.text;
            const COLORREF fill = down ? colors.accent : enabled && hovered ? colors.panelAlt : colors.panel;
            if (fill != colors.panel)
                DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), fill, fill);
            const ToolbarIcon icon = id == IdAi ? ToolbarIcon::Ai :
                (id == IdCmd || id == IdBoardSmoke) ? ToolbarIcon::Cmd : id == IdPower ? ToolbarIcon::Power :
                static_cast<ToolbarIcon>(id - IdSsh);
            const int size = std::min(Ui::Scale(24), static_cast<int>(rect.right - rect.left));
            const int top = (rect.top+rect.bottom-size)/2;
            const int iconLeft = compactNavigation_ ? (rect.left + rect.right - size) / 2 : rect.left + Ui::Scale(12);
            RECT iconRect{iconLeft, top, iconLeft+size, top+size};
            toolbarIcons_.Draw(dc, icon, iconRect, inverse);
            RECT textRect = rect;
            textRect.left += Ui::Scale(44);
            textRect.right -= Ui::Scale(12);
            if (!compactNavigation_)
                DrawTextSimple(dc, ControlText(item.hwndItem), textRect, ink,
                    uiFont_, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend)));
            return;
        }
        if (id == IdTheme || id == IdSettings) {
            const auto visual = UiFlatIconVisual(UiTheme(darkMode_), colors.window, enabled, pressed, hovered);
            if (visual.fill != colors.window)
                DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), visual.fill, visual.fill);
            const int size = Ui::Scale(Ui::UtilityGlyphSize);
            const int left = (rect.left + rect.right - size) / 2;
            const int top = (rect.top + rect.bottom - size) / 2;
            const RECT icon{left, top, left + size, top + size};
            if (id == IdTheme && UiIsChristmas())
                UiDrawChristmasArt(dc, ChristmasArt::Tree, icon);
            else
                toolbarIcons_.Draw(dc, id == IdSettings ? ToolbarIcon::Settings
                                       : darkMode_ ? ToolbarIcon::Sun : ToolbarIcon::Moon, icon, darkMode_);
            UiButtonKeyboardFocus(dc, rect, item.itemState, Ui::Dpi, UiFocusInk(darkMode_));
            return;
        }
        if (id == IdConnectionHeader) {
            const auto visual=UiFlatIconVisual(UiTheme(darkMode_),outside,enabled,pressed,hovered);
            if(visual.fill!=outside) DrawRoundedBox(dc,rect,UiCapsuleRadius(rect),visual.fill,visual.fill);
            if(leftPanelCollapsed_) DrawChevronHorizontal(dc,rect,visual.ink,true);
            else {
                const int size=Ui::Scale(Ui::UtilityGlyphSize);
                const int x=rect.left+(rect.right-rect.left-size)/2, y=rect.top+(rect.bottom-rect.top-size)/2;
                UiDrawGlyph(dc,{x,y,x+size,y+size},visual.ink,UiGlyph::SessionList);
            }
            UiButtonKeyboardFocus(dc,rect,item.itemState,Ui::Dpi,UiFocusInk(darkMode_));
            return;
        }
        if (id == IdRightPanelToggle) {
            const auto visual = UiFlatIconVisual(UiTheme(darkMode_), outside, enabled, pressed, hovered);
            if (visual.fill != outside)
                DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), visual.fill, visual.fill);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend)));
            DrawChevronHorizontal(dc, rect, visual.ink,
                                  (powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) ||
                                      rightPanelAutoCollapsed_);
            return;
        }
        if (id == IdDisconnectAll) {
            const auto visual = UiButtonVisual(UiTheme(darkMode_), enabled, pressed, hovered);
            DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), visual.fill, visual.border);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend)));
            DrawTextSimple(dc, ControlText(item.hwndItem), UiCapsuleContentRect(rect, Ui::Dpi),
                           !enabled  ? colors.muted
                           : pressed ? visual.ink
                                     : colors.danger,
                           uiFont_, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            return;
        }
        if (id == IdDisconnect || id == IdReconnect) {
            const bool close = id == IdDisconnect && reinterpret_cast<UINT_PTR>(GetPropW(item.hwndItem, UiButtonGlyphProperty)) ==
                static_cast<UINT_PTR>(UiGlyph::Close) + 1;
            const COLORREF ink=!enabled?colors.muted:id==IdReconnect?(darkMode_?RGB(48,209,88):RGB(28,137,61)):close?colors.muted:colors.danger;
            const auto v=UiFlatIconVisual(UiTheme(darkMode_),colors.panel,enabled,pressed,hovered);
            if(v.fill!=colors.panel) UiRoundedSurface(dc,rect,v.fill,v.fill,UiCapsuleRadius(rect),Ui::Dpi);
            UiDrawButtonGlyph(dc,item,ink,Ui::Dpi);
            UiButtonKeyboardFocus(dc,rect,item.itemState,Ui::Dpi,ink); return;
        }
        if (id == IdCommandTab || id == IdSftpTab || id == IdXferTab) {
            const bool active = (id == IdXferTab) ? (xferPanelVisible_ || tftpPanelVisible_)
                              : (id == IdSftpTab) ? sftpPanelVisible_
                              : (!xferPanelVisible_ && !sftpPanelVisible_ && !tftpPanelVisible_);
            const auto visual = UiButtonVisual(UiTheme(darkMode_), enabled, pressed, hovered);
            const auto tabFill = pressed ? visual.fill : (active || hovered) ? colors.panelAlt : colors.panel;
            if (tabFill != colors.panel)
                DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), tabFill, tabFill);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend)));
            DrawTextSimple(dc, ControlText(item.hwndItem), UiCapsuleContentRect(rect, Ui::Dpi), visual.ink, uiFont_,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            return;
        }
        if (id == IdAiCompileTab || id == IdAiTerminalTab || id == IdAiChangesTab) {
            const bool active = (id == IdAiCompileTab && aiSidebarTab_ == AiSidebarTab::Compile)
                             || (id == IdAiTerminalTab && aiSidebarTab_ == AiSidebarTab::Terminal)
                             || (id == IdAiChangesTab && aiSidebarTab_ == AiSidebarTab::Changes);
            const auto visual = UiButtonVisual(UiTheme(darkMode_), enabled, pressed, hovered, active);
            DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), visual.fill, visual.border);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (active || pressed)));
            DrawTextSimple(dc, ControlText(item.hwndItem), UiCapsuleContentRect(rect, Ui::Dpi), visual.ink, uiFont_,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            return;
        }
        if (id == IdSftpNameHeader || id == IdSftpSizeHeader || id == IdSftpModifiedHeader) {
            const SftpSortColumn column = id == IdSftpNameHeader ? SftpSortColumn::Name :
                (id == IdSftpSizeHeader ? SftpSortColumn::Size : SftpSortColumn::Modified);
            const bool active = sftp_.SortColumn() == column;
            HBRUSH background = CreateSolidBrush(hovered ? colors.accentSoft : colors.panel);
            FillRect(dc, &rect, background);
            DeleteObject(background);
            RECT textRect = rect;
            textRect.left += Ui::Space;
            textRect.right -= active ? 22 : Ui::Space;
            DrawTextSimple(dc, ControlText(item.hwndItem), textRect,
                active ? UiAccentInk(darkMode_) : colors.muted, smallFont_,
                id == IdSftpNameHeader ? DT_LEFT | DT_VCENTER | DT_SINGLELINE :
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            if (active) DrawSortChevron(dc, rect, UiAccentInk(darkMode_), sftp_.SortAscending());
            return;
        }
        if (id == IdSftpTransferToggle) {
            HBRUSH background = CreateSolidBrush(hovered ? colors.accentSoft : colors.panel);
            FillRect(dc, &rect, background);
            DeleteObject(background);
            RECT textRect = rect;
            textRect.left += Ui::Space;
            textRect.right -= 28;
            DrawTextSimple(dc, ControlText(item.hwndItem), textRect, colors.text, smallFont_,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            RECT arrow = rect;
            arrow.left = arrow.right - 28;
            DrawChevronDown(dc, arrow, colors.muted);
            if (!sftpTransferExpanded_) {
                // Rotate the disclosure affordance into a right-facing chevron.
                HBRUSH erase = CreateSolidBrush(hovered ? colors.accentSoft : colors.panel);
                FillRect(dc, &arrow, erase);
                DeleteObject(erase);
                DrawChevronHorizontal(dc, arrow, colors.muted, true);
            }
            return;
        }
        if (id == IDC_HOST_REVERIFY) {
            DrawRoundedBox(dc, rect, UiCapsuleRadius(rect), pressed ? colors.accent : hovered ? colors.panelAlt : colors.panel,
                           pressed ? colors.accent : hovered ? colors.panelAlt : colors.panel);
            DrawTextSimple(dc, ControlText(item.hwndItem), UiCapsuleContentRect(rect, Ui::Dpi),
                !enabled ? colors.muted : pressed ? RGB(255, 255, 255) : UiAccentInk(darkMode_),
                uiFont_, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            UiButtonKeyboardFocus(dc, rect, item.itemState, Ui::Dpi, UiFocusInk(darkMode_, enabled && pressed));
            return;
        }
        if (id == IdAddCommand || id == IDC_COMMAND_ADD_STEP) {
            const auto visual = UiButtonVisual(UiTheme(darkMode_), enabled, pressed, hovered);
            DrawRoundedBox(dc, rect, UiCapsuleRadius(rect),
                           pressed   ? visual.fill
                           : hovered ? colors.panelAlt
                                     : colors.panel,
                           pressed ? visual.fill : colors.panel);
            UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend)));
            RECT icon = rect;
            auto label = id == IdAddCommand && addCommandCompact_ ? std::wstring() : ControlText(item.hwndItem);
            if (!label.empty())
                icon.right = icon.left + Ui::Scale(32);
            const COLORREF ink = !enabled ? colors.muted : pressed ? visual.ink : UiAccentInk(darkMode_);
            DrawPlusIcon(dc, icon, ink);
            RECT textRect = rect;
            textRect.left += Ui::Scale(32);
            textRect.right -= Ui::Scale(12);
            DrawTextSimple(dc, label, textRect, ink, uiFont_,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            return;
        }

        const bool flatIcon = GetPropW(item.hwndItem, L"SerialCtl.FlatIconVisual") != nullptr;
        const bool terminalBg = (id == IdAiWrap || id == IdAiExecCopy);
        const auto visual = (terminalBg || flatIcon)
            ? UiFlatIconVisual(UiTheme(darkMode_), outside, enabled, pressed, hovered)
            : UiButtonVisual(UiTheme(darkMode_), enabled, pressed, hovered, id == IDOK || id == IdUpdateRestart);
        const bool settingsTab = GetPropW(item.hwndItem, L"SerialCtl.Settings.Selected") != nullptr;
        const auto fill = settingsTab && !pressed ? colors.accentSoft : visual.fill;
        const COLORREF baseFill = (terminalBg ? outside : colors.panel);
        const bool capsuleButton = true;
        if ((!flatIcon && !terminalBg) || visual.fill != baseFill)
            DrawRoundedBox(dc, rect, UiButtonRadius(rect, capsuleButton, Ui::Dpi), fill,
                           (flatIcon || terminalBg) ? visual.fill : visual.border);
        UiButtonKeyboardFocus(dc, rect, item.itemState, GetDeviceCaps(dc, LOGPIXELSX),
                UiFocusInk(darkMode_, enabled && (pressed || id == IDOK || id == IdSend || id == IdUpdateRestart)));
        if (id == IdAiWrap && rect.right - rect.left <= Ui::CompactHeight) {
            RECT glyph = rect;
            InflateRect(&glyph, -Ui::Scale(7), -Ui::Scale(7));
            UiDrawGlyph(dc, glyph, visual.ink, UiGlyph::Wrap);
            return;
        }
        const bool utility = id == IdMenuSaveLog || id == IdMenuClear || id == IdMenuCopy || id == IdMenuPaste ||
                             id == IdMenuSelectAll || id == IdSendSelectionToAi || id == IdMenuNetworkDiagnostics ||
                             id == IdMenuCancelLogExport || id == IdMenuOpenLastManualLog;
        if (utility) {
            RECT text = rect;
            SIZE size{};
            const auto label = ControlText(item.hwndItem);
            const auto oldFont = SelectObject(dc, uiFont_);
            GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &size);
            SelectObject(dc, oldFont);
            const int group = std::min<int>(rect.right - rect.left - Ui::Scale(16), size.cx + Ui::Scale(24));
            const int start = rect.left + (rect.right - rect.left - group) / 2;
            text.left = start + Ui::Scale(24);
            text.right = rect.right - Ui::Scale(8);
            const int cy = (rect.top + rect.bottom) / 2;
            RECT icon{start, cy - Ui::Scale(9), start + Ui::Scale(18), cy + Ui::Scale(9)};
            const auto color = visual.ink;
            if (id == IdSendSelectionToAi)
                toolbarIcons_.Draw(dc, ToolbarIcon::Ai, icon, darkMode_ || (pressed && enabled));
            else
                UiDrawGlyph(dc, icon, color,
                            id == IdMenuClear             ? UiGlyph::Trash
                            : id == IdMenuCopy            ? UiGlyph::Copy
                            : id == IdMenuPaste           ? UiGlyph::Paste
                            : id == IdMenuSelectAll       ? UiGlyph::SelectAll
                            : id == IdMenuCancelLogExport ? UiGlyph::Stop
                            : id == IdMenuOpenLastManualLog ? UiGlyph::Folder
                                                          : UiGlyph::Document);
            DrawTextSimple(dc, ControlText(item.hwndItem), text, color, uiFont_,
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        } else if (!UiDrawButtonGlyph(dc, item,
                   id == IDC_SSH_HISTORY_DELETE && enabled && (pressed || hovered) ? colors.danger : visual.ink, Ui::Dpi)) {
            const auto textInk = id == IdSettingsMcpStart && enabled
                ? (mcpEmbeddedServer_ && mcpEmbeddedServer_->IsRunning() ? colors.danger :
                   (darkMode_ ? RGB(48, 209, 88) : RGB(28, 137, 61))) : visual.ink;
            DrawTextSimple(dc, ControlText(item.hwndItem), UiCapsuleContentRect(rect, Ui::Dpi), textInk, uiFont_,
                           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        return;
    }

    OverlayScrollMetrics connectionScrollMetrics;
    const bool connectionHasScroll = item.CtlID == IdConnectionList &&
        GetOverlayScrollMetrics(item.hwndItem, connectionScrollMetrics);
    RECT rowBg = rect;
    if (connectionHasScroll) {
        rowBg.right = std::min(rowBg.right, connectionScrollMetrics.lane.left);
    }
    HBRUSH background = CreateSolidBrush(colors.panel);
    FillRect(dc, &rowBg, background);
    DeleteObject(background);

    if (item.CtlID == IdConnectionList) {
        const bool hasNav = item.itemID < connectionListItems_.size();
        const CardVisualSnapshot cardVisual = hasNav
            ? BuildCardVisual(connectionListItems_[item.itemID])
            : CardVisualSnapshot{NavItemKind::Session, 0, ToolbarIcon::Cmd, L"暂无连接", L"已断开"};
        RECT card{rect.left, rect.top + Ui::Gap / 2,
                  connectionHasScroll ? std::min(rect.right, connectionScrollMetrics.lane.left) : rect.right,
                  rect.bottom - (Ui::Gap - Ui::Gap / 2)};
        DrawRoundedBox(dc, card, Ui::CardRadius, cardVisual.active ? colors.accent : colors.panelAlt,
                       cardVisual.active ? colors.accent : colors.panelAlt);
        const int iconSize = Ui::Scale(18);
        RECT icon{card.left + Ui::Scale(12), card.top + ((card.bottom - card.top) - iconSize) / 2,
                  card.left + Ui::Scale(12) + iconSize,
                  card.top + ((card.bottom - card.top) - iconSize) / 2 + iconSize};
        toolbarIcons_.Draw(dc, cardVisual.glyph, icon, darkMode_ || cardVisual.active);
        const int textLeft = icon.right + Ui::Space;
        RECT title{textLeft, card.top + Ui::Scale(3), card.right - Ui::Scale(8), card.top + Ui::Scale(25)};
        RECT subtitle{textLeft, card.top + Ui::Scale(25), card.right - Ui::Scale(8), card.bottom - Ui::Scale(3)};
        DrawTextSimple(dc, cardVisual.title,
                       title, cardVisual.active ? RGB(255, 255, 255) : colors.text, smallFont_,
                       DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT dot{textLeft, subtitle.top + Ui::Scale(5), textLeft + Ui::Scale(7), subtitle.top + Ui::Scale(12)};
        const COLORREF dotColor = cardVisual.loginPending ? (cardVisual.active || darkMode_ ? RGB(255, 214, 110) : RGB(168, 105, 0))
            : cardVisual.linkConnected ? (cardVisual.active || darkMode_ ? RGB(102, 231, 160) : RGB(25, 124, 72))
                                       : (cardVisual.active || darkMode_ ? RGB(255, 145, 145) : RGB(206, 44, 57));
        const COLORREF subColor = cardVisual.active ? RGB(255, 255, 255)
                                : cardVisual.unreadError ? colors.danger
                                : cardVisual.aiAccent ? colors.accent
                                : colors.muted;
        DrawStatusDot(dc, dot, dotColor);
        subtitle.left += Ui::Scale(14);
        DrawTextSimple(dc, cardVisual.stateText, subtitle, subColor, smallFont_,
                       DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    } else if (item.CtlID == IdCommandList && item.itemID < macro_.Items().size()) {
        const bool ghost = source.itemData == ~ULONG_PTR(0);
        const bool sourceDragging = !ghost && draggingCommandIndex_ == static_cast<int>(item.itemID);
        HBRUSH bg = CreateSolidBrush(colors.panel);
        FillRect(dc, &rect, bg);
        DeleteObject(bg);
        const CommandItem& command = macro_.Items()[item.itemID];
        OverlayScrollMetrics scrollMetrics;
        const int rightInset = GetOverlayScrollMetrics(item.hwndItem, scrollMetrics) ?
            Ui::OverlayScrollLaneWidth : 0;
        RECT card{rect.left, rect.top + Ui::Gap / 2, rect.right - rightInset, rect.bottom - (Ui::Gap - Ui::Gap / 2)};
        const COLORREF cardFill = ghost ? (commandDragInside_ ? colors.accent : colors.muted)
                                         : sourceDragging ? colors.panel : colors.panelAlt;
        const COLORREF mainInk = ghost ? RGB(255, 255, 255) : sourceDragging ? colors.muted : colors.text;
        const COLORREF secondaryInk = ghost ? RGB(255, 255, 255) : colors.muted;
        DrawRoundedBox(dc, card, Ui::CardRadius, cardFill,
                       ghost ? cardFill : sourceDragging ? colors.border : selected ? colors.muted : colors.border);
        const int cy = (card.top + card.bottom) / 2;
        RECT marker{card.left + Ui::Scale(8), cy - Ui::Scale(8), card.left + Ui::Scale(24), cy + Ui::Scale(8)};
        UiDrawGlyph(dc, marker, secondaryInk, UiGlyph::Command);
        const CommandActionRects actions = GetCommandActionRects(card);
        RECT title{card.left + Ui::Scale(32), card.top + Ui::Scale(9), actions.run.left - Ui::Space, card.top + Ui::Scale(30)};
        RECT value{card.left + Ui::Scale(32), card.top + Ui::Scale(31), actions.run.left - Ui::Space, card.bottom - Ui::Scale(6)};
        DrawTextSimple(dc, command.name, title, mainInk, uiFont_, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        const bool macro = command.commands.size() > 1;
        const std::wstring summary = ghost ?
            (commandDragInside_ && commandDropIndex_ >= 0 ? L"移至第 " + std::to_wstring(commandDropIndex_ + 1) + L" 项"
                                                          : L"松开取消") : macro ?
            L"宏 · " + std::to_wstring(command.commands.size()) + L" 条指令 · " +
                std::to_wstring(command.intervalMs) + L" ms" :
            (command.commands.empty() ? std::wstring() : command.commands.front());
        DrawTextSimple(dc, summary, value, secondaryInk, smallFont_, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);

        const bool connected = connection_ && connection_->IsConnected();
        const bool sequenceRunning = macro_.RunningIndex() >= 0;
        const bool isRunning = macro_.RunningIndex() == static_cast<int>(item.itemID);
        const bool runnable = !sourceDragging && connected && (!sequenceRunning || isRunning);
        const bool editable = !sourceDragging && !sequenceRunning;
        const bool hoverRun = hoveredCommandIndex_ == static_cast<int>(item.itemID) && hoveredCommandAction_ == 1;
        const bool hoverEdit = hoveredCommandIndex_ == static_cast<int>(item.itemID) && hoveredCommandAction_ == 2;
        const bool runDown =
            runnable && pressedCommandIndex_ == static_cast<int>(item.itemID) && pressedCommandAction_ == 1;
        const bool editDown =
            editable && pressedCommandIndex_ == static_cast<int>(item.itemID) && pressedCommandAction_ == 2;
        DrawRoundedBox(dc, actions.run, UiCapsuleRadius(actions.run),
                       ghost                  ? cardFill
                       : runDown              ? colors.accent
                       : hoverRun && runnable ? colors.panel
                                              : cardFill,
                       ghost ? cardFill : runDown ? colors.accent : cardFill);
        DrawRoundedBox(dc, actions.edit, UiCapsuleRadius(actions.edit),
                       ghost                   ? cardFill
                       : editDown              ? colors.accent
                       : hoverEdit && editable ? colors.panel
                                               : cardFill,
                       ghost ? cardFill : editDown ? colors.accent : cardFill);

        RECT runIcon = actions.run;
        InflateRect(&runIcon, -Ui::Scale(6), -Ui::Scale(6));
        UiDrawGlyph(dc, runIcon,
                    ghost || runDown ? RGB(255, 255, 255)
                    : runnable ? colors.text
                               : colors.muted,
                    isRunning ? UiGlyph::Stop : UiGlyph::Run);
        if (isRunning)
            DrawCommandProgress(dc, actions.run, macro_.Accepted(), command.commands.size(),
                colors.border, colors.accent);
        DrawEditIcon(dc, actions.edit, ghost || editDown ? RGB(255, 255, 255) : editable ? colors.muted : colors.border);
        if (!ghost && draggingCommandIndex_ >= 0 && commandDragInside_ && commandInsertIndex_ >= 0) {
            const bool above = commandInsertIndex_ == static_cast<int>(item.itemID);
            const bool belowLast = commandInsertIndex_ == static_cast<int>(macro_.Items().size()) &&
                item.itemID + 1 == macro_.Items().size();
            if (above || belowLast) {
                const int y = above ? rect.top + Ui::Gap / 4 : rect.bottom - Ui::Gap / 4;
                HPEN pen = CreatePen(PS_SOLID, std::max(2, Ui::Scale(2)), colors.accent);
                HGDIOBJ previous = SelectObject(dc, pen);
                MoveToEx(dc, card.left + Ui::Scale(4), y, nullptr);
                LineTo(dc, card.right - Ui::Scale(4), y);
                SelectObject(dc, previous);
                DeleteObject(pen);
            }
        }
    } else if (item.CtlID == IdSftpList && item.itemID < sftp_.Entries().size()) {
        const SftpEntry& entry = sftp_.Entries()[item.itemID];
        OverlayScrollMetrics scrollMetrics;
        const int rightInset = Ui::OverlayScrollLaneWidth;
        RECT row{rect.left, rect.top, rect.right - rightInset, rect.bottom};
        HBRUSH rowBrush = CreateSolidBrush(selected ? colors.accent : colors.terminal);
        FillRect(dc, &row, rowBrush);
        DeleteObject(rowBrush);
        RECT tableClient{}; GetClientRect(sftpList_, &tableClient);
        const int contentWidth = std::max(1, static_cast<int>(tableClient.right) - rightInset);
        const bool showModified = contentWidth >= 300;
        int nameWidth, sizeWidth, modifiedWidth;
        SftpColumnWidths(contentWidth, nameWidth, sizeWidth, modifiedWidth);
        RECT icon{row.left + Ui::Space, row.top, row.left + Ui::Scale(32), row.bottom};
        DrawSftpEntryIcon(dc, icon,
                          selected          ? RGB(255, 255, 255)
                          : entry.directory ? colors.accent
                                            : colors.muted,
                          entry.directory, entry.symlink);
        RECT name{row.left + Ui::Scale(36), row.top, row.left + nameWidth - Ui::Space, row.bottom};
        DrawTextSimple(dc, entry.name, name, selected ? RGB(255, 255, 255) : colors.text, uiFont_,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!entry.directory) {
            RECT size{row.left + nameWidth, row.top,
                row.left + nameWidth + sizeWidth - Ui::Space, row.bottom};
            DrawTextSimple(dc, FileSizeText(entry.size), size, selected ? RGB(235, 240, 255) : colors.muted, smallFont_,
                           DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
        if (showModified) {
            RECT modified{row.left + nameWidth + sizeWidth, row.top,
                row.right - Ui::Space, row.bottom};
            DrawTextSimple(dc, entry.modifiedText, modified, selected ? RGB(235, 240, 255) : colors.muted, smallFont_,
                           DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        HPEN divider = CreatePen(PS_SOLID, 1, colors.border);
        HPEN oldDivider = reinterpret_cast<HPEN>(SelectObject(dc, divider));
        MoveToEx(dc, row.left, row.bottom - 1, nullptr);
        LineTo(dc, row.right, row.bottom - 1);
        SelectObject(dc, oldDivider);
        DeleteObject(divider);
    } else if (item.CtlID == IdSftpTransferList && item.itemID < sftp_.Transfers().size()) {
        const SftpTransferItem& transfer = sftp_.Transfers()[item.itemID];
        OverlayScrollMetrics scrollMetrics;
        const int rightInset = GetOverlayScrollMetrics(item.hwndItem, scrollMetrics) ?
            Ui::OverlayScrollLaneWidth : 0;
        RECT row{rect.left, rect.top, rect.right - rightInset, rect.bottom};
        HBRUSH rowBrush = CreateSolidBrush(selected ? colors.accentSoft : colors.panel);
        FillRect(dc, &row, rowBrush);
        DeleteObject(rowBrush);

        RECT title{row.left + Ui::Space, row.top + 3, row.right - Ui::Space, row.top + 23};
        const std::wstring direction = transfer.direction == SftpTransferDirection::Upload ?
            L"上传 · " : L"下载 · ";
        DrawTextSimple(dc, direction + transfer.name, title, colors.text, smallFont_,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        std::wstring status;
        COLORREF statusColor = colors.muted;
        switch (transfer.state) {
        case SftpTransferState::Queued:
            status = L"等待中";
            break;
        case SftpTransferState::Running:
            if (!transfer.error.empty()) {
                status = transfer.error;
            } else {
                status = transfer.percent >= 0 ? std::to_wstring(transfer.percent) + L"%" : L"传输中";
                if (const std::wstring rate = TransferRateText(
                        transfer.bytesPerSecond, transfer.remainingSeconds); !rate.empty())
                    status += L" · " + rate;
                statusColor = colors.accent;
            }
            break;
        case SftpTransferState::Completed:
            status = L"已完成";
            statusColor = colors.accent;
            break;
        case SftpTransferState::Failed:
            status = transfer.error.empty() ? L"失败" : transfer.error;
            statusColor = colors.danger;
            break;
        case SftpTransferState::Canceled:
            status = L"已取消";
            break;
        }
        RECT subtitle{row.left + Ui::Space, row.top + Ui::Scale(20), row.right - Ui::Space, row.bottom - Ui::Scale(12)};
        DrawTextSimple(dc, status, subtitle, statusColor, smallFont_,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        const int percent = transfer.state == SftpTransferState::Completed ? 100 : transfer.percent;
        UiDrawProgressBar(dc, row.left + Ui::Space, row.bottom - Ui::Scale(10), row.right - Ui::Space, Ui::Dpi,
                          static_cast<uint64_t>(std::clamp(percent, 0, 100)), percent >= 0 ? 100 : 0,
                          transfer.state == SftpTransferState::Running, colors.border, statusColor);
    }
}

void MainWindow::SetThemeMode(UiThemeMode mode) {
    UiCurrentTheme = mode;
    darkMode_ = mode == UiThemeMode::Dark;
}

void MainWindow::ApplyTheme() {
    terminalViewport_.InvalidateRenderFrames();
    if (boardSmokePane_.Handle()) boardSmokePane_.Theme(darkMode_, Ui::Dpi, uiFont_, terminalFont_);
    xferPane_.Theme(darkMode_,Ui::Dpi,smallFont_);
    tftpPane_.Theme(darkMode_,Ui::Dpi,smallFont_);
    if (aiChangesPane_.Handle()) aiChangesPane_.Theme(darkMode_, Ui::Dpi, smallFont_);
    terminalSearchBar_.Theme(darkMode_, Ui::Dpi, smallFont_);
    notebook_.Style(darkMode_, Ui::Dpi, smallFont_, terminalFont_);
    powerPane_.Theme(darkMode_);
    for (auto& card : aiCards_) {
        if (card && card->pane) card->pane->Theme(darkMode_);
    }
    aiPet_.Theme(darkMode_);
    const Palette colors = Colors(darkMode_);
    if (windowBrush_) DeleteObject(windowBrush_);
    if (panelBrush_) DeleteObject(panelBrush_);
    if (terminalBrush_) DeleteObject(terminalBrush_);
    windowBrush_ = CreateSolidBrush(colors.window);
    panelBrush_ = CreateSolidBrush(colors.panel);
    terminalBrush_ = CreateSolidBrush(colors.terminal);
    ApplyDarkTitleBar(window_, darkMode_);
    const int iconId = darkMode_ ? IDI_APP_ICON : IDI_APP_ICON_LIGHT;
    HICON largeIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(iconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    HICON smallIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(iconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(largeIcon));
    SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    if (aiVisible_) {
        const COLORREF selectorBg = darkMode_ ? colors.panelAlt : colors.panel;
        UiSetControlBackdrop(powerMonitorTarget_, selectorBg);
        UiSetControlBackdrop(aiExecCombo_, selectorBg);
    } else if (powerVisible_) {
        UiSetControlBackdrop(powerMonitorTarget_, colors.terminal);
    } else {
        UiClearControlBackdrop(powerMonitorTarget_);
    }
    SetWindowTextW(themeButton_, darkMode_ ? L"切换到浅色主题"
        : UiIsChristmas() ? L"切换到深色主题" : L"切换到圣诞浅色主题");
    // Theme changes can occur inside the theme button's native notification.
    // Commit parent and children together; do not leave the pressed/focused
    // button or an inset edit frame using the previous palette until focus loss.
    RedrawWindow(window_, nullptr, nullptr,
        RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
}

void MainWindow::OpenConnectionDialog(int mode) {
    if (pendingSession_) {
        AppendStatus(L"正在连接，请等待当前连接完成。", false);
        return;
    }
    pendingMode_ = mode;
    remoteSerialBatch_.clear();
    pendingHostKeyReverify_ = false;
    if (UiDialogBoxOwned(instance_, MAKEINTRESOURCEW(IDD_CONNECTION), window_, ConnectionDialogProc,
                         reinterpret_cast<LPARAM>(this)) == IDOK) {
        if (remoteSerialBatch_.empty()) ConnectFromDialog();
        else ConnectNextRemoteSerial();
    }
    discoveryCancel_ = true;
    discoveryDialog_ = nullptr;
    ++discoveryGeneration_;
}

// The serial form can switch between local and remote. Style both sets of
// controls when opening it, so switching only changes visibility and layout.
static bool IsConnectionControlUsed(int mode, int id) {
    switch (id) {
    case IDC_SERIAL_LOCATION_LABEL: case IDC_SERIAL_LOCATION:
    case IDC_SERIAL_LABEL: case IDC_SERIAL: case IDC_REMOTE_SERIAL_IP: case IDC_REMOTE_SERIAL_CONNECT_ALL:
    case IDC_BAUD_LABEL: case IDC_BAUD: case IDC_DATABITS_LABEL: case IDC_DATABITS:
    case IDC_PARITY_LABEL: case IDC_PARITY: case IDC_STOPBITS_LABEL: case IDC_STOPBITS:
    case IDC_FLOW_LABEL: case IDC_FLOW:
        return mode == 1 || mode == 3;
    case IDC_PORT_LABEL: case IDC_PORT:
        return mode == 0 || mode == 2;
    case IDC_USER_LABEL: case IDC_USER: case IDC_PASSWORD_LABEL: case IDC_PASSWORD:
    case IDC_HOST_IDENTITY: case IDC_HOST_REVERIFY:
        return mode == 0;
    case IDC_SHARE_LABEL: case IDC_SHARE_PORT: case IDC_DIALOG_NOTE:
        return false;
    default:
        return true;
    }
}

void MainWindow::UpdateSerialPortSelector(HWND dialog, bool measureList) {
    const HWND combo = GetDlgItem(dialog, IDC_SERIAL);
    if (measureList) {
        RECT field{};
        GetWindowRect(combo, &field);
        const int fieldWidth = field.right - field.left;
        int width = fieldWidth;
        if (HDC dc = GetDC(combo)) {
            const auto font = reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0));
            const auto oldFont = font ? SelectObject(dc, font) : nullptr;
            const auto count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
            for (LRESULT i = 0; i < count; ++i) {
                const auto len = SendMessageW(combo, CB_GETLBTEXTLEN, i, 0);
                if (len <= 0 || len >= 65536) continue;
                std::wstring label(static_cast<size_t>(len) + 1, L'\0');
                SendMessageW(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(label.data()));
                SIZE extent{};
                // Shared painter insets, popup border and potential 16 px scroll lane.
                if (GetTextExtentPoint32W(dc, label.data(), static_cast<int>(len), &extent))
                    width = std::max(width, static_cast<int>(extent.cx) + Ui::Scale(40));
            }
            if (oldFont) SelectObject(dc, oldFont);
            ReleaseDC(combo, dc);
        }
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST), &monitor))
            width = std::min(width, std::max(fieldWidth,
                static_cast<int>(monitor.rcWork.right - monitor.rcWork.left) - Ui::Scale(24)));
        SendMessageW(combo, CB_SETDROPPEDWIDTH, width, 0);
    }
    UiSetControlTooltip(combo, ControlText(combo).c_str());
    const auto tip = reinterpret_cast<HWND>(GetPropW(dialog, UiControlTipsProperty));
    if (tip) SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, Ui::Scale(400));
}

INT_PTR CALLBACK MainWindow::ConnectionDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        self = reinterpret_cast<MainWindow*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
        self->initializingConnectionDialog_ = true;
        struct InitializationScope {
            bool& active;
            ~InitializationScope() { active = false; }
        } initialization{self->initializingConnectionDialog_};
        ApplyDarkTitleBar(dialog, self->darkMode_);
        for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            if (!IsConnectionControlUsed(self->pendingMode_, GetDlgCtrlID(child))) continue;
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(self->uiFont_), FALSE);
            wchar_t className[32]{};
            GetClassNameW(child, className, static_cast<int>(std::size(className)));
            if (_wcsicmp(className, L"Edit") == 0 || _wcsicmp(className, WC_COMBOBOXW) == 0) {
                if (_wcsicmp(className, L"Edit") == 0) {
                    PrepareDialogEditField(dialog, child, self);
                    SetWindowSubclass(child, DialogControlSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
                    // PrepareDialogEditField already refreshes the frame on
                    // success. Retain a fallback if the frame could not be
                    // created or registered as a window property.
                    if (!GetPropW(child, Ui::FieldFrameProperty))
                        SetWindowPos(child, nullptr, 0, 0, 0, 0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
                } else {
                    // UiStyleField performs its own SWP_FRAMECHANGED.
                    UiStyleField(child, &self->dialogFieldStyle_);
                }
            } else if (_wcsicmp(className, L"Button") == 0) {
                SetWindowSubclass(child, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
            }
        }
        if(self->pendingMode_==0) {
            self->loadedSshCredentialTarget_.clear();
            const auto add=[&](const wchar_t* cls,const wchar_t* label,int id,DWORD style) {
                auto c=CreateWindowExW(0,cls,label,WS_CHILD|WS_VISIBLE|style,0,0,1,1,dialog,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),self->instance_,nullptr);
                SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(self->uiFont_),FALSE);
                if(id==IDC_SSH_HISTORY)UiStyleField(c,&self->dialogFieldStyle_);
                else if (_wcsicmp(cls,L"BUTTON")==0 && (style & BS_TYPEMASK) == BS_AUTOCHECKBOX) UiStyleCheckBox(c,&self->dialogFieldStyle_,true);
                else if (_wcsicmp(cls,L"BUTTON")==0) SetWindowSubclass(c, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
                return c;
            };
            add(WC_COMBOBOXW,L"",IDC_SSH_HISTORY,CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL|WS_TABSTOP);
            add(L"STATIC",L"历史连接",IDC_SSH_HISTORY_LABEL,0);
            auto delBtn = add(L"BUTTON",L"删除",IDC_SSH_HISTORY_DELETE,BS_OWNERDRAW|WS_TABSTOP);
            UiSetFlatIconButton(delBtn);
            UiSetButtonGlyph(delBtn,UiGlyph::Trash,L"删除选中的历史连接");
            EnableWindow(delBtn,FALSE);
            add(L"BUTTON",L"成功后保存连接",IDC_SSH_SAVE,BS_AUTOCHECKBOX|WS_TABSTOP);
        }
        self->ConfigureConnectionDialog(dialog);
        CenterOnOwner(dialog, self->window_);
        UiRunAfterFirstPaint(dialog);
        return TRUE;
    }
    if (!self) return FALSE;
    if (message == UiFirstPaintReady) {
        if(self->pendingMode_==0) {
            auto combo=GetDlgItem(dialog,IDC_SSH_HISTORY);
            SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"历史连接…"));
            for(const auto& row:self->sshHistory_) {
                auto label=row["username"].get<std::string>()+"@"+row["host"].get<std::string>();
                label+=":"+std::to_string(row["port"].get<unsigned>());
                const auto wide=MultiByteToWide(reinterpret_cast<const uint8_t*>(label.data()),label.size(),CP_UTF8);
                SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(wide.c_str()));
            }
            SendMessageW(combo,CB_SETCURSEL,0,0);
        }
        if (self->pendingMode_ == 1) self->RefreshSerialPorts(dialog);
        else if (self->pendingMode_ == 3) SetTimer(dialog, DiscoveryTimerId, 500, nullptr);
        return TRUE;
    }
    if (message == WM_ERASEBKGND) {
        RECT client{};
        GetClientRect(dialog, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, self->panelBrush_);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT ||
        message == WM_CTLCOLORLISTBOX || message == WM_CTLCOLORBTN) {
        const Palette colors = Colors(self->darkMode_);
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, TRANSPARENT);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetTextColor(dc, GetDlgCtrlID(control) == IDC_DIALOG_ERROR ? colors.danger :
                        GetDlgCtrlID(control) == IDC_HOST_IDENTITY ? colors.muted : colors.text);
        if (GetDlgCtrlID(control) == IDC_DIALOG_ERROR || GetDlgCtrlID(control) == IDC_HOST_IDENTITY)
            SelectObject(dc, self->smallFont_);
        if (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX) {
            SetBkColor(dc, colors.terminal);
            return reinterpret_cast<INT_PTR>(self->terminalBrush_);
        }
        SetBkColor(dc, colors.panel);
        return reinterpret_cast<INT_PTR>(self->panelBrush_);
    }
    if (message == WM_DRAWITEM) {
        self->DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_MEASUREITEM) {
        reinterpret_cast<MEASUREITEMSTRUCT*>(lParam)->itemHeight = Ui::Scale(28);
        return TRUE;
    }
    if(message==WM_APP+210 && self->pendingMode_==0) {
        const auto index=static_cast<size_t>(wParam);
        if(index<self->sshHistory_.size()) {
            const auto row=self->sshHistory_[index];
            const auto wide=[](const std::string& value){return MultiByteToWide(reinterpret_cast<const uint8_t*>(value.data()),value.size(),CP_UTF8);};
            self->initializingConnectionDialog_=true;
            SetDlgItemTextW(dialog,IDC_HOST,wide(row["host"].get<std::string>()).c_str());
            SetDlgItemTextW(dialog,IDC_USER,wide(row["username"].get<std::string>()).c_str());
            SetDlgItemTextW(dialog,IDC_PORT,std::to_wstring(row["port"].get<unsigned>()).c_str());
            SetDlgItemTextW(dialog,IDC_PASSWORD,L"");
            std::wstring password;
            DWORD credentialError = ERROR_SUCCESS;
            const auto target = SshCredentialTarget(wide(row["host"].get<std::string>()), row["port"].get<unsigned>(), wide(row["username"].get<std::string>()));
            const auto result = ReadSshCredential(target, password, credentialError);
            self->loadedSshCredentialTarget_ = result == SshCredentialResult::Loaded ? target : L"";
            if (result == SshCredentialResult::Loaded) SetDlgItemTextW(dialog,IDC_PASSWORD,password.c_str());
            ClearSshSecret(password);
            SetDlgItemTextW(dialog,IDC_DIALOG_ERROR,result == SshCredentialResult::Error ?
                (L"无法读取已存密码，请手动输入（" + std::to_wstring(credentialError) + L"）").c_str() : L"");
            CheckDlgButton(dialog,IDC_SSH_SAVE,BST_CHECKED);
            SetDlgItemTextW(dialog,IDC_PORT_LABEL,L"SSH 端口");
            self->initializingConnectionDialog_=false;self->RefreshConnectionHostIdentity(dialog);
        }
        return TRUE;
    }
    if(message==WM_CONTEXTMENU && self->pendingMode_==0 && reinterpret_cast<HWND>(wParam)==GetDlgItem(dialog,IDC_SSH_HISTORY)) {
        const auto selected=SendDlgItemMessageW(dialog,IDC_SSH_HISTORY,CB_GETCURSEL,0,0);
        if(selected>0 && static_cast<size_t>(selected)<=self->sshHistory_.size()) {
            HMENU menu=CreatePopupMenu();AppendMenuW(menu,MF_STRING,1,L"删除此历史连接");POINT point{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            if(point.x==-1)GetCursorPos(&point);
            const auto choice=UiPopupMenu::Track(menu,TPM_RETURNCMD,point.x,point.y,dialog,UiFieldStyle{&self->darkMode_,self->uiFont_,Ui::Dpi});DestroyMenu(menu);
            if(choice) {
                self->DeleteSshHistoryEntry(dialog, selected - 1);
            }
        }
        return TRUE;
    }
    if (message == WM_TIMER && wParam == DiscoveryTimerId) {
        KillTimer(dialog, DiscoveryTimerId);
        if (self->pendingMode_ == 3) self->DiscoverSharedSerialPorts(dialog);
        return TRUE;
    }
    if (message == WM_TIMER && wParam == SerialScanTimerId) {
        if (self->pendingMode_ == 1) self->CompleteSerialPortScan(dialog);
        else KillTimer(dialog, SerialScanTimerId);
        return TRUE;
    }
    if (message == WM_CLOSE) {
        UiEndOwnedDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(wParam) == IDC_SERIAL &&
            (HIWORD(wParam) == CBN_SELCHANGE || HIWORD(wParam) == CBN_CLOSEUP))
            UpdateSerialPortSelector(dialog, false);
        if (LOWORD(wParam) == IDC_SERIAL_LOCATION && !self->aiRemoteConnect_ &&
            (HIWORD(wParam) == CBN_CLOSEUP ||
             (HIWORD(wParam) == CBN_SELCHANGE && !SendDlgItemMessageW(dialog, IDC_SERIAL_LOCATION, CB_GETDROPPEDSTATE, 0, 0)))) {
            const auto selected = SendDlgItemMessageW(dialog, IDC_SERIAL_LOCATION, CB_GETCURSEL, 0, 0);
            if (selected == 0 || selected == 1) {
                const int mode = selected == 0 ? 1 : 3;
                if (self->pendingMode_ != mode) {
                    KillTimer(dialog, SerialScanTimerId);
                    KillTimer(dialog, DiscoveryTimerId);
                    self->discoveryCancel_ = true;
                    self->discoveryDialog_ = nullptr;
                    ++self->discoveryGeneration_;
                    self->pendingMode_ = mode;
                    self->ConfigureConnectionDialog(dialog, false);
                    if (self->measurePaint_) UiRunAfterFirstPaint(dialog, false);
                    if (mode == 1) self->RefreshSerialPorts(dialog);
                    else SetTimer(dialog, DiscoveryTimerId, 500, nullptr);
                    RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
                }
            }
            return TRUE;
        }
        if (self->pendingMode_ == 0 && HIWORD(wParam) == EN_CHANGE &&
            (LOWORD(wParam) == IDC_HOST || LOWORD(wParam) == IDC_USER || LOWORD(wParam) == IDC_PORT) &&
            !self->initializingConnectionDialog_ && !self->loadedSshCredentialTarget_.empty()) {
            const auto target = SshCredentialTarget(ControlText(GetDlgItem(dialog,IDC_HOST)),
                ParsePositive(ControlText(GetDlgItem(dialog,IDC_PORT))),ControlText(GetDlgItem(dialog,IDC_USER)));
            if (target != self->loadedSshCredentialTarget_) {
                self->loadedSshCredentialTarget_.clear();
                SetDlgItemTextW(dialog,IDC_PASSWORD,L"");
            }
        }
        if (self->pendingMode_ == 0 && LOWORD(wParam) == IDC_SSH_HISTORY_DELETE && HIWORD(wParam) == BN_CLICKED) {
            const auto selected = SendDlgItemMessageW(dialog, IDC_SSH_HISTORY, CB_GETCURSEL, 0, 0);
            if (selected > 0 && static_cast<size_t>(selected) <= self->sshHistory_.size()) {
                self->DeleteSshHistoryEntry(dialog, selected - 1);
            }
            return TRUE;
        }
        if(self->pendingMode_==0 && LOWORD(wParam)==IDC_SSH_HISTORY && (HIWORD(wParam)==CBN_SELENDOK || HIWORD(wParam)==CBN_SELCHANGE)) {
            const auto i=SendDlgItemMessageW(dialog,IDC_SSH_HISTORY,CB_GETCURSEL,0,0);
            const bool valid=(i>0 && static_cast<size_t>(i)<=self->sshHistory_.size());
            EnableWindow(GetDlgItem(dialog,IDC_SSH_HISTORY_DELETE),valid);
            if(HIWORD(wParam)==CBN_SELENDOK && i>0)PostMessageW(dialog,WM_APP+210,i-1,0);return TRUE;
        }
        if (self->pendingMode_ == 0 &&
            (LOWORD(wParam) == IDC_HOST || LOWORD(wParam) == IDC_PORT) && HIWORD(wParam) == EN_CHANGE) {
            if (!self->initializingConnectionDialog_)
                self->RefreshConnectionHostIdentity(dialog);
        }
        const int id = LOWORD(wParam), notification = HIWORD(wParam);
        const bool remoteIpChanged = self->aiRemoteConnect_
            ? id == IDC_HOST && notification == EN_CHANGE
            : id == IDC_REMOTE_SERIAL_IP && (notification == CBN_EDITCHANGE || notification == CBN_SELENDOK ||
                (notification == CBN_SELCHANGE && !SendDlgItemMessageW(dialog, id, CB_GETDROPPEDSTATE, 0, 0)));
        if (self->pendingMode_ == 3 && remoteIpChanged) {
            if (self->initializingConnectionDialog_) return TRUE;
            ++self->discoveryGeneration_; self->discoveryCancel_ = true;
            self->pendingRemoteInstance_.clear();
            self->discoveredSerialPort_ = 0;
            self->discoveredRemoteSerialCount_ = 0;
            HWND ports = GetDlgItem(dialog, IDC_SERIAL);
            SendMessageW(ports, CB_RESETCONTENT, 0, 0);
            AddComboItems(ports, {L"输入 IP 后自动查找"}, 0);
            UpdateSerialPortSelector(dialog, true);
            SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"");
            EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
            EnableWindow(GetDlgItem(dialog, IDC_REMOTE_SERIAL_CONNECT_ALL), FALSE);
            SetTimer(dialog, DiscoveryTimerId, 500, nullptr); return TRUE;
        }
        const bool connectAll = id == IDC_REMOTE_SERIAL_CONNECT_ALL && notification == BN_CLICKED;
        if (connectAll && (self->pendingMode_ != 3 || self->aiRemoteConnect_ ||
                          !IsWindowEnabled(GetDlgItem(dialog, id)))) return TRUE;
        if (id == IDOK || id == IDC_HOST_REVERIFY || connectAll) {
            std::wstring error;
            if (!self->ReadConnectionDialog(dialog, error, connectAll)) {
                SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, error.c_str());
                InvalidateRect(GetDlgItem(dialog, IDC_DIALOG_ERROR), nullptr, TRUE);
                return TRUE;
            }
            self->pendingHostKeyReverify_ = LOWORD(wParam) == IDC_HOST_REVERIFY;
            UiEndOwnedDialog(dialog, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            UiEndOwnedDialog(dialog, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}

void MainWindow::RefreshConnectionHostIdentity(HWND dialog) {
    const auto host = Trim(ControlText(GetDlgItem(dialog, IDC_HOST)));
    unsigned port = ParsePositive(ControlText(GetDlgItem(dialog, IDC_PORT)));
    const bool saved = port > 0 && port <= 65535 &&
        !TrustedPuttyHostKey(host, static_cast<std::uint16_t>(port)).empty();
    SetDlgItemTextW(dialog, IDC_HOST_IDENTITY, saved ? L"主机身份已保存" : L"连接时核验主机身份");
}

bool MainWindow::DeleteSshHistoryEntry(HWND dialog, size_t historyIndex) {
    if (historyIndex >= sshHistory_.size()) return false;
    if (MessageBoxW(dialog, L"确定要删除此 SSH 历史连接及其保存的密码吗？", L"删除历史连接", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) {
        return false;
    }
    const auto& row = sshHistory_[historyIndex];
    const auto wide = [](const std::string& v) { return MultiByteToWide(reinterpret_cast<const uint8_t*>(v.data()), v.size(), CP_UTF8); };
    DWORD credentialError = ERROR_SUCCESS;
    if (!ForgetSshCredential(SshCredentialTarget(wide(row["host"].get<std::string>()), row["port"].get<unsigned>(), wide(row["username"].get<std::string>())), credentialError)) {
        SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"无法清除该连接的已存密码，请稍后重试");
        return false;
    }
    sshHistory_.erase(sshHistory_.begin() + historyIndex);
    SendDlgItemMessageW(dialog, IDC_SSH_HISTORY, CB_DELETESTRING, historyIndex + 1, 0);
    SendDlgItemMessageW(dialog, IDC_SSH_HISTORY, CB_SETCURSEL, 0, 0);
    EnableWindow(GetDlgItem(dialog, IDC_SSH_HISTORY_DELETE), FALSE);
    loadedSshCredentialTarget_.clear();
    SetDlgItemTextW(dialog, IDC_PASSWORD, L"");
    SaveUiState();
    return true;
}

void MainWindow::ConfigureConnectionDialog(HWND dialog, bool initialize) {
    const bool serial = pendingMode_ == 1;
    const bool ssh = pendingMode_ == 0;
    const bool share = pendingMode_ == 3;
    const bool serialLocation = (serial || share) && !aiRemoteConnect_;
    // Hide retired controls before layout and reveal newly active controls only
    // after geometry and centering settle, so a cross-process observer or live
    // paint never sees controls (or reads IDCANCEL rects) at stale coordinates.
    const std::pair<int, bool> visibility[] = {
        {IDC_SERIAL_LOCATION_LABEL, serialLocation},
        {IDC_SERIAL_LOCATION, serialLocation},
        {IDC_HOST_IDENTITY, false},
        {IDC_HOST_REVERIFY, false},
        {IDC_SERIAL_LABEL, serial || share},
        {IDC_SERIAL, serial || share},
        {IDC_BAUD_LABEL, serial}, {IDC_BAUD, serial},
        {IDC_DATABITS_LABEL, serial}, {IDC_DATABITS, serial},
        {IDC_PARITY_LABEL, serial}, {IDC_PARITY, serial},
        {IDC_STOPBITS_LABEL, serial}, {IDC_STOPBITS, serial},
        {IDC_FLOW_LABEL, serial}, {IDC_FLOW, serial},
        {IDC_HOST_LABEL, !serial}, {IDC_HOST, !serial && !(share && serialLocation)},
        {IDC_PORT_LABEL, !serial && !share}, {IDC_PORT, !serial && !share},
        {IDC_USER_LABEL, ssh}, {IDC_USER, ssh},
        {IDC_PASSWORD_LABEL, ssh}, {IDC_PASSWORD, ssh},
        {IDC_SHARE_LABEL, false}, {IDC_SHARE_PORT, false},
        {IDC_REMOTE_SERIAL_IP, share && serialLocation},
        {IDC_REMOTE_SERIAL_CONNECT_ALL, share && serialLocation},
        {IDC_DIALOG_NOTE, false},
    };
    for (const auto& [id, show] : visibility) {
        if (!show) ShowDialogItem(dialog, id, false);
    }
    pendingRemoteInstance_.clear();
    discoveredSerialPort_ = 0;
    discoveredRemoteSerialCount_ = 0;
    if (initialize && serialLocation) {
        const auto history = GetDlgItem(dialog, IDC_REMOTE_SERIAL_IP);
        for (const auto& ip : remoteSerialHistory_)
            SendMessageW(history, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ip.c_str()));
        SendMessageW(history, CB_LIMITTEXT, 63, 0);
    }

    constexpr int dialogWidth = 238;
    constexpr int margin = 12;
    constexpr int columnWidth = 101;
    constexpr int rightColumn = 125;
    constexpr int fullWidth = dialogWidth - margin * 2;
    constexpr int localLocationWidth = 52;
    const int locationWidth = serial ? localLocationWidth : columnWidth;
    if (serialLocation) {
        MoveDialogItemDlu(dialog, IDC_SERIAL_LOCATION_LABEL, margin, 10, locationWidth, 10);
        MoveDialogItemDlu(dialog, IDC_SERIAL_LOCATION, margin, 22, locationWidth, 70);
        if (initialize) AddComboItems(GetDlgItem(dialog, IDC_SERIAL_LOCATION), {L"本地", L"远程"}, share ? 1 : 0);
    }
    const auto moveSerial = [&](int id, int x, int y, int width, int height) {
        MoveDialogItemDlu(dialog, id, x, y, width, height);
    };
    if (serial) {
        SetDlgItemTextW(dialog, IDC_SERIAL_LABEL, L"串口");
        const int portLeft = serialLocation ? rightColumn - columnWidth + localLocationWidth : margin;
        const int portWidth = dialogWidth - margin - portLeft;
        moveSerial(IDC_SERIAL_LABEL, portLeft, 10, portWidth, 10);
        moveSerial(IDC_SERIAL, portLeft, 22, portWidth, 154);
        moveSerial(IDC_BAUD_LABEL, margin, 44, 64, 10);
        moveSerial(IDC_BAUD, margin, 56, columnWidth, 140);
        moveSerial(IDC_DATABITS_LABEL, rightColumn, 44, 64, 10);
        moveSerial(IDC_DATABITS, rightColumn, 56, columnWidth, 84);
        moveSerial(IDC_PARITY_LABEL, margin, 78, 64, 10);
        moveSerial(IDC_PARITY, margin, 90, columnWidth, 72);
        moveSerial(IDC_STOPBITS_LABEL, rightColumn, 78, 64, 10);
        moveSerial(IDC_STOPBITS, rightColumn, 90, columnWidth, 72);
        moveSerial(IDC_FLOW_LABEL, margin, 112, 64, 10);
        moveSerial(IDC_FLOW, margin, 124, columnWidth, 72);
    } else {
        MoveDialogItemDlu(dialog, IDC_HOST_LABEL, margin, 10, columnWidth, 10);
        MoveDialogItemDlu(dialog, IDC_HOST, margin, 22, columnWidth, 14);
        MoveDialogItemDlu(dialog, IDC_PORT_LABEL, rightColumn, 10, columnWidth, 10);
        MoveDialogItemDlu(dialog, IDC_PORT, rightColumn, 22, columnWidth, 14);
        if (ssh) {
            MoveDialogItemDlu(dialog, IDC_USER_LABEL, margin, 44, columnWidth, 10);
            MoveDialogItemDlu(dialog, IDC_USER, margin, 56, columnWidth, 14);
            MoveDialogItemDlu(dialog, IDC_PASSWORD_LABEL, rightColumn, 44, columnWidth, 10);
            MoveDialogItemDlu(dialog, IDC_PASSWORD, rightColumn, 56, columnWidth, 14);
        } else if (share) {
            SetDlgItemTextW(dialog, IDC_HOST_LABEL, L"远端 IP");
            const int hostLeft = serialLocation ? rightColumn : margin;
            moveSerial(IDC_HOST_LABEL, hostLeft, 10, columnWidth, 10);
            moveSerial(IDC_HOST, hostLeft, 22, columnWidth, 14);
            if (serialLocation) moveSerial(IDC_REMOTE_SERIAL_IP, hostLeft, 22, columnWidth, 120);
            SetDlgItemTextW(dialog, IDC_SERIAL_LABEL, L"远端串口");
            moveSerial(IDC_SERIAL_LABEL, margin, 44, fullWidth, 10);
            moveSerial(IDC_SERIAL, margin, 56, fullWidth, 154);
        }
    }

    int errorY = 106;
    int errorHeight = 20;
    int buttonY = 128;
    int dialogHeight = 154;
    if (serial) {
        errorY = 142;
        errorHeight = 20;
        buttonY = 164;
        dialogHeight = 190;
    } else if (ssh) {
        MoveDialogItemDlu(dialog,IDC_SSH_HISTORY_LABEL,margin,10,fullWidth,10);
        MoveDialogItemDlu(dialog,IDC_SSH_HISTORY,margin,22,174,114);
        MoveDialogItemDlu(dialog,IDC_SSH_HISTORY_DELETE,194,22,32,14);
        MoveDialogItemDlu(dialog,IDC_HOST_LABEL,margin,44,columnWidth,10);
        MoveDialogItemDlu(dialog,IDC_HOST,margin,56,columnWidth,14);
        MoveDialogItemDlu(dialog,IDC_PORT_LABEL,rightColumn,44,columnWidth,10);
        MoveDialogItemDlu(dialog,IDC_PORT,rightColumn,56,columnWidth,14);
        MoveDialogItemDlu(dialog,IDC_USER_LABEL,margin,78,columnWidth,10);
        MoveDialogItemDlu(dialog,IDC_USER,margin,90,columnWidth,14);
        MoveDialogItemDlu(dialog,IDC_PASSWORD_LABEL,rightColumn,78,columnWidth,10);
        MoveDialogItemDlu(dialog,IDC_PASSWORD,rightColumn,90,columnWidth,14);
        MoveDialogItemDlu(dialog,IDC_SSH_SAVE,margin,112,fullWidth,14);
        if (initialize) CheckDlgButton(dialog, IDC_SSH_SAVE, BST_CHECKED);
        errorY = 130;
        errorHeight = 20;
        buttonY = 152;
        dialogHeight = 178;
    } else if (share) {
        errorY = 74;
        errorHeight = serialLocation ? 24 : 20;
        buttonY = serialLocation ? 164 : 96;
        dialogHeight = serialLocation ? 190 : 122;
    } else if (!serial && !share) {
        errorY = 40;
        errorHeight = 20;
        buttonY = 62;
        dialogHeight = 88;
    }
    moveSerial(IDC_DIALOG_ERROR, margin, errorY, fullWidth, errorHeight);
    moveSerial(IDCANCEL, serialLocation ? margin : dialogWidth - 156, buttonY, serialLocation ? 66 : 68, 18);
    moveSerial(IDOK, serialLocation ? 160 : dialogWidth - 80, buttonY, serialLocation ? 66 : 68, 18);
    moveSerial(IDC_REMOTE_SERIAL_CONNECT_ALL, 86, buttonY, 66, 18);
    EnableWindow(GetDlgItem(dialog, IDC_REMOTE_SERIAL_CONNECT_ALL), FALSE);
    ResizeDialogClientDlu(dialog, dialogWidth, dialogHeight);

    const wchar_t* titles[] = {L"新建 SSH 连接", L"新建串口连接", L"新建 Telnet 连接", L"连接共享串口"};
    SetWindowTextW(dialog, serialLocation ? titles[1] : titles[pendingMode_]);
    ShowWindow(GetDlgItem(dialog, IDC_DIALOG_NOTE), SW_HIDE);
    if (initialize) {
        SetDlgItemTextW(dialog, IDC_HOST, serial || share ? L"" : L"127.0.0.1");
        SetDlgItemTextW(dialog, IDC_PORT, ssh ? L"22" : pendingMode_ == 2 ? L"23" : L"");
    }
    SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"");

    if (!serial) {
        SendDlgItemMessageW(dialog, IDC_HOST, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        if (!share)
            SendDlgItemMessageW(dialog, IDC_PORT, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        if (ssh) {
            for (int id : {IDC_USER, IDC_PASSWORD})
                SendDlgItemMessageW(dialog, id, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        }
    }

    if (serial) {
        HWND ports = GetDlgItem(dialog, IDC_SERIAL);
        SendMessageW(ports, CB_RESETCONTENT, 0, 0);
        SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"正在查找串口…"));
        SendMessageW(ports, CB_SETCURSEL, 0, 0);
        EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
    } else if (share) {
        HWND ports = GetDlgItem(dialog, IDC_SERIAL);
        SendMessageW(ports, CB_RESETCONTENT, 0, 0);
        SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"输入 IP 后自动查找"));
        SendMessageW(ports, CB_SETCURSEL, 0, 0);
        EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
        discoveryDialog_ = dialog;
    }
    if (initialize && (serial || share)) {
        AddComboItems(GetDlgItem(dialog, IDC_BAUD), {L"9600", L"38400", L"57600", L"115200", L"230400", L"460800", L"921600", L"1500000"}, 3);
        AddComboItems(GetDlgItem(dialog, IDC_DATABITS), {L"5", L"6", L"7", L"8"}, 3);
        AddComboItems(GetDlgItem(dialog, IDC_PARITY), {L"无", L"奇", L"偶"}, 0);
        AddComboItems(GetDlgItem(dialog, IDC_STOPBITS), {L"1", L"1.5", L"2"}, 0);
        AddComboItems(GetDlgItem(dialog, IDC_FLOW), {L"无", L"CTS/RTS", L"XON/XOFF"}, 0);
    }
    if (serial || share) {
        UiLayoutBatch fields;
        fields.ComboVisibleHeight(GetDlgItem(dialog, IDC_SERIAL), Ui::Scale(28));
        if (serialLocation) fields.ComboVisibleHeight(GetDlgItem(dialog, IDC_SERIAL_LOCATION), Ui::Scale(28));
        if (share && serialLocation) fields.ComboVisibleHeight(GetDlgItem(dialog, IDC_REMOTE_SERIAL_IP), Ui::Scale(28));
        if (serial) {
            for (int id : {IDC_BAUD, IDC_DATABITS, IDC_PARITY, IDC_STOPBITS, IDC_FLOW})
                fields.ComboVisibleHeight(GetDlgItem(dialog, id), Ui::Scale(28));
        }
        fields.Commit();
        UpdateSerialPortSelector(dialog, true);
    }
    if (ssh) {
        MatchDialogControlHeight(dialog, IDC_SSH_HISTORY, IDC_SSH_HISTORY_DELETE);
        RefreshConnectionHostIdentity(dialog);
    }
    for (const auto& [id, show] : visibility) {
        if (show) ShowDialogItem(dialog, id, true);
    }
    FitDialogLabels(dialog, true);
}

void MainWindow::RefreshSerialPorts(HWND dialog) {
    if (!serialPortScan_ || serialPortScan_->done) {
        if (serialPortScanThread_.joinable()) serialPortScanThread_.join();
        serialPortScan_ = std::make_shared<SerialPortScan>();
        // The job owns no HWND or MainWindow reference. Closing a dialog cannot
        // block on a slow SetupAPI driver or deliver to a recycled dialog handle.
        serialPortScanThread_ = std::thread([job = serialPortScan_] {
            try { job->ports = EnumerateSerialPorts(); }
            catch (...) { job->error = L"串口枚举失败，请检查设备后刷新。"; }
            job->done = true;
        });
    }
    HWND ports = GetDlgItem(dialog, IDC_SERIAL);
    constexpr const wchar_t* kScanningLabel = L"正在查找串口…";
    bool hasScanningPlaceholder = false;
    if (SendMessageW(ports, CB_GETCOUNT, 0, 0) == 1 && SendMessageW(ports, CB_GETCURSEL, 0, 0) == 0) {
        const auto len = SendMessageW(ports, CB_GETLBTEXTLEN, 0, 0);
        if (len > 0 && static_cast<size_t>(len) == wcslen(kScanningLabel)) {
            std::wstring text(static_cast<size_t>(len) + 1, L'\0');
            SendMessageW(ports, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<size_t>(len));
            hasScanningPlaceholder = (text == kScanningLabel);
        }
    }
    if (!hasScanningPlaceholder) {
        SendMessageW(ports, CB_RESETCONTENT, 0, 0);
        SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kScanningLabel));
        SendMessageW(ports, CB_SETCURSEL, 0, 0);
        UpdateSerialPortSelector(dialog, true);
    }
    for (int id : {IDOK}) {
        HWND button = GetDlgItem(dialog, id);
        if (button && IsWindowEnabled(button)) EnableWindow(button, FALSE);
    }
    SetTimer(dialog, SerialScanTimerId, 40, nullptr);
}
void MainWindow::CompleteSerialPortScan(HWND dialog) {
    if (!serialPortScan_ || !serialPortScan_->done) return;
    KillTimer(dialog, SerialScanTimerId);
    HWND ports = GetDlgItem(dialog, IDC_SERIAL);
    SendMessageW(ports, CB_RESETCONTENT, 0, 0);
    serialPorts_ = serialPortScan_->ports;
    int count = 0;
    for (const auto &port : serialPorts_) {
        const auto label = SerialPortIdentityFirst(port.port, port.friendlyName);
        SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        ++count;
    }
    if (count == 0) {
        SendMessageW(ports, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"未检测到串口"));
    }
    SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, serialPortScan_->error.c_str());
    SendMessageW(ports, CB_SETCURSEL, 0, 0);
    UpdateSerialPortSelector(dialog, true);
    EnableWindow(GetDlgItem(dialog, IDOK), !((pendingMode_ == 1 || pendingMode_ == 3) && count == 0));
    InvalidateRect(ports, nullptr, TRUE);
    InvalidateRect(GetDlgItem(dialog, IDC_DIALOG_ERROR), nullptr, TRUE);
}

void MainWindow::DiscoverSharedSerialPorts(HWND dialog) {
    KillTimer(dialog, DiscoveryTimerId);
    pendingRemoteInstance_.clear();
    discoveredSerialPort_ = 0;
    EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
    EnableWindow(GetDlgItem(dialog, IDC_REMOTE_SERIAL_CONNECT_ALL), FALSE);
    if (!discoveryFinished_) { SetTimer(dialog, DiscoveryTimerId, 100, nullptr); return; }
    if (discoveryThread_.joinable()) discoveryThread_.join();
    const std::wstring host = Trim(ControlText(GetDlgItem(dialog, aiRemoteConnect_ ? IDC_HOST : IDC_REMOTE_SERIAL_IP)));
    if (host.empty()) {
        SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"");
        return;
    }
    IN_ADDR ipv4{}; IN6_ADDR ipv6{};
    if (InetPtonW(AF_INET, host.c_str(), &ipv4) != 1 && InetPtonW(AF_INET6, host.c_str(), &ipv6) != 1) {
        SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"请输入完整的 IP 地址"); return;
    }
    discoveryDialog_ = dialog;
    discoveryCancel_ = false;
    discoveryFinished_ = false;
    const unsigned generation = ++discoveryGeneration_;
    SetDlgItemTextW(dialog, IDC_DIALOG_ERROR, L"正在自动发现串口…");
    discoveryThread_ = std::thread([this, host, dialog, generation] {
        auto result = std::make_unique<DiscoveryMessage>();
        result->dialog = dialog;
        result->generation = generation;
        try {
            std::vector<std::wstring> descriptions;
            result->success = SharedSerialConnection::DiscoverAuto(
                                                    host, result->port, result->names, result->error, &discoveryCancel_,
                                                    0, &descriptions, &result->instance);
            if (result->success)
                result->names = std::move(descriptions);
        } catch (...) {
            result->error = L"串口查询失败";
        }
        discoveryFinished_ = true;
        if (PostMessageW(window_, MessageDiscovery, 0, reinterpret_cast<LPARAM>(result.get())))
            result.release();
    });
}

bool MainWindow::ReadConnectionDialog(HWND dialog, std::wstring& error, bool connectAll) {
    auto text = [dialog](int id) { return Trim(ControlText(GetDlgItem(dialog, id))); };
    if (pendingMode_ == 1) {
        const auto selected = SendMessageW(GetDlgItem(dialog, IDC_SERIAL), CB_GETCURSEL, 0, 0);
        if (!IsWindowEnabled(GetDlgItem(dialog, IDOK)) || selected < 0 || static_cast<size_t>(selected) >= serialPorts_.size()) {
            error = L"请选择有效串口";
            return false;
        }
        pendingSerial_.portName = serialPorts_[selected].port;
        pendingSerial_.friendlyName = serialPorts_[selected].friendlyName;
        pendingSerial_.baudRate = ParsePositive(text(IDC_BAUD));
        if (pendingSerial_.portName.empty() || pendingSerial_.baudRate == 0) {
            error = L"请选择串口并填写正确的波特率。";
            return false;
        }
        pendingSerial_.dataBits = static_cast<BYTE>(5 + SendDlgItemMessageW(dialog, IDC_DATABITS, CB_GETCURSEL, 0, 0));
        const int parity = static_cast<int>(SendDlgItemMessageW(dialog, IDC_PARITY, CB_GETCURSEL, 0, 0));
        pendingSerial_.parity = parity == 1 ? ODDPARITY : parity == 2 ? EVENPARITY : NOPARITY;
        const int stop = static_cast<int>(SendDlgItemMessageW(dialog, IDC_STOPBITS, CB_GETCURSEL, 0, 0));
        pendingSerial_.stopBits = stop == 1 ? ONE5STOPBITS : stop == 2 ? TWOSTOPBITS : ONESTOPBIT;
        pendingSerial_.flowControl = static_cast<DWORD>(SendDlgItemMessageW(dialog, IDC_FLOW, CB_GETCURSEL, 0, 0));
        return true;
    }
    pendingHost_ = text(pendingMode_ == 3 && !aiRemoteConnect_ ? IDC_REMOTE_SERIAL_IP : IDC_HOST);
    pendingUsername_ = text(IDC_USER);
    pendingPassword_ = ControlText(GetDlgItem(dialog, IDC_PASSWORD));
    const DWORD port = pendingMode_ == 3 ? discoveredSerialPort_ : ParsePositive(text(IDC_PORT));
    pendingSaveSshHistory_=pendingMode_==0 && IsDlgButtonChecked(dialog,IDC_SSH_SAVE)==BST_CHECKED;
    pendingEmployeeNumber_.clear();
    if (pendingMode_ != 3 && (pendingHost_.empty() || port == 0 || port > 65535)) {
        error = L"主机或端口无效。";
        return false;
    }
    if (pendingMode_ == 3) {
        if (pendingHost_.empty() || !port || pendingRemoteInstance_.empty() || !IsWindowEnabled(GetDlgItem(dialog, IDOK))) {
            error = L"请输入远端 IP，等待自动发现后选择串口。";
            return false;
        }
        pendingRemoteSerial_ = text(IDC_SERIAL);
        if (connectAll && !aiRemoteConnect_ && discoveredRemoteSerialCount_ > 0) {
            remoteSerialBatch_.clear();
            for (size_t i = 0; i < discoveredRemoteSerialCount_; ++i) {
                const auto size = SendDlgItemMessageW(dialog, IDC_SERIAL, CB_GETLBTEXTLEN, i, 0);
                if (size <= 0) continue;
                std::wstring label(static_cast<size_t>(size) + 1, L'\0');
                SendDlgItemMessageW(dialog, IDC_SERIAL, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(label.data()));
                label.resize(static_cast<size_t>(size));
                remoteSerialBatch_.push_back(std::move(label));
            }
            remoteSerialBatchHost_ = pendingHost_;
            remoteSerialBatchInstance_ = pendingRemoteInstance_;
            remoteSerialBatchPort_ = static_cast<std::uint16_t>(port);
            return !remoteSerialBatch_.empty();
        }
        pendingRemoteLabel_ = pendingRemoteSerial_;
        const auto description = pendingRemoteSerial_.find(L" · ");
        if (description != std::wstring::npos) pendingRemoteSerial_.erase(description);
        if (pendingRemoteSerial_.empty() || pendingRemoteSerial_ == L"未发现可连接的串口") {
            error = L"请先查询并选择远端串口。";
            return false;
        }
    }
    pendingPort_ = static_cast<std::uint16_t>(port);
    return true;
}

void MainWindow::ConnectNextRemoteSerial() {
    if (closing_ || pendingSession_ || remoteSerialBatch_.empty()) return;
    pendingMode_ = 3;
    pendingHost_ = remoteSerialBatchHost_;
    pendingPort_ = remoteSerialBatchPort_;
    pendingRemoteInstance_ = remoteSerialBatchInstance_;
    while (!remoteSerialBatch_.empty()) {
        pendingRemoteLabel_ = std::move(remoteSerialBatch_.front());
        remoteSerialBatch_.erase(remoteSerialBatch_.begin());
        pendingRemoteSerial_ = pendingRemoteLabel_.substr(0, pendingRemoteLabel_.find(L" · "));
        const auto previous = std::find_if(sessions_.begin(), sessions_.end(), [this](const auto& session) {
            return session->mode == 3 && session->port == pendingPort_ &&
                   _wcsicmp(session->host.c_str(), pendingHost_.c_str()) == 0 &&
                   _wcsicmp(session->remoteCom.c_str(), pendingRemoteSerial_.c_str()) == 0;
        });
        if (previous != sessions_.end() && (!(*previous)->disconnected || (*previous)->disconnecting)) continue;
        pendingReconnectId_ = previous == sessions_.end() ? 0 : (*previous)->id;
        ConnectFromDialog();
        if (pendingSession_) return;
        pendingReconnectId_ = 0;
    }
}

void MainWindow::ConnectFromDialog() {
    std::unique_ptr<IConnection> connection;
    std::wstring sessionName;
    if (pendingMode_ == 0) {
        connection = std::make_unique<PlinkConnection>(pendingHost_, pendingPort_, pendingUsername_,
            pendingPassword_, terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows,
            HostKeyConfirmation{}, pendingHostKeyReverify_);
        sessionName = pendingUsername_ + L"@" + pendingHost_;
    } else if (pendingMode_ == 1) {
        connection = std::make_unique<SerialConnection>(pendingSerial_);
        sessionName = pendingSerial_.friendlyName.empty() ? pendingSerial_.portName : pendingSerial_.friendlyName;
    } else if (pendingMode_ == 2) {
        connection = std::make_unique<PlinkConnection>(pendingHost_, pendingPort_,
            terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows,
            PlinkConnection::Protocol::Telnet);
        sessionName = pendingHost_ + L":" + std::to_wstring(pendingPort_);
    } else if (pendingMode_ == 4) {
        connection = std::make_unique<CmdConnection>(); sessionName = L"本地 CMD";
    } else {
        connection = std::make_unique<SharedSerialConnection>(pendingHost_, pendingPort_, pendingRemoteSerial_,
                                                              pendingRemoteInstance_);
        sessionName = pendingRemoteLabel_ + L" @ " + pendingHost_;
    }

    auto session = std::make_unique<SessionState>();
    session->terminal.Resize(terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows);
    session->id = nextSessionId_++;
    session->mode = pendingMode_;
    // Only the desktop that owns the local COM answers terminal queries.
    // A shared viewer receives live output and history through the same Feed
    // path, so neither may synthesize additional device input. SSH/Telnet keep
    // their own replies; CMD retains its existing unsupported-query warning.
    session->terminal.SetResponseRole(session->mode == 3 ? TerminalModel::ResponseRole::Viewer
                                                       : TerminalModel::ResponseRole::Owner);
    if (pendingMode_ == 4) { session->codePage = GetOEMCP(); session->lineEndingIndex = 2; }
    session->lineEndingIndex = pendingMode_ == 0 ? 1 : (pendingMode_ == 4 ? 2 : 0);
    session->name = sessionName + (pendingMode_ == 4 ? L" #" + std::to_wstring(session->id) : L"");
    session->host = pendingMode_ == 1 || pendingMode_ == 4 ? L"" : pendingHost_;
    session->serialSettings = pendingSerial_;
    session->remoteInstance = pendingRemoteInstance_;
    session->saveSshHistory=pendingMode_==0 && pendingSaveSshHistory_;
    session->employeeNumber=pendingMode_==0?pendingEmployeeNumber_:L"";
    if (session->mode == 3 && !session->udpRaw)
        session->remoteCom = pendingRemoteSerial_;
    if (session->mode == 1)
        session->remoteCom = pendingSerial_.portName;
    session->username = pendingUsername_;
    session->password = pendingPassword_;
    session->port = pendingPort_;
    const auto aliasKey = SessionAliasKey(*session);
    if (!aliasKey.empty() && std::none_of(sessions_.begin(), sessions_.end(), [&](const auto& existing) {
            return SessionAliasKey(*existing) == aliasKey;
        })) session->cardAlias = ReadCardAlias(aliasKey);
    session->logger = std::make_shared<SessionLogger>();
    const bool resumeLog = pendingReconnectId_ && FindSession(pendingReconnectId_) &&
        FindSession(pendingReconnectId_)->logger &&
        !FindSession(pendingReconnectId_)->logger->Path().empty();
    if (auto* previous = FindSession(pendingReconnectId_)) {
        // Reuse the same append-only log across disconnect/reconnect. The terminal
        // already preserves its display model; don't discard its earlier disk log.
        if (resumeLog) session->logger = previous->logger;
        session->name=previous->name; session->codePage=previous->codePage;
        session->cardAlias = previous->cardAlias;
        session->lineEndingIndex=previous->lineEndingIndex; session->rawTrace=previous->rawTrace;
        session->terminal=previous->terminal; session->terminal.BeginConnection();
    }
    session->terminalParser = CreateTerminalParser(*session);
    const std::uint64_t sessionId = session->id;

    session->connection = std::make_shared<QueuedConnection>(std::move(connection));
    if (session->mode == 1 || session->mode == 4) {
        Json resource = {{"id", "session-" + std::to_string(session->id)},
                         {"name", WideToMultiByte(session->name, CP_UTF8)},
                         {"kind", session->mode == 1 ? "serial" : "cmd"},
                         {"codePage", session->codePage}};
        if (session->mode == 1) {
            resource["com"] = WideToMultiByte(pendingSerial_.portName, CP_UTF8);
            resource["baudRate"] = pendingSerial_.baudRate;
            resource["friendlyName"] = WideToMultiByte(pendingSerial_.friendlyName, CP_UTF8);
        }
        sessionService_.Register(resource, session->connection,[this, sessionId, boot=session->boot] {
            const auto state=boot->Status(GetTickCount64()).state;
            return state!="prepared"&&state!="armed"&&state!="interrupting"&&!powerPane_.KeywordListening(sessionId);
        });
        apiServer_.EnqueueSessions(sessionService_.Ids());
    }
    pendingSession_ = std::move(session);
    pendingConnectionData_.clear();
    pendingConnectionBytes_ = 0;
    connectionResultReady_ = false;
    connectionResultError_.clear();
    connectionCancel_.store(false);
    AppendStatus(L"正在连接：" + pendingSession_->name, false);
    SessionState* pending = pendingSession_.get();
    try {
        connectionThread_ = std::thread([this, pending, sessionId, resumeLog] {
            auto result = std::make_unique<ConnectionMessage>();
            result->sessionId = sessionId;
            try {
                if (!connectionCancel_.load() && (resumeLog
                        ? pending->logger->Resume(pending->name, result->error)
                        : pending->logger->Start(pending->name, result->error))) {
                    result->success = pending->connection->Start(
                        [this, sessionId, boot = pending->boot, transport = std::weak_ptr<IConnection>(pending->connection)](const Bytes& data) {
                            const auto burst = boot->FeedBurst(reinterpret_cast<const char*>(data.data()), data.size(), GetTickCount64());
                            if (!burst.bytes.empty()) {
                                std::wstring error;
                                const auto connection = transport.lock();
                                const bool accepted = connection && connection->IsConnected() &&
                                    connection->SendConditional(Bytes(burst.bytes.begin(),burst.bytes.end()),error,
                                        [boot,generation=burst.generation]{return boot->CanSend(generation);});
                                boot->Delivery(accepted, WideToMultiByte(error, CP_UTF8),burst.generation);
                            }
                            const auto connection = transport.lock();
                            PostData(sessionId, data, connection ? connection->OutputCodePage() : 0);
                        },
                        [this, sessionId](const std::wstring& text, bool isError) {
                            PostStatus(sessionId, text, isError);
                        }, result->error);
                }
                if (connectionCancel_.load()) result->success = false;
                if (!result->success) {
                    pending->connection->Stop();
                    pending->logger->Stop();
                }
            } catch (...) {
                result->success = false;
                result->error = L"连接初始化失败。";
                pending->connection->Stop();
                pending->logger->Stop();
            }
            if (PostMessageW(window_, MessageConnection, 0, reinterpret_cast<LPARAM>(result.get())))
                result.release();
        });
    } catch (...) {
        sessionService_.Unregister("session-" + std::to_string(sessionId));
        apiServer_.EnqueueSessions(sessionService_.Ids());
        pendingSession_.reset();
        AppendStatus(L"无法启动连接工作线程。", true);
    }
}

void MainWindow::CompleteConnection(bool success, const std::wstring& error) {
    if (!pendingSession_) return;
    const auto reconnectId = pendingReconnectId_; pendingReconnectId_ = 0;
    const bool fromCard = std::exchange(pendingCardReconnect_, false);
    const bool lostDuringStart = success && !pendingSession_->connection->IsConnected();
    if (lostDuringStart) success = false;
    if (!success || closing_ || connectionCancel_.load()) {
        aiRemoteConnect_ = false;
        if (pendingSession_->mode == 0 && ai::IsAuthenticationFailure(error)) {
            SecureZeroMemory(pendingPassword_.data(), pendingPassword_.size() * sizeof(wchar_t));
            pendingPassword_.clear();
            SecureZeroMemory(pendingSession_->password.data(), pendingSession_->password.size() * sizeof(wchar_t));
            pendingSession_->password.clear();
        }
        sessionService_.Unregister("session-" + std::to_string(pendingSession_->id));
        apiServer_.EnqueueSessions(sessionService_.Ids());
        const auto failedTransport=pendingSession_->connection; const auto failedLog=pendingSession_->logger;
        connectionCleanup_.Retire([failedTransport,failedLog] {if(failedTransport)failedTransport->Stop();if(failedLog)failedLog->Stop();});
        SetTimer(window_,SessionCleanupTimerId,40,nullptr);
        pendingSession_.reset();
        RefreshConnectionActions(); RefreshConnectionList();
        pendingConnectionData_.clear();
        pendingConnectionBytes_ = 0;
        if (!closing_) {
            auto reason = !error.empty() ? error : lostDuringStart ? L"连接在初始化完成前已断开。" : L"连接已取消。";
            if(!pendingEmployeeNumber_.empty())reason=PlatformConnectionFailure(reason);
            if(ai::IsAuthenticationFailure(reason))reason+=L" 请检查并更新用户名或密码后重新连接。";
            AppendStatus(reason,true);
        }
        return;
    }
    if (pendingSession_->mode == 1)
        pendingSession_->port = static_cast<std::uint16_t>(apiServer_.Port());
    if (pendingSession_->mode == 3) {
        const auto& ip = pendingSession_->host;
        IN_ADDR ipv4{}; IN6_ADDR ipv6{};
        if (InetPtonW(AF_INET, ip.c_str(), &ipv4) == 1 || InetPtonW(AF_INET6, ip.c_str(), &ipv6) == 1) {
            remoteSerialHistory_.erase(std::remove_if(remoteSerialHistory_.begin(), remoteSerialHistory_.end(),
                [&ip](const auto& item) { return _wcsicmp(ip.c_str(), item.c_str()) == 0; }), remoteSerialHistory_.end());
            remoteSerialHistory_.insert(remoteSerialHistory_.begin(), ip);
            if (remoteSerialHistory_.size() > 5) remoteSerialHistory_.resize(5);
            SaveUiState();
        }
    }
    const std::uint64_t id = pendingSession_->id;
    std::wstring credentialWarning;
    if (pendingSession_->mode == 0 && pendingSession_->saveSshHistory && pendingSession_->connection->IsAuthenticated()) {
        const auto& c = *pendingSession_;
        DWORD credentialError = ERROR_SUCCESS;
        const auto target = SshCredentialTarget(c.host, c.port, c.username);
        if (!SaveSshCredential(target, c.username, c.password, credentialError))
            credentialWarning = L"SSH 已连接；密码未能写入 Windows 用户凭据（" + std::to_wstring(credentialError) + L"）";
        sshHistory_=RememberSshConnection(sshHistory_,{{"host",WideToMultiByte(c.host,CP_UTF8)},{"port",static_cast<unsigned>(c.port)},{"username",WideToMultiByte(c.username,CP_UTF8)},{"employee",WideToMultiByte(c.employeeNumber,CP_UTF8)},{"lastSuccess",static_cast<std::uint64_t>(time(nullptr))}});
        SaveUiState();
    }
    size_t connectedIndex=sessions_.size();
    bool replacedActive = false;
    if (reconnectId) {
        const auto previous=std::find_if(sessions_.begin(),sessions_.end(),[reconnectId](const auto& item){return item->id==reconnectId;});
        if(previous!=sessions_.end()) {
            connectedIndex=static_cast<size_t>(previous-sessions_.begin());
            if(previous->get()==activeSession_) {
                replacedActive = true;
                terminalViewport_.InvalidateRenderFrames();
                activeSession_=nullptr;connection_=nullptr;logger_=nullptr;
            }
            if(!(*previous)->password.empty()) SecureZeroMemory((*previous)->password.data(),(*previous)->password.size()*sizeof(wchar_t));
            terminalParser_.Cancel((*previous)->terminalParser);
            if (pendingSession_->sidebarTab == SessionSidebarTab::Default)
                pendingSession_->sidebarTab = (*previous)->sidebarTab;
            *previous=std::move(pendingSession_);
        }
    }
    if(pendingSession_) sessions_.push_back(std::move(pendingSession_));
    auto& connected = *sessions_[connectedIndex];
    const bool background = fromCard && (!replacedActive || boardSmokeVisible_ || aiVisible_ || powerVisible_);
    if (background && replacedActive) {
        activeSession_ = &connected;
        connection_ = connected.connection.get();
        logger_ = connected.logger.get();
    }
    RefreshConnectionList();
    const bool interruptedMacro = macro_.RunningIndex() >= 0;
    if (!background) SwitchSession(connectedIndex, fromCard ? SessionFocus::Preserve : SessionFocus::Terminal);
    RefreshConnectionActions();
    OperationAuditLogger::Instance().Record("MANUAL", connected.connection->IsAuthenticated() ? "session.connect" : "session.login_pending",
        "session-" + std::to_string(id),
        WideToMultiByte(connected.name, CP_UTF8));
    const std::wstring macroStatus = interruptedMacro ? statusText_ : L"";
    {
        // A remote subscription may replay a full history during startup.
        // Transfer those older batches in front of live output, instead of
        // parsing the whole replay synchronously in connection completion.
        bool needsPost = false;
        receiveDispatcher_.PrependBatch(std::move(pendingConnectionData_), needsPost);
        if (needsPost)
            PostReceiveNotification();
    }
    pendingConnectionData_.clear();
    pendingConnectionBytes_ = 0;
    if (background) return;
    // A new connection switches the active session. Do not replace a macro's
    // unknown execution outcome with the ordinary connection success message.
    if (interruptedMacro) {
        AppendStatus(macroStatus, true);
    } else if (activeSession_->mode == 1) {
        AppendStatus(activeSession_->port
                         ? L"已连接：" + activeSession_->name + L" · WebSocket " + std::to_wstring(activeSession_->port)
                         : L"本地串口已连接；7000–7015 均不可用，网络服务未启用",
                     activeSession_->port == 0);
    } else if (activeSession_->mode == 0 && !activeSession_->connection->IsAuthenticated())
        AppendStatus(L"SSH 登录中，请在终端按提示输入。", false);
    else AppendStatus(L"已连接：" + activeSession_->name, false);
    if (!credentialWarning.empty()) AppendStatus(credentialWarning, true);
    if (aiRemoteConnect_) {
        aiRemoteConnect_ = false;
        const auto targetCardId = aiRemoteConnectCardId_ ? aiRemoteConnectCardId_ : activeAiCardId_;
        aiRemoteConnectCardId_ = 0;
        if (auto* card = FindAiCard(targetCardId)) {
            if (card->pane) card->pane->SelectTarget("session-" + std::to_string(id));
            SelectAiCard(card->id, false);
        } else {
            ShowAiPage(false);
            if (auto* pane = ActiveAiPane()) pane->SelectTarget("session-" + std::to_string(id));
        }
    } else if (!fromCard) SetFocus(terminal_);
}

void MainWindow::BeginDisconnect(SessionState& session, const std::wstring& failure) {
    if (session.disconnecting || session.disconnected) return;
    if (boardSmokeTest_.UsesSerial(session.id)) boardSmokeTest_.Cancel();
    session.disconnecting = true;
    session.disconnectFailure = failure;
    if (session.mode == 1 && session.connection) session.connection->RequestStop();
    powerPane_.KeywordTargetDisconnected(session.id);
    if (session.boot) session.boot->Cancel();
    if (macro_.Running() && macro_.Session() == session.id)
        StopCommandSequence(CommandSequenceEnd::Interrupted, L"连接已断开");
    xfer_.CancelSession(session.id); sftp_.CancelSession(session.id);
    session.sftpInitialLoad = SftpInitialLoadState::NotStarted;
    session.sftpLastError.clear();
    AiDeviceRequest("release", {{"sessionId", "session-" + std::to_string(session.id)}});
    sessionService_.Unregister("session-" + std::to_string(session.id));
    apiServer_.EnqueueSessions(sessionService_.Ids());
    session.cleanupDone = std::make_shared<std::atomic_bool>(false);
    const auto done = session.cleanupDone;
    const auto transport = session.connection; const auto log = session.logger;
    const HWND notify=window_;
    // An unresponsive COM driver must not serialize cleanup of other cards.
    if (session.mode == 1) session.serialCleanup = std::make_unique<BackgroundCleanup>();
    auto& cleanup = session.serialCleanup ? *session.serialCleanup : connectionCleanup_;
    cleanup.Retire([transport, log, done, notify, failure] {
        if (transport) transport->Stop();
        if (log && !failure.empty()) log->WriteStatus(failure);
        if (log) log->Stop();
        done->store(true);
        PostMessageW(notify,MessageSessionCleanup,0,0);
    });
    SetTimer(window_, SessionCleanupTimerId, 40, nullptr);
    RefreshConnectionActions(); RefreshConnectionList();
    if (!failure.empty()) {
        session.lastStatus = failure;
        session.lastStatusIsError = true;
        session.unreadStatus = &session != activeSession_;
        GetLocalTime(&session.statusTime);
    }
    if (&session == activeSession_) {
        SetConnectedUi(false);
        if (!failure.empty()) AppendStatus(failure, true);
    }
}

bool MainWindow::ConfirmActiveTransfers(const wchar_t* actionLabel, bool activeSessionOnly, std::uint64_t targetId) const {
    const auto xferState = xfer_.State();
    const bool xferActive = xferState.busy && (targetId ? xferState.session == targetId :
        !activeSessionOnly || (activeSession_ && xferState.session == activeSession_->id));
    const bool sftpActive = sftp_.Busy() && (targetId ? sftp_.OperationSession() == targetId :
        !activeSessionOnly || (activeSession_ && activeSession_->mode == 0));
    const auto tftpActivity = (!activeSessionOnly && tftpServer_)
        ? tftpServer_->QueryActivity().state : TftpActivityState::Stopped;
    const bool tftpActive = tftpActivity == TftpActivityState::Active;
    const bool tftpUnknown = tftpActivity == TftpActivityState::Unknown;
    if (!xferActive && !sftpActive && !tftpActive && !tftpUnknown) return true;
    std::wstring items;
    auto append = [&](const wchar_t* name) {
        if (!items.empty()) items += L"、";
        items += name;
    };
    if (xferActive) append(L"串口文件传输 (Xfer)");
    if (sftpActive) append(L"SFTP 文件传输");
    if (tftpActive) append(L"TFTP 服务传输");
    if (tftpUnknown) append(L"TFTP 传输状态未知（可能仍有传输在进行）");
    const std::wstring message = std::wstring(L"当前存在正在进行的 ") + items + L"。\n\n继续" +
                                 (actionLabel ? actionLabel : L"操作") + L"将中断传输，是否确定继续？";
    return MessageBoxW(window_, message.c_str(), L"活动传输确认",
                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

void MainWindow::TouchPowerTestActivity() {
    powerTestLastActivityTick_ = GetTickCount64();
    if (window_) {
        KillTimer(window_, PowerTestIdleTimerId);
    }
}

void MainWindow::Disconnect() {
    if (!activeSession_ || activeSession_->disconnecting) return;
    if (pendingReconnectId_ == activeSession_->id && pendingSession_) {
        if (!cancelledConnectionPending_) {
            CancelPendingConnection();
        }
        RefreshConnectionActions(); return;
    }
    if (activeSession_->disconnected) { CloseSession(activeSession_->id); return; }
    BeginDisconnect(*activeSession_);
    OperationAuditLogger::Instance().Record("MANUAL", "session.disconnect",
        "session-" + std::to_string(activeSession_->id),
        WideToMultiByte(activeSession_->name, CP_UTF8));
    const auto& outcome = activeSession_->disconnectCommandOutcome;
    AppendStatus(outcome.empty() ? L"正在断开，释放资源后保留卡片" :
                 outcome + L"\n正在断开，释放资源后保留卡片", !outcome.empty());
}

void MainWindow::CloseSession(std::uint64_t id, bool preservePage) {
    receiveDispatcher_.RemoveSession(id);
    auto* session = FindSession(id);
    if (!session) return;
    if (!session->disconnected) { session->closeAfterStop = true; BeginDisconnect(*session); return; }
    terminalParser_.Cancel(session->terminalParser);
    const auto it = std::find_if(sessions_.begin(), sessions_.end(), [id](const auto& item){return item->id == id;});
    const auto index = static_cast<size_t>(it - sessions_.begin());
    const bool wasActive = session == activeSession_;
    if (!session->password.empty()) SecureZeroMemory(session->password.data(), session->password.size()*sizeof(wchar_t));
    // A slow destination (for example SMB) must not block the UI when the
    // disconnected card is closed. Keep the logger alive until mirror shutdown.
    if (session->logger && session->logger->ContinuousSaving()) {
        auto retainedLog = session->logger;
        connectionCleanup_.Retire([retainedLog] { retainedLog->StopContinuousSave(); });
    }
    sessions_.erase(it);
    if (wasActive) {
        activeSession_=nullptr; connection_=nullptr; logger_=nullptr; activeConnectionName_.clear(); selectedMode_=-1;
        terminalViewport_.Clear(); ClearTerminalSelection();
        if (preservePage && (boardSmokeVisible_ || aiVisible_ || powerVisible_)) { /* retain visible page */ }
        else if (!sessions_.empty()) SwitchSession(std::min(index, sessions_.size()-1));
        else { ShowSftpPanel(false); sftp_.ClearView(); SetConnectedUi(false); InvalidateRect(terminal_,nullptr,TRUE); }
    }
    RefreshConnectionList(); RefreshConnectionActions();
}

void MainWindow::PollSessionCleanup() {
    std::vector<std::uint64_t> close;
    bool pending = false;
    for (const auto& session : sessions_) {
        if (!session->disconnecting) continue;
        if (!session->cleanupDone || !session->cleanupDone->load()) { pending = true; continue; }
        session->serialCleanup.reset();
        session->disconnecting=false; session->disconnected=true; session->cleanupDone.reset();
        if (session->closeAfterStop) close.push_back(session->id);
        if (session.get()==activeSession_) {
            auto outcome = session->disconnectCommandOutcome;
            if (!session->disconnectFailure.empty()) {
                if (!outcome.empty()) outcome += L"\n";
                outcome += session->disconnectFailure;
            }
            AppendStatus(outcome.empty() ? L"已断开，连接资源已释放；可重连或关闭卡片" :
                         outcome + L"\n已断开，连接资源已释放；可重连或关闭卡片", !outcome.empty());
        }
    }
    for (const auto id : close) CloseSession(id, true);
    pending = pending || connectionCleanup_.Busy();
    if (pending) SetTimer(window_,SessionCleanupTimerId,40,nullptr);
    else KillTimer(window_,SessionCleanupTimerId);
    RefreshConnectionActions(); RefreshConnectionList();
}

void MainWindow::Reconnect() {
    if (aiVisible_) {
        if (auto* card = ActiveAiCard(); card && card->pane && !card->pane->Connected())
            SelectAiCard(card->id, true);
        return;
    }
    if (powerVisible_) { if(!powerPane_.HasConnection()&&!disconnectAllPending_) powerPane_.ShowConnection(); return; }
    if (activeSession_) ReconnectSession(activeSession_->id, false);
}

void MainWindow::ReconnectSession(std::uint64_t id, bool fromCard) {
    auto* target = FindSession(id);
    if (!target || pendingSession_ || pendingReconnectId_ || target->disconnecting || !target->disconnected) return;
    if (connectionThread_.joinable()) connectionThread_.join();
    const auto& old = *target;
    pendingMode_=old.mode; pendingHost_=old.host; pendingPort_=old.port;
    pendingUsername_=old.username; pendingPassword_=old.password;
    pendingSerial_=old.serialSettings; pendingRemoteSerial_=old.remoteCom;
    pendingRemoteLabel_=old.remoteCom; pendingRemoteInstance_=old.remoteInstance;
    pendingSaveSshHistory_=old.saveSshHistory;
    pendingEmployeeNumber_=old.employeeNumber; pendingHostKeyReverify_=false;
    pendingReconnectId_=old.id;
    pendingCardReconnect_ = fromCard;
    ConnectFromDialog();
    if (!pendingSession_) { pendingReconnectId_=0; pendingCardReconnect_=false; }
    RefreshConnectionActions(); RefreshConnectionList();
}

std::optional<MainWindow::NavItem> MainWindow::HeaderCard() {
    if (!connectionList_) return std::nullopt;
    const auto selected = SendMessageW(connectionList_, LB_GETCURSEL, 0, 0);
    if (selected < 0 || static_cast<size_t>(selected) >= connectionListItems_.size()) return std::nullopt;
    const auto item = connectionListItems_[static_cast<size_t>(selected)];
    // The list can show a fallback highlight, while activeSession_ can point at a preview.
    if (boardSmokeVisible_) {
        if (item.kind == NavItemKind::Board) return item;
    } else if (aiVisible_) {
        if (item.kind == NavItemKind::AiCard && item.id == activeAiCardId_) return item;
    } else if (powerVisible_) {
        if (item.kind == NavItemKind::Power && powerPageOpened_) return item;
    } else if (item.kind == NavItemKind::Session && activeSession_ && item.id == activeSession_->id) {
        return item;
    }
    return std::nullopt;
}

MainWindow::CardAction MainWindow::HeaderDisconnectAction(NavItem item) {
    if (item.kind == NavItemKind::Session) {
        if (const auto* session = FindSession(item.id); session && session->disconnected) return CardAction::Close;
    } else if (item.kind == NavItemKind::Power) {
        if (!powerPane_.HasConnection()) return CardAction::Close;
    } else if (const auto* card = FindAiCard(item.id); card && (!card->pane || !card->pane->Connected())) {
        return CardAction::Close;
    }
    return CardAction::Disconnect;
}

void MainWindow::RefreshConnectionActions() {
    if (!disconnectButton_ || !reconnectButton_) return;
    const auto card = HeaderCard();
    const auto action = card ? HeaderDisconnectAction(*card) : CardAction::Disconnect;
    const bool close = action == CardAction::Close;
    const auto caption = close ? L"关闭卡片" : L"断开连接";
    if (ControlText(disconnectButton_) != caption) {
        SetWindowTextW(disconnectButton_, caption);
        UiSetButtonGlyph(disconnectButton_, close ? UiGlyph::Close : UiGlyph::Disconnect, caption);
        InvalidateRect(disconnectButton_, nullptr, FALSE);
    }
    EnableWindow(disconnectButton_, card && CanUseCardAction(*card, action));
    EnableWindow(reconnectButton_, card && CanUseCardAction(*card, CardAction::Reconnect));
    if (disconnectAllButton_) {
        const bool live = pendingSession_ || AnyAiConnected() || powerPane_.HasConnection() ||
            std::any_of(sessions_.begin(), sessions_.end(), [](const auto& s) { return s && !s->disconnected; });
        const bool closable = std::any_of(sessions_.begin(), sessions_.end(), [](const auto& s) {
            return s && s->disconnected && !s->disconnecting;
        }) || !aiCards_.empty() || powerPageOpened_;
        const bool busy = disconnectAllPending_ || disconnectAllInProgress_ ||
            connectionCleanup_.Busy() || cancelledConnectionPending_ ||
            std::any_of(sessions_.begin(), sessions_.end(), [](const auto& s) { return s && s->disconnecting; });
        const wchar_t* batchText = busy ? L"正在断开…" : live ? L"全部断开" : L"全部关闭";
        if (ControlText(disconnectAllButton_) != batchText) {
            SetWindowTextW(disconnectAllButton_, batchText);
        }
        EnableWindow(disconnectAllButton_, !busy && (live || closable) && !boardSmokeTest_.Running());
        InvalidateRect(disconnectAllButton_, nullptr, FALSE);
    }
}

void MainWindow::ContinueReconnectAll() {
    if (!reconnectAllActive_ || closing_) { KillTimer(window_, ReconnectAllTimerId); return; }
    if (boardSmokeTest_.Running() || macro_.Running()) {
        reconnectAllActive_ = false;
        KillTimer(window_, ReconnectAllTimerId);
        AppendStatus(L"测试或命令正在运行，已停止批量重连。", true);
        RefreshConnectionActions();
        return;
    }
    if (pendingSession_ || pendingReconnectId_ || connectionCleanup_.Busy()) return;
    while (!reconnectAllSessions_.empty()) {
        const auto id = reconnectAllSessions_.front();
        reconnectAllSessions_.erase(reconnectAllSessions_.begin());
        const auto it = std::find_if(sessions_.begin(), sessions_.end(), [id](const auto& s) { return s && s->id == id; });
        if (it == sessions_.end() || !(*it)->disconnected || (*it)->disconnecting) continue;
        SwitchSession(static_cast<size_t>(std::distance(sessions_.begin(), it)));
        Reconnect();
        return;
    }
    if (reconnectAllPower_) {
        reconnectAllPower_ = false;
        KillTimer(window_, ReconnectAllTimerId);
        if (powerPageOpened_ && !powerPane_.HasConnection()) { ShowPowerPage(); powerPane_.ShowConnection(); }
        if (reconnectAllActive_) SetTimer(window_, ReconnectAllTimerId, 100, nullptr);
        return;
    }
    reconnectAllActive_ = false;
    KillTimer(window_, ReconnectAllTimerId);
    AppendStatus(L"全部重连操作结束，请查看各连接卡片的实际状态。", false);
    RefreshConnectionActions();
}

void MainWindow::DisconnectNonAiConnections() {
    if (connectionCleanup_.Busy() || disconnectAllPending_ || boardSmokeTest_.Running()) return;
    const bool live = (pendingSession_ && !aiRemoteConnect_) || powerPane_.HasConnection() ||
        std::any_of(sessions_.begin(), sessions_.end(), [](const auto& s) { return s && !s->disconnected; });
    if (!live) {
        std::vector<std::uint64_t> ids;
        const auto activeId = activeSession_ ? activeSession_->id : 0;
        for (const auto& session : sessions_)
            if (session && session->disconnected && session->id != activeId) ids.push_back(session->id);
        if (activeId && FindSession(activeId) && FindSession(activeId)->disconnected) ids.push_back(activeId);
        for (const auto id : ids) CloseSession(id);
        if (powerPageOpened_ && !powerPane_.HasConnection()) {
            powerPageOpened_ = false;
            if (powerVisible_) { powerVisible_ = false; ShowWindow(powerPane_.Handle(), SW_HIDE); }
        }
        RefreshConnectionList(); RefreshConnectionActions(); SyncTerminalVisibility();
        RECT bounds{}; GetClientRect(window_, &bounds); LayoutControls(bounds.right, bounds.bottom);
        OperationAuditLogger::Instance().Record("MANUAL", "session.close_all", "all", "count=" + std::to_string(ids.size()));
        AppendStatus(L"已关闭断开的连接卡片。", false);
        return;
    }
    xfer_.Cancel();
    sftp_.CancelIo();
    const auto macroSession = macro_.Running() ? macro_.Session() : 0;
    StopCommandSequence(CommandSequenceEnd::Interrupted, L"用户断开所有连接");
    const std::wstring outcome = macroSession ? statusText_ : L"";
    if (auto* owner = FindSession(macroSession)) owner->disconnectCommandOutcome = outcome;
    if (pendingSession_ && !aiRemoteConnect_) {
        connectionCancel_ = true;
        CancelPendingConnection();
    }
    for (const auto& session : sessions_) if (session && !session->disconnected) BeginDisconnect(*session);
    OperationAuditLogger::Instance().Record("MANUAL", "session.disconnect_all", "all",
                                            "count=" + std::to_string(sessions_.size()));
    bool powerFailed = false;
    if (powerPane_.HasConnection()) {
        const auto action = powerPane_.DisconnectConnection(false);
        powerDisconnectActionId_ = action.value("id", std::string());
        if (action.contains("error")) powerFailed = true;
        else disconnectAllPending_ = true;
    }
    RefreshConnectionActions(); RefreshConnectionList();
    auto status = outcome.empty() ? std::wstring(L"正在断开连接，卡片将保留。") : outcome;
    if (powerFailed) status += L"\n电源断开请求失败；请检查连接和输出状态。";
    AppendStatus(status, powerFailed || !outcome.empty());
}

void MainWindow::DisconnectAll() {
    if (connectionCleanup_.Busy() || disconnectAllPending_) return;
    const bool live=pendingSession_||AnyAiConnected()||powerPane_.HasConnection()||
        std::any_of(sessions_.begin(),sessions_.end(),[](const auto& s){return !s->disconnected;});
    if (!live) {
        OperationAuditLogger::Instance().Record("MANUAL", "session.close_all", "all",
                                                "count=" + std::to_string(sessions_.size()));
        while(!sessions_.empty()) CloseSession(sessions_.back()->id);
        ShutdownAllAiCards();
        aiVisible_=false; powerVisible_=false; powerPageOpened_=false;
        RefreshConnectionList(); RefreshConnectionActions();
        RECT r{};GetClientRect(window_,&r);LayoutControls(r.right,r.bottom);
        AppendStatus(L"全部卡片已关闭",false); return;
    }
    xfer_.Cancel();
    for (auto& card : aiCards_) {
        if (card && card->pane) card->pane->Disconnect();
    }
    sftp_.CancelIo();
    const auto macroSession = macro_.Running() ? macro_.Session() : 0;
    StopCommandSequence(CommandSequenceEnd::Interrupted,L"用户断开全部连接");
    const std::wstring commandOutcome = macroSession ? statusText_ : L"";
    if (auto* owner = FindSession(macroSession)) owner->disconnectCommandOutcome = commandOutcome;
    connectionCancel_=true;
    if (pendingSession_) CancelPendingConnection();
    for(const auto& session:sessions_) BeginDisconnect(*session);
    OperationAuditLogger::Instance().Record("MANUAL", "session.disconnect_all", "all",
                                            "count=" + std::to_string(sessions_.size()));
    if(powerPane_.HasConnection()) {
        const auto action=powerPane_.DisconnectConnection(false);
        powerDisconnectActionId_ = action.value("id", std::string());
        if(action.contains("error")) {
            AppendStatus(L"电源断开请求失败；请检查连接和输出状态。", true);
        } else disconnectAllPending_=true;
    }
    RefreshConnectionActions(); RefreshConnectionList();
    AppendStatus(commandOutcome.empty() ? L"正在断开全部连接，卡片将保留；完成后可点击全部关闭" :
                 commandOutcome + L"\n正在断开全部连接，卡片将保留；完成后可点击全部关闭", !commandOutcome.empty());
}

void MainWindow::CancelPendingConnection() {
    remoteSerialBatch_.clear();
    if (!pendingSession_ || cancelledConnectionPending_) return;
    connectionCancel_ = true;
    cancelledConnectionPending_ = true;
    pendingSession_->connection->CancelStart();
    sessionService_.Unregister("session-" + std::to_string(pendingSession_->id));
    apiServer_.EnqueueSessions(sessionService_.Ids());
    AppendStatus(L"已请求取消连接，等待驱动或连接线程释放资源。", false);
    FinishPendingConnection();
}

void MainWindow::FinishPendingConnection() {
    if (!cancelledConnectionPending_ && !connectionResultReady_) return;
    if (connectionThread_.joinable() &&
        WaitForSingleObject(reinterpret_cast<HANDLE>(connectionThread_.native_handle()), 0) != WAIT_OBJECT_0) {
        SetTimer(window_, PendingConnectionTimerId, 10, nullptr);
        return;
    }
    KillTimer(window_, PendingConnectionTimerId);
    if (connectionThread_.joinable()) connectionThread_.join();
    if (!cancelledConnectionPending_) {
        connectionResultReady_ = false;
        auto error = std::move(connectionResultError_);
        CompleteConnection(connectionResultSuccess_, error);
        ConnectNextRemoteSerial();
        return;
    }
    connectionResultReady_ = false;
    connectionResultError_.clear();
    // Startup can succeed just before the cancel flag is observed. Retain and
    // stop that transport off the UI thread even in that race.
    if (pendingSession_) {
        auto transport = pendingSession_->connection;
        auto log = pendingSession_->logger;
        connectionCleanup_.Retire([transport, log] {
            if (transport) transport->Stop();
            if (log) log->Stop();
        });
        // This task has no retained card completion token. Poll its cleanup
        // counter too, so cancel cannot leave the reconnect button disabled.
        SetTimer(window_,SessionCleanupTimerId,40,nullptr);
    }
    pendingSession_.reset(); pendingReconnectId_=0; pendingCardReconnect_=false;
    pendingConnectionData_.clear(); pendingConnectionBytes_=0;
    cancelledConnectionPending_ = false;
    AppendStatus(L"连接已取消。", false);
    RefreshConnectionActions(); RefreshConnectionList();
}

MainWindow::SessionState* MainWindow::FindSession(std::uint64_t id) {
    const auto found = std::find_if(sessions_.begin(), sessions_.end(),
        [id](const std::unique_ptr<SessionState>& item) { return item->id == id; });
    return found == sessions_.end() ? nullptr : found->get();
}

MainWindow::AiCardState* MainWindow::FindAiCard(std::uint64_t cardId) {
    for (auto& card : aiCards_) {
        if (card && card->id == cardId) return card.get();
    }
    return nullptr;
}

const MainWindow::AiCardState* MainWindow::FindAiCard(std::uint64_t cardId) const {
    for (const auto& card : aiCards_) {
        if (card && card->id == cardId) return card.get();
    }
    return nullptr;
}

MainWindow::AiCardState* MainWindow::ActiveAiCard() {
    return FindAiCard(activeAiCardId_);
}

const MainWindow::AiCardState* MainWindow::ActiveAiCard() const {
    return FindAiCard(activeAiCardId_);
}

AiPane* MainWindow::ActiveAiPane() {
    auto* card = ActiveAiCard();
    return card ? card->pane.get() : nullptr;
}

const AiPane* MainWindow::ActiveAiPane() const {
    const auto* card = ActiveAiCard();
    return card ? card->pane.get() : nullptr;
}

std::shared_ptr<ai::LocalWorkspaceService> MainWindow::ActiveLocalWorkspace() const {
    if (const auto* card = ActiveAiCard(); card && card->localWorkspace)
        return card->localWorkspace;
    return localWorkspace_;
}

std::wstring MainWindow::AiCardTitle(const AiCardState& card) const {
    if (const auto alias = ReadCardAlias(AiAliasKey(card)); !alias.empty()) return alias;
    if (!card.customTitle.empty()) return card.customTitle;
    if (card.boardSmoke) return L"板卡测试";
    if (card.pane) {
        const auto leaf = card.pane->WorkspaceDisplayName();
        if (!leaf.empty()) return L"AI · " + leaf;
    }
    if (aiCards_.size() <= 1) return L"AI 助手";
    return L"AI #" + std::to_wstring(card.id);
}

bool MainWindow::AnyAiConnected() const {
    return std::any_of(aiCards_.begin(), aiCards_.end(), [](const auto& card) {
        return card && card->pane && card->pane->Connected();
    });
}

bool MainWindow::AnyAiBusy() const {
    return std::any_of(aiCards_.begin(), aiCards_.end(), [](const auto& card) {
        return card && card->pane && card->pane->Busy();
    });
}

void MainWindow::UpdateAiPetActivity() {
    pet::Activity activity = pet::Activity::Offline;
    if (const auto* active = ActiveAiCard(); active && active->pane && aiVisible_) {
        activity = active->pane->CompanionActivity();
    } else if (const auto* active = ActiveAiCard(); active && active->pane && active->pane->TaskRunning()) {
        activity = active->pane->CompanionActivity();
    } else {
        for (const auto& card : aiCards_) {
            if (card && card->pane && card->pane->TaskRunning()) {
                activity = card->pane->CompanionActivity();
                break;
            }
        }
        if (activity == pet::Activity::Offline) {
            if (const auto* active = ActiveAiCard(); active && active->pane) {
                activity = active->pane->CompanionActivity();
            }
        }
    }
    aiPet_.Activity(activity);
}

MainWindow::AiCardState* MainWindow::CreateAiCard() {
    auto card = std::make_unique<AiCardState>();
    const std::uint64_t cardId = nextAiCardId_++;
    card->id = cardId;
    card->localWorkspace = std::make_shared<ai::LocalWorkspaceService>();
    card->pane = std::make_unique<AiPane>();
    card->pane->SetCardId(cardId);
    if (!card->pane->Create(window_, uiFont_, darkMode_,
            [this, cardId](const std::string& method, const Json& params) {
                return AiDeviceRequestForCard(cardId, method, params);
            })) {
        return nullptr;
    }
    if (card->pane->Handle()) ShowWindow(card->pane->Handle(), SW_HIDE);
    card->pane->SetLocalWorkspaceService(card->localWorkspace);
    card->pane->SetEnsureMcpPortProvider([this, cardId]() { return EnsureAiCardMcpPort(cardId); });
    card->pane->SetRemoteFsRunner([this, cardId](const std::string& op, const Json& params, AiPane::RemoteFsCallback done) {
        RunAiRemoteFsForCard(cardId, op, params, std::move(done));
    });
    card->pane->SetVoiceGuard([this, cardId]() {
        for (const auto& c : aiCards_) {
            if (c && c->id != cardId && c->pane && c->pane->VoiceBusy())
                return false;
        }
        return true;
    });
    AiPane::SidebarCallbacks callbacks;
    callbacks.onTurnStarted = [this, cardId](std::uint64_t turnSeq) { HandleAiTurnStarted(cardId, turnSeq); };
    callbacks.onExecEvent = [this, cardId](const ai::ExecProgressEvent& ev) { HandleAiExecEvent(cardId, ev); };
    callbacks.onFocusExec = [this, cardId](const std::string& execId) { FocusAiExecInSidebar(cardId, execId); };
    callbacks.onFileChangesUpdated = [this, cardId](const std::vector<ai::FileChangeRecord>& changes,
                                                    std::uint64_t turnSeq,
                                                    const std::string& focusId,
                                                    bool autoSwitch) {
        HandleAiFileChanges(cardId, changes, turnSeq, focusId, autoSwitch);
    };
    card->pane->SetSidebarCallbacks(std::move(callbacks));
    AiCardState* raw = card.get();
    aiCards_.push_back(std::move(card));
    return raw;
}

void MainWindow::SelectAiCard(std::uint64_t cardId, bool connectIfDisconnected) {
    auto* card = FindAiCard(cardId);
    if (card && card->boardSmoke) {
        ShowBoardSmokePage(connectIfDisconnected);
        return;
    }
    if (!card || !card->pane) return;
    boardSmokeVisible_ = false;
    if (macro_.Running()) StopCommandSequence(CommandSequenceEnd::Interrupted, L"切换到 AI 页面");
    const bool switchingCard = !aiVisible_ || activeAiCardId_ != cardId;
    if (activeAiCardId_ != cardId && aiChangesPane_.Handle()) {
        if (auto* prevCard = FindAiCard(activeAiCardId_)) {
            const std::string selectedId = aiChangesPane_.SelectedChangeId();
            if (!selectedId.empty()) prevCard->fileChangesFocusId = selectedId;
        }
    }
    activeAiCardId_ = cardId;
    KillTimer(window_, SideAnimationTimerId);
    rightPanelAnimating_ = false;
    rightPanelAnimatedWidth_ = -1;
    powerVisible_ = false;
    aiVisible_ = true;
    card->unreadComplete = false;
    card->unreadError = false;
    aiSidebarTab_ = card->sidebarTab;
    aiPreviewSessionId_ = card->previewSessionId;
    UiResetActionCooldown(disconnectButton_, IdDisconnect);
    SyncAiTargetBinding();
    {
        std::lock_guard<std::mutex> lock(activeMcpWorkspaceMutex_);
        activeMcpWorkspace_ = card->localWorkspace ? card->localWorkspace : localWorkspace_;
    }
    if (switchingCard) {
        if (aiChangesPane_.Handle()) {
            aiChangesPane_.SetGitWorkspace(card->localWorkspace);
            const auto& cardChanges = !card->pane->FileChanges().empty() ? card->pane->FileChanges() : card->fileChanges;
            const std::uint64_t cardTurnSeq = !card->pane->FileChanges().empty() ? card->pane->CurrentTurnSeq() : card->fileChangesTurnSeq;
            aiChangesPane_.SetChanges(cardChanges, cardTurnSeq, card->fileChangesFocusId);
        }
        const AiExecHistoryEntry* activeExec = nullptr;
        for (const auto& entry : card->execHistory) {
            if (entry.execId == card->execSelectedId) {
                activeExec = &entry;
                break;
            }
        }
        if (activeExec) {
            ResetAiExecTerminalToEntry(*activeExec);
        } else {
            if (aiExecParser_) {
                const auto clearSeq = terminalParser_.Clear(aiExecParser_);
                aiExecMinimumSequence_ = (std::max)(aiExecMinimumSequence_, clearSeq);
            }
            aiExecTerminalState_.terminal.Clear();
            aiExecTerminalState_.terminalScrollOffset = 0;
            aiExecTerminalState_.terminalHorizontalOffset = 0;
            aiExecTerminalState_.terminalHasNewOutput = false;
            terminalViewport_.ClearSelection();
        }
    } else if (aiChangesPane_.Handle()) {
        const auto& cardChanges = !card->pane->FileChanges().empty() ? card->pane->FileChanges() : card->fileChanges;
        const std::uint64_t cardTurnSeq = !card->pane->FileChanges().empty() ? card->pane->CurrentTurnSeq() : card->fileChangesTurnSeq;
        aiChangesPane_.SetChanges(cardChanges, cardTurnSeq, card->fileChangesFocusId);
    }
    UpdateAiChangesTabBadge();
    RefreshAiExecCombo();
    RefreshConnectionList();
    RECT client{};
    GetClientRect(window_, &client);
    LayoutControls(client.right, client.bottom);
    InvalidateRect(window_, nullptr, FALSE);
    for (HWND button : toolbarButtons_) InvalidateRect(button, nullptr, FALSE);
    SyncAiTerminal();
    UpdateAiPetActivity();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);

    if (connectIfDisconnected && !card->pane->Connected()) {
        const bool ok = card->pane->ShowConnection();
        if (ok && card->pane->Connected()) card->pane->FocusInput();
    }
}

void MainWindow::OpenNewAiCard() {
    if (aiCards_.size() >= 12) {
        AppendStatus(L"最多同时打开 12 个 AI 卡片", true);
        if (auto* cur = ActiveAiCard()) SelectAiCard(cur->id, false);
        else if (!aiCards_.empty()) SelectAiCard(aiCards_.back()->id, false);
        return;
    }
    const bool hadCards = !aiCards_.empty();
    const bool wasAi = aiVisible_;
    const bool wasPower = powerVisible_;
    const std::uint64_t prevCardId = activeAiCardId_;
    auto* card = CreateAiCard();
    if (!card || !card->pane) return;
    SelectAiCard(card->id, false);
    const bool confirmed = card->pane->ShowConnection();
    if (!confirmed && hadCards && card->pane && !card->pane->Connected() && !card->pane->Busy()) {
        const std::uint64_t newId = card->id;
        CloseAiCard(newId);
        if (wasAi && FindAiCard(prevCardId)) {
            SelectAiCard(prevCardId, false);
        } else if (wasPower && powerPageOpened_) {
            ShowPowerPage();
        } else if (activeSession_) {
            for (size_t i = 0; i < sessions_.size(); ++i) {
                if (sessions_[i].get() == activeSession_) {
                    SwitchSession(i, SessionFocus::Preserve);
                    break;
                }
            }
        }
        return;
    }
    RefreshConnectionList();
    UpdateAiPetActivity();
    if (card->pane && card->pane->Connected()) card->pane->FocusInput();
}

void MainWindow::ShowAiPage(bool connect) {
    const auto normal = std::find_if(aiCards_.rbegin(), aiCards_.rend(), [](const auto& card) { return !card->boardSmoke; });
    if (normal == aiCards_.rend()) {
        auto* card = CreateAiCard();
        if (!card) return;
        activeAiCardId_ = card->id;
    } else if (!FindAiCard(activeAiCardId_) || FindAiCard(activeAiCardId_)->boardSmoke) {
        activeAiCardId_ = (*normal)->id;
    }
    SelectAiCard(activeAiCardId_, connect);
}

void MainWindow::CloseAiCard(std::uint64_t cardId) {
    auto it = std::find_if(aiCards_.begin(), aiCards_.end(),
                           [cardId](const auto& item) { return item && item->id == cardId; });
    if (it == aiCards_.end()) return;
    for (auto ownIt = sessionAiWriteOwner_.begin(); ownIt != sessionAiWriteOwner_.end();) {
        if (ownIt->second == cardId) ownIt = sessionAiWriteOwner_.erase(ownIt);
        else ++ownIt;
    }
    auto removed = std::move(*it);
    aiCards_.erase(it);
    const bool wasBoardVisible = boardSmokeVisible_ && removed->boardSmoke;
    const bool wasActive = (activeAiCardId_ == cardId);
    const bool wasVisible = aiVisible_ && wasActive;
    if (wasActive) activeAiCardId_ = 0;

    if (removed->localWorkspace) removed->localWorkspace->CancelAllExecs();
    if (removed->pane) removed->pane->DestroyUi();
    if (removed->loopbackMcpServer) removed->loopbackMcpServer->Stop();
    auto sharedCard = std::shared_ptr<AiCardState>(std::move(removed));
    connectionCleanup_.Retire([sharedCard]() mutable {
        if (sharedCard->loopbackMcpServer) {
            sharedCard->loopbackMcpServer->Stop();
            sharedCard->loopbackMcpServer.reset();
        }
        sharedCard->loopbackMcpDispatcher.reset();
        if (sharedCard->pane) sharedCard->pane->WaitForShutdown();
        if (sharedCard->localWorkspace) {
            sharedCard->localWorkspace->CancelAllExecs();
            sharedCard->localWorkspace.reset();
        }
        sharedCard->pane.reset();
    });
    if (window_) SetTimer(window_, SessionCleanupTimerId, 40, nullptr);

    if (aiCards_.empty()) {
        activeAiCardId_ = 0;
        aiVisible_ = false;
        aiPreviewSessionId_.clear();
        if (aiExecParser_) {
            const auto clearSeq = terminalParser_.Clear(aiExecParser_);
            aiExecMinimumSequence_ = (std::max)(aiExecMinimumSequence_, clearSeq);
        }
        aiExecTerminalState_.terminal.Clear();
        if (aiChangesPane_.Handle()) {
            aiChangesPane_.SetGitWorkspace(localWorkspace_);
            aiChangesPane_.SetChanges({}, 0);
        }
        {
            std::lock_guard<std::mutex> lock(activeMcpWorkspaceMutex_);
            activeMcpWorkspace_ = localWorkspace_;
        }
        if (wasVisible) {
            if (activeSession_) {
                for (size_t i = 0; i < sessions_.size(); ++i) {
                    if (sessions_[i].get() == activeSession_) {
                        SwitchSession(i, SessionFocus::Preserve);
                        UpdateAiPetActivity();
                        return;
                    }
                }
            } else if (powerPageOpened_) {
                ShowPowerPage();
                UpdateAiPetActivity();
                return;
            }
            ShowWindow(terminal_, SW_SHOW);
        }
    } else if (wasVisible || !FindAiCard(activeAiCardId_)) {
        const auto nextId = aiCards_.back()->id;
        if (wasVisible) {
            SelectAiCard(nextId, false);
            UpdateAiPetActivity();
            return;
        }
        activeAiCardId_ = nextId;
    }
    if (wasBoardVisible) {
        LeaveBoardSmokePage();
        UpdateAiPetActivity();
        return;
    }
    RefreshConnectionList();
    RECT r{};
    GetClientRect(window_, &r);
    LayoutControls(r.right, r.bottom);
    UpdateAiPetActivity();
    RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void MainWindow::ShowCardContextMenu(NavItem item, POINT screenPoint) {
    const auto powerTarget = item.kind == NavItemKind::Power ? powerPane_.CardConnectionIdentity() : std::string{};
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const std::pair<CardAction, const wchar_t*> entries[] = {
        {CardAction::Close, L"关闭"}, {CardAction::Reconnect, L"重连"},
        {CardAction::Disconnect, L"断开"}, {CardAction::Rename, L"重命名"}};
    for (const auto& [action, label] : entries)
        AppendMenuW(menu, MF_STRING | (CanUseCardAction(item, action) ? 0 : MF_GRAYED),
                    static_cast<UINT>(action), label);
    const UINT command = UiPopupMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPoint.x, screenPoint.y,
        window_, UiFieldStyle{&darkMode_, uiFont_, Ui::Dpi});
    DestroyMenu(menu);
    if (command && (item.kind != NavItemKind::Power || powerTarget == powerPane_.CardConnectionIdentity()))
        RunCardAction(item, static_cast<CardAction>(command));
}

bool MainWindow::CanUseCardAction(NavItem item, CardAction action) {
    if (closing_ || disconnectAllPending_) return false;
    const bool running = boardSmokeTest_.Running();
    switch (item.kind) {
    case NavItemKind::Session: {
        const auto* session = FindSession(item.id);
        if (!session || session->disconnecting || pendingReconnectId_ == item.id ||
            (running && boardSmokeTest_.UsesSerial(item.id))) return false;
        const bool live = !session->disconnected && session->connection && session->connection->IsConnected();
        switch (action) {
        case CardAction::Close: return session->disconnected || live;
        case CardAction::Reconnect:
            return session->disconnected && !session->udpRaw && !pendingSession_ && !pendingReconnectId_ &&
                !cancelledConnectionPending_ && !reconnectAllActive_ && !connectionCleanup_.Busy() &&
                (session->mode == 3 ? !session->remoteCom.empty() && !session->remoteInstance.empty()
                                    : session->mode >= 0 && session->mode <= 4);
        case CardAction::Disconnect: return live;
        case CardAction::Rename: return !CardAliasKey(item).empty();
        }
        return false;
    }
    case NavItemKind::AiCard:
    case NavItemKind::Board: {
        const auto* card = FindAiCard(item.id);
        if (!card || card->boardSmoke != (item.kind == NavItemKind::Board) ||
            (running && (card->boardSmoke || item.id == boardSmokeAiId_)) ||
            (aiRemoteConnect_ && aiRemoteConnectCardId_ == item.id)) return false;
        const auto* pane = card->pane.get();
        const bool connected = pane && pane->Connected();
        if (pane && (pane->TaskRunning() || pane->VoiceBusy() || (!connected && pane->Busy()))) return false;
        if (action == CardAction::Rename) return !CardAliasKey(item).empty();
        if (card->boardSmoke) return action == (connected ? CardAction::Disconnect : CardAction::Close);
        return action == CardAction::Close || (action == CardAction::Disconnect && connected);
    }
    case NavItemKind::Power: {
        if (!powerPageOpened_ || !powerDisconnectActionId_.empty() || powerPane_.CardConnectionBusy() ||
            (running && boardSmokeTest_.UsesBoardHardware() && !boardSmokePowerId_.empty() &&
             powerService_.State().value("connectionId", std::string{}) == boardSmokePowerId_)) return false;
        return action == CardAction::Close || action == CardAction::Rename ||
               (action == CardAction::Disconnect && powerPane_.HasConnection());
    }
    }
    return false;
}

void MainWindow::RunCardAction(NavItem item, CardAction action) {
    if (!CanUseCardAction(item, action)) return;
    if (action == CardAction::Rename) {
        const auto key = CardAliasKey(item);
        std::wstring alias;
        if (!PromptSftpValue(L"重命名连接卡片", L"卡片名称（留空恢复默认）", ReadCardAlias(key),
                             SftpInputPurpose::CardTitle, alias) ||
            !CanUseCardAction(item, action) || CardAliasKey(item) != key) return;
        alias = Trim(std::move(alias));
        if (alias.empty()) cardAliases_.erase(key);
        else cardAliases_[key] = alias;
        if (item.kind == NavItemKind::Session) FindSession(item.id)->cardAlias = std::move(alias);
        SaveUiState();
        RefreshConnectionList();
        return;
    }
    if (item.kind == NavItemKind::Session) {
        if (action == CardAction::Reconnect) { ReconnectSession(item.id, true); return; }
        // Re-evaluate the exact target and its transfer after the confirmation's modal pump.
        const auto xfer = xfer_.State();
        const auto sftp = sftp_.OperationSession() == item.id ? sftp_.ActiveTransfer() : 0;
        if (!ConfirmActiveTransfers(action == CardAction::Close ? L"关闭该卡片" : L"断开该连接", true, item.id) ||
            !CanUseCardAction(item, action)) return;
        const auto current = xfer_.State();
        if ((current.busy && current.session == item.id && (!xfer.busy || xfer.session != item.id ||
            current.path != xfer.path || current.direction != xfer.direction || current.protocol != xfer.protocol)) ||
            (sftp_.OperationSession() == item.id && sftp_.ActiveTransfer() != sftp)) return;
        auto* session = FindSession(item.id);
        if (action == CardAction::Close) CloseSession(item.id, true);
        else {
            BeginDisconnect(*session);
            OperationAuditLogger::Instance().Record("MANUAL", "session.disconnect",
                "session-" + std::to_string(item.id), WideToMultiByte(session->name, CP_UTF8));
        }
        return;
    }
    if (item.kind == NavItemKind::Power) {
        if (!powerPane_.HasConnection()) { ClosePowerCard(); return; }
        const auto result = powerPane_.DisconnectConnection(true);
        powerDisconnectActionId_ = result.value("id", std::string{});
        if (action == CardAction::Close) {
            closePowerCardAfterDisconnect_ = !powerDisconnectActionId_.empty();
            if (!closePowerCardAfterDisconnect_ && result.value("state", std::string{}) == "completed" &&
                !powerPane_.HasConnection()) ClosePowerCard();
        }
        RefreshConnectionList();
        return;
    }
    if (action == CardAction::Close) CloseAiCard(item.id);
    else if (auto* card = FindAiCard(item.id); card && card->pane) {
        card->pane->Disconnect();
        if (item.kind == NavItemKind::Board) LeaveBoardSmokePage();
    }
}

void MainWindow::ClosePowerCard() {
    powerPageOpened_ = false;
    if (powerVisible_) {
        powerVisible_ = false;
        ShowWindow(powerPane_.Handle(), SW_HIDE);
        SyncTerminalVisibility();
        RECT bounds{};
        GetClientRect(window_, &bounds);
        LayoutControls(bounds.right, bounds.bottom);
    }
    RefreshConnectionList();
}

void MainWindow::ShutdownAllAiCards() {
    for (auto& card : aiCards_) {
        if (!card) continue;
        if (card->localWorkspace) card->localWorkspace->CancelAllExecs();
        if (card->pane) card->pane->BeginShutdown();
        if (card->loopbackMcpServer) {
            card->loopbackMcpServer->Stop();
            card->loopbackMcpServer.reset();
        }
        card->loopbackMcpDispatcher.reset();
    }
    for (auto& card : aiCards_) {
        if (!card) continue;
        if (card->pane) card->pane->WaitForShutdown();
        if (card->localWorkspace) {
            card->localWorkspace->CancelAllExecs();
            card->localWorkspace.reset();
        }
    }
    aiCards_.clear();
    activeAiCardId_ = 0;
    aiVisible_ = false;
    sessionAiWriteOwner_.clear();
}

Json MainWindow::AiDeviceRequest(const std::string& method, const Json& params) {
    return AiDeviceRequestForCard(activeAiCardId_, method, params);
}

Json MainWindow::AiDeviceRequestForCard(std::uint64_t cardId, const std::string& method, const Json& params) {
    auto error = [](const std::string& text) -> Json { return {{"error", text}}; };
    if (closing_ && method != "release") return error("Application closing");
    if (method.rfind("mcp:", 0) == 0) {
        if (const auto* card = FindAiCard(cardId); card && method.rfind("mcp:workspace.", 0) == 0 && card->localWorkspace) {
            return card->localWorkspace->ExecuteTool(method.substr(4), params);
        }
        return McpExecute(method.substr(4), params);
    }
    if (method == "clipboardNotice") {
        const std::string text = params.value("text", std::string(u8"已复制选中文字"));
        const auto wide = MultiByteToWide(reinterpret_cast<const uint8_t*>(text.data()), text.size(), CP_UTF8);
        ShowClipboardNotice(wide.empty() ? L"已复制选中文字" : wide);
        return Json::object();
    }
    if (method == "selection") {
        const auto id=params.value("sessionId",std::string());
        if (ShowingAiExecTerminal() || !activeSession_ || id!="session-"+std::to_string(activeSession_->id) || !HasTerminalSelection())
            return error("请先在关联终端选择需要附加的内容");
        return {{"text",WideToMultiByte(TerminalSelectionText(false),CP_UTF8)}};
    }
    if (method == "connectRemote") {
        if (pendingSession_) return error("Another connection is being established");
        aiRemoteConnect_ = true;
        aiRemoteConnectCardId_ = cardId;
        OpenConnectionDialog(3);
        if (!pendingSession_) {
            aiRemoteConnect_ = false;
            aiRemoteConnectCardId_ = 0;
        }
        return {{"pending", pendingSession_ != nullptr}};
    }
    if (method == "remote_fs.sessions") {
        Json arr = Json::array();
        for (const auto& s : sessions_) {
            if (!s || s->mode != 0 || s->disconnecting || s->disconnected || !s->connection || !s->connection->IsConnected())
                continue;
            arr.push_back({
                {"id", "session-" + std::to_string(s->id)},
                {"name", WideToMultiByte(s->name, CP_UTF8)},
                {"host", WideToMultiByte(s->host, CP_UTF8)},
                {"port", s->port},
                {"directory", WideToMultiByte(s->sftpDirectory, CP_UTF8)}
            });
        }
        return arr;
    }
    if (method.rfind("tftp.", 0) == 0) {
        if (!tftpServer_) return error("TFTP server not initialized");
        auto isAllowedBindIp = [&](const std::string& ip) -> bool {
            if (ip.empty()) return false;
            if (ip == "0.0.0.0") return true;
            sockaddr_in sa{};
            if (InetPtonA(AF_INET, ip.c_str(), &sa.sin_addr) != 1) return false;
            if (ip == "127.0.0.1") return true;
            const auto ips = tftpServer_->LocalIps();
            return std::find(ips.begin(), ips.end(), ip) != ips.end();
        };
        auto buildDirFilesJson = [](const std::wstring& dir, Json& outFiles, Json& outPublished, std::wstring& err) -> bool {
            std::vector<TftpDirectoryEntry> entries;
            if (!ListLocalTftpDirectory(dir, entries, err)) {
                return false;
            }
            outFiles = Json::array();
            outPublished = Json::array();
            for (const auto& entry : entries) {
                const auto nameW = MultiByteToWide(reinterpret_cast<const uint8_t*>(entry.name.data()),
                                                   entry.name.size(), CP_UTF8);
                const std::wstring fullW = (std::filesystem::path(dir) / nameW).native();
                const std::string fullUtf8 = WideToMultiByte(fullW, CP_UTF8);
                outFiles.push_back({
                    {"name", entry.name},
                    {"size", entry.size},
                    {"sizeKnown", entry.sizeKnown},
                    {"path", fullUtf8}
                });
                outPublished.push_back({
                    {"tftpName", entry.name},
                    {"type", "local"},
                    {"path", fullUtf8},
                    {"host", ""},
                    {"size", entry.size},
                    {"sizeKnown", entry.sizeKnown},
                    {"status", "Ready"},
                    {"error", ""}
                });
            }
            return true;
        };

        if (method == "tftp.status") {
            const auto root = tftpServer_->RootConfig();
            const auto localIps = tftpServer_->LocalIps();
            const std::string defaultIp = tftpServer_->DefaultIp();
            const std::string selectedIp = tftpPane_.Handle()
                ? WideToMultiByte(tftpPane_.SelectedBindIp(), CP_UTF8)
                : (tftpServer_->IsListening() ? tftpServer_->BindIp() : defaultIp);
            const std::string effectiveBindIp = tftpServer_->IsListening()
                ? tftpServer_->BindIp()
                : (selectedIp.empty() ? defaultIp : selectedIp);
            size_t fileCount = tftpServer_->PublishedCount();
            if (root.mode == TftpRootMode::Local && !root.localDirectory.empty()) {
                std::vector<TftpDirectoryEntry> entries;
                std::wstring listErr;
                fileCount = ListLocalTftpDirectory(root.localDirectory, entries, listErr) ? entries.size() : 0;
            }
            Json res = Json::object();
            res["ok"] = true;
            res["status"] = tftpServer_->State();
            res["listening"] = tftpServer_->IsListening();
            res["bindIp"] = effectiveBindIp;
            res["selectedBindIp"] = selectedIp;
            res["defaultIp"] = defaultIp;
            res["port"] = tftpServer_->Port();
            res["serverIps"] = localIps;
            res["directory"] = WideToMultiByte(root.localDirectory, CP_UTF8);
            res["rootMode"] = (root.mode == TftpRootMode::Local ? "local" : "none");
            res["fileCount"] = fileCount;
            res["publishedCount"] = tftpServer_->PublishedCount();
            res["activeTransfers"] = tftpServer_->ActiveTransferCount();
            return res;
        }
        if (method == "tftp.set_directory") {
            if (!params.contains("directory") || !params["directory"].is_string()) {
                return error("directory is required");
            }
            const std::string dirUtf8 = params["directory"].get<std::string>();
            if (dirUtf8.empty()) {
                return error("directory is required");
            }
            bool hasBindIp = false;
            std::string newBindIp;
            if (params.contains("bindIp") && !params["bindIp"].is_null()) {
                if (!params["bindIp"].is_string()) {
                    return error("bindIp must be a string");
                }
                newBindIp = params["bindIp"].get<std::string>();
                if (!newBindIp.empty()) {
                    if (!isAllowedBindIp(newBindIp)) {
                        return error("bindIp must be a valid local IPv4 address from serverIps, 127.0.0.1, or 0.0.0.0");
                    }
                    hasBindIp = true;
                }
            }
            const std::wstring dirW = MultiByteToWide(reinterpret_cast<const uint8_t*>(dirUtf8.data()),
                                                      dirUtf8.size(), CP_UTF8);
            std::wstring normalized, err;
            if (!ValidateLocalTftpDirectory(dirW, normalized, err)) {
                return error(WideToMultiByte(err, CP_UTF8));
            }
            const std::string prevIp = tftpServer_->BindIp();
            const uint16_t prevPort = tftpServer_->Port();
            if (!tftpServer_->SetLocalRoot(normalized, err)) {
                return error(WideToMultiByte(err, CP_UTF8));
            }
            if (hasBindIp) {
                if (tftpServer_->IsListening() && prevIp != newBindIp) {
                    tftpServer_->Stop();
                    if (!tftpServer_->Start(newBindIp, prevPort, err)) {
                        std::wstring rollbackErr;
                        tftpServer_->Start(prevIp, prevPort, rollbackErr);
                        if (tftpPane_.Handle()) tftpPane_.Refresh();
                        return error(WideToMultiByte(err, CP_UTF8));
                    }
                }
                if (tftpPane_.Handle()) {
                    tftpPane_.ConfigureBindIp(
                        MultiByteToWide(reinterpret_cast<const uint8_t*>(newBindIp.data()), newBindIp.size(), CP_UTF8),
                        true);
                }
            }
            if (tftpPane_.Handle()) {
                tftpPane_.ConfigureDirectory(normalized);
            }
            SaveUiState();
            Json files = Json::array();
            Json published = Json::array();
            std::wstring listErr;
            if (!buildDirFilesJson(normalized, files, published, listErr)) {
                return error(WideToMultiByte(listErr, CP_UTF8));
            }
            const std::string effectiveBindIp = tftpServer_->IsListening()
                ? tftpServer_->BindIp()
                : (tftpPane_.Handle() ? WideToMultiByte(tftpPane_.SelectedBindIp(), CP_UTF8)
                                      : (hasBindIp ? newBindIp : tftpServer_->DefaultIp()));
            return {
                {"ok", true},
                {"directory", WideToMultiByte(normalized, CP_UTF8)},
                {"listening", tftpServer_->IsListening()},
                {"bindIp", effectiveBindIp},
                {"fileCount", files.size()},
                {"files", files}
            };
        }
        if (method == "tftp.set_bind_ip") {
            if (!params.contains("bindIp") || !params["bindIp"].is_string()) {
                return error("bindIp is required");
            }
            const std::string newBindIp = params["bindIp"].get<std::string>();
            if (!isAllowedBindIp(newBindIp)) {
                return error("bindIp must be a valid local IPv4 address from serverIps, 127.0.0.1, or 0.0.0.0");
            }
            if (tftpServer_->IsListening() && tftpServer_->BindIp() != newBindIp) {
                const std::string prevIp = tftpServer_->BindIp();
                const uint16_t prevPort = tftpServer_->Port();
                tftpServer_->Stop();
                std::wstring err;
                if (!tftpServer_->Start(newBindIp, prevPort, err)) {
                    std::wstring rollbackErr;
                    tftpServer_->Start(prevIp, prevPort, rollbackErr);
                    if (tftpPane_.Handle()) tftpPane_.Refresh();
                    return error(WideToMultiByte(err, CP_UTF8));
                }
            }
            if (tftpPane_.Handle()) {
                tftpPane_.ConfigureBindIp(
                    MultiByteToWide(reinterpret_cast<const uint8_t*>(newBindIp.data()), newBindIp.size(), CP_UTF8),
                    true);
            }
            SaveUiState();
            return {
                {"ok", true},
                {"bindIp", tftpPane_.Handle() ? WideToMultiByte(tftpPane_.SelectedBindIp(), CP_UTF8) : newBindIp},
                {"listening", tftpServer_->IsListening()},
                {"port", tftpServer_->Port()},
                {"serverIps", tftpServer_->LocalIps()}
            };
        }
        if (method == "tftp.start") {
            bool hasDirectory = false;
            std::wstring normalizedDir;
            if (params.contains("directory") && !params["directory"].is_null()) {
                if (!params["directory"].is_string()) {
                    return error("directory must be a string");
                }
                const std::string dirUtf8 = params["directory"].get<std::string>();
                if (!dirUtf8.empty()) {
                    const std::wstring dirW = MultiByteToWide(
                        reinterpret_cast<const uint8_t*>(dirUtf8.data()), dirUtf8.size(), CP_UTF8);
                    std::wstring dirErr;
                    if (!ValidateLocalTftpDirectory(dirW, normalizedDir, dirErr)) {
                        return error(WideToMultiByte(dirErr, CP_UTF8));
                    }
                    hasDirectory = true;
                }
            }
            bool explicitIpProvided = false;
            std::string bindIp;
            if (params.contains("bindIp") && !params["bindIp"].is_null()) {
                if (!params["bindIp"].is_string()) {
                    return error("bindIp must be a string");
                }
                bindIp = params["bindIp"].get<std::string>();
                if (!bindIp.empty()) {
                    if (!isAllowedBindIp(bindIp)) {
                        return error("bindIp must be a valid local IPv4 address from serverIps, 127.0.0.1, or 0.0.0.0");
                    }
                    explicitIpProvided = true;
                }
            }
            if (!explicitIpProvided) {
                bindIp = tftpPane_.Handle()
                    ? WideToMultiByte(tftpPane_.SelectedBindIp(), CP_UTF8)
                    : tftpServer_->DefaultIp();
            }
            std::wstring err;
            if (hasDirectory) {
                if (!tftpServer_->SetLocalRoot(normalizedDir, err)) {
                    return error(WideToMultiByte(err, CP_UTF8));
                }
                if (tftpPane_.Handle()) {
                    tftpPane_.ConfigureDirectory(normalizedDir);
                }
            }
            uint16_t port = static_cast<uint16_t>(params.value("port", 69));
            if (!tftpServer_->Start(bindIp, port, err)) {
                if (tftpPane_.Handle()) tftpPane_.Refresh();
                return error(WideToMultiByte(err, CP_UTF8));
            }
            if (tftpPane_.Handle()) {
                if (explicitIpProvided) {
                    tftpPane_.ConfigureBindIp(
                        MultiByteToWide(reinterpret_cast<const uint8_t*>(bindIp.data()), bindIp.size(), CP_UTF8),
                        true);
                } else {
                    tftpPane_.Refresh();
                }
            }
            SaveUiState();
            return {
                {"ok", true},
                {"status", tftpServer_->State()},
                {"bindIp", tftpServer_->BindIp()},
                {"port", tftpServer_->Port()},
                {"serverIps", tftpServer_->LocalIps()},
                {"directory", WideToMultiByte(tftpServer_->RootConfig().localDirectory, CP_UTF8)}
            };
        }
        if (method == "tftp.stop") {
            tftpServer_->Stop();
            if (tftpPane_.Handle()) tftpPane_.Refresh();
            SaveUiState();
            return {{"ok", true}, {"status", "stopped"}};
        }
        if (method == "tftp.publish_local") {
            std::string tftpName = params.value("tftpName", std::string());
            std::string localPath = params.value("localPath", std::string());
            bool overwrite = params.value("allowOverwrite", false);
            if (tftpName.empty() || localPath.empty()) {
                return error("tftpName and localPath are required");
            }
            std::wstring pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(localPath.data()), localPath.size(), CP_UTF8);
            wchar_t configuredRoot[32768]{};
            const auto count = GetPrivateProfileStringW(L"Tftp", L"LocalPublishRoot", L"", configuredRoot,
                static_cast<DWORD>(std::size(configuredRoot)), uiSettingsPath_.c_str());
            auto root = std::filesystem::path(configuredRoot);
            if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();
            const std::filesystem::path file(pathW);
            const auto prefix = std::mismatch(root.begin(), root.end(), file.begin(), file.end());
            if (count >= std::size(configuredRoot) - 1 || !root.is_absolute() || !root.has_relative_path() ||
                prefix.first != root.end() || prefix.second == file.end())
                return error("Path is outside the locally configured Tftp.LocalPublishRoot");
            std::wstring err;
            if (!tftpServer_->PublishLocal(tftpName, pathW, overwrite, err)) {
                return error(WideToMultiByte(err, CP_UTF8));
            }
            if (tftpPane_.Handle()) tftpPane_.Refresh();
            SaveUiState();
            return {
                {"ok", true},
                {"tftpName", tftpName},
                {"type", "local"},
                {"path", localPath},
                {"status", "Ready"}
            };
        }
        if (method == "tftp.publish_remote") {
            return error("Remote SSH TFTP streaming has been removed; use local directory mode");
        }
        if (method == "tftp.unpublish") {
            std::string tftpName = params.value("tftpName", std::string());
            if (tftpName.empty()) return error("tftpName is required");
            bool ok = tftpServer_->Unpublish(tftpName);
            if (tftpPane_.Handle()) tftpPane_.Refresh();
            SaveUiState();
            return {{"ok", ok}, {"tftpName", tftpName}};
        }
        if (method == "tftp.list") {
            const auto root = tftpServer_->RootConfig();
            if (root.mode == TftpRootMode::Local && !root.localDirectory.empty()) {
                Json files = Json::array();
                Json published = Json::array();
                std::wstring err;
                if (!buildDirFilesJson(root.localDirectory, files, published, err)) {
                    return error(WideToMultiByte(err, CP_UTF8));
                }
                return {
                    {"ok", true},
                    {"mode", "directory"},
                    {"directory", WideToMultiByte(root.localDirectory, CP_UTF8)},
                    {"files", files},
                    {"published", published}
                };
            }
            auto items = tftpServer_->ListPublished();
            auto published = Json::array();
            auto files = Json::array();
            for (const auto& item : items) {
                auto info = item.source->Info();
                const std::string pathUtf8 = WideToMultiByte(info.displayPath, CP_UTF8);
                published.push_back({
                    {"tftpName", item.tftpName},
                    {"type", info.type},
                    {"path", pathUtf8},
                    {"host", ""},
                    {"size", info.size},
                    {"sizeKnown", info.sizeKnown},
                    {"status", info.status},
                    {"error", WideToMultiByte(info.error, CP_UTF8)}
                });
                files.push_back({
                    {"name", item.tftpName},
                    {"size", info.size},
                    {"sizeKnown", info.sizeKnown},
                    {"path", pathUtf8}
                });
            }
            return {
                {"ok", true},
                {"mode", "published"},
                {"directory", ""},
                {"files", files},
                {"published", published}
            };
        }
        if (method == "tftp.transfers") {
            auto trans = tftpServer_->ListTransfers();
            auto arr = Json::array();
            for (const auto& t : trans) {
                arr.push_back({
                    {"transferId", t.transferId},
                    {"clientIp", t.clientIp},
                    {"clientPort", t.clientPort},
                    {"tftpName", t.tftpName},
                    {"phase", t.phase},
                    {"sentBytes", t.sentBytes},
                    {"ackedBytes", t.ackedBytes},
                    {"totalBytes", t.totalBytes},
                    {"retransmits", t.retransmits},
                    {"speedBps", t.speedBps},
                    {"error", WideToMultiByte(t.error, CP_UTF8)}
                });
            }
            return {{"ok", true}, {"transfers", arr}};
        }
        if (method == "tftp.cancel_transfer") {
            uint64_t tid = params.value("transferId", static_cast<uint64_t>(0));
            bool ok = tftpServer_->CancelTransfer(tid);
            if (tftpPane_.Handle()) tftpPane_.Refresh();
            return {{"ok", ok}};
        }
    }
    for(const auto& session:sessions_) if(!session->bootPresetLoaded) {
        const auto saved=bootPresets_.find(BootProfileKey(*session));
        if(saved!=bootPresets_.end()) { session->bootPreset=saved->second.first;session->bootIntervalMs=saved->second.second; }
        session->bootPresetLoaded=true;
    }
    std::vector<AiDeviceBridge::Target> targets;
    targets.reserve(sessions_.size());
    for (const auto& session : sessions_)
        targets.push_back({*session, session->terminal, session->id, session->mode, session->name,
                           session->connection, session->codePage, session->username, session->host,
                           session->remoteCom, session->port, session->udpRaw, session->udpReceived,
                           session->lineEndingIndex});
    AiDeviceBridge::Context context;
    context.instance = apiServer_.Instance(); context.macroRunning = macro_.Running();
    if (method.rfind("power.", 0) == 0 || method == "recover") {
        context.selectedChannels = powerPane_.SelectedChannels();
        context.recoveryBinding = powerPane_.RecoveryBinding();
    }
    const bool isWriteOp = (method == "command" || method == "text" || method == "key" ||
                            method == "boot_enter" || method == "boot_arm" ||
                            method == "boot_stop" || method == "recover");
    const std::string leasedSid = params.is_object() ? params.value("sessionId", std::string()) : std::string();
    if (isWriteOp && !leasedSid.empty() && cardId != 0) {
        if (const auto it = sessionAiWriteOwner_.find(leasedSid);
            it != sessionAiWriteOwner_.end() && it->second != cardId) {
            const auto* owner = FindAiCard(it->second);
            if (owner && owner->pane && owner->pane->TaskRunning()) {
                return error(u8"该终端正由另一张 AI 卡片操作中，请等待其本轮任务完成或切换目标终端");
            }
        }
        sessionAiWriteOwner_[leasedSid] = cardId;
    } else if (method == "release" && !leasedSid.empty()) {
        if (const auto it = sessionAiWriteOwner_.find(leasedSid); it != sessionAiWriteOwner_.end()) {
            if (cardId != 0 && it->second != cardId) {
                const auto* owner = FindAiCard(it->second);
                if (owner && owner->pane && owner->pane->TaskRunning()) {
                    return {{"released", false}, {"heldByOtherCard", true}};
                }
            }
            sessionAiWriteOwner_.erase(it);
        }
    }
    bool armBootPulse = false;
    auto result = aiDeviceBridge_.Request(method, params, targets, context, GetTickCount64(), armBootPulse);
    if (armBootPulse) SetTimer(window_, BootPulseTimerId, 20, nullptr);
    auto stringParam = [&](const char* key) -> std::string {
        if (!params.is_object()) return {};
        auto it = params.find(key);
        return (it != params.end() && it->is_string()) ? it->get<std::string>() : std::string();
    };
    const auto targetSessionId = stringParam("sessionId");
    if (!targetSessionId.empty() && method != "release") {
        for (const auto& session : sessions_) {
            if ("session-" + std::to_string(session->id) == targetSessionId && session->logger) {
                auto toWide = [](const std::string& utf8) {
                    return MultiByteToWide(reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size(), CP_UTF8);
                };
                auto sanitize = [](std::wstring s) {
                    for (wchar_t& ch : s) if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
                    if (s.size() > 160) s = s.substr(0, 160) + L"…";
                    return s;
                };
                std::wstring entry;
                if (method == "command") entry = L"[AI 操作] 发送命令: " + sanitize(toWide(stringParam("command")));
                else if (method == "text") entry = L"[AI 操作] 输入文本: " + sanitize(toWide(stringParam("text")));
                else if (method == "key") entry = L"[AI 操作] 发送按键: " + toWide(stringParam("key"));
                else if (method == "screen") entry = L"[AI 操作] 读取当前终端屏幕";
                else if (method == "read") entry = L"[AI 操作] 读取终端日志";
                else if (method == "observe") entry = L"[AI 操作] 观察终端输出";
                else if (method.rfind("boot_", 0) == 0 || method.rfind("power.", 0) == 0 || method == "recover")
                    entry = L"[AI 操作] " + toWide(method);
                if (!entry.empty()) {
                    if (result.contains("error") && result["error"].is_string())
                        entry += L"（失败: " + sanitize(toWide(result["error"].get<std::string>())) + L"）";
                    session->logger->WriteStatus(entry);
                }
                break;
            }
        }
    }
    if(method=="boot_enter" && !result.contains("error")) {
        for(const auto& session:sessions_) if(params.value("sessionId",std::string())=="session-"+std::to_string(session->id)) {
            bootPresets_[BootProfileKey(*session)]={session->bootPreset,session->bootIntervalMs};
            SaveUiState(); break;
        }
    }
    return result;
}

void MainWindow::ShowPowerPage() {
    if(macro_.Running()) StopCommandSequence(CommandSequenceEnd::Interrupted,L"切换到电源页面");
    TouchPowerTestActivity();
    UiRedrawScope redraw(window_);
    boardSmokeVisible_ = false;
    aiVisible_ = false;
    KillTimer(window_, SideAnimationTimerId);
    rightPanelAnimating_ = false;
    rightPanelAnimatedWidth_ = -1;
    powerVisible_ = true;
    powerPageOpened_ = true;
    UiResetActionCooldown(disconnectButton_, IdDisconnect);
    if (powerMonitorSession_.empty() && activeSession_ && !activeSession_->disconnecting &&
        activeSession_->connection && activeSession_->connection->IsConnected())
        powerMonitorSession_ = "session-" + std::to_string(activeSession_->id);
    RefreshConnectionList();
    SyncPowerTerminal();
    for (HWND button : toolbarButtons_) InvalidateRect(button, nullptr, FALSE);
}

void MainWindow::SwitchSession(size_t index, SessionFocus focus) {
    if (index >= sessions_.size()) return;
    if (activeSession_ != sessions_[index].get()) {
        if (sftpPath_) KillTimer(sftpPath_, 1);
        FinishSftpPathEdit(false);
        terminalViewport_.InvalidateRenderFrames();
    }
    const bool sameVisibleSession = activeSession_ == sessions_[index].get() &&
        !boardSmokeVisible_ && !aiVisible_ && !powerVisible_;
    if (focus != SessionFocus::AiPreview && focus != SessionFocus::PowerPreview) {
        boardSmokeVisible_ = false;
        KillTimer(window_, SideAnimationTimerId);
        rightPanelAnimating_ = false;
        rightPanelAnimatedWidth_ = -1;
        aiVisible_ = false;
        for (auto& card : aiCards_) {
            if (card && card->pane && card->pane->Handle()) ShowWindow(card->pane->Handle(), SW_HIDE);
        }
    }
    if (focus != SessionFocus::PowerPreview) { powerVisible_ = false; ShowWindow(powerPane_.Handle(), SW_HIDE); }
    const bool interruptedMacro = macro_.RunningIndex() >= 0 &&
        activeSession_ && activeSession_ != sessions_[index].get();
    if (interruptedMacro)
        StopCommandSequence(CommandSequenceEnd::Interrupted, L"用户切换当前会话");
    const std::wstring macroStatus = interruptedMacro ? statusText_ : L"";
    activeSession_ = sessions_[index].get();
    activeSession_->unreadStatus = false;
    connection_ = activeSession_->connection.get();
    logger_ = activeSession_->logger.get();
    activeConnectionName_ = activeSession_->name;
    selectedMode_ = activeSession_->mode;
    selectedCodePage_ = activeSession_->codePage;
    lineEndingIndex_ = activeSession_->lineEndingIndex;

    pendingHost_ = activeSession_->host;
    pendingUsername_ = activeSession_->username;
    pendingPassword_ = activeSession_->password;
    pendingPort_ = activeSession_->port;
    sftp_.Select(*activeSession_);
    ClearTerminalSelection();
    SyncTerminalVisibility();
    InvalidateRect(terminal_, nullptr, TRUE);
    const auto listTop = SendMessageW(connectionList_, LB_GETTOPINDEX, 0, 0);
    SendMessageW(connectionList_, LB_SETCURSEL, index, 0);
    SendMessageW(connectionList_, LB_SETTOPINDEX, listTop, 0);
    SetConnectedUi(connection_ && connection_->IsConnected());
    if (focus != SessionFocus::AiPreview && focus != SessionFocus::PowerPreview) {
        restoringSidebarTab_ = true;
        const bool canSftp = selectedMode_ == 0 && connection_ && connection_->IsAuthenticated() &&
                             !activeSession_->username.empty() && SftpClient::IsAvailable();
        auto targetTab = activeSession_->sidebarTab;
        if (targetTab == SessionSidebarTab::Default)
            targetTab = canSftp ? SessionSidebarTab::Sftp : SessionSidebarTab::Commands;
        if (targetTab == SessionSidebarTab::Sftp && canSftp) {
            ShowSftpPanel(true);
            RefreshSftpList();
            if ((!sameVisibleSession || activeSession_->sftpInitialLoad == SftpInitialLoadState::Pending ||
                 activeSession_->sftpInitialLoad == SftpInitialLoadState::NotStarted) &&
                connection_ && connection_->IsConnected()) {
                if (!sftp_.Busy()) {
                    if (!RefreshPendingSftpDirectory()) RefreshSftp();
                } else if (activeSession_->sftpInitialLoad == SftpInitialLoadState::NotStarted) {
                    activeSession_->sftpInitialLoad = SftpInitialLoadState::Pending;
                }
            }
        } else if (targetTab == SessionSidebarTab::Xfer) {
            ShowTftpPanel(true);
        } else {
            ShowSftpPanel(false);
        }
        restoringSidebarTab_ = false;
    }
    RefreshConnectionList();
    RECT client{}; GetClientRect(window_, &client); LayoutControls(client.right, client.bottom);
    if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
    else terminalViewport_.ClearSearchHighlights();
    InvalidateRect(window_, nullptr, FALSE);
    for (HWND button : toolbarButtons_) InvalidateRect(button, nullptr, FALSE);
    if (focus == SessionFocus::Terminal) SetFocus(terminal_);
    if (interruptedMacro) AppendStatus(macroStatus, true);
    else if (!activeSession_->lastStatus.empty()) {
        const auto &t = activeSession_->statusTime;
        wchar_t timestamp[32]{};
        swprintf_s(timestamp, L"%02u:%02u:%02u · ", t.wHour, t.wMinute, t.wSecond);
        AppendStatus(timestamp + activeSession_->lastStatus, activeSession_->lastStatusIsError);
    } else AppendStatus(L"", false);
    UpdateAiPetActivity();
}

bool MainWindow::SendBytesToActive(const Bytes& data, bool localEcho, const std::wstring& echoedText, std::function<bool()> allowed) {
    if (closing_) return false;
    if (activeSession_)
        return SendBytesToSession(*activeSession_, data, localEcho, echoedText, std::move(allowed));
    AppendStatus(L"请先建立连接。", true);
    return false;
}

MainWindow::SessionState* MainWindow::TerminalInputSession() {
    if (!boardSmokeVisible_) return activeSession_;
    if (!boardSmokePane_.TerminalSelected() || closing_) return nullptr;
    auto* session = FindSession(boardSmokeSerialId_);
    return session && (session->mode == 1 || session->mode == 3) &&
        !session->disconnecting && !session->disconnected && session->connection &&
        session->connection->IsConnected() ? session : nullptr;
}

UINT MainWindow::TerminalInputCodePage(const SessionState& session) const {
    if (!boardSmokeVisible_) return SelectedCodePage();
    return session.codePage == 20936 && !IsValidCodePage(20936) ? 936 : session.codePage;
}

bool MainWindow::SendBytesToSession(SessionState& session, const Bytes& data, bool localEcho,
                                    const std::wstring& echoedText, std::function<bool()> allowed) {
    if (closing_) return false;
    const auto& connection = session.connection;
    if (session.disconnecting || session.disconnected || !connection || !connection->IsConnected()) {
        AppendStatus(L"请先建立连接。", true);
        return false;
    }
    if (data.empty())
        return false;
    const bool sshAuthenticationInput = session.mode == 0 && !connection->IsAuthenticated();
    const bool sshUsernameInput = sshAuthenticationInput && connection->IsUsernamePrompt();
    ScrollTerminalToBottom();
    std::wstring error;
    if (session.mode == 1 || session.mode == 4) {
        auto result = sessionService_.Input("session-" + std::to_string(session.id), data, "gui", allowed);
        if (result.contains("error")) {
            auto text = result["error"].dump();
            AppendStatus(MultiByteToWide(reinterpret_cast<const std::uint8_t *>(text.data()), text.size(), CP_UTF8),
                         true);
            return false;
        }
    } else if (!connection->SendConditional(data, error, allowed)) {
        AppendStatus(error, true);
        return false;
    }
    if (session.mode == 1 || session.mode == 3)
        OperationAuditLogger::Instance().Record("MANUAL", "device.send", "session-" + std::to_string(session.id),
                                                 "bytes=" + std::to_string(data.size()), "queued");
    if (session.mode == 4)
        localEcho = false;
    if (sshAuthenticationInput) {
        const auto newline = echoedText.find_first_of(L"\r\n");
        // A pasted username and password must never echo as a single batch.
        localEcho = sshUsernameInput && (newline == std::wstring::npos || newline + 1 == echoedText.size());
    }
    if (localEcho && !echoedText.empty()) {
        if (!session.terminalParser)
            session.terminalParser = CreateTerminalParser(session);
        const std::wstring timestamp = timestampEnabled_ ? CurrentTerminalTimestamp() : std::wstring();
        std::wstring display=echoedText;
        if (!display.empty() && display.back()==L'\r') display+=L'\n';
        else if (!display.empty() && display.back()==L'\n' && (display.size()==1 || display[display.size()-2]!=L'\r')) display.insert(display.size()-1,1,L'\r');
        if (!terminalParser_.EnqueueText(session.terminalParser, std::move(display), timestamp)) {
            AppendStatus(L"终端解析队列超过有界容量，本地回显存在明确缺口。", true);
            return false;
        }
    }
    return true;
}

static void RecordLocalEchoWidths(std::vector<std::uint8_t>& widths, const std::wstring& text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch == L'\r' || ch == L'\n') {
            widths.clear();
            continue;
        }
        if (ch == L'\b') {
            if (!widths.empty()) widths.pop_back();
            continue;
        }
        if (ch < 32 || ch == 127) continue;
        bool wide = false;
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < text.size() &&
            text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
            wide = true;
            ++i;
        } else {
            wide = TerminalModel::IsWideCharacter(ch);
        }
        if (widths.size() >= 4096) widths.erase(widths.begin());
        widths.push_back(wide ? 2 : 1);
    }
}

void MainWindow::SendTerminalText(const std::wstring& text) {
    auto* session = TerminalInputSession();
    if (!session) return;
    const int mode = boardSmokeVisible_ ? session->mode : selectedMode_;
    if (text.empty() || !session->connection || !session->connection->IsConnected() ||
        macro_.RunningIndex() >= 0) return;
    if (mode == 4) {
        if (!session->cmdEditor.Insert(text))
            AppendStatus(L"CMD 输入超过 8191 字符", true);
        ScrollTerminalToBottom();
        return;
    }
    const auto bytes = EncodeTerminalText(text, TerminalInputCodePage(*session), mode);
    if (!bytes.empty() && SendBytesToSession(*session, Bytes(bytes.begin(), bytes.end()), localEchoEnabled_, text) &&
        localEchoEnabled_) {
        RecordLocalEchoWidths(session->localEchoWidths, text);
    }
}

void MainWindow::SendTerminalCharacter(wchar_t character) {
    auto* session = TerminalInputSession();
    if (!session) return;
    const int mode = boardSmokeVisible_ ? session->mode : selectedMode_;
    if (!session->connection || !session->connection->IsConnected()) return;
    if (character >= 32 && character != 127) {
        SendTerminalText(std::wstring(1, character));
        return;
    }
    if (mode == 4 && character == 3) {
        std::wstring error;
        if (!session->connection->Interrupt(error)) {
            AppendStatus(error.empty() ? L"CMD 中断请求发送失败" : error, true);
            return;
        }
        if (macro_.RunningIndex() >= 0)
            StopCommandSequence(CommandSequenceEnd::Interrupted, L"用户按下 Ctrl+C");
        session->cmdEditor.Clear();
        ScrollTerminalToBottom();
        InvalidateRect(terminal_, nullptr, FALSE);
        return;
    }
    if (macro_.RunningIndex() >= 0) return;
    ScrollTerminalToBottom();
    if (mode == 4) {
        auto &editor = session->cmdEditor;
        if (character == L'\r') {
            auto text = editor.Text() + L"\r\n";
            auto encoded = EncodeTerminalText(text, TerminalInputCodePage(*session), mode);
            if (SendBytesToSession(*session, Bytes(encoded.begin(), encoded.end()), false))
                editor.Submitted();
        } else if (character == L'\b')
            editor.Edit(CmdLineEditor::Key::Backspace);
        else if (character >= 32 || character == L'\t') {
            if (!editor.Insert(std::wstring(1, character)))
                AppendStatus(L"CMD 输入超过 8191 字符", true);
        }
        InvalidateRect(terminal_, nullptr, FALSE);
        return;
    }
    if (session->terminal.KeyboardFlags() && (character < 32 || character == 127)) {
        std::string key = character == L'\r' ? "Enter" : character == L'\t' ? "Tab" :
            character == L'\b' || character == 127 ? "Backspace" : character == 27 ? "Escape" : "";
        unsigned modifiers = (GetKeyState(VK_SHIFT) & 0x8000 ? 1u : 0u) |
            (GetKeyState(VK_MENU) & 0x8000 ? 2u : 0u) | (GetKeyState(VK_CONTROL) & 0x8000 ? 4u : 0u);
        if (key.empty() && character >= 1 && character <= 26) {
            key.assign(1, static_cast<char>('a' + character - 1));
            modifiers |= 4;
        }
        const auto sequence = session->terminal.KeySequence(key, modifiers);
        if (!sequence.empty()) SendBytesToSession(*session, Bytes(sequence.begin(), sequence.end()), false);
        return;
    }
    std::wstring text;
    if (character == L'\r') text = mode == 0 ? L"\r" : (boardSmokeVisible_ ? LineEnding(session->lineEndingIndex) : SelectedLineEnding());
    else if (character == L'\b' && selectedMode_ == 0) text.assign(1, static_cast<wchar_t>(0x7f));
    else text.assign(1, character);
    const std::string encoded = EncodeTerminalText(text, TerminalInputCodePage(*session), mode);
    if (encoded.empty() && character != 0) return;
    std::wstring echoed = text;
    if (character == L'\r' || character == L'\n' || character == 3 || character == 27) {
        session->localEchoWidths.clear();
    } else if ((localEchoEnabled_ || (mode == 0 && session->connection->IsUsernamePrompt())) && character == L'\b') {
        bool wide = false;
        bool hasCol = true;
        if (!session->localEchoWidths.empty()) {
            wide = session->localEchoWidths.back() == 2;
            session->localEchoWidths.pop_back();
        } else {
            const int col = session->terminal.CursorColumn();
            const size_t row = session->terminal.CursorDisplayLine();
            hasCol = col > 0;
            if (col >= 2 && row < session->terminal.DisplayLineCount()) {
                const auto &line = session->terminal.DisplayLine(row);
                wide = static_cast<size_t>(col - 1) < line.cells.size() && line.cells[static_cast<size_t>(col - 1)].continuation;
            }
        }
        echoed = wide ? L"\b\b  \b\b" : hasCol ? L"\b \b" : L"";
    }
    SendBytesToSession(*session, Bytes(encoded.begin(), encoded.end()), localEchoEnabled_ || mode == 4, echoed);
}

void MainWindow::SendTerminalKey(WPARAM key, bool shift, bool control, bool alt) {
    auto* session = TerminalInputSession();
    if (!session) return;
    const int mode = boardSmokeVisible_ ? session->mode : selectedMode_;
    if (macro_.RunningIndex() >= 0) return;
    ScrollTerminalToBottom();
    if (mode == 4) {
        using Key = CmdLineEditor::Key;
        switch (key) {
        case VK_LEFT:
            session->cmdEditor.Edit(Key::Left);
            break;
        case VK_RIGHT:
            session->cmdEditor.Edit(Key::Right);
            break;
        case VK_HOME:
            session->cmdEditor.Edit(Key::Home);
            break;
        case VK_END:
            session->cmdEditor.Edit(Key::End);
            break;
        case VK_DELETE:
            session->cmdEditor.Edit(Key::Delete);
            break;
        case VK_UP:
            session->cmdEditor.Edit(Key::Up);
            break;
        case VK_DOWN:
            session->cmdEditor.Edit(Key::Down);
            break;
        case VK_ESCAPE:
            session->cmdEditor.Clear();
            break;
        default:
            AppendStatus(L"CMD 本地行编辑不支持该控制键", true);
            break;
        }
        InvalidateRect(terminal_, nullptr, FALSE);
        return;
    }
    std::string name;
    switch (key) {
    case VK_UP: name = "Up"; break;
    case VK_DOWN: name = "Down"; break;
    case VK_LEFT: name = "Left"; break;
    case VK_RIGHT: name = "Right"; break;
    case VK_HOME: name = "Home"; break;
    case VK_END: name = "End"; break;
    case VK_INSERT: name = "Insert"; break;
    case VK_DELETE: name = "Delete"; break;
    case VK_PRIOR: name = "PageUp"; break;
    case VK_NEXT: name = "PageDown"; break;
    case VK_ESCAPE: name = "Escape"; break;
    case VK_TAB: name = "Tab"; break;
    default:
        if (key >= VK_F1 && key <= VK_F12) name = "F" + std::to_string(key - VK_F1 + 1);
        else return;
    }
    const auto sequence = session->terminal.KeySequence(name, (shift ? 1u : 0u) | (alt ? 2u : 0u) | (control ? 4u : 0u));
    if (!sequence.empty()) {
        if (key == VK_LEFT || key == VK_RIGHT || key == VK_HOME || key == VK_END ||
            key == VK_UP || key == VK_DOWN || key == VK_ESCAPE) {
            session->localEchoWidths.clear();
        }
        SendBytesToSession(*session, Bytes(sequence.begin(), sequence.end()), false);
    }
}

void MainWindow::RunNotebook(std::vector<std::wstring> commands, bool repeat) {
    if (commands.empty() || macro_.Running() || !connection_ || !connection_->IsAuthenticated() || !activeSession_) return;
    if (commands.size() > 1000) { AppendStatus(L"一次最多发送 1000 行命令，请缩小选区",true); return; }
    std::wstring fingerprint;
    for(const auto& command:commands) { fingerprint+=command;fingerprint+=L'\n'; }
    auto now=GetTickCount64();
#ifdef SERIALCTL_AI_TESTING
    if(commandClock_) now=commandClock_();
#endif
    if(lastNotebookPlan_==fingerprint && lastNotebookSession_==activeSession_->id && now-lastNotebookAt_<std::max<DWORD>(350,GetDoubleClickTime())) return;
    CommandItem plan;plan.name=L"命令笔记";plan.commands=std::move(commands);plan.intervalMs=notebook_.Interval();
    if(!macro_.BeginPlan(std::move(plan),activeSession_->id,SelectedCodePage(),SelectedLineEnding()))return;
    notebookRepeating_ = repeat; notebookRound_ = 1;
    commandSendPermit_ = std::make_shared<std::atomic_bool>(true);
    lastNotebookPlan_=std::move(fingerprint);lastNotebookSession_=activeSession_->id;lastNotebookAt_=now;
    UpdateCommandActions();SendNextCommandStep();
}

void MainWindow::SendCommand(size_t index) {
    if (index >= macro_.Items().size() || macro_.Items()[index].commands.empty() || macro_.Running()) return;
    if (!connection_ || !connection_->IsAuthenticated() || !activeSession_) {
        AppendStatus(L"请先建立连接，再执行常用命令。", true);
        return;
    }
    ULONGLONG now = GetTickCount64();
#ifdef SERIALCTL_AI_TESTING
    if (commandClock_) now = commandClock_();
#endif
    if (macro_.Duplicate(index, activeSession_->id, now, std::max<DWORD>(350, GetDoubleClickTime()))) return;
    const CommandItem& command = macro_.Items()[index];
    if (command.commands.size() == 1) {
        const std::wstring text = command.commands.front() + SelectedLineEnding();
        const std::string encoded = EncodeTerminalText(text);
        if (SendBytesToActive(Bytes(encoded.begin(), encoded.end()), localEchoEnabled_ || selectedMode_ == 4, text)) {
            macro_.Activated(index, activeSession_->id, now);
            AppendStatus(L"已提交命令；执行结果见输出：" + command.commands.front(), false);
        }
        return;
    }
    if (!macro_.Begin(index, activeSession_->id, SelectedCodePage(), SelectedLineEnding())) return;
    macro_.Activated(index, activeSession_->id, now);
    UpdateCommandActions();
    InvalidateRect(commandList_, nullptr, FALSE);
    SendNextCommandStep();
}

void MainWindow::SendNextCommandStep() {
    if (!macro_.Running()) return;
    std::wstring text;
    if (!macro_.Next(activeSession_ ? activeSession_->id : 0, connection_ && connection_->IsConnected(), text)) {
        StopCommandSequence(CommandSequenceEnd::Interrupted, L"连接或当前会话已变化");
        return;
    }
    const std::string encoded = selectedMode_ == 4 ? EncodeTerminalText(text) : WideToMultiByte(text, macro_.CodePage());
    const auto permit = commandSendPermit_;
    if (!SendBytesToActive(Bytes(encoded.begin(), encoded.end()), localEchoEnabled_ || selectedMode_ == 4, text,
                           permit ? std::function<bool()>([permit] { return permit->load(); }) : std::function<bool()>{})) {
        StopCommandSequence(CommandSequenceEnd::Interrupted, statusText_);
        return;
    }
    macro_.Accept();
    UpdateCommandActions();
    InvalidateRect(commandList_, nullptr, FALSE);
    if (macro_.Complete()) {
        if (!notebookRepeating_) { StopCommandSequence(CommandSequenceEnd::Submitted); return; }
        macro_.RestartRound();
        if (notebookRound_ < UINT64_MAX) ++notebookRound_;
    }
    if (notebookRepeating_) AppendStatus(L"持续发送 · 第 " + std::to_wstring(notebookRound_) + L" 轮 · 点击红色暂停按钮停止", false);
    else AppendStatus(L"宏“" + macro_.Name() + L"”已提交 " +
        std::to_wstring(macro_.Accepted()) + L"/" + std::to_wstring(macro_.Total()) +
        L" 条，等待下一次提交；执行结果见输出。", false);
    KillTimer(window_, StatusTimerId);
    if (!SetTimer(window_, CommandTimerId, macro_.Interval(), nullptr))
        StopCommandSequence(CommandSequenceEnd::Interrupted, L"计时器创建失败");
}

void MainWindow::StopCommandSequence(CommandSequenceEnd end, const std::wstring& detail) {
    if (end != CommandSequenceEnd::Submitted) {
        lastNotebookPlan_.clear(); lastNotebookSession_=0; lastNotebookAt_=0;
    }
    if (end != CommandSequenceEnd::Submitted && commandSendPermit_) commandSendPermit_->store(false);
    commandSendPermit_.reset(); notebookRepeating_ = false; notebookRound_ = 0;
    const auto completion = macro_.Stop(end, detail);
    if (!completion.active) return;
    auto* owner = FindSession(completion.session);
    KillTimer(window_, CommandTimerId);
    UpdateCommandActions();
    InvalidateRect(commandList_, nullptr, FALSE);
    if (!completion.message.empty()) AppendStatus(completion.message, completion.error);
    if (owner && end != CommandSequenceEnd::Silent) {
        owner->lastStatus = statusText_;
        owner->lastStatusIsError = completion.error;
        if (end == CommandSequenceEnd::Interrupted &&
            (owner->disconnecting || !owner->connection || !owner->connection->IsConnected()))
            owner->disconnectCommandOutcome = completion.message;
        owner->unreadStatus = owner != activeSession_;
        GetLocalTime(&owner->statusTime);
    }
}

void MainWindow::PostData(std::uint64_t sessionId, const Bytes& data, UINT codePage) {
    if (closing_) return;
    performanceMetrics_.RecordReceive(data.size());
    LARGE_INTEGER arrival{};
    if (measurePaint_)
        QueryPerformanceCounter(&arrival);
    powerPane_.ObserveKeywords(sessionId, data);
    QueueReceived({sessionId, data, codePage, {}, arrival.QuadPart});
    // Neither this batch nor the next device read waits for network fan-out.
    apiServer_.EnqueuePublish("session-" + std::to_string(sessionId), data, "device", "output", codePage);
}
void MainWindow::QueueReceived(ReceivedItem item) {
    if (closing_)
        return;
    bool needsPost = false;
    const auto id = item.sessionId;
    const bool localEcho = item.localEcho;
    if (!receiveDispatcher_.Enqueue(std::move(item), needsPost) && localEcho)
        PostStatus(id, L"接收队列已满，板卡本地回显未显示。", true);
    if (needsPost)
        PostReceiveNotification();
}

void MainWindow::PostBoardSerialEcho(std::uint64_t sessionId, const Bytes& utf8) {
    if (!utf8.empty())
        QueueReceived({sessionId, utf8, 0, {}, 0, false, true});
}

void MainWindow::AppendLocalEcho(const ReceivedItem& item) {
    auto* session = FindSession(item.sessionId);
    if (!session || session->disconnecting || session->disconnected) return;
    if (!session->terminalParser)
        session->terminalParser = CreateTerminalParser(*session);
    if (!terminalParser_.EnqueueText(session->terminalParser,
            MultiByteToWide(item.data.data(), item.data.size(), CP_UTF8),
            timestampEnabled_ ? CurrentTerminalTimestamp() : L"", false, {},
            TerminalParseScheduler::TextRole::LocalEcho))
        PostStatus(item.sessionId, L"解析队列已满，板卡本地回显未显示。", true);
}

bool MainWindow::PostReceiveNotification() {
    if (closing_.load(std::memory_order_acquire)) {
        receiveDispatcher_.NotificationFailed(true);
        return false;
    }
    const HWND target = receiveWindow_.load(std::memory_order_acquire);
    if (!target) {
        receiveDispatcher_.NotificationFailed(true);
        return false;
    }
    if (PostMessageW(target, MessageData, 0, 0))
        return true;

    // PostMessage can fail when the thread queue is temporarily full.  A
    // window timer does not consume another queue slot immediately; a bounded
    // synchronous send covers the remaining recoverable cases.  The slow path
    // is exceptional and never holds the queue mutex.
    if (SetTimer(target, ReceivePumpTimerId, 1, nullptr) != 0)
        return true;
    DWORD_PTR ignored = 0;
    if (SendMessageTimeoutW(target, MessageData, 0, 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &ignored))
        return true;
    // Make the next producer retry rather than leaving a permanently armed
    // state with no corresponding Windows notification.
    receiveDispatcher_.NotificationFailed(true);
    return false;
}
void MainWindow::AppendInput(const ReceivedItem &item) {
    SessionState *session = FindSession(item.sessionId);
    if (!session)
        return;
    if (!session->terminalParser)
        session->terminalParser = CreateTerminalParser(*session);
    if (session->rawTrace && session->logger) {
        auto raw = Encode64(item.data);
        session->logger->WriteStatus(
            L"TX Base64 " + MultiByteToWide(reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size(), CP_UTF8));
    }
    const bool isAiSource = item.source == "ai" || item.source == "mcp" || item.source == "ai-device";
    const bool isGuiSource = item.source == "gui";
    const auto sourceW = MultiByteToWide(reinterpret_cast<const std::uint8_t *>(item.source.data()), item.source.size(), CP_UTF8);
    if (session->mode == 4) {
        const auto text =
            MultiByteToWide(item.data.data(), item.data.size(), item.codePage ? item.codePage : session->codePage);
        std::wstring status;
        if (isAiSource) {
            std::wstring preview = text;
            for (wchar_t& ch : preview) if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
            if (preview.size() > 160) preview = preview.substr(0, 160) + L"…";
            status = L"[AI 终端输入] (" + sourceW + L") " + preview + L" · " + std::to_wstring(item.data.size()) + L" 字节";
        } else if (!isGuiSource) {
            status = L"输入来源 " + sourceW + L" · " + std::to_wstring(item.data.size()) + L" 字节";
        }
        if (!terminalParser_.EnqueueText(session->terminalParser, text,
                timestampEnabled_ ? CurrentTerminalTimestamp() : L"", false, status))
            PostStatus(item.sessionId, L"终端解析队列超过有界容量，CMD 输入回显存在明确缺口。", true);
    } else if (session->logger) {
        if (isAiSource) {
            std::wstring preview = MultiByteToWide(item.data.data(), item.data.size(), item.codePage ? item.codePage : session->codePage);
            for (wchar_t& ch : preview) if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
            if (preview.size() > 160) preview = preview.substr(0, 160) + L"…";
            session->logger->WriteStatus(
                L"[AI 终端输入] (" + sourceW + L") " + preview + L" · " + std::to_wstring(item.data.size()) + L" 字节");
        } else if (!isGuiSource) {
            session->logger->WriteStatus(
                L"输入来源 " + sourceW + L" · " + std::to_wstring(item.data.size()) + L" 字节");
        }
    }
    if (measurePaint_ && session == activeSession_ && session->logger)
        SetPropW(window_, L"SerialCtl.LogAcceptedBytes", reinterpret_cast<HANDLE>(
            static_cast<UINT_PTR>(session->logger->CaptureExportPoint().bytes)));
}

void MainWindow::PostStatus(std::uint64_t sessionId, const std::wstring& text, bool isError) {
    if (closing_) return;
    const auto utf8=WideToMultiByte(text,CP_UTF8);
    apiServer_.EnqueuePublish("session-"+std::to_string(sessionId),Bytes(utf8.begin(),utf8.end()),"connection",isError?"error":"status");
    auto* status = new StatusMessage{sessionId, text, isError};
    if (!PostMessageW(window_, MessageStatus, 0, reinterpret_cast<LPARAM>(status))) delete status;
}

std::shared_ptr<TerminalParseScheduler::Context> MainWindow::CreateTerminalParser(SessionState& session) {
    const auto logger = session.logger;
    return terminalParser_.Create(session.id, session.terminal,
        [logger](const std::vector<std::pair<bool, std::wstring>>& entries) {
            if (logger) logger->WriteBatch(entries);
        });
}

void MainWindow::AppendData(std::uint64_t sessionId, Bytes data, UINT codePage, LONGLONG arrival) {
    SessionState* session = FindSession(sessionId);
    if (!session || session->disconnecting || session->disconnected) return;
    if (!session->terminalParser)
        session->terminalParser = CreateTerminalParser(*session);
    if (session->udpRaw && !data.empty())
        session->udpReceived = true;
    if (session->rawTrace && session->logger) {
        auto raw = Encode64(data);
        session->logger->WriteStatus(
            L"RX Base64 " + MultiByteToWide(reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size(), CP_UTF8));
    }
    if (session->mode == 4 && codePage && codePage != session->codePage) {
        session->codePage = codePage;
        if (session == activeSession_)
            selectedCodePage_ = codePage;
    }
    const std::wstring timestamp = timestampEnabled_ ? CurrentTerminalTimestamp() : std::wstring();
    if (!terminalParser_.Enqueue(session->terminalParser, std::move(data),
                                 codePage ? codePage : session->codePage, timestamp, arrival)) {
        const std::wstring failure = L"终端解析队列超过有界容量；存在数据缺口，正在断开连接。";
        PostStatus(sessionId, failure, true);
        BeginDisconnect(*session, failure);
    }
}

void MainWindow::CompleteTerminalParse(std::unique_ptr<TerminalParseScheduler::Update> update) {
    if (!update || closing_) return;
    performanceMetrics_.Record(PerformanceMetrics::Timing::Decode, update->decodeUsec);
    performanceMetrics_.Record(PerformanceMetrics::Timing::Parse, update->parseUsec);
    if (update->sessionId == kAiExecSessionId) {
        if (!aiExecParser_ || update->context != aiExecParser_ || !update->snapshot) return;
        if (update->snapshotSequence >= aiExecMinimumSequence_ &&
            update->snapshotSequence > aiExecSnapshotSequence_) {
            aiExecTerminalState_.terminal = std::move(*update->snapshot);
            aiExecSnapshotSequence_ = update->snapshotSequence;
        }
        if (ShowingAiExecTerminal() && terminal_) {
            const ULONGLONG now = GetTickCount64();
            if (now - lastTerminalPaintTick_ >= 16 && !terminalPaintPending_) {
                lastTerminalPaintTick_ = now;
                InvalidateRect(terminal_, nullptr, FALSE);
            } else if (!terminalPaintPending_) {
                terminalPaintPending_ = true;
                SetTimer(window_, TerminalPaintTimerId, 16, nullptr);
            }
        }
        return;
    }
    SessionState* session = FindSession(update->sessionId);
    if (!session || session->terminalParser != update->context) return;
    if (!session->pendingScreenClears && update->snapshot && update->snapshotSequence >= session->terminalMinimumSequence &&
        update->snapshotSequence > session->terminalSnapshotSequence) {
        session->terminal = std::move(*update->snapshot);
        session->terminalSnapshotSequence = update->snapshotSequence;
    }
    if (measurePaint_ && update->arrival) {
        session->paintProbeText += update->decoded;
        static const std::wstring prefix = L"SERIALCTL_PAINT_";
        const auto marker = session->paintProbeText.rfind(prefix);
        if (marker != std::wstring::npos && marker + prefix.size() + 3 <= session->paintProbeText.size()) {
            const auto digits = session->paintProbeText.substr(marker + prefix.size(), 3);
            if (std::all_of(digits.begin(), digits.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
                const auto probe = static_cast<INT_PTR>(std::stoi(digits) + 1);
                if (probe != session->paintProbe) {
                    session->paintProbe = probe;
                    session->pendingProbeArrival = update->arrival;
                }
            }
        }
        if (session->paintProbeText.size() > 96)
            session->paintProbeText.erase(0, session->paintProbeText.size() - 96);
    }
    const auto sessionId = update->sessionId;
    const TerminalFeedResult& result = update->result;
    if (*ai::TerminalKind(session->mode) && !update->observedDecoded.empty())
        AiDeviceBridge::Observe(*session, update->observedDecoded,
            update->timestamp.empty() ? CurrentTerminalTimestamp() : update->timestamp, GetTickCount64());
    if (!result.response.empty() && session->connection && session->connection->IsConnected()) {
        if (session->mode == 4) {
            if (!session->cmdInteractionWarning) {
                session->cmdInteractionWarning = true;
                PostStatus(sessionId, L"CMD 行提交模式不支持全屏终端查询；未向控制台发送控制序列", true);
            }
        } else if (session->mode == 1) {
            const auto reply =
                sessionService_.Input("session-" + std::to_string(sessionId),
                                      Bytes(result.response.begin(), result.response.end()), "terminal-response");
            if (reply.contains("error")) {
                const auto message = reply.at("error").at("message").get<std::string>();
                PostStatus(sessionId,
                           L"终端协议响应发送失败：" +
                               MultiByteToWide(reinterpret_cast<const std::uint8_t *>(message.data()), message.size(),
                                               CP_UTF8),
                           true);
            }
        } else {
            std::wstring ignored;
            session->connection->Send(Bytes(result.response.begin(), result.response.end()), ignored);
        }
    }
    if (result.titleChanged) session->terminalTitle = result.title;
    if (!result.workingDirectory.empty()) {
        if (result.workingDirectory != session->terminalDirectory)
            session->failedSftpFollowDirectory.clear();
        session->terminalDirectory = result.workingDirectory;
    }
    if (session->logger && !session->logger->Error().empty() && loggerErrorsShown_.insert(sessionId).second)
        AppendStatus(session->logger->Error(), true);
    const auto& observed = update->observedDecoded;
    const bool promptEvent = !observed.empty() &&
        (observed.find(L'\r') != std::wstring::npos || observed.find(L'\n') != std::wstring::npos ||
         observed.find(L"\x1b]7;") != std::wstring::npos ||
         (observed.size() >= 2 && observed.back() == L' ' &&
          (observed[observed.size() - 2] == L'$' || observed[observed.size() - 2] == L'#' ||
           observed[observed.size() - 2] == L'>' || observed[observed.size() - 2] == L'%')));
    if (!result.workingDirectory.empty() || promptEvent)
        SyncSftpDirectoryFromTerminal(*session, !result.workingDirectory.empty());
    if (session == activeSession_ && !ShowingAiExecTerminal()) {
        if (update->wasAlternateScreen != update->alternateScreen)
            UpdateTerminalDimensions();
        if (session->terminalScrollOffset > 0) {
            session->terminalScrollOffset += static_cast<int>(result.scrollbackAdded);
            session->terminalHasNewOutput = true;
        }
        const int maximumOffset = std::max(0,
            static_cast<int>(session->terminal.DisplayLineCount()) - terminalViewport_.Metrics().rows);
        session->terminalScrollOffset = std::min(session->terminalScrollOffset, maximumOffset);
        if (measurePaint_) {
            InvalidateRect(terminal_, nullptr, FALSE);
        } else {
            const ULONGLONG now = GetTickCount64();
            if (now - lastTerminalPaintTick_ >= 16 && !terminalPaintPending_) {
                lastTerminalPaintTick_ = now;
                InvalidateRect(terminal_, nullptr, FALSE);
            } else if (!terminalPaintPending_) {
                terminalPaintPending_ = true;
                SetTimer(window_, TerminalPaintTimerId, 16, nullptr);
            }
        }
    }
}

void MainWindow::SyncSftpDirectoryFromTerminal(SessionState& session, bool receivedOscDirectory) {
    if (session.mode != 0 || session.username.empty() || !session.sftpFollowTerminal) return;

    // Check terminal current line for shell prompt path as fallback or when subshell changes directory
    std::wstring line = Trim(session.terminal.CurrentLineText());
    std::wstring extractedPromptPath;
    if (!line.empty() && TryExtractPromptDirectory(line, extractedPromptPath)) {
        std::wstring resolved = extractedPromptPath;
        if (resolved == L"~") {
            if (session.sftpHomeDirectory.empty()) resolved.clear();
            else resolved = session.sftpHomeDirectory;
        } else if (resolved.rfind(L"~/", 0) == 0) {
            if (session.sftpHomeDirectory.empty()) resolved.clear();
            else resolved = JoinSftpRemotePath(session.sftpHomeDirectory, resolved.substr(2));
        }
        while (resolved.size() > 1 && resolved.back() == L'/') resolved.pop_back();

        if (!resolved.empty() && resolved.front() == L'/' && resolved != session.lastPromptDirectory) {
            session.lastPromptDirectory = resolved;
            if (!receivedOscDirectory && resolved != session.terminalDirectory) {
                session.terminalDirectory = resolved;
                session.failedSftpFollowDirectory.clear();
            }
        }
    }

    const auto& directory = session.terminalDirectory;
    if (directory.empty() || directory.front() != L'/' || directory == session.sftpFollowInFlight ||
        directory == session.failedSftpFollowDirectory ||
        (directory == session.sftpDirectory && sftp_.OperationSession() != session.id)) {
        session.pendingSftpDirectory.clear();
    } else {
        session.pendingSftpDirectory = directory;
    }
    if (&session == activeSession_) RefreshPendingSftpDirectory();
}

void MainWindow::ShowClipboardNotice(const std::wstring& notice) {
    clipboardNotice_=notice;
    RefreshStatusDisplay();
    SetTimer(window_,ClipboardNoticeTimerId,2500,nullptr);
}

void MainWindow::RefreshStatusDisplay() {
    auto text = statusText_;
    if (!clipboardNotice_.empty())
        text = statusIsError_ && !text.empty() ? text + L"\n" + clipboardNotice_ : clipboardNotice_;
    if (!powerAlert_.empty())
        text = text.empty() ? powerAlert_ : powerAlert_ + L"\n" + text;
    displayedStatusText_ = std::move(text);
    TOOLINFOW tool{sizeof(tool)};tool.hwnd=window_;tool.uId=reinterpret_cast<UINT_PTR>(status_);
    tool.lpszText=displayedStatusText_.data();
    SendMessageW(statusTip_,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&tool));
    SetWindowTextW(status_, displayedStatusText_.c_str());
    ShowWindow(status_,leftPanelCollapsed_ || leftPanelAnimating_?SW_HIDE:SW_SHOW);
    InvalidateRect(status_, nullptr, TRUE);
}

void MainWindow::AppendStatus(const std::wstring& text, bool isError) {
    HideStartupUpdateTip();
    statusIsError_ = isError;
    statusText_ = text;
    clipboardNotice_.clear();
    RefreshStatusDisplay();
    KillTimer(window_, StatusTimerId);
    if (!text.empty() && !isError) SetTimer(window_, StatusTimerId, 3500, nullptr);
    if (logger_ && !text.empty()) logger_->WriteStatus(text);
}

void MainWindow::StartLogExport(const std::wstring &source, const std::wstring &destination,
                                std::uint64_t total, LogExportTask task, LogExportOrigin origin) {
    PollLogExport();
    if (logExportJob_) {
        if (!statusIsError_ && macro_.RunningIndex() < 0)
            AppendStatus(L"已有日志正在导出，可在设置中取消", false);
        return;
    }
    auto job = std::make_shared<LogExportJob>();
    job->source = source;
    job->destination = destination;
    job->origin = origin;
    job->total.store(total);
    logExportJob_ = job;
    if (measurePaint_) {
        SetPropW(window_, L"SerialCtl.LogExportBusy", reinterpret_cast<HANDLE>(1));
        SetPropW(window_, L"SerialCtl.LogExportCutoff", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(total)));
    }
    logExportNotice_ = L"正在准备日志快照 · " + source;
    powerPane_.SetLogExportBusy(true);
    logExportMainStatus_.clear();
    if (!statusIsError_ && macro_.RunningIndex() < 0) {
        AppendStatus(logExportNotice_, false);
        logExportMainStatus_ = logExportNotice_;
    }
    try {
        const HWND wakeWindow = window_;
        logExportThread_ = std::thread([job, task = std::move(task), wakeWindow]() mutable {
            try {
                job->success = task(job->error, &job->cancel,
                    [job](std::uint64_t copied, std::uint64_t length) {
                        job->total.store(length);
                        job->copied.store(copied);
                        job->copying.store(true);
                    });
            } catch (...) { job->error = L"日志导出失败，原目标文件未替换"; }
            // Release source ownership before done: UI completion must not join
            // a thread whose last logger destructor is still stopping a writer.
            task = {};
            job->done.store(true, std::memory_order_release);
            PostMessageW(wakeWindow, MessageLogExport, 0, 0); // no owning message payload
        });
        SetTimer(window_, LogExportTimerId, 200, nullptr);
    } catch (...) {
        logExportJob_.reset();
        if (measurePaint_) RemovePropW(window_, L"SerialCtl.LogExportBusy");
        powerPane_.SetLogExportBusy(false);
        logExportNotice_ = L"无法启动后台日志导出，原目标文件未替换";
        if (!statusIsError_ && macro_.RunningIndex() < 0) AppendStatus(logExportNotice_, true);
    }
}

void MainWindow::PollLogExport() {
    if (closing_) return;
    auto job = logExportJob_;
    if (!job) return;
    std::wstring notice;
    bool failed = false;
    if (job->done.load(std::memory_order_acquire)) {
        if (logExportThread_.joinable()) logExportThread_.join();
        failed = !job->success && !job->cancel.load();
        if (job->SavedManualSessionLog()) RememberManualLogSave(job->destination);
        notice = job->success ? L"日志已保存：" + job->destination + L" · " + job->source :
            job->error + L" · " + job->source;
        logExportJob_.reset();
        if (measurePaint_) RemovePropW(window_, L"SerialCtl.LogExportBusy");
        powerPane_.SetLogExportBusy(false);
        KillTimer(window_, LogExportTimerId);
    } else if (job->cancel.load()) {
        if (logExportThread_.joinable())
            CancelSynchronousIo(reinterpret_cast<HANDLE>(logExportThread_.native_handle()));
        notice = L"正在取消日志导出 · " + job->source;
    } else if (!job->copying.load()) {
        notice = L"正在准备日志快照 · " + job->source;
    } else {
        const auto total = job->total.load(), copied = std::min(job->copied.load(), total);
        const auto percent = total ? static_cast<unsigned>(static_cast<long double>(copied) * 100 / total) : 100;
        notice = L"日志复制 " + std::to_wstring(percent) + L"%（" +
            std::to_wstring(copied / (1024 * 1024)) + L"/" + std::to_wstring(total / (1024 * 1024)) +
            L" MiB）" + (copied == total ? L"，正在完成 · " : L" · ") + job->source;
    }
    if (notice != logExportNotice_) {
        logExportNotice_ = std::move(notice);
        // Export feedback must not hide a device fault or an unknown macro
        // outcome. The instance note in Settings always retains this feedback.
        if (!statusIsError_ && macro_.RunningIndex() < 0 &&
            (statusText_.empty() || statusText_ == logExportMainStatus_)) {
            AppendStatus(logExportNotice_, failed);
            logExportMainStatus_ = logExportNotice_;
        }
    }
}

void MainWindow::CancelLogExport() {
    PollLogExport();
    if (!logExportJob_) return;
    logExportJob_->cancel.store(true);
    PollLogExport();
}

void MainWindow::JoinLogExport() {
    if (logExportThread_.joinable()) {
        const HANDLE thread = reinterpret_cast<HANDLE>(logExportThread_.native_handle());
        while (WaitForSingleObject(thread, 50) == WAIT_TIMEOUT)
            CancelSynchronousIo(thread);
        logExportThread_.join();
    }
}
void MainWindow::StopLogExport() {
    if (logExportJob_) logExportJob_->cancel.store(true);
    JoinLogExport();
    if (window_) KillTimer(window_, LogExportTimerId);
    logExportJob_.reset();
}

void MainWindow::ToggleContinuousLogSave(HWND owner) {
    if (!activeSession_ || !activeSession_->logger || activeSession_->logger->Path().empty()) {
        AppendStatus(L"当前没有可持续保存的日志", true); return;
    }
    auto logger = activeSession_->logger;
    if (logger->ContinuousSaving()) {
        // Joining the follower is potentially slow on a network destination:
        // reuse the existing nonblocking export task machinery.
        const auto point = logger->CaptureExportPoint();
        StartLogExport(L"正在结束持续保存", L"", point.bytes,
            [logger](std::wstring& error, const std::atomic<bool>*, const SessionLogger::ExportProgress&) {
                logger->StopContinuousSave();
                error = logger->ContinuousSaveError();
                return error.empty();
            });
        return;
    }
    const auto sessionId = activeSession_->id;
    wchar_t path[MAX_PATH] = L"SerialCtl-持续日志.log";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner ? owner : window_;
    dialog.lpstrFilter = L"日志文件 (*.log)\0*.log\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrDefExt = L"log";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&dialog)) return;
    if (!activeSession_ || activeSession_->id != sessionId || activeSession_->logger != logger) {
        AppendStatus(L"会话已切换，请重新选择持续保存目标", true); return;
    }
    std::wstring error;
    if (!logger->StartContinuousSave(path, error)) {
        AppendStatus(L"持续保存启动失败：" + error, true); return;
    }
    AppendStatus(L"日志正在持续保存，新输出将自动追加到指定文件", false);
}

void MainWindow::SaveCurrentLog(HWND owner) {
    PollLogExport();
    if (logExportJob_) return;
    const bool hasLogger = logger_ && !logger_->Path().empty();
    const bool hasScreen = activeSession_ && activeSession_->terminal.DisplayLineCount() > 0;
    if (!hasLogger && !hasScreen) {
        AppendStatus(L"当前没有可保存的会话日志。", true);
        return;
    }
    const auto sessionId = activeSession_ ? activeSession_->id : 0;
    const auto originalPath = hasLogger ? logger_->Path() : std::wstring();
    wchar_t path[MAX_PATH] = L"SerialCtl-会话日志.log";
    const auto name = LocalFileNameOf(originalPath);
    if (!name.empty() && name.size() < std::size(path)) wcscpy_s(path, name.c_str());
    const auto folder = std::filesystem::path(lastManualLogPath_).parent_path().wstring();
    std::wstring destination;
    const bool rememberedFolderAvailable = IsExistingDirectory(folder);
#ifdef SERIALCTL_AI_TESTING
    if (logSavePickerForTest_) {
        destination = logSavePickerForTest_(owner ? owner : window_,
            rememberedFolderAvailable ? folder : std::wstring(), path);
    } else
#endif
    if (!rememberedFolderAvailable || !ShowLogSaveInFolder(owner ? owner : window_, folder, path, destination)) {
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = owner ? owner : window_;
        dialog.lpstrFilter = L"日志文件 (*.log)\0*.log\0文本文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = static_cast<DWORD>(std::size(path));
        dialog.lpstrInitialDir = rememberedFolderAvailable ? folder.c_str() : nullptr;
        dialog.lpstrDefExt = L"log";
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&dialog)) return;
        destination = path;
    }
    if (destination.empty()) return;
    if (!activeSession_ || activeSession_->id != sessionId || (hasLogger && (!logger_ || logger_->Path() != originalPath))) {
        AppendStatus(L"原会话已切换或关闭，日志未保存；请重新选择会话", true);
        return;
    }
    if (!hasLogger) {
        const std::string utf8 = WideToMultiByte(activeSession_->terminal.ScreenText(100000), CP_UTF8);
        HANDLE file = CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            AppendStatus(L"无法保存终端日志：" + Win32ErrorMessage(), true);
            return;
        }
        DWORD written = 0;
        const bool ok = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) && written == utf8.size();
        const std::wstring error = ok ? std::wstring() : Win32ErrorMessage();
        CloseHandle(file);
        if (!ok) {
            AppendStatus(L"保存终端日志失败：" + error, true);
        } else {
            RememberManualLogSave(destination);
            logExportNotice_ = L"已保存当前终端屏幕日志";
            if (!statusIsError_ && macro_.RunningIndex() < 0)
                AppendStatus(logExportNotice_, false);
        }
        return;
    }
    auto logger = activeSession_->logger;
    const auto point = logger->CaptureExportPoint();
    StartLogExport(L"会话日志 · " + activeSession_->name, destination, point.bytes,
        [logger, point, destination](std::wstring& error, const std::atomic<bool>* cancel,
                                     const SessionLogger::ExportProgress& progress) {
            return logger->SaveCopy(destination, point, error, cancel, progress);
        }, LogExportOrigin::ManualSessionSave);
}

void MainWindow::RememberManualLogSave(const std::wstring& path) {
    lastManualLogPath_ = path;
    SaveUiState();
}

void MainWindow::OpenLastManualLog(HWND owner) {
    const auto path = lastManualLogPath_;
#ifdef SERIALCTL_AI_TESTING
    if (openLastLogForTest_) { openLastLogForTest_(path); return; }
#endif
    if (path.empty()) {
        MessageBoxW(owner ? owner : window_, L"还没有保存过会话日志。", L"打开上次保存位置", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto folder = std::filesystem::path(path).parent_path().wstring();
    auto notify = [&](const wchar_t* text) { MessageBoxW(owner ? owner : window_, text,
        L"打开上次保存位置", MB_OK | MB_ICONINFORMATION); };
    if (!IsExistingDirectory(folder)) {
        notify(L"上次保存的目录不可用。请使用“保存日志…”重新选择位置。");
        return;
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    const bool fileExists = attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    ShellApartment apartment;
    if (fileExists) {
        PIDLIST_ABSOLUTE raw = nullptr;
        if (SUCCEEDED(apartment.result) &&
            SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &raw, 0, nullptr))) {
            const auto opened = SHOpenFolderAndSelectItems(raw, 0, nullptr, 0);
            CoTaskMemFree(raw);
            if (SUCCEEDED(opened)) return;
        }
    }
    // Open the directory itself, not its parent with the directory selected.
    // Also cover a file disappearing between the attributes check and selection.
    const DWORD current = GetFileAttributesW(path.c_str());
    if (current == INVALID_FILE_ATTRIBUTES || (current & FILE_ATTRIBUTE_DIRECTORY)) {
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner ? owner : window_, L"explore",
                folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32) {
            notify(L"上次保存的日志文件已不存在，已打开原目录。");
            return;
        }
    }
    notify(L"无法打开上次保存位置。请检查该路径，或使用“保存日志…”重新选择位置。");
}

void MainWindow::SaveNetworkDiagnostics(HWND owner) {
    wchar_t path[MAX_PATH] = L"SerialCtl-network-diagnostics.json";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner ? owner : window_;
    dialog.lpstrFilter = L"JSON (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrDefExt = L"json";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&dialog))
        return;
    const auto text = Json{{"protocol", "serialctl.v1"},
                           {"instance", apiServer_.Instance()},
                           {"port", apiServer_.Port()},
                           {"readOnly", apiServer_.ReadOnly()},
                           {"authRequired", apiServer_.RequiresAuth()},
                           {"activeClients", apiServer_.ClientCount()},
                           {"records", apiServer_.Diagnostics()}}
                          .dump(2);
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        AppendStatus(L"无法保存网络诊断：" + Win32ErrorMessage(), true);
        return;
    }
    DWORD written = 0;
    bool ok =
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
    const auto error = ok ? std::wstring() : Win32ErrorMessage();
    CloseHandle(file);
    AppendStatus(ok ? L"网络连接诊断已保存" : L"网络连接诊断写入失败：" + error, !ok);
}

static std::wstring ShortcutLabel(unsigned chord) {
    if (!chord) return L"未设置";
    std::wstring text;
    if ((chord >> 8) & shortcuts::Ctrl) text += L"Ctrl+";
    if ((chord >> 8) & shortcuts::Shift) text += L"Shift+";
    if ((chord >> 8) & shortcuts::Alt) text += L"Alt+";
    const auto key = chord & 0xff;
    if (key >= VK_F1 && key <= VK_F24) return text + L"F" + std::to_wstring(key - VK_F1 + 1);
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return text + static_cast<wchar_t>(key);
    switch (key) {
    case VK_RETURN: return text + L"Enter";
    case VK_BACK: return text + L"Backspace";
    case VK_DELETE: return text + L"Delete";
    case VK_INSERT: return text + L"Insert";
    default: return text + L"VK " + std::to_wstring(key);
    }
}

LRESULT CALLBACK MainWindow::ShortcutRecordProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& state = *reinterpret_cast<SettingsDialogState*>(data);
    const auto index = GetDlgCtrlID(h) - IdShortcutRecord;
    auto finish = [&] {
        state.recording = -1;
        if (HWND display = GetDlgItem(GetParent(h), IdShortcutRecord + index)) {
            RemovePropW(display, L"SerialCtl.ShortcutRecording");
            SetWindowTextW(display, ShortcutLabel(state.bindings[index]).c_str());
            InvalidateRect(display, nullptr, FALSE);
        }
    };
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, ShortcutRecordProc, id);
    if (state.recording == index) {
        if (m == WM_GETDLGCODE && l) {
            const auto& key = *reinterpret_cast<const MSG*>(l);
            if (shortcuts::KeyDown(key.message) && key.wParam != VK_TAB) return DLGC_WANTMESSAGE;
        }
        if (m == WM_KILLFOCUS) finish();
        if (shortcuts::KeyDown(m)) {
            if (!shortcuts::FirstPress(l)) return 0;
            if (w == VK_ESCAPE) { finish(); return 0; }
            if (w == VK_BACK && shortcuts::Current(VK_BACK) == VK_BACK) {
                state.bindings[index] = 0;
                finish();
                return 0;
            }
            if (w == VK_CONTROL || w == VK_SHIFT || w == VK_MENU) return 0;
            const auto chord = shortcuts::Current(static_cast<unsigned>(w));
            if (shortcuts::Recordable(chord) || shortcuts::Reserved(chord)) {
                state.bindings[index] = chord;
                SetDlgItemTextW(GetParent(h), IdShortcutNote, L"");
                finish();
            } else {
                SetDlgItemTextW(GetParent(h), IdShortcutNote, L"请使用功能键或 Ctrl 组合键。");
            }
            return 0;
        }
        if ((m == WM_KEYUP || m == WM_SYSKEYUP) && w == VK_SPACE) return 0;
    }
    // Capture may have just ended on keydown; discard its translated character
    // and the corresponding Space release instead of activating the button.
    if (m == WM_CHAR || m == WM_SYSCHAR) return 0;
    return DefSubclassProc(h, m, w, l);
}

void MainWindow::ShowSettings() {
    SettingsDialogState state{this, activeSession_ ? activeSession_->id : 0};
    state.bindings = shortcutBindings_;
    struct Template {
        DLGTEMPLATE dialog;
        WORD menu = 0, cls = 0, title = 0;
    } data{};
    data.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    data.dialog.cx = 238;
    data.dialog.cy = 280;
    UiDialogBoxIndirectOwned(instance_, &data.dialog, window_, SettingsDialogProc,
        reinterpret_cast<LPARAM>(&state));
}

INT_PTR CALLBACK MainWindow::SettingsDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<SettingsDialogState*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<SettingsDialogState*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state || !state->owner) return FALSE;
    auto* self = state->owner;
    const bool hasSession = state->sessionId && self->activeSession_ &&
        self->activeSession_->id == state->sessionId;
    auto cancelShortcutRecording = [&] {
        if (state->recording < 0 || state->recording >= shortcuts::Count) return;
        const int prev = state->recording;
        state->recording = -1;
        if (HWND display = GetDlgItem(dialog, IdShortcutRecord + prev)) {
            RemovePropW(display, L"SerialCtl.ShortcutRecording");
            SetWindowTextW(display, ShortcutLabel(state->bindings[prev]).c_str());
            InvalidateRect(display, nullptr, FALSE);
        }
    };
    auto changePage = [&](int page) {
        cancelShortcutRecording();
        UiRedrawScope redraw(dialog);
        UiDialogViewport::Reset(dialog);
        state->page = page;
        for (int i = 0; i < static_cast<int>(state->pages.size()); ++i) {
            HWND tab = GetDlgItem(dialog, IdSettingsTabGeneral + i);
            if (page == i) SetPropW(tab, L"SerialCtl.Settings.Selected", reinterpret_cast<HANDLE>(1));
            else RemovePropW(tab, L"SerialCtl.Settings.Selected");
            InvalidateRect(tab, nullptr, FALSE);
            for (HWND control : state->pages[i]) ShowWindow(control, page == i ? SW_SHOWNA : SW_HIDE);
        }
        if (page == 1) UiDialogViewport::Fit(dialog, Ui::Dpi, {IDCANCEL, IDOK, 2561, 2562, IdShortcutEdit, IdShortcutReset}, Ui::Scale(80));
        else UiDialogViewport::Fit(dialog, Ui::Dpi);
    };
    auto refreshMcp = [&] {
        const bool running = self->mcpEmbeddedServer_ && self->mcpEmbeddedServer_->IsRunning();
        auto ip = self->mcpBindIp_;
        if (ip == "0.0.0.0") {
            const auto addresses = TftpServer::EnumerateLocalIps();
            const auto found = std::find_if(addresses.begin(), addresses.end(), [](const auto& value) {
                return !value.empty() && value.rfind("127.", 0) != 0 && value != "0.0.0.0";
            });
            ip = found == addresses.end() ? "127.0.0.1" : *found;
        }
        auto host = MultiByteToWide(reinterpret_cast<const uint8_t*>(ip.data()), ip.size(), CP_UTF8);
        if (host.find(L':') != std::wstring::npos && host.front() != L'[') host = L"[" + host + L"]";
        const auto url = L"http://" + host + L":" + std::to_wstring(self->mcpPort_) + L"/mcp";
        SetDlgItemTextW(dialog, IdSettingsMcpUrl, url.c_str());
        const auto status = self->mcpStartError_.empty() ? std::wstring() : L"启动失败：" + self->mcpStartError_;
        SetDlgItemTextW(dialog, IdSettingsMcpStatus, status.c_str());
        HWND action = GetDlgItem(dialog, IdSettingsMcpStart);
        SetWindowTextW(action, running ? L"停止服务" : L"启动服务");
        EnableWindow(GetDlgItem(dialog, IdSettingsMcpUrl), running);
        EnableWindow(action, running || IsDlgButtonChecked(dialog, IdSettingsMcpEnabled) == BST_CHECKED);
        InvalidateRect(action, nullptr, FALSE);
    };
    auto refresh = [&](bool pollExport = true) {
        if (pollExport) self->PollLogExport();
        const bool connected = hasSession && self->connection_ && self->connection_->IsConnected();
        auto enable = [&](int id, bool enabled) {
            HWND control = GetDlgItem(dialog, id);
            if ((IsWindowEnabled(control) != FALSE) != enabled) EnableWindow(control, enabled);
        };
        enable(IdSettingsRawTrace, hasSession);
        enable(IdSettingsEncoding, hasSession);
        enable(IdSettingsEnding, hasSession && self->activeSession_->mode != 0 &&
            self->activeSession_->mode != 4);
        const bool canSaveLog = hasSession && !self->logExportJob_ &&
            ((self->logger_ && !self->logger_->Path().empty()) || self->activeSession_->terminal.DisplayLineCount() > 0);
        enable(IdMenuSaveLog, canSaveLog);
        enable(IdMenuOpenLastManualLog, !self->lastManualLogPath_.empty());
        enable(IdMenuCancelLogExport, self->logExportJob_ && !self->logExportJob_->cancel.load());
        const auto& note = self->logExportNotice_;
        HWND help = GetDlgItem(dialog, IdSettingsExportNote);
        if (help && ControlText(help) != note) {
            SetWindowTextW(help, note.c_str());
            wcsncpy_s(state->exportTip, note.c_str(), _TRUNCATE);
            TOOLINFOW tool{sizeof(tool)};
            tool.hwnd = dialog;
            tool.uId = reinterpret_cast<UINT_PTR>(help);
            tool.lpszText = state->exportTip;
            SendMessageW(self->statusTip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        enable(IdMenuClear, hasSession);
        enable(IdMenuSelectAll, hasSession && self->activeSession_->terminal.DisplayLineCount() > 0);
        enable(IdMenuCopy, hasSession && self->HasTerminalSelection());
        enable(IdSendSelectionToAi, hasSession && self->HasTerminalSelection());
        enable(IdMenuPaste, connected && self->macro_.RunningIndex() < 0 &&
            IsClipboardFormatAvailable(CF_UNICODETEXT));
    };
    if (message == WM_INITDIALOG) {
        SetWindowTextW(dialog, L"设置");
        ApplyDarkTitleBar(dialog, self->darkMode_);
        UiResizeDialog(dialog, Ui::Dpi, 860, 514);
        int page = -1;
        auto add = [&](const wchar_t* type, const wchar_t* text, int id, int x, int y,
                       int width, int height, DWORD style = 0) {
            if (page == 0 && y >= 364) {
                x += 424;
                y -= 352;
            }
            if (page >= 0) y += 52;
            HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
                Ui::Scale(x), Ui::Scale(y), Ui::Scale(width), Ui::Scale(height), dialog,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), self->instance_, nullptr);
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(self->uiFont_), FALSE);
            if (_wcsicmp(type, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_OWNERDRAW)
                SetWindowSubclass(control, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
            if (_wcsicmp(type, L"BUTTON") == 0 && (style & BS_TYPEMASK) == BS_AUTOCHECKBOX)
                UiStyleCheckBox(control, &self->dialogFieldStyle_, true);
            if (_wcsicmp(type, WC_COMBOBOXW) == 0)
                UiStyleField(control, &self->dialogFieldStyle_);
            if (page >= 0) state->pages[page].push_back(control);
            return control;
        };
        const DWORD check = BS_AUTOCHECKBOX | WS_TABSTOP;
        const DWORD button = BS_OWNERDRAW | WS_TABSTOP;
        add(L"BUTTON", L"普通设置", IdSettingsTabGeneral, 16, 12, 128, 28, button);
        add(L"BUTTON", L"快捷键设置", IdSettingsTabKeys, 152, 12, 128, 28, button);
        add(L"BUTTON", L"MCP 服务设置", IdSettingsTabMcp, 288, 12, 132, 28, button);
        page = 0;
        add(L"STATIC", L"全局", -1, 16, 12, 404, 24);
        add(L"BUTTON", L"本地回显", IdSettingsEcho, 16, 36, 196, 28, check);
        add(L"BUTTON", L"毫秒时间戳", IdSettingsTimestamp, 224, 36, 196, 28, check);
        const auto sessionLabel = std::wstring(L"当前会话");
        add(L"STATIC", sessionLabel.c_str(), -1, 16, 76, 404, 24, SS_ENDELLIPSIS);
        add(L"BUTTON", L"记录 RX/TX 原始字节", IdSettingsRawTrace,
            16, 104, 404, 28, check);
        add(L"STATIC", L"收发编码", -1, 16, 144, 196, 24);
        const wchar_t* endingLabel = L"Enter 换行方式";
        add(L"STATIC", endingLabel, -1, 224, 144, 196, 24);
        HWND encoding = add(WC_COMBOBOXW, L"", IdSettingsEncoding, 16, 168, 196, 180,
            CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL);
        for (auto value : {L"UTF-8", L"GBK", L"GB2312"})
            SendMessageW(encoding, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        int selectedEncoding = self->selectedCodePage_ == 936 ? 1 : self->selectedCodePage_ == 20936 ? 2 : 0;
        if (hasSession && self->activeSession_->mode == 4) {
            SendMessageW(encoding, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自动（CMD 代码页）"));
            if (self->connection_ && std::strcmp(self->connection_->CodePageSource(), "manual") != 0)
                selectedEncoding = 3;
        }
        state->initialEncoding = selectedEncoding;
        SendMessageW(encoding, CB_SETCURSEL, selectedEncoding, 0);
        HWND ending = add(WC_COMBOBOXW, L"", IdSettingsEnding, 224, 168, 196, 180,
            CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL);
        for (auto value : {L"CR", L"LF", L"CRLF", L"不追加换行"})
            SendMessageW(ending, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        SendMessageW(ending, CB_SETCURSEL, hasSession && self->activeSession_->mode == 4 ? 2 :
            hasSession && self->activeSession_->mode == 0 ? 0 : self->lineEndingIndex_, 0);
        CheckDlgButton(dialog, IdSettingsEcho, self->localEchoEnabled_ ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IdSettingsTimestamp, self->timestampEnabled_ ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IdSettingsRawTrace,
            hasSession && self->activeSession_->rawTrace ? BST_CHECKED : BST_UNCHECKED);
        add(L"STATIC", L"会话操作", -1, 16, 208, 404, 24);
        add(L"BUTTON", L"保存日志…", IdMenuSaveLog, 16, 240, 196, 32, button);
        add(L"BUTTON", L"打开上次保存位置", IdMenuOpenLastManualLog, 224, 240, 196, 32, button);
        add(L"BUTTON", L"复制", IdMenuCopy, 16, 280, 129, 32, button);
        add(L"BUTTON", L"粘贴", IdMenuPaste, 153, 280, 130, 32, button);
        add(L"BUTTON", L"全选", IdMenuSelectAll, 291, 280, 129, 32, button);
        add(L"BUTTON", L"发送选中内容到 AI", IdSendSelectionToAi, 16, 320, 196, 32, button);
        add(L"BUTTON", L"清空终端", IdMenuClear, 224, 320, 196, 32, button);
        add(L"STATIC", L"诊断与日志导出", -1, 16, 512, 404, 24);
        add(L"BUTTON", L"保存网络连接诊断…", IdMenuNetworkDiagnostics, 16, 540, 196, 32, button);
        add(L"BUTTON", L"取消日志导出", IdMenuCancelLogExport, 224, 540, 196, 32, button);
        HWND help = add(L"STATIC", L"", IdSettingsExportNote, 16, 580, 404, 24, SS_ENDELLIPSIS);
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = dialog;
        tool.uId = reinterpret_cast<UINT_PTR>(help);
        tool.lpszText = state->exportTip;
        SendMessageW(self->statusTip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        SendMessageW(help, WM_SETFONT, reinterpret_cast<WPARAM>(self->smallFont_), FALSE);
        add(L"BUTTON",L"Test",IdSettingsTest,16,364,84,28,check);
        CheckDlgButton(dialog,IdSettingsTest,PowerService::ConnectionAvailable()?BST_CHECKED:BST_UNCHECKED);
        auto testNote=add(L"STATIC",L"",IdSettingsTestNote,104,364,316,32,SS_NOPREFIX);
        SendMessageW(testNote,WM_SETFONT,reinterpret_cast<WPARAM>(self->smallFont_),FALSE);
        add(L"STATIC", L"操作审计日志", -1, 16, 440, 404, 24);
        add(L"BUTTON", L"退出时自动清理", IdSettingsAuditAutoDelete, 16, 400, 196, 28, check);
        CheckDlgButton(dialog, IdSettingsAuditAutoDelete,
                       OperationAuditLogger::Instance().AutoDeleteOnExit() ? BST_CHECKED : BST_UNCHECKED);
        add(L"BUTTON", L"导出操作日志…", IdSettingsAuditExport, 16, 468, 196, 32, button);
        add(L"BUTTON", L"清理记录", IdSettingsAuditClear, 224, 468, 196, 32, button);

        page = 1;
        constexpr int nameX = 16, nameWidth = 212, keyX = 236, keyWidth = 260;
        constexpr int rowHeight = 28, rowPitch = 36;
        add(L"STATIC", L"", IdShortcutNote, nameX, 0, 796, 28, SS_CENTERIMAGE | SS_NOPREFIX);
        const auto rowY = [](int row) { return 32 + row * rowPitch; };
        for (int i = 0; i < shortcuts::Count; ++i) {
            const int y = rowY(i + (i >= 4 ? 1 : 0));
            add(L"STATIC", shortcuts::Names[i], -1, nameX, y, nameWidth, rowHeight, SS_CENTERIMAGE | SS_NOPREFIX);
            const auto text = ShortcutLabel(state->bindings[i]);
            HWND field = add(L"BUTTON", text.c_str(), IdShortcutRecord + i, keyX, y, keyWidth, rowHeight, button);
            EnableWindow(field, FALSE);
            SetWindowSubclass(field, ShortcutRecordProc, 2, reinterpret_cast<DWORD_PTR>(state));
        }
        const int f2Y = rowY(4);
        add(L"STATIC", L"串口快捷操作", -1, nameX, f2Y, nameWidth, rowHeight, SS_CENTERIMAGE | SS_NOPREFIX);
        HWND f2 = add(WC_COMBOBOXW, L"", IdShortcutMode, keyX, f2Y, keyWidth, 112,
            CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP);
        for (const wchar_t* item : {L"F2：232start", L"F2：原生"})
            SendMessageW(f2, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(f2, CB_SETCURSEL, self->serialF2CustomEnabled_ ? 0 : 1, 0);
        EnableWindow(f2, FALSE);
        add(L"BUTTON", L"修改", IdShortcutEdit, nameX, 360, 96, 36, button);
        add(L"BUTTON", L"恢复默认", IdShortcutReset, nameX + 104, 360, 112, 36, button);

        page = 2;
        add(L"BUTTON", L"启用 MCP 网络访问", IdSettingsMcpEnabled, 16, 12, 404, 28, check);
        CheckDlgButton(dialog, IdSettingsMcpEnabled, self->mcpEnabled_ ? BST_CHECKED : BST_UNCHECKED);
        add(L"BUTTON", L"", IdSettingsMcpUrl, 16, 52, 300, 32, button);
        add(L"BUTTON", L"启动服务", IdSettingsMcpStart, 324, 52, 96, 32, button);
        add(L"STATIC", L"", IdSettingsMcpStatus, 16, 96, 404, 48);
        page = -1;
        add(L"BUTTON", L"取消", IDCANCEL, 644, 412, 96, 36, button);
        add(L"BUTTON", L"保存", IDOK, 748, 412, 96, 36, button);
        HWND version = add(L"STATIC", L"SerialCtl " SERIALCTL_VERSION, 2561, 16, 464, 136, 24, SS_LEFT);
        HWND credit = add(L"STATIC", L"Application design by jiojio", 2562, 576, 464, 268, 24, SS_RIGHT);
        SetPropW(version, L"SerialCtl.Secondary", reinterpret_cast<HANDLE>(1));
        SetPropW(credit, L"SerialCtl.Secondary", reinterpret_cast<HANDLE>(1));
        SendMessageW(version, WM_SETFONT, reinterpret_cast<WPARAM>(self->smallFont_), FALSE);
        SendMessageW(credit, WM_SETFONT, reinterpret_cast<WPARAM>(self->smallFont_), FALSE);
        UiLayoutBatch layout;
        layout.ComboVisibleHeight(encoding, Ui::Scale(28));
        layout.ComboVisibleHeight(ending, Ui::Scale(28));
        layout.ComboVisibleHeight(f2, Ui::Scale(28));
        layout.Commit();
        refresh(false);
        CenterOnOwner(dialog, self->window_);
        changePage(0);
        refreshMcp();
        UiRunAfterFirstPaint(dialog);
        return TRUE;
    }
    if (message == UiFirstPaintReady) {
        refresh();
        SetTimer(dialog, 1, 250, nullptr);
        return TRUE;
    }
    if (message == WM_TIMER) {
        refresh();
        return TRUE;
    }
    if (message == WM_ERASEBKGND) {
        RECT client{};
        GetClientRect(dialog, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, self->panelBrush_);
        UiSeparator(reinterpret_cast<HDC>(wParam), Ui::Scale(16), client.right - Ui::Scale(16), client.bottom - Ui::Scale(38),
                    Colors(self->darkMode_).border);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN ||
        message == WM_CTLCOLORLISTBOX) {
        const auto colors = Colors(self->darkMode_);
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, IsWindowEnabled(reinterpret_cast<HWND>(lParam)) &&
                                 !GetPropW(reinterpret_cast<HWND>(lParam), L"SerialCtl.Secondary")
                             ? colors.text
                             : colors.muted);
        if (GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == IdSettingsMcpStatus)
            SetTextColor(dc, self->mcpEmbeddedServer_ && self->mcpEmbeddedServer_->IsRunning()
                ? (self->darkMode_ ? RGB(48, 209, 88) : RGB(28, 137, 61)) : colors.danger);
        SetBkColor(dc, colors.panel);
        return reinterpret_cast<INT_PTR>(self->panelBrush_);
    }
    if (message == WM_MEASUREITEM) {
        auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (item.CtlType == ODT_COMBOBOX) {
            item.itemHeight = Ui::Scale(28);
            return TRUE;
        }
    }
    if (message == WM_DRAWITEM) {
        self->DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL)) {
        UiEndOwnedDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_DESTROY) {
        KillTimer(dialog, 1);
        TOOLINFOW tool{sizeof(tool)};
        tool.hwnd = dialog;
        tool.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(dialog, IdSettingsExportNote));
        SendMessageW(self->statusTip_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const UINT id = LOWORD(wParam);
        if (id >= IdSettingsTabGeneral && id <= IdSettingsTabMcp) {
            const int nextPage = static_cast<int>(id - IdSettingsTabGeneral);
            if (nextPage == state->page) return TRUE;
            changePage(nextPage);
            if (id == IdSettingsTabMcp) refreshMcp();
            return TRUE;
        }
        if (id == IdShortcutEdit) {
            state->editingShortcuts = true;
            EnableWindow(GetDlgItem(dialog, IdShortcutEdit), FALSE);
            EnableWindow(GetDlgItem(dialog, IdShortcutMode), TRUE);
            for (int i = 0; i < shortcuts::Count; ++i) EnableWindow(GetDlgItem(dialog, IdShortcutRecord + i), TRUE);
            SetDlgItemTextW(dialog, IdShortcutNote, L"点击键位录入，按退格键清除。");
            SetFocus(GetDlgItem(dialog, IdShortcutRecord));
            return TRUE;
        }
        if (id >= IdShortcutRecord && id < IdShortcutRecord + shortcuts::Count && HIWORD(wParam) == BN_CLICKED) {
            if (!state->editingShortcuts) return TRUE;
            cancelShortcutRecording();
            state->recording = static_cast<int>(id - IdShortcutRecord);
            HWND field = GetDlgItem(dialog, id);
            SetPropW(field, L"SerialCtl.ShortcutRecording", reinterpret_cast<HANDLE>(1));
            SetWindowTextW(field, L"请按键…");
            InvalidateRect(field, nullptr, FALSE);
            SetFocus(field);
            return TRUE;
        }
        if (id == IdShortcutReset) {
            cancelShortcutRecording();
            state->bindings = shortcuts::Defaults;
            SendDlgItemMessageW(dialog, IdShortcutMode, CB_SETCURSEL, 0, 0);
            for (int i = 0; i < shortcuts::Count; ++i) {
                SetDlgItemTextW(dialog, IdShortcutRecord + i, ShortcutLabel(state->bindings[i]).c_str());
                InvalidateRect(GetDlgItem(dialog, IdShortcutRecord + i), nullptr, FALSE);
            }
            SetDlgItemTextW(dialog, IdShortcutNote, L"");
            return TRUE;
        }
        if(id==IdSettingsTest) {
            const bool enabled=PowerService::ConnectionAvailable();
            CheckDlgButton(dialog,IdSettingsTest,enabled?BST_CHECKED:BST_UNCHECKED);
            if(enabled) {
                self->powerService_.DisableTest();
                SetDlgItemTextW(dialog,IdSettingsTestNote,L"Test 已关闭，正在断开电源通信");
            } else {
                std::wstring password;
                if(UiPasswordPrompt::Show(dialog,self->uiFont_,self->darkMode_,Ui::Dpi,password)) {
                    const bool accepted=self->powerService_.AuthorizeTest(password);
                    SecureZeroMemory(password.data(),password.size()*sizeof(wchar_t));password.clear();
                    if (accepted) self->TouchPowerTestActivity();
                    SetDlgItemTextW(dialog,IdSettingsTestNote,accepted?L"Test 已开启 · 仅本次运行（闲置30分钟自动回锁）":L"密码错误，Test 未开启");
                }
            }
            CheckDlgButton(dialog,IdSettingsTest,PowerService::ConnectionAvailable()?BST_CHECKED:BST_UNCHECKED);
            self->powerPane_.RefreshAvailability();
            return TRUE;
        }
        if (id == IdSettingsMcpEnabled) {
            refreshMcp();
            return TRUE;
        }
        if (id == IdSettingsMcpUrl) {
            const auto url = WideToMultiByte(ControlText(GetDlgItem(dialog, IdSettingsMcpUrl)), CP_UTF8);
            Json server = {{"url", url}};
            if (!self->mcpAuthToken_.empty() && self->mcpBindIp_ != "127.0.0.1" &&
                self->mcpBindIp_ != "localhost" && self->mcpBindIp_ != "::1")
                server["headers"] = {{"Authorization", "Bearer " + self->mcpAuthToken_}};
            const auto config = Json{{"mcpServers", {{"SerialCtl", server}}}}.dump(2);
            const auto text = MultiByteToWide(reinterpret_cast<const uint8_t*>(config.data()), config.size(), CP_UTF8);
            if (SetClipboardText(dialog, text)) self->AppendStatus(L"MCP 连接配置已复制", false);
            return TRUE;
        }
        if (id == IdSettingsMcpStart) {
            state->mcpActionUsed = true;
            if (self->mcpEmbeddedServer_ && self->mcpEmbeddedServer_->IsRunning()) {
                self->StopEmbeddedMcpServer();
                self->mcpStartError_.clear();
            } else if (IsDlgButtonChecked(dialog, IdSettingsMcpEnabled) == BST_CHECKED) {
                self->StartEmbeddedMcpServer();
            }
            refreshMcp();
            return TRUE;
        }
        if (id == IdSettingsAuditExport) {
            wchar_t path[MAX_PATH] = L"serialctl-operations-audit.jsonl";
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = dialog;
            ofn.lpstrFilter = L"JSON Lines (*.jsonl)\0*.jsonl\0Text (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = path;
            ofn.nMaxFile = static_cast<DWORD>(std::size(path));
            ofn.lpstrDefExt = L"jsonl";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
            if (GetSaveFileNameW(&ofn)) {
                std::wstring err;
                const bool ok = OperationAuditLogger::Instance().ExportTo(path, err);
                self->AppendStatus(ok ? (L"操作审计日志已导出：" + std::wstring(path)) : err, !ok);
                MessageBoxW(dialog, ok ? L"操作审计日志导出成功。" : err.c_str(), L"操作审计日志",
                            MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONERROR));
            }
            return TRUE;
        }
        if (id == IdSettingsAuditClear) {
            if (MessageBoxW(dialog, L"确认清理历史操作审计日志文件？当前会话记录文件将重新建立。", L"清理操作日志",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                std::wstring err;
                const bool ok = OperationAuditLogger::Instance().ClearHistory(err);
                self->AppendStatus(ok ? L"已清理操作审计日志" : err, !ok);
            }
            return TRUE;
        }
        if (id == IDOK) {
            cancelShortcutRecording();
            for (size_t i = 0; i < shortcuts::Count; ++i) {
                const auto chord = state->bindings[i];
                if (!chord) continue;
                const wchar_t* occupied = shortcuts::Reserved(chord, static_cast<shortcuts::Action>(i));
                for (size_t j = 0; !occupied && j < i; ++j)
                    if (state->bindings[j] == chord && (shortcuts::Scopes[i] & shortcuts::Scopes[j])) occupied = shortcuts::Names[j];
                if (!occupied) continue;
                changePage(1);
                const auto error = std::wstring(shortcuts::Names[i]) + L"：" + ShortcutLabel(chord) +
                    L" 已被“" + occupied + L"”占用。";
                SetDlgItemTextW(dialog, IdShortcutNote, error.c_str());
                SetFocus(GetDlgItem(dialog, IdShortcutRecord));
                return TRUE;
            }
            self->shortcutBindings_ = state->bindings;
            self->serialF2CustomEnabled_ = SendDlgItemMessageW(dialog, IdShortcutMode, CB_GETCURSEL, 0, 0) == 0;
            const bool echo = IsDlgButtonChecked(dialog, IdSettingsEcho) == BST_CHECKED;
            const bool timestamps = IsDlgButtonChecked(dialog, IdSettingsTimestamp) == BST_CHECKED;
            const bool autoDeleteAudit = IsDlgButtonChecked(dialog, IdSettingsAuditAutoDelete) == BST_CHECKED;
            OperationAuditLogger::Instance().SetAutoDeleteOnExit(autoDeleteAudit);
            if (self->localEchoEnabled_ != echo) self->ExecuteTerminalAction(IdMenuLocalEcho);
            if (self->timestampEnabled_ != timestamps) self->ExecuteTerminalAction(IdMenuTimestamp);
            const bool mcpEn = IsDlgButtonChecked(dialog, IdSettingsMcpEnabled) == BST_CHECKED;
            if (self->mcpEnabled_ != mcpEn) {
                self->mcpEnabled_ = mcpEn;
                if (!mcpEn) {
                    self->StopEmbeddedMcpServer();
                    self->mcpStartError_.clear();
                } else if (!state->mcpActionUsed) self->StartEmbeddedMcpServer();
            }
            if (hasSession) {
                self->activeSession_->rawTrace = IsDlgButtonChecked(dialog, IdSettingsRawTrace) == BST_CHECKED;
                const auto encoding = SendDlgItemMessageW(dialog, IdSettingsEncoding, CB_GETCURSEL, 0, 0);
                // Do not freeze automatic CMD code pages merely by saving unrelated settings.
                if (encoding != state->initialEncoding && encoding >= 0 && encoding <= 3)
                    self->ExecuteTerminalAction(encoding == 3 ? IdMenuEncodingCmdAuto :
                        IdMenuEncodingUtf8 + static_cast<UINT>(encoding));
                if (IsWindowEnabled(GetDlgItem(dialog, IdSettingsEnding))) {
                    const auto ending = SendDlgItemMessageW(dialog, IdSettingsEnding, CB_GETCURSEL, 0, 0);
                    if (ending >= 0 && ending <= 3)
                        self->ExecuteTerminalAction(IdMenuEndingCr + static_cast<UINT>(ending));
                }
            }
            self->SaveUiState();
            self->AppendStatus(state->sessionId && !hasSession ?
                L"全局设置已保存；原会话已切换，请重新打开设置修改会话选项" : L"终端设置已保存", false);
            UiEndOwnedDialog(dialog, IDOK);
            return TRUE;
        }
        if (id == IdSendSelectionToAi) {
            if (hasSession && self->HasTerminalSelection()) {
                const auto text = self->TerminalSelectionText(false);
                const auto target = "session-" + std::to_string(self->activeSession_->id);
                UiEndOwnedDialog(dialog, IDCANCEL);
                self->ShowAiPage(false);
                if (auto* pane = self->ActiveAiPane()) pane->AttachSelection(text, target);
            }
            return TRUE;
        }
        if (id == IdMenuNetworkDiagnostics || id == IdMenuCancelLogExport ||
            id == IdMenuSaveLog || id == IdMenuOpenLastManualLog || id == IdMenuClear ||
            id == IdMenuCopy || id == IdMenuPaste || id == IdMenuSelectAll) {
            refresh();
            if (IsWindowEnabled(GetDlgItem(dialog, id))) self->ExecuteTerminalAction(id, dialog);
            refresh();
            return TRUE;
        }
    }
    return FALSE;
}

void MainWindow::ExecuteTerminalAction(UINT command, HWND owner) {
    switch (command) {
    case IdMenuCancelLogExport:
        CancelLogExport();
        break;
    case IdMenuNetworkDiagnostics:
        SaveNetworkDiagnostics(owner);
        break;
    case IdMenuEncodingCmdAuto:
        if (activeSession_ && activeSession_->mode == 4 && connection_) {
            connection_->OverrideTextCodePage(0);
            activeSession_->codePage = selectedCodePage_ = connection_->OutputCodePage();
            activeSession_->decoder.Reset();
            AppendStatus(L"CMD 编码已恢复自动检测；无法访问控制台时使用 OEM 并标明来源", false);
        }
        break;
    case IdMenuRawTrace:
        if (activeSession_)
            activeSession_->rawTrace = !activeSession_->rawTrace;
        break;
    case IdMenuPaste: PasteToTerminal(); break;
    case IdMenuEndingCr: case IdMenuEndingLf: case IdMenuEndingCrLf: case IdMenuEndingNone:
        if (selectedMode_ != 0) { lineEndingIndex_ = static_cast<int>(command - IdMenuEndingCr); if (activeSession_) activeSession_->lineEndingIndex = lineEndingIndex_; }
        break;
    case IdMenuLocalEcho:
        localEchoEnabled_ = !localEchoEnabled_;
        if (activeSession_) activeSession_->localEchoWidths.clear();
        AppendStatus(localEchoEnabled_ ? L"本地回显已开启" : L"本地回显已关闭", false);
        break;
    case IdMenuTimestamp:
        timestampEnabled_ = !timestampEnabled_;
        UpdateTerminalDimensions();
        InvalidateRect(terminal_, nullptr, TRUE);
        AppendStatus(timestampEnabled_ ? L"毫秒时间戳已开启" : L"毫秒时间戳已关闭", false);
        break;
    case IdMenuEncodingUtf8:
    case IdMenuEncodingGbk:
    case IdMenuEncodingGb2312: {
        selectedCodePage_ = command == IdMenuEncodingUtf8 ? CP_UTF8 :
            (command == IdMenuEncodingGbk ? 936 : 20936);
        if (activeSession_) {
            if (activeSession_->mode == 4 && connection_)
                connection_->OverrideTextCodePage(selectedCodePage_);
            activeSession_->codePage = selectedCodePage_;
            activeSession_->decoder.Reset();
        }
        const wchar_t* name = selectedCodePage_ == CP_UTF8 ? L"UTF-8" :
            (selectedCodePage_ == 936 ? L"GBK" : L"GB2312");
        AppendStatus(std::wstring(L"终端编码已切换为 ") + name + L"，仅影响后续收发", false);
        break;
    }
    case IdMenuSaveLog:
        SaveCurrentLog(owner);
        break;
    case IdMenuOpenLastManualLog:
        OpenLastManualLog(owner);
        break;
    case IdMenuContinuousLog:
        ToggleContinuousLogSave(owner);
        break;
    case IdMenuClear:
        if (activeSession_) {
            activeSession_->terminal.Clear();
            if (!activeSession_->terminalParser)
                activeSession_->terminalParser = CreateTerminalParser(*activeSession_);
            const auto sequence = terminalParser_.Clear(activeSession_->terminalParser);
            activeSession_->terminalMinimumSequence =
                (std::max)(activeSession_->terminalMinimumSequence, sequence);
            activeSession_->terminalScrollOffset = 0;
            activeSession_->terminalHasNewOutput = false;
        }
        ClearTerminalSelection();
    if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
    else terminalViewport_.ClearSearchHighlights();
        InvalidateRect(terminal_, nullptr, TRUE);
        AppendStatus(L"终端内容已清空", false);
        break;
    case IdMenuCopy:
        SendMessageW(terminal_, WM_COPY, 0, 0);
        break;
    case IdMenuSelectAll:
        if (activeSession_ && activeSession_->terminal.DisplayLineCount() > 0) {
            terminalViewport_.Input().anchorLine = 0;
            terminalViewport_.Input().anchorColumn = 0;
            terminalViewport_.Input().focusLine = activeSession_->terminal.DisplayLineCount() - 1;
            terminalViewport_.Input().focusColumn = activeSession_->terminal.Columns();
            terminalViewport_.Input().selectionActive = true;
            InvalidateRect(terminal_, nullptr, FALSE);
        }
        break;
    default:
        break;
    }
}

void MainWindow::QueueTerminalScreenClear() {
    if (!activeSession_) return;
    auto& session = *activeSession_;
    ReceivedItem marker;
    marker.sessionId = session.id;
    marker.clearScreen = true;
    bool notify = false;
    if (!receiveDispatcher_.Enqueue(std::move(marker), notify)) {
        AppendStatus(L"接收队列已满，未清屏；请重试。", true);
        if (notify) PostReceiveNotification();
        return;
    }
    ++session.pendingScreenClears;
    // A missing parser must start with the real pre-clear history, not the
    // optimistic cleared UI copy. The receive marker will clear it in order.
    if (!session.terminalParser) session.terminalParser = CreateTerminalParser(session);
    session.terminal.ClearCurrentScreen();
    session.terminalScrollOffset = 0;
    session.terminalHasNewOutput = false;
    ClearTerminalSelection();
    if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
    else terminalViewport_.ClearSearchHighlights();
    InvalidateRect(terminal_, nullptr, FALSE);
    if (notify) PostReceiveNotification();
}

void MainWindow::PasteToTerminal() {
    const auto* session = TerminalInputSession();
    if (macro_.RunningIndex() >= 0 || !session || !session->connection || !session->connection->IsConnected()) return;
    const bool board = boardSmokeVisible_;
    const auto generation = boardTerminalGeneration_;
    const auto connection = session->connection;
    if (!OpenClipboard(terminal_)) {
        AppendStatus(L"剪贴板正被其他程序使用，请重试粘贴", true);
        return;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    const auto* value = handle ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
    std::wstring pasted;
    bool clipboardInvalid = false;
    bool clipboardTooLarge = false;
    bool clipboardAllocationFailed = false;
    if (value) {
        const size_t capacity = GlobalSize(handle) / sizeof(wchar_t);
        const size_t maximumUnits = !board && selectedMode_ == 4 ? 65536 : 4 * 1024 * 1024;
        const size_t inspectedUnits = std::min(capacity, maximumUnits + 1);
        const auto* end = std::find(value, value + inspectedUnits, L'\0');
        if (end == value + inspectedUnits) {
            clipboardTooLarge = capacity > maximumUnits;
            clipboardInvalid = !clipboardTooLarge;
        } else {
            try { pasted.assign(value, end); }
            catch (const std::bad_alloc&) { clipboardAllocationFailed = true; }
        }
        GlobalUnlock(handle);
    }
    CloseClipboard();
    if (clipboardTooLarge || clipboardInvalid || clipboardAllocationFailed) {
        AppendStatus(clipboardTooLarge ? L"剪贴板文本超过粘贴上限；未发送，原草稿保留" :
            clipboardInvalid ? L"剪贴板文本格式无效；未发送，原草稿保留" :
            L"内存不足，无法粘贴；未发送，原草稿保留", true);
        return;
    }
    const auto* current = TerminalInputSession();
    if ((board || boardSmokeVisible_) && (!board || !boardSmokeVisible_ || generation != boardTerminalGeneration_ ||
        !current || current != session || current->connection != connection)) return;
    PasteTerminalText(pasted);
}

void MainWindow::PasteTerminalText(const std::wstring& pasted) {
    if (pasted.empty()) return;
    auto* session = TerminalInputSession();
    if (!session) return;
    const bool board = boardSmokeVisible_;
    const int mode = board ? session->mode : selectedMode_;
    const auto generation = boardTerminalGeneration_;
    const auto connection = session->connection;
    if (mode == 4) {
        auto &editor = activeSession_->cmdEditor;
        CmdLineEditor::PastePlan plan;
        if (!editor.PreparePaste(pasted, plan)) {
            AppendStatus(L"CMD 粘贴包含不支持的控制字符或超长行；未发送，原草稿保留", true);
            return;
        }
        // Validate ALL complete lines and the incomplete tail before enqueueing
        // any command. A rejected tail must not leave an already executed prefix.
        const auto combined = plan.submitted + plan.tail;
        const auto encodedAll = EncodeTerminalText(combined);
        if (encodedAll.empty()) return;
        try {
            Bytes validation(encodedAll.begin(), encodedAll.end());
            if (!plan.tail.empty()) {
                validation.push_back('\r');
                validation.push_back('\n');
            }
            const auto normalized = SessionService::CmdBatch(validation);
            if (normalized.size() > 65536) throw std::runtime_error("CMD paste batch is too large");
        } catch (const std::exception&) {
            AppendStatus(L"CMD 粘贴超过单行 8191 字节或批次 65536 字节限制；未发送，原草稿保留", true);
            return;
        }
        if (!plan.submitted.empty()) {
            const auto encoded = EncodeTerminalText(plan.submitted);
            if (encoded.empty() || !SendBytesToActive(Bytes(encoded.begin(), encoded.end()), false)) return;
        }
        editor.CommitPaste(plan);
        ShowClipboardNotice(plan.submitted.empty()?L"已粘贴到 CMD 输入行":L"已提交粘贴内容");
        ScrollTerminalToBottom();
        ClearTerminalSelection();
    if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
    else terminalViewport_.ClearSearchHighlights();
        InvalidateRect(terminal_, nullptr, FALSE);
        return;
    }
    std::wstring transmitted = pasted;
    if (session->terminal.BracketedPaste())
        transmitted = std::wstring(1, 0x1b) + L"[200~" + pasted +
            std::wstring(1, 0x1b) + L"[201~";
    const auto encoded = EncodeTerminalText(transmitted, TerminalInputCodePage(*session), mode);
    if (!encoded.empty()) {
        if ((mode == 1 || mode == 3) && encoded.size() > 4096) {
            const std::wstring confirmText = L"即将向串口粘贴 " + std::to_wstring(encoded.size()) +
                L" 字节文本，可能阻塞或冲击下位机缓冲区。\n\n是否继续发送？";
            if (MessageBoxW(window_, confirmText.c_str(), L"大文本串口粘贴确认",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
                AppendStatus(L"已取消大文本串口粘贴", false);
                return;
            }
        }
        auto* current = TerminalInputSession();
        if ((board || boardSmokeVisible_) && (!board || !boardSmokeVisible_ || generation != boardTerminalGeneration_ ||
            !current || current != session || current->connection != connection)) return;
        if (current && SendBytesToSession(*current, Bytes(encoded.begin(), encoded.end()), localEchoEnabled_, pasted)) {
            if (localEchoEnabled_) RecordLocalEchoWidths(current->localEchoWidths, pasted);
            ScrollTerminalToBottom();
            ClearTerminalSelection();
    if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
    else terminalViewport_.ClearSearchHighlights();
            ShowClipboardNotice(L"已提交粘贴内容");
        }
    }
}

void MainWindow::UpdateTerminalDimensions() {
    // Defer terminal reflow while native resize, sidebar dragging or animation
    // is in progress; the corresponding completion handlers update it once.
    if (!terminal_ || !terminalFont_ || rightPanelAnimating_ || leftPanelAnimating_ || rightPanelDragging_ || windowResizing_) return;
    notebook_.SetDeferLayout(false);
    const int oldColumns = terminalViewport_.Metrics().columns, oldRows = terminalViewport_.Metrics().rows;
    const bool timestamps = timestampEnabled_ && !LiveMonitorPage() && activeSession_ && !activeSession_->terminal.AlternateScreen();
    terminalViewport_.Measure(terminal_, terminalFont_, timestamps);
    for (const auto& session : sessions_) {
        const bool wrap = !LiveMonitorPage() || (powerVisible_ ? powerMonitorWrap_ : aiMonitorWrap_);
        terminalViewport_.Resize(*session, wrap,
                                 session.get() == activeSession_, oldRows);
        if (!session->terminalParser)
            session->terminalParser = CreateTerminalParser(*session);
        const auto sequence = terminalParser_.Resize(session->terminalParser,
            terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows, wrap);
        session->terminalMinimumSequence = (std::max)(session->terminalMinimumSequence, sequence);
        if (session->connection && (oldColumns != terminalViewport_.Metrics().columns || oldRows != terminalViewport_.Metrics().rows))
            session->connection->ResizeTerminal(terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows);
    }
    if (aiVisible_ || aiExecParser_) {
        terminalViewport_.Resize(aiExecTerminalState_, aiMonitorWrap_, ShowingAiExecTerminal(), oldRows);
        if (aiExecParser_) {
            const auto seq = terminalParser_.Resize(
                aiExecParser_, terminalViewport_.Metrics().columns, terminalViewport_.Metrics().rows, aiMonitorWrap_);
            aiExecMinimumSequence_ = (std::max)(aiExecMinimumSequence_, seq);
        }
    }
    InvalidateRect(terminal_, nullptr, TRUE);
}

TerminalViewport::Options MainWindow::TerminalViewportOptions() const {
    TerminalViewport::Options options{
        darkMode_, timestampEnabled_, LiveMonitorPage() || boardSmokeVisible_, measurePaint_,
        ShowingAiExecTerminal() ? -1 : (activeSession_ ? activeSession_->mode : -1),
        terminalFont_, smallFont_, &performanceMetrics_};
    options.christmas = UiIsChristmas();
    if (ShowingAiExecTerminal()) {
        const auto* activeCard = ActiveAiCard();
        options.emptyHint = (!activeCard || activeCard->execHistory.empty())
            ? L""
            : L"正在准备终端输出…";
    } else if (aiVisible_ && aiSidebarTab_ == AiSidebarTab::Terminal && !ActiveTerminalViewState()) {
        options.emptyHint = L"请在上方选择已连接的实时终端";
    }
    return options;
}

void MainWindow::PaintTerminal(HDC dc) {
    if (terminalSearchBar_.Visible()) {
        const auto* state = ActiveTerminalViewState();
        const std::uint64_t rev = state ? state->terminal.Revision() : 0;
        if (state != terminalSearchOwner_) {
            terminalViewport_.ClearSearchHighlights();
            terminalSearchMatches_.reset();
            ScheduleTerminalSearchRefresh();
        } else if (rev != terminalSearchScheduledRevision_ && !terminalSearchQuery_.empty()) {
            ScheduleTerminalSearchRefresh();
        }
    }
    terminalViewport_.Paint(dc, terminal_, ActiveTerminalViewState(), TerminalViewportOptions());
}

void MainWindow::ScheduleTerminalSearchRefresh() {
    if (!window_ || terminalSearchRefreshPending_) return;
    terminalSearchRefreshPending_ = true;
    if (SetTimer(window_, TerminalSearchRefreshTimerId, 150, nullptr) == 0) {
        terminalSearchRefreshPending_ = false;
        RefreshTerminalSearch(false);
    }
}

void MainWindow::OpenTerminalSearch() {
    if (!terminal_ || !IsWindowVisible(terminal_)) return;
    terminalSearchBar_.Theme(darkMode_, Ui::Dpi, smallFont_);
    terminalSearchQuery_ = terminalSearchBar_.Query();
    terminalSearchBar_.Open(true);
    RefreshTerminalSearch(false);
}

void MainWindow::CloseTerminalSearch(bool returnFocus) {
    if (window_) KillTimer(window_, TerminalSearchRefreshTimerId);
    terminalSearchRefreshPending_ = false;
    ++terminalSearchGeneration_;
    terminalSearchWorker_.Cancel();
    terminalSearchOwner_ = nullptr;
    terminalSearchScheduledRevision_ = 0;
    terminalSearchAppliedRevision_ = 0;
    terminalSearchScrollOnReady_ = false;
    terminalSearchMatches_.reset();
    terminalSearchIndex_ = -1;
    terminalViewport_.ClearSearchHighlights();
    terminalSearchBar_.Close(returnFocus);
    if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
}

void MainWindow::ScrollTerminalToMatch(const TerminalSearchMatch& match) {
    auto* state = ActiveTerminalViewState();
    if (!state || !terminal_) return;
    const auto& metrics = terminalViewport_.Metrics();
    const auto options = TerminalViewportOptions();
    const bool showTimestamps = options.timestamps && !options.liveMonitor && !state->terminal.AlternateScreen();
    RECT client{};
    GetClientRect(terminal_, &client);
    const RECT defaultBounds = terminalSearchBar_.DefaultCardBoundsInParent();

    TerminalSearchViewportGeometry geom;
    geom.padding = Ui::TerminalPadding;
    geom.textLeft = Ui::TerminalPadding + (showTimestamps ? Ui::TerminalTimestampWidth : 0);
    geom.textRight = std::max(geom.textLeft + std::max(1, metrics.cellWidth),
        TerminalTextRight(client, Ui::OverlayScrollLaneWidth));
    geom.cellWidth = std::max(1, metrics.cellWidth);
    geom.lineHeight = std::max(1, metrics.lineHeight);
    geom.rows = std::max(1, metrics.rows);
    geom.columns = std::max(1, metrics.columns);
    geom.lineWrap = state->terminal.LineWrapView();
    geom.maxColumns = state->terminal.MaximumDisplayColumns();
    geom.occludedLeft = static_cast<int>(defaultBounds.left);
    geom.occludedTop = static_cast<int>(defaultBounds.top);
    geom.occludedRight = static_cast<int>(defaultBounds.right);
    geom.occludedBottom = static_cast<int>(defaultBounds.bottom);

    const size_t totalLines = state->terminal.DisplayLineCount();
    const auto offsets = TerminalSearchEngine::ScrollOffsetsForMatch(
        match, totalLines,
        state->terminalScrollOffset, state->terminalHorizontalOffset, geom);
    if (offsets.first != state->terminalScrollOffset) {
        state->terminalScrollOffset = offsets.first;
        if (!state->terminalScrollOffset) state->terminalHasNewOutput = false;
    }
    if (!geom.lineWrap) {
        state->terminalHorizontalOffset = offsets.second;
    }

    RECT avoidRect{};
    if (!TerminalSearchEngine::IsMatchVisiblyClear(
            match, totalLines, state->terminalScrollOffset, state->terminalHorizontalOffset, geom) &&
        TerminalSearchEngine::MatchBoundingRect(
            match, totalLines, state->terminalScrollOffset, state->terminalHorizontalOffset, geom, avoidRect)) {
        terminalSearchBar_.SetAvoidRect(&avoidRect);
    } else {
        terminalSearchBar_.SetAvoidRect(nullptr);
    }
}

void MainWindow::RefreshTerminalSearch(bool scrollToCurrent) {
    if (window_) KillTimer(window_, TerminalSearchRefreshTimerId);
    terminalSearchRefreshPending_ = false;
    ++terminalSearchGeneration_;
    auto* state = ActiveTerminalViewState();
    terminalSearchOwner_ = state;
    terminalSearchScheduledRevision_ = state ? state->terminal.Revision() : 0;
    if (!state || terminalSearchQuery_.empty()) {
        terminalSearchWorker_.Cancel();
        terminalSearchAppliedRevision_ = 0;
        terminalSearchScrollOnReady_ = false;
        terminalSearchMatches_.reset();
        terminalSearchIndex_ = -1;
        terminalViewport_.ClearSearchHighlights();
        terminalSearchBar_.SetAvoidRect(nullptr);
        terminalSearchBar_.SetCountState(-1, 0, !terminalSearchQuery_.empty());
        if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
        return;
    }

    terminalSearchScrollOnReady_ = scrollToCurrent;
    auto snap = TerminalSearchEngine::CaptureSnapshot(
        state->terminal, state, terminalSearchGeneration_, terminalSearchQuery_);
    terminalSearchWorker_.Submit(std::move(snap));
}

void MainWindow::ApplyTerminalSearchResult() {
    auto res = terminalSearchWorker_.ConsumeResult();
    if (!res) return;
    if (!terminalSearchBar_.Visible()) return;
    auto* state = ActiveTerminalViewState();
    if (!state || res->owner != state || res->owner != terminalSearchOwner_) return;
    if (res->generation != terminalSearchGeneration_) return;
    const std::uint64_t currentRev = state->terminal.Revision();
    if (res->modelRevision != currentRev && res->modelRevision <= terminalSearchAppliedRevision_) return;

    terminalSearchMatches_ = std::move(res->matches);
    terminalSearchAppliedRevision_ = res->modelRevision;
    const size_t matchCount = terminalSearchMatches_ ? terminalSearchMatches_->size() : 0;
    if (matchCount == 0) {
        terminalSearchIndex_ = -1;
        terminalSearchBar_.SetAvoidRect(nullptr);
    } else if (terminalSearchScrollOnReady_ || terminalSearchIndex_ < 0 ||
               static_cast<size_t>(terminalSearchIndex_) >= matchCount) {
        const size_t totalLines = state->terminal.DisplayLineCount();
        const int rows = std::max(1, terminalViewport_.Metrics().rows);
        const size_t topLine = totalLines > static_cast<size_t>(rows + state->terminalScrollOffset)
            ? totalLines - static_cast<size_t>(rows + state->terminalScrollOffset)
            : 0;
        terminalSearchIndex_ = TerminalSearchEngine::InitialMatchIndex(*terminalSearchMatches_, topLine);
    }

    if (terminalSearchScrollOnReady_ && terminalSearchIndex_ >= 0 &&
        static_cast<size_t>(terminalSearchIndex_) < matchCount) {
        ScrollTerminalToMatch((*terminalSearchMatches_)[static_cast<size_t>(terminalSearchIndex_)]);
    }
    terminalSearchScrollOnReady_ = false;

    ++terminalSearchUiRevision_;
    terminalViewport_.SetSearchHighlights(
        state, terminalSearchMatches_, terminalSearchIndex_, terminalSearchUiRevision_);
    terminalSearchBar_.SetCountState(terminalSearchIndex_, matchCount, true);
    if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);

    if (res->modelRevision < currentRev && !terminalSearchQuery_.empty()) {
        ScheduleTerminalSearchRefresh();
    }
}

void MainWindow::StepTerminalSearch(int delta) {
    auto* state = ActiveTerminalViewState();
    if (!state) return;
    if (state != terminalSearchOwner_) {
        terminalViewport_.ClearSearchHighlights();
        terminalSearchMatches_.reset();
        RefreshTerminalSearch(true);
        return;
    }
    if (state->terminal.Revision() != terminalSearchScheduledRevision_) {
        ScheduleTerminalSearchRefresh();
    }
    if (!terminalSearchMatches_ || terminalSearchMatches_->empty()) return;
    const size_t matchCount = terminalSearchMatches_->size();
    terminalSearchIndex_ = TerminalSearchEngine::StepMatchIndex(
        terminalSearchIndex_, matchCount, delta);
    if (terminalSearchIndex_ >= 0 &&
        static_cast<size_t>(terminalSearchIndex_) < matchCount) {
        ScrollTerminalToMatch((*terminalSearchMatches_)[static_cast<size_t>(terminalSearchIndex_)]);
    }
    ++terminalSearchUiRevision_;
    terminalViewport_.SetSearchHighlights(
        state, terminalSearchMatches_, terminalSearchIndex_, terminalSearchUiRevision_);
    terminalSearchBar_.SetCountState(terminalSearchIndex_, matchCount, true);
    if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
}

void MainWindow::ScrollTerminal(int lines) {
    if (auto* state = ActiveTerminalViewState()) {
        terminalViewport_.Scroll(*state, lines);
        InvalidateRect(terminal_, nullptr, FALSE);
    }
}

void MainWindow::ScrollTerminalHorizontal(int columns) {
    if (auto* state = ActiveTerminalViewState()) {
        terminalViewport_.ScrollHorizontal(*state, columns);
        InvalidateRect(terminal_, nullptr, FALSE);
    }
}

void MainWindow::ScrollTerminalToBottom() {
    if (auto* state = ActiveTerminalViewState()) {
        terminalViewport_.ToBottom(*state);
        InvalidateRect(terminal_, nullptr, FALSE);
    }
}

void MainWindow::ZoomTerminalFont(int steps) {
    if (steps == 0 || !terminal_) return;
    const int nextHeight = std::max(Ui::TerminalFontMinimumHeight,
        std::min(Ui::TerminalFontMaximumHeight, terminalFontHeight_ + Ui::Scale(steps)));
    if (nextHeight == terminalFontHeight_) return;
    HFONT nextFont = CreateFontW(-nextHeight, 0, 0, 0, FW_NORMAL,
        FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    if (!nextFont) return;
    HFONT oldFont = terminalFont_;
    terminalFont_ = nextFont;
    terminalFontHeight_ = nextHeight;
    SendMessageW(terminal_, WM_SETFONT, reinterpret_cast<WPARAM>(terminalFont_), FALSE);
    UpdateTerminalDimensions();
    notebook_.Style(darkMode_, Ui::Dpi, smallFont_, terminalFont_);
    if (oldFont) DeleteObject(oldFont);
    AppendStatus(L"终端字号：" + std::to_wstring(terminalFontHeight_), false);
}

bool MainWindow::TerminalPointToCell(POINT point, size_t& line, int& column) const {
    const auto* state = ActiveTerminalViewState();
    return state && terminalViewport_.PointToCell(terminal_, *state, point, TerminalViewportOptions(), line, column);
}

void MainWindow::UpdateTerminalSelection(size_t line, int column, bool extend) {
    terminalViewport_.Select(line, column, extend);
    InvalidateRect(terminal_, nullptr, FALSE);
}

void MainWindow::ClearTerminalSelection() {
    terminalViewport_.ClearSelection();
    InvalidateRect(terminal_, nullptr, FALSE);
}

bool MainWindow::HasTerminalSelection() const {
    return ActiveTerminalViewState() != nullptr && terminalViewport_.Input().selectionActive;
}

std::wstring MainWindow::TerminalSelectionText(bool selectAll) const {
    const auto* state = ActiveTerminalViewState();
    return state ? terminalViewport_.SelectionText(*state, selectAll) : L"";
}

bool MainWindow::CopyTextToClipboard(HWND owner, const std::wstring& text, const wchar_t* notice) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void* destination = memory ? GlobalLock(memory) : nullptr;
    if (!destination) {
        if (memory) GlobalFree(memory);
        AppendStatus(L"无法分配复制所需内存；原剪贴板未改动", true);
        return false;
    }
    memcpy(destination, text.c_str(), bytes);
    GlobalUnlock(memory);
    if (!OpenClipboard(owner)) {
        GlobalFree(memory);
        AppendStatus(L"剪贴板正被其他程序使用，请重试复制", true);
        return false;
    }
    const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
    if (!copied) GlobalFree(memory);
    CloseClipboard();
    if (!copied) {
        AppendStatus(L"复制失败，请重试复制", true);
        return false;
    }
    if (notice && *notice) ShowClipboardNotice(notice);
    return true;
}

void MainWindow::CopyTerminalSelection(bool selectAll, bool inspectRegister) {
    const std::wstring text = TerminalSelectionText(selectAll);
    if (inspectRegister) terminalViewport_.ShowRegisterPreview(terminal_, text);
    CopyTextToClipboard(terminal_, text, L"已复制选中文本，右键可粘贴");
}

std::string MainWindow::EncodeTerminalText(const std::wstring &text) {
    return EncodeTerminalText(text, SelectedCodePage(), selectedMode_);
}

std::string MainWindow::EncodeTerminalText(const std::wstring& text, UINT page, int mode) {
    if (mode != 4) {
        const auto bytes = WideToMultiByte(text, page);
        if (bytes.empty() || MultiByteToWide(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                            bytes.size(), page) != text) {
            AppendStatus(L"当前终端编码无法无损表示输入字符，请调整 UTF-8/GBK/GB2312 编码", true);
            return {};
        }
        return bytes;
    }
    BOOL replacement = FALSE;
    const DWORD flags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    auto used = page == CP_UTF8 ? nullptr : &replacement;
    int size = WideCharToMultiByte(page, flags, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, used);
    if (size <= 0 || replacement) {
        AppendStatus(L"当前 CMD 代码页无法表示输入，请先用 chcp 切换代码页", true);
        return {};
    }
    std::string encoded(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(page, flags, text.data(), static_cast<int>(text.size()), encoded.data(), size, nullptr, used);
    if (replacement) {
        AppendStatus(L"当前 CMD 代码页无法表示输入，请先用 chcp 切换代码页", true);
        return {};
    }
    return encoded;
}

UINT MainWindow::SelectedCodePage() const {
    if (selectedMode_ == 4 && connection_ && connection_->InputCodePage())
        return connection_->InputCodePage();
    return selectedCodePage_ == 20936 && !IsValidCodePage(20936) ? 936 : selectedCodePage_;
}

std::wstring MainWindow::LineEnding(int index) {
    switch (index) {
    case 0: return L"\r";
    case 1: return L"\n";
    case 2: return L"\r\n";
    default: return {};
    }
}

void MainWindow::SetConnectedUi(bool connected) {
    connected = connected && (!activeSession_ || (!activeSession_->disconnecting && !activeSession_->disconnected));
    ShowWindow(disconnectButton_, !leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);
    RefreshConnectionActions();
    ShowWindow(reconnectButton_, !leftPanelCollapsed_ && !leftPanelAnimating_ ? SW_SHOW : SW_HIDE);

    EnableWindow(sftpTabButton_, connected && selectedMode_ == 0 && connection_ && connection_->IsAuthenticated() &&
                 activeSession_ && !activeSession_->username.empty() && SftpClient::IsAvailable());
    EnableWindow(xferTabButton_, TRUE);


    SetSftpBusy(sftp_.Busy());
    UpdateCommandActions();
    for (HWND button : toolbarButtons_) InvalidateRect(button, nullptr, FALSE);



    InvalidateRect(window_, nullptr, FALSE);
}

std::wstring MainWindow::ConnectionCardTitle(const SessionState& session) {
    if (!session.cardAlias.empty()) return session.cardAlias;
    const auto& port = session.serialSettings.portName;
    if (session.mode != 1 || port.empty()) return session.name;
    return SerialPortIdentityFirst(port, session.serialSettings.friendlyName);
}

std::wstring MainWindow::SessionAliasKey(const SessionState& session) {
    Json key = Json::array({"session", session.mode});
    auto append = [&](const std::wstring& value) { key.push_back(WideToMultiByte(value, CP_UTF8)); };
    switch (session.mode) {
    case 1:
        if (session.serialSettings.portName.empty()) return {};
        append(session.serialSettings.portName); // Local listener port is ephemeral, not the COM identity.
        break;
    case 0:
    case 2:
    case 3:
        if (session.host.empty() || !session.port || session.udpRaw) return {};
        append(session.host);
        key.push_back(session.port);
        if (session.mode == 0) append(session.username);
        if (session.mode == 3) {
            if (session.remoteInstance.empty() || session.remoteCom.empty()) return {};
            append(session.remoteCom);
            key.push_back(session.remoteInstance);
        }
        break;
    default: return {}; // A new CMD process has no saved identity.
    }
    const auto utf8 = key.dump();
    return MultiByteToWide(reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size(), CP_UTF8);
}

std::wstring MainWindow::AiAliasKey(const AiCardState& card) const {
    if (card.boardSmoke) return L"board";
    const auto key = card.pane ? card.pane->CardAliasIdentity() : std::wstring{};
    if (key.empty()) return {};
    for (const auto& other : aiCards_)
        if (other.get() != &card && !other->boardSmoke && other->pane && other->pane->CardAliasIdentity() == key)
            return {};
    return key;
}

std::wstring MainWindow::CardAliasKey(NavItem item) {
    if (item.kind == NavItemKind::Power) return L"power"; // The single power page, not its current instrument.
    if (item.kind != NavItemKind::Session) {
        const auto* card = FindAiCard(item.id);
        return card ? AiAliasKey(*card) : std::wstring{};
    }
    const auto* session = FindSession(item.id);
    if (!session) return {};
    const auto key = SessionAliasKey(*session);
    if (key.empty()) return {};
    for (const auto& other : sessions_)
        if (other.get() != session && SessionAliasKey(*other) == key) return {};
    return key;
}

std::wstring MainWindow::ReadCardAlias(const std::wstring& key) const {
    const auto it = cardAliases_.find(key);
    return it == cardAliases_.end() ? std::wstring{} : it->second;
}

MainWindow::CardVisualSnapshot MainWindow::BuildCardVisual(const NavItem& nav) {
    CardVisualSnapshot out;
    out.kind = nav.kind;
    out.id = nav.id;
    SessionState* session = (nav.kind == NavItemKind::Session) ? FindSession(nav.id) : nullptr;
    const bool power = nav.kind == NavItemKind::Power;
    const AiCardState* aiCard = (nav.kind == NavItemKind::AiCard || nav.kind == NavItemKind::Board)
        ? FindAiCard(nav.id) : nullptr;
    const bool ai = aiCard != nullptr;
    const bool connected = ai ? (!aiCard->boardSmoke && aiCard->pane && aiCard->pane->Connected())
                         : power ? powerPane_.HasConnection()
                         : session && !session->disconnecting && !session->disconnected &&
                               session->connection && session->connection->IsConnected();
    out.active = boardSmokeVisible_
                      ? (ai && aiCard->boardSmoke)
                      : ai ? (aiVisible_ && aiCard->id == activeAiCardId_)
                      : power ? powerVisible_
                      : !powerVisible_ && !aiVisible_ && session == activeSession_;
    out.glyph = ai                              ? ToolbarIcon::Ai
              : power                           ? ToolbarIcon::Power
              : session && session->mode == 0   ? ToolbarIcon::Ssh
              : session && session->mode == 1   ? ToolbarIcon::Serial
              : session && session->mode == 2   ? ToolbarIcon::Telnet
              : session && session->mode == 3   ? ToolbarIcon::RemoteSerial
                                                : ToolbarIcon::Cmd;
    out.title = ai      ? AiCardTitle(*aiCard)
              : power   ? (ReadCardAlias(L"power").empty() ? L"IT6332A" : ReadCardAlias(L"power"))
              : session ? ConnectionCardTitle(*session)
                        : L"暂无连接";
    std::wstring state = connected && session && session->mode == 0 && !session->connection->IsAuthenticated()
        ? L"登录中" : connected ? L"已连接" : L"已断开";
    bool aiRunning = false;
    bool aiUnreadNotice = false;
    bool aiErrorNotice = false;
    if (aiCard) {
        const bool running = aiCard->pane && aiCard->pane->TaskRunning();
        if (running) {
            aiRunning = true;
            state = L"运行中…";
        } else if (aiCard->unreadError) {
            aiErrorNotice = true;
            state = L"任务失败";
        } else if (aiCard->unreadComplete) {
            aiUnreadNotice = true;
            state = L"已完成";
        } else {
            state = aiCard->boardSmoke ? L"测试工位" : connected ? L"已连接" : L"已断开";
        }
    } else if (power) {
        const auto powerState = powerPane_.ViewState();
        const auto host = powerState.value("remoteHost", std::string());
        if (!host.empty()) {
            state = powerState.value("connected", false) ? L"远程 · " : connected ? L"正在连接 · " : L"远程已断开 · ";
            state += MultiByteToWide(reinterpret_cast<const std::uint8_t*>(host.data()), host.size(), CP_UTF8);
        } else if (!connected && powerState.value("unconfirmedPowerOff", false)) {
            state = L"断开 · 输出未确认(未知)";
        }
    }
    if (session && session->disconnecting) state = L"正在断开…";
    if (session && pendingReconnectId_ == session->id) state = L"正在重连…";
    if (session && session->udpRaw && connected)
        state = session->udpReceived ? L"已接收数据" : L"等待 UDP 数据";
    const bool sharedSerial = connected && session && session->mode == 1 && session->port;
    if (connected && session && session->mode == 1)
        state = sharedSerial ? L"WS " + std::to_wstring(session->port) + L" · 共享" : L"本地可用";
    if (session && !session->host.empty())
        state = session->host + L" · " + state;
    else if (session && session->mode == 4)
        state = L"本机 · " + state;
    if (session && session->unreadStatus) {
        const auto notice = session->lastStatusIsError ? L"新错误" : L"新状态";
        state = sharedSerial ? state + L" · " + notice : std::wstring(notice) + L" · " + state;
    }
    const bool powerWarning = power && !connected &&
        (powerPane_.ViewState().value("unconfirmedPowerOff", false) || !powerAlert_.empty());
    out.stateText = std::move(state);
    out.unreadError = (session && session->unreadStatus && session->lastStatusIsError) || powerWarning || aiErrorNotice;
    out.aiAccent = aiRunning || aiUnreadNotice;
    out.linkConnected = power ? powerPane_.ViewState().value("connected", false) : connected;
    out.loginPending = session && session->mode == 0 && connected && !session->connection->IsAuthenticated();
    return out;
}

void MainWindow::RefreshConnectionList() {
    const LRESULT top = SendMessageW(connectionList_, LB_GETTOPINDEX, 0, 0);
    const NavItem topNav = (top >= 0 && static_cast<size_t>(top) < connectionListItems_.size())
                               ? connectionListItems_[static_cast<size_t>(top)]
                               : NavItem{NavItemKind::Session, UINT64_MAX};
    std::vector<NavItem> items;
    std::vector<std::wstring> titles;
    items.reserve(sessions_.size() + (powerPageOpened_ ? 1 : 0) + aiCards_.size());
    titles.reserve(items.capacity());
    for (const auto& session : sessions_) {
        items.push_back({NavItemKind::Session, session->id});
        titles.push_back(ConnectionCardTitle(*session));
    }
    if (powerPageOpened_) {
        items.push_back({NavItemKind::Power, 0});
        auto alias = ReadCardAlias(L"power");
        titles.push_back(alias.empty() ? L"IT6332A" : std::move(alias));
    }
    for (const auto& card : aiCards_) {
        if (!card) continue;
        items.push_back({card->boardSmoke ? NavItemKind::Board : NavItemKind::AiCard, card->id});
        titles.push_back(AiCardTitle(*card));
    }
    bool same = items.size() == connectionListItems_.size() &&
                SendMessageW(connectionList_, LB_GETCOUNT, 0, 0) == static_cast<LRESULT>(items.size());
    if (same) {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind != connectionListItems_[i].kind || items[i].id != connectionListItems_[i].id) {
                same = false;
                break;
            }
            auto length = SendMessageW(connectionList_, LB_GETTEXTLEN, i, 0);
            std::vector<wchar_t> text(static_cast<size_t>(std::max<LRESULT>(length, 0)) + 1);
            SendMessageW(connectionList_, LB_GETTEXT, i, reinterpret_cast<LPARAM>(text.data()));
            if (titles[i] != text.data()) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        SendMessageW(connectionList_, WM_SETREDRAW, FALSE, 0);
        SendMessageW(connectionList_, LB_RESETCONTENT, 0, 0);
        for (const auto& title : titles) {
            SendMessageW(connectionList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
        }
        size_t topIdx = static_cast<size_t>(top >= 0 ? top : 0);
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind == topNav.kind && items[i].id == topNav.id) {
                topIdx = i;
                break;
            }
        }
        SendMessageW(connectionList_, LB_SETTOPINDEX, static_cast<WPARAM>(topIdx), 0);
        SendMessageW(connectionList_, WM_SETREDRAW, TRUE, 0);
    }
    connectionListItems_ = std::move(items);
    for (auto& card : aiCards_) {
        if (card && card->pane) card->pane->RefreshTargets();
    }
    if (boardSmokeVisible_) {
        RefreshBoardSmokeTargets();
        SyncTerminalVisibility();
    }
    size_t selectedIndex = 0;
    bool hasSelection = false;
    for (size_t i = 0; i < connectionListItems_.size(); ++i) {
        const auto& nav = connectionListItems_[i];
        if (boardSmokeVisible_) {
            const auto* card = nav.kind == NavItemKind::Board ? FindAiCard(nav.id) : nullptr;
            if (!card || !card->boardSmoke) continue;
            selectedIndex = i;
            hasSelection = true;
            break;
        }
        if (aiVisible_ && nav.kind == NavItemKind::AiCard && nav.id == activeAiCardId_) {
            selectedIndex = i;
            hasSelection = true;
            break;
        }
        if (powerVisible_ && !aiVisible_ && nav.kind == NavItemKind::Power) {
            selectedIndex = i;
            hasSelection = true;
            break;
        }
        if (!aiVisible_ && !powerVisible_ && activeSession_ && nav.kind == NavItemKind::Session && nav.id == activeSession_->id) {
            selectedIndex = i;
            hasSelection = true;
            break;
        }
    }
    std::vector<CardVisualSnapshot> visuals;
    visuals.reserve(connectionListItems_.size());
    for (const auto& nav : connectionListItems_) {
        visuals.push_back(BuildCardVisual(nav));
    }
    if (!connectionListItems_.empty()) {
        const LRESULT prevSel = SendMessageW(connectionList_, LB_GETCURSEL, 0, 0);
        const WPARAM desiredSel = boardSmokeVisible_ && !hasSelection
            ? static_cast<WPARAM>(-1)
            : static_cast<WPARAM>(selectedIndex);
        const LRESULT keepTop = SendMessageW(connectionList_, LB_GETTOPINDEX, 0, 0);
        const bool selChanged = prevSel != static_cast<LRESULT>(desiredSel);
        if (selChanged) {
            SendMessageW(connectionList_, LB_SETCURSEL, desiredSel, 0);
        }
        if (SendMessageW(connectionList_, LB_GETTOPINDEX, 0, 0) != keepTop) {
            SendMessageW(connectionList_, LB_SETTOPINDEX, keepTop, 0);
        }
        if (!same || visuals.size() != connectionListVisuals_.size()) {
            InvalidateRect(connectionList_, nullptr, TRUE);
        } else {
            auto invalidateRow = [&](LRESULT index) {
                RECT row{};
                if (index >= 0 && SendMessageW(connectionList_, LB_GETITEMRECT,
                        static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&row)) != LB_ERR) {
                    InvalidateRect(connectionList_, &row, FALSE);
                }
            };
            if (selChanged) {
                invalidateRow(prevSel);
                invalidateRow(static_cast<LRESULT>(desiredSel));
            }
            for (size_t i = 0; i < visuals.size(); ++i) {
                if (selChanged && (static_cast<LRESULT>(i) == prevSel || static_cast<LRESULT>(i) == static_cast<LRESULT>(desiredSel))) {
                    continue;
                }
                if (visuals[i] != connectionListVisuals_[i]) {
                    invalidateRow(static_cast<LRESULT>(i));
                }
            }
        }
    } else if (!same) {
        InvalidateRect(connectionList_, nullptr, TRUE);
    }
    connectionListVisuals_ = std::move(visuals);
    RefreshPowerTargets();
    RefreshConnectionActions();
}

void MainWindow::RefreshPowerTargets() {
    if (!powerMonitorTarget_ || SendMessageW(powerMonitorTarget_,CB_GETDROPPEDSTATE,0,0)) return;
    std::vector<std::string> ids;
    std::vector<std::wstring> labels;
    bool eligible = false;
    std::wstring selectedLabel;
    for (const auto &session : sessions_) {
        if (!session->connection || !session->connection->IsConnected()) continue;
        const auto id = "session-" + std::to_string(session->id);
        ids.push_back(id);
        labels.push_back(session->name);
        if (id == powerMonitorSession_) {
            selectedLabel = session->name;
            eligible = session->mode == 1 || session->mode == 3;
        }
    }
    if (ids != powerMonitorIds_ || labels != powerMonitorLabels_ || SendMessageW(powerMonitorTarget_,CB_GETCOUNT,0,0)==0) {
        powerMonitorIds_ = ids;
        powerMonitorLabels_ = labels;
        SendMessageW(powerMonitorTarget_, CB_RESETCONTENT, 0, 0);
        SendMessageW(powerMonitorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"选择实时终端…"));
        for (const auto &label : labels) SendMessageW(powerMonitorTarget_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    const auto* activeAi = ActiveAiPane();
    const std::string activeTarget = aiVisible_
        ? (aiPreviewSessionId_.empty() ? (activeAi ? activeAi->AssociatedTarget() : std::string()) : aiPreviewSessionId_)
        : powerMonitorSession_;
    const auto selected = std::find(ids.begin(), ids.end(), activeTarget);
    if (!aiVisible_ && selected == ids.end()) powerMonitorSession_.clear();
    if (aiVisible_ && selected == ids.end() && !aiPreviewSessionId_.empty()) {
        aiPreviewSessionId_.clear();
        if (auto* card = ActiveAiCard()) card->previewSessionId.clear();
    }
    SendMessageW(powerMonitorTarget_, CB_SETCURSEL, selected == ids.end() ? 0 : selected - ids.begin() + 1, 0);
    EnableWindow(powerMonitorTarget_, TRUE);
    powerPane_.SetRecoveryTarget(powerMonitorSession_, selectedLabel, eligible);
}

std::shared_ptr<PowerKeywordRun> MainWindow::CreatePowerKeywordRun(const PowerKeywordConfig &config) {
    const auto target = std::find_if(sessions_.begin(), sessions_.end(), [&](const auto &session) {
        return powerMonitorSession_ == "session-" + std::to_string(session->id);
    });
    if (target == sessions_.end() || (*target)->disconnecting || (*target)->disconnected)
        throw std::runtime_error("请先在右侧选择已连接的终端");
    const auto &session = **target;
    auto queue = std::dynamic_pointer_cast<QueuedConnection>(session.connection);
    if (!queue || !queue->IsConnected() || queue->TransferActive())
        throw std::runtime_error("关联终端已断开或正在传输文件");
    const auto bootState = session.boot->Status(GetTickCount64()).state;
    if (bootState == "prepared" || bootState == "armed" || bootState == "interrupting")
        throw std::runtime_error("请先停止关联终端的启动按键任务");

    const auto outputPage = queue->OutputCodePage() ? queue->OutputCodePage() : session.codePage;
    const auto inputPage = queue->InputCodePage() ? queue->InputCodePage() : session.codePage;
    const auto encode = [](const std::wstring &text, UINT page) {
        if (text.empty()) return std::string();
        if (page == 20936 && !IsValidCodePage(page)) page = 936;
        const auto result = WideToMultiByte(text, page);
        if (result.empty() || MultiByteToWide(reinterpret_cast<const std::uint8_t *>(result.data()), result.size(), page) != text)
            throw std::runtime_error("关联终端的编码无法表示关键字或指令");
        return result;
    };
    const auto ending = session.mode == 0 ? L"\r" : session.mode == 4 ? L"\r\n" : LineEnding(session.lineEndingIndex);
    const auto command = [&](const std::wstring &line) {
        if (line.empty()) return Bytes{};
        const auto bytes = encode(line + ending, inputPage);
        Bytes result(bytes.begin(), bytes.end());
        return session.mode == 4 ? SessionService::CmdBatch(result) : result;
    };
    std::vector<PowerKeywordRun::Rule> rules;
    for (const auto &rule : config.rules) {
        PowerKeywordRun::Rule compiled{rule, encode(rule.keyword, outputPage), encode(rule.begin, outputPage),
                                       encode(rule.end, outputPage), command(rule.onHit), command(rule.onMiss)};
        compiled.hitAction = rule.hitAction;
        compiled.missAction = rule.missAction;
        if (compiled.hitAction == PowerKeywordAction::None && !rule.onHit.empty())
            compiled.hitAction = PowerKeywordAction::RunCommands;
        if (compiled.missAction == PowerKeywordAction::None && !rule.onMiss.empty())
            compiled.missAction = PowerKeywordAction::RunCommands;
        for (const auto &entry : rule.commands) {
            if (entry.text.empty()) continue;
            PowerKeywordRun::Command encoded{command(entry.text), entry.text, entry.delayMs, entry.intervalMs};
            if (entry.trigger == PowerKeywordCommandTrigger::OnHit || entry.trigger == PowerKeywordCommandTrigger::Both)
                compiled.hitCommands.push_back(encoded);
            if (entry.trigger == PowerKeywordCommandTrigger::OnMiss || entry.trigger == PowerKeywordCommandTrigger::Both)
                compiled.missCommands.push_back(std::move(encoded));
        }
        rules.push_back(std::move(compiled));
    }

    const std::weak_ptr<QueuedConnection> bound = queue;
    auto connected = [bound, inputPage, outputPage] {
        const auto link = bound.lock();
        return link && link->IsConnected() && !link->TransferActive() &&
            (!link->InputCodePage() || link->InputCodePage() == inputPage) &&
            (!link->OutputCodePage() || link->OutputCodePage() == outputPage);
    };
    auto send = [bound, inputPage](const Bytes &bytes, const std::function<bool()> &allowed,
                        PowerKeywordRun::Completion complete, std::wstring &error) {
        const auto link = bound.lock();
        if (!link) { error = L"关联终端已断开"; return false; }
        if (const auto page = link->InputCodePage(); page && page != inputPage) {
            error = L"关联终端编码已变更";
            return false;
        }
        return link->SendObserved(bytes, error, {}, [allowed] { return PowerService::ConnectionAvailable() && allowed(); },
            [complete = std::move(complete)](QueuedConnection::WriteResult result, const std::wstring &detail) {
                using Write = QueuedConnection::WriteResult;
                using Delivery = PowerKeywordRun::Delivery;
                complete(result == Write::Written ? Delivery::Written :
                         result == Write::NotWritten ? Delivery::NotWritten : Delivery::Unknown, detail);
            });
    };
    return std::make_shared<PowerKeywordRun>(session.id, session.name, encode(config.ready, outputPage),
        std::move(rules), std::move(send), std::move(connected),
        [this](const std::wstring &event) { powerService_.LogKeywordEvent(event); });
}

void MainWindow::SyncPowerTerminal() {
    if (!powerVisible_) return;
    SetWindowTextW(aiTerminalHeader_, L"实时终端");
    for (size_t i = 0; i < sessions_.size(); ++i)
        if (powerMonitorSession_ == "session-" + std::to_string(sessions_[i]->id)) {
            if (activeSession_ != sessions_[i].get()) SwitchSession(i, SessionFocus::PowerPreview);
            else SyncTerminalVisibility();
            RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
            return;
        }
    ShowWindow(terminal_, SW_HIDE);
    SyncTerminalVisibility();
    RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
}

void MainWindow::SyncTerminalVisibility() {
    const auto* boardInput = boardSmokeVisible_ ? TerminalInputSession() : nullptr;
    const auto boardInputId = boardInput ? boardInput->id : 0;
    const auto boardConnection = boardInput ? boardInput->connection : nullptr;
    if (boardTerminalInputId_ != boardInputId || boardTerminalConnection_.lock() != boardConnection) {
        boardTerminalInputId_ = boardInputId;
        boardTerminalConnection_ = boardConnection;
        ++boardTerminalGeneration_;
        pendingHighSurrogate_ = 0;
        terminalViewport_.ClearSelection();
        if (boardSmokeVisible_) {
            terminalViewport_.InvalidateRenderFrames();
            if (terminalSearchBar_.Visible()) CloseTerminalSearch(false);
            InvalidateRect(terminal_, nullptr, FALSE);
        }
    }
    const bool collapsedMonitor = LiveMonitorPage() && SidebarCollapsed();
    const bool aiExecVis = aiVisible_ && !collapsedMonitor && ShowingAiExecTerminal();
    if (aiExecParser_) {
        const bool wasVis = TerminalParseScheduler::IsVisible(aiExecParser_);
        TerminalParseScheduler::SetVisible(aiExecParser_, aiExecVis);
        if (!wasVis && aiExecVis) {
            TerminalModel latest(80, 24);
            std::uint64_t seq = 0;
            if (TerminalParseScheduler::CopySnapshot(aiExecParser_, latest, seq) &&
                seq >= aiExecMinimumSequence_ && seq > aiExecSnapshotSequence_) {
                aiExecTerminalState_.terminal = std::move(latest);
                aiExecSnapshotSequence_ = seq;
                if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
            }
        }
    }
    const SessionState* visibleSession = boardSmokeVisible_
        ? boardInput
        : (!aiExecVis && !collapsedMonitor ? activeSession_ : nullptr);
    for (const auto& s : sessions_) {
        if (!s || !s->terminalParser) continue;
        const bool isVis = (s.get() == visibleSession);
        const bool wasVis = TerminalParseScheduler::IsVisible(s->terminalParser);
        TerminalParseScheduler::SetVisible(s->terminalParser, isVis);
        if (!wasVis && isVis) {
            TerminalModel latest(80, 24);
            std::uint64_t seq = 0;
            if (!s->pendingScreenClears && TerminalParseScheduler::CopySnapshot(s->terminalParser, latest, seq) &&
                seq >= s->terminalMinimumSequence && seq > s->terminalSnapshotSequence) {
                s->terminal = std::move(latest);
                s->terminalSnapshotSequence = seq;
                if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
            }
        }
    }
}

bool MainWindow::SidebarCollapsed() const {
    return (powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) || rightPanelAutoCollapsed_ || rightPanelAnimating_;
}
int MainWindow::SidebarWidth() const {
    if (!LiveMonitorPage())
        return rightPanelWidth_;
    RECT client{};
    GetClientRect(window_, &client);
    const int left = LeftWidth();
    return std::max(Ui::MinRightWidth,
                    MulDiv(std::max(1, static_cast<int>(client.right) - left - Ui::Gap * 3), powerVisible_ ? powerMonitorRatio_ : aiMonitorRatio_, 1000) +
                        Ui::Gap);
}
bool MainWindow::HasRunningAiExec() const {
    const auto* card = ActiveAiCard();
    return card && std::any_of(card->execHistory.begin(), card->execHistory.end(),
                               [](const auto& entry) { return entry.running; });
}

void MainWindow::SyncAiTargetBinding() {
    auto* card = ActiveAiCard();
    if (!card || !card->pane) return;
    if (!card->pane->TaskRunning()) {
        const std::string target = card->pane->AssociatedTarget();
        const bool changed = (card->previewSessionId != target);
        card->previewSessionId = target;
        aiPreviewSessionId_ = target;
        if (!target.empty() && !HasRunningAiExec() &&
            (changed || (card->execHistory.empty() && card->sidebarTab == AiSidebarTab::Compile))) {
            card->sidebarTab = AiSidebarTab::Terminal;
            aiSidebarTab_ = AiSidebarTab::Terminal;
        }
    } else if (card->previewSessionId.empty() && !card->pane->AssociatedTarget().empty()) {
        card->previewSessionId = card->pane->AssociatedTarget();
        aiPreviewSessionId_ = card->previewSessionId;
    }
}

void MainWindow::SyncAiTerminal() {
    if (!aiVisible_) return;
    SetWindowTextW(aiTerminalHeader_, L"实时终端");
    SyncAiTargetBinding();
    RefreshPowerTargets();
    for (HWND btn : {aiCompileTabButton_, aiTerminalTabButton_, aiChangesTabButton_}) {
        if (btn) InvalidateRect(btn, nullptr, FALSE);
    }
    if (aiSidebarTab_ != AiSidebarTab::Terminal) {
        SyncTerminalVisibility();
        RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
        return;
    }
    for (size_t i = 0; i < sessions_.size(); ++i)
        if (aiPreviewSessionId_ == "session-" + std::to_string(sessions_[i]->id)) {
            if (activeSession_ != sessions_[i].get()) SwitchSession(i, SessionFocus::AiPreview);
            SyncTerminalVisibility();
            RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
            return;
        }
    SyncTerminalVisibility();
    RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
    if (terminal_) InvalidateRect(terminal_, nullptr, FALSE);
}

std::wstring MainWindow::BootProfileKey(const SessionState& session) const {
    // Exact identity, hex-encoded for INI keys (not a lossy/small hash).
    const auto identity=Json{{"mode",session.mode},{"name",WideToMultiByte(session.name,CP_UTF8)},
        {"host",WideToMultiByte(session.host,CP_UTF8)},{"port",session.port},
        {"com",WideToMultiByte(session.remoteCom,CP_UTF8)}}.dump();
    const wchar_t digits[]=L"0123456789abcdef";std::wstring key;
    for(unsigned char c:identity) {key+=digits[c>>4];key+=digits[c&15];}
    return key;
}

std::wstring MainWindow::ReadManualLogPath(const std::wstring& settings) {
    wchar_t buffer[32768]{};
    const DWORD size = GetPrivateProfileStringW(L"Logs", L"LastManualSavePath", L"", buffer,
        static_cast<DWORD>(std::size(buffer)), settings.c_str());
    if (!size || size >= std::size(buffer) - 1) return {};
    const auto entry = Json::parse(WideToMultiByte(buffer, CP_UTF8), nullptr, false);
    if (!entry.is_array() || entry.size() != 1 || !entry[0].is_string()) return {};
    const auto& value = entry[0].get_ref<const std::string&>();
    if (value.find('\0') != std::string::npos) return {};
    const auto path = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(value.data()), value.size(), CP_UTF8);
    return std::filesystem::path(path).is_absolute() && !LocalFileNameOf(path).empty() ? path : std::wstring{};
}

bool MainWindow::LoadUiState() {
    if (uiSettingsPath_.empty()) {
        std::wstring directory = DirectoryOf(DefaultCommandsPath());
        if (directory.empty()) {
            wchar_t modulePath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
            directory = DirectoryOf(modulePath);
        }
        uiSettingsPath_ = JoinLocalPath(directory, L"settings.ini");
    }
    const std::wstring &path = uiSettingsPath_;
    const auto savedTheme = GetPrivateProfileIntW(L"Theme", L"Mode", 3, path.c_str());
    const bool useChristmasDefaults = savedTheme > static_cast<UINT>(UiThemeMode::Christmas);
    SetThemeMode(useChristmasDefaults ? UiThemeMode::Christmas : static_cast<UiThemeMode>(savedTheme));
    wchar_t aliases[32768]{};
    const auto aliasLength = GetPrivateProfileStringW(L"ConnectionCards", L"Aliases", L"{}", aliases,
        static_cast<DWORD>(std::size(aliases)), path.c_str());
    cardAliases_.clear();
    if (aliasLength < std::size(aliases) - 1) {
        const auto entries = Json::parse(WideToMultiByte(aliases, CP_UTF8), nullptr, false);
        const auto wide = [](const std::string& s) {
            return MultiByteToWide(reinterpret_cast<const std::uint8_t*>(s.data()), s.size(), CP_UTF8);
        };
        if (entries.is_object()) for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (!it.value().is_string()) continue;
            const auto value = wide(it.value().get_ref<const std::string&>());
            if (!value.empty() && value.size() <= 64 && value.find_first_of(L"\r\n\x001a") == std::wstring::npos)
                cardAliases_.emplace(wide(it.key()), value);
        }
    }
    lastManualLogPath_ = ReadManualLogPath(path);
    serialF2CustomEnabled_ = GetPrivateProfileIntW(L"Shortcuts", L"SerialF2Custom", 1, path.c_str()) != 0;
    shortcutBindings_ = shortcuts::Read(path.c_str());
    localEchoEnabled_ = GetPrivateProfileIntW(L"Terminal", L"LocalEcho", localEchoEnabled_, path.c_str()) != 0;
    timestampEnabled_ = GetPrivateProfileIntW(L"Terminal", L"Timestamp", timestampEnabled_, path.c_str()) != 0;
    petSettings_.character = static_cast<pet::Character>(GetPrivateProfileIntW(L"Pet", L"Character", 0, path.c_str()));
    petSettings_.enabled = GetPrivateProfileIntW(L"Pet", L"Enabled", 1, path.c_str()) != 0;
    petSettings_.follow = GetPrivateProfileIntW(L"Pet", L"Follow", 1, path.c_str()) != 0;
    petSettings_.opening = GetPrivateProfileIntW(L"Pet", L"Opening", 1, path.c_str()) != 0;
    petSettings_.desktop = GetPrivateProfileIntW(L"Pet", L"Desktop", 1, path.c_str()) != 0;
    petSettings_.topmost = GetPrivateProfileIntW(L"Pet", L"Topmost", 1, path.c_str()) != 0;
    petSettings_.desktopX = static_cast<int>(GetPrivateProfileIntW(L"Pet", L"DesktopX", -2147483647, path.c_str()));
    petSettings_.desktopY = static_cast<int>(GetPrivateProfileIntW(L"Pet", L"DesktopY", -2147483647, path.c_str()));
    const bool petMigrated = GetPrivateProfileIntW(L"Pet",L"LargeDefaultV216",0,path.c_str()) != 0;
    petSettings_.size = petMigrated ? static_cast<int>(GetPrivateProfileIntW(L"Pet",L"Size",144,path.c_str())) : 144;
    petSettings_.roaming = GetPrivateProfileIntW(L"Pet",L"Roaming",0,path.c_str()) != 0;
    petSettings_.x = static_cast<int>(GetPrivateProfileIntW(L"Pet", L"X", 500, path.c_str()));
    petSettings_.y = static_cast<int>(GetPrivateProfileIntW(L"Pet", L"Y", 500, path.c_str()));
    if (useChristmasDefaults) {
        petSettings_.character = pet::Character::RedScarfCat;
        petSettings_.enabled = true;
        petSettings_.opening = true;
        petSettings_.desktop = true;
    }
    petSettings_.Normalize();
    const bool logical = GetPrivateProfileIntW(L"Layout", L"LayoutVersion", 0, path.c_str()) >= 2;
    const int savedDpi = std::clamp(static_cast<int>(GetPrivateProfileIntW(
        L"Layout", L"SavedDpi", Ui::Dpi, path.c_str())), 48, 768);
    auto width = [&](const wchar_t *key, const wchar_t *logicalKey, int fallback, int minimum, int maximum) {
        int value = static_cast<int>(GetPrivateProfileIntW(L"Layout", logical ? logicalKey : key, 0, path.c_str()));
        if (!value) value = fallback;
        else if (!logical) value = MulDiv(value, 96, savedDpi);
        return Ui::Scale(std::clamp(value, minimum, maximum));
    };
    rightPanelWidth_ = width(L"RightPanelWidth", L"RightPanelWidth96", 360, 338, 650);
    sftpNameWidth_ = width(L"SftpNameWidth", L"SftpNameWidth96", 180, 80, 600);
    aiMonitorWidth_ = width(L"AiMonitorWidth", L"AiMonitorWidth96", 360, 260, 650);
    // New ratio key migrates the old narrow/collapsed monitor default once.
    aiMonitorRatio_ =
        std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Layout", L"AiMonitorRatio", 500, path.c_str())), 200, 800);
    aiMonitorCollapsed_ = GetPrivateProfileIntW(L"Layout", L"AiMonitorRatio", 0, path.c_str()) &&
                          GetPrivateProfileIntW(L"Layout", L"AiMonitorCollapsed", 0, path.c_str());
    aiMonitorWrap_ = GetPrivateProfileIntW(L"Layout", L"AiMonitorWrap", 0, path.c_str()) != 0;
    powerMonitorRatio_ = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Layout", L"PowerMonitorRatio", 500, path.c_str())), 200, 800);
    powerMonitorCollapsed_ = GetPrivateProfileIntW(L"Layout", L"PowerMonitorCollapsed", 0, path.c_str()) != 0;
    powerMonitorWrap_ = GetPrivateProfileIntW(L"Layout", L"PowerMonitorWrap", 0, path.c_str()) != 0;
    wchar_t history[65536]{};
    GetPrivateProfileStringW(L"SSH",L"History",L"[]",history,static_cast<DWORD>(std::size(history)),path.c_str());
    try {sshHistory_=NormalizeSshHistory(Json::parse(WideToMultiByte(history,CP_UTF8)));}catch(...){sshHistory_=Json::array();}
    remoteSerialHistory_.clear();
    for (int i = 0; i < 5; ++i) {
        wchar_t ip[64]{};
        const auto key = L"Recent" + std::to_wstring(i);
        GetPrivateProfileStringW(L"RemoteSerial", key.c_str(), L"", ip, static_cast<DWORD>(std::size(ip)), path.c_str());
        IN_ADDR ipv4{}; IN6_ADDR ipv6{};
        if (InetPtonW(AF_INET, ip, &ipv4) == 1 || InetPtonW(AF_INET6, ip, &ipv6) == 1)
            remoteSerialHistory_.emplace_back(ip);
    }
    wchar_t profiles[65536]{};
    GetPrivateProfileSectionW(L"BootPresets",profiles,static_cast<DWORD>(std::size(profiles)),path.c_str());
    for(const wchar_t* row=profiles;*row;row+=wcslen(row)+1) {
        const std::wstring entry(row);const auto split=entry.find(L'=');
        if(split==std::wstring::npos || split==0) continue;
        const auto key=entry.substr(0,split), value=entry.substr(split+1);
        const auto separator=value.find(L'|');const auto preset=value.substr(0,separator);
        const auto interval=separator==std::wstring::npos?L"300":value.substr(separator+1);
        if(std::all_of(key.begin(),key.end(),[](wchar_t c){return (c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f');}) &&
           (preset==L"uboot_space" || preset==L"uboot_stop" || preset==L"phytium_uefi_f2") && (interval==L"300" || interval==L"500"))
            bootPresets_[key]={preset==L"uboot_space"?"uboot_stop":WideToMultiByte(preset,CP_UTF8),preset!=L"phytium_uefi_f2"?500u:interval==L"500"?500u:300u};
    }
    leftPanelWidth_=Ui::Scale(std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Layout",L"LeftPanelWidth96",190,path.c_str())),190,Ui::MaxResizableLeftWidth96));
    leftPanelCollapsed_ = GetPrivateProfileIntW(L"Layout", L"LeftPanelCollapsed", 0, path.c_str()) != 0;
    rightPanelCollapsed_ = GetPrivateProfileIntW(
        L"Layout", L"RightPanelCollapsed", 0, path.c_str()) != 0;
    mcpEnabled_ = GetPrivateProfileIntW(L"Mcp", L"Enabled", 1, path.c_str()) != 0;
    mcpPort_ = static_cast<uint16_t>(GetPrivateProfileIntW(L"Mcp", L"Port", 7080, path.c_str()));
    wchar_t mcpBindBuf[64]{}, mcpTokenBuf[512]{};
    GetPrivateProfileStringW(L"Mcp", L"BindIp", L"0.0.0.0", mcpBindBuf, 64, path.c_str());
    mcpBindIp_ = WideToMultiByte(mcpBindBuf, CP_UTF8);
    GetPrivateProfileStringW(L"Mcp", L"AuthToken", L"", mcpTokenBuf, 512, path.c_str());
    mcpAuthToken_ = WideToMultiByte(mcpTokenBuf, CP_UTF8);
    OperationAuditLogger::Instance().SetAutoDeleteOnExit(
        GetPrivateProfileIntW(L"Audit", L"AutoDeleteOnExit", 0, path.c_str()) != 0);
    return useChristmasDefaults;
}

void MainWindow::SaveUiState() {
    // LoadUiState normally resolves this once at startup. The fallback supports
    // native fixtures that construct controls without sending WM_CREATE.
    if (uiSettingsPath_.empty()) {
        std::wstring directory = DirectoryOf(DefaultCommandsPath());
        if (directory.empty()) {
            wchar_t modulePath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
            directory = DirectoryOf(modulePath);
        }
        uiSettingsPath_ = JoinLocalPath(directory, L"settings.ini");
    }
    UiSettingsWriter::Snapshot snapshot;
    snapshot.path = uiSettingsPath_;
    Json aliases = Json::object();
    for (const auto& [key, alias] : cardAliases_)
        aliases[WideToMultiByte(key, CP_UTF8)] = WideToMultiByte(alias, CP_UTF8);
    const auto aliasJson = aliases.dump(-1, ' ', true, Json::error_handler_t::replace);
    snapshot.entries.push_back({L"ConnectionCards", L"Aliases",
        MultiByteToWide(reinterpret_cast<const std::uint8_t*>(aliasJson.data()), aliasJson.size(), CP_UTF8)});
    if (!lastManualLogPath_.empty()) snapshot.entries.push_back(ManualLogPathEntry(lastManualLogPath_));
    auto add = [&](const wchar_t *section, const wchar_t *key, int value) {
        snapshot.entries.push_back({section, key, std::to_wstring(value)});
    };
    add(L"Pet", L"Character", static_cast<int>(petSettings_.character));
    add(L"Pet", L"Enabled", petSettings_.enabled); add(L"Pet", L"Follow", petSettings_.follow);
    add(L"Pet",L"LargeDefaultV216",1); add(L"Pet",L"Roaming",petSettings_.roaming);
    add(L"Pet", L"Opening", petSettings_.opening); add(L"Pet", L"Size", petSettings_.size);
    add(L"Pet", L"Desktop", petSettings_.desktop); add(L"Pet", L"Topmost", petSettings_.topmost);
    add(L"Pet", L"DesktopX", petSettings_.desktopX); add(L"Pet", L"DesktopY", petSettings_.desktopY);
    add(L"Pet", L"X", petSettings_.x); add(L"Pet", L"Y", petSettings_.y);
    add(L"Layout", L"RightPanelWidth96", MulDiv(rightPanelWidth_, 96, Ui::Dpi));
    add(L"Layout", L"SftpNameWidth96", MulDiv(sftpNameWidth_, 96, Ui::Dpi));
    add(L"Layout", L"AiMonitorWidth96", MulDiv(aiMonitorWidth_, 96, Ui::Dpi));
    add(L"Layout", L"SavedDpi", Ui::Dpi); add(L"Layout", L"LayoutVersion", 2);
    add(L"Layout", L"AiMonitorRatio", aiMonitorRatio_); add(L"Layout", L"AiMonitorWrap", aiMonitorWrap_);
    add(L"Layout", L"PowerMonitorRatio", powerMonitorRatio_);
    add(L"Layout", L"PowerMonitorCollapsed", powerMonitorCollapsed_);
    add(L"Layout", L"PowerMonitorWrap", powerMonitorWrap_);
    add(L"Layout", L"AiMonitorWidth", aiMonitorWidth_); add(L"Layout", L"AiMonitorCollapsed", aiMonitorCollapsed_);
    add(L"Layout", L"SftpNameWidth", sftpNameWidth_); add(L"Layout", L"RightPanelWidth", rightPanelWidth_);
    add(L"Layout", L"RightPanelCollapsed", rightPanelCollapsed_);
    add(L"Layout", L"LeftPanelCollapsed", leftPanelCollapsed_);
    add(L"Layout",L"LeftPanelWidth96",MulDiv(leftPanelWidth_,96,Ui::Dpi));
    const auto history=sshHistory_.dump();
    snapshot.entries.push_back({L"SSH",L"History",MultiByteToWide(reinterpret_cast<const uint8_t*>(history.data()),history.size(),CP_UTF8)});
    for (size_t i = 0; i < 5; ++i)
        snapshot.entries.push_back({L"RemoteSerial", L"Recent" + std::to_wstring(i),
            i < remoteSerialHistory_.size() ? remoteSerialHistory_[i] : std::wstring{}});
    add(L"Commands", L"DoubleClickRun", notebook_.DoubleClick());
    add(L"Commands", L"IntervalMs", notebook_.Interval());
    add(L"Shortcuts", L"SerialF2Custom", serialF2CustomEnabled_ ? 1 : 0);
    for (size_t i = 0; i < shortcuts::Count; ++i)
        add(L"Shortcuts", shortcuts::IniKeys[i], shortcutBindings_[i]);
    add(L"Terminal", L"LocalEcho", localEchoEnabled_);
    add(L"Terminal", L"Timestamp", timestampEnabled_);
    add(L"Mcp", L"Enabled", mcpEnabled_ ? 1 : 0);
    add(L"Mcp", L"Port", mcpPort_);
    add(L"Audit", L"AutoDeleteOnExit", OperationAuditLogger::Instance().AutoDeleteOnExit() ? 1 : 0);
    snapshot.entries.push_back({L"Mcp", L"BindIp", MultiByteToWide(reinterpret_cast<const uint8_t*>(mcpBindIp_.data()), mcpBindIp_.size(), CP_UTF8)});
    if (!mcpAuthToken_.empty())
        snapshot.entries.push_back({L"Mcp", L"AuthToken", MultiByteToWide(reinterpret_cast<const uint8_t*>(mcpAuthToken_.data()), mcpAuthToken_.size(), CP_UTF8)});
    if (tftpServer_) {
        add(L"Tftp", L"Enabled", tftpServer_->IsListening() ? 1 : 0);
        add(L"Tftp", L"Port", 69);
        add(L"Tftp", L"BindIpExplicit", tftpPane_.IsBindIpExplicit() ? 1 : 0);
        const std::string fallbackIpUtf8 = tftpServer_->DefaultIp();
        const auto fallbackIp = MultiByteToWide(reinterpret_cast<const uint8_t*>(fallbackIpUtf8.data()),
                                                fallbackIpUtf8.size(), CP_UTF8);
        const auto bindIp = tftpPane_.Handle()
            ? tftpPane_.SelectedBindIp()
            : MultiByteToWide(reinterpret_cast<const uint8_t*>(tftpServer_->BindIp().data()),
                              tftpServer_->BindIp().size(), CP_UTF8);
        snapshot.entries.push_back({L"Tftp", L"BindIp", bindIp.empty() ? fallbackIp : bindIp});
        auto published = tftpServer_->ListPublished();
        int localCount = 0;
        for (const auto& item : published) {
            auto info = item.source->Info();
            if (info.type == "local" && !info.displayPath.empty()) {
                std::wstring key = L"LocalItem_" + std::to_wstring(localCount++);
                std::wstring val = MultiByteToWide(reinterpret_cast<const uint8_t*>(item.tftpName.data()), item.tftpName.size(), CP_UTF8) + L"|" + info.displayPath;
                snapshot.entries.push_back({L"Tftp", key, val});
            }
        }
        add(L"Tftp", L"LocalCount", localCount);
        snapshot.entries.push_back({L"Tftp", L"LocalRootDir", tftpPane_.LocalDirectory()});
    }
    for(const auto& preset:bootPresets_) {
        const auto value=preset.second.first+"|"+std::to_string(preset.second.second);
        snapshot.entries.push_back({L"BootPresets",preset.first,MultiByteToWide(reinterpret_cast<const uint8_t*>(value.data()),value.size(),CP_UTF8)});
    }
    // Save the new mode after the pet preferences it also marks as migrated.
    add(L"Theme", L"Mode", static_cast<int>(UiCurrentTheme));
    uiSettingsWriter_.Submit(std::move(snapshot));
    SetTimer(window_,SettingsWriteTimerId,250,nullptr);
}

void MainWindow::LoadTftpState() {
    if (!tftpServer_ || uiSettingsPath_.empty()) return;
    const std::wstring& path = uiSettingsPath_;
    bool tftpEnabled = GetPrivateProfileIntW(L"Tftp", L"Enabled", 0, path.c_str()) != 0;
    wchar_t bindIpBuf[64]{};
    GetPrivateProfileStringW(L"Tftp", L"BindIp", L"", bindIpBuf, 64, path.c_str());
    bool bindIpExplicit = GetPrivateProfileIntW(L"Tftp", L"BindIpExplicit", 0, path.c_str()) != 0;
    std::string bindIp = WideToMultiByte(bindIpBuf, CP_UTF8);
    int localCount = GetPrivateProfileIntW(L"Tftp", L"LocalCount", 0, path.c_str());
    for (int i = 0; i < localCount; ++i) {
        std::wstring key = L"LocalItem_" + std::to_wstring(i);
        wchar_t itemBuf[1024]{};
        GetPrivateProfileStringW(L"Tftp", key.c_str(), L"", itemBuf, 1024, path.c_str());
        std::wstring row(itemBuf);
        auto sep = row.find(L'|');
        if (sep != std::wstring::npos && sep > 0) {
            std::string tftpName = WideToMultiByte(row.substr(0, sep), CP_UTF8);
            std::wstring localPath = row.substr(sep + 1);
            std::wstring err;
            tftpServer_->PublishLocal(tftpName, localPath, true, err);
        }
    }
    wchar_t localRootBuf[2048]{};
    GetPrivateProfileStringW(L"Tftp", L"LocalRootDir", L"", localRootBuf, 2048, path.c_str());
    if (tftpPane_.Handle()) {
        tftpPane_.ConfigureBindIp(bindIpBuf, bindIpExplicit);
        tftpPane_.ConfigureDirectory(localRootBuf);
    } else if (localRootBuf[0] != L'\0') {
        std::wstring err;
        tftpServer_->SetLocalRoot(localRootBuf, err);
    }
    if (tftpEnabled) {
        std::string effectiveBindIp;
        if (tftpPane_.Handle()) {
            effectiveBindIp = WideToMultiByte(tftpPane_.SelectedBindIp(), CP_UTF8);
        } else if (bindIpExplicit && !bindIp.empty()) {
            effectiveBindIp = bindIp;
        } else {
            effectiveBindIp = tftpServer_->DefaultIp();
        }
        std::wstring err;
        tftpServer_->Start(effectiveBindIp, 69, err);
    }
    if (tftpPane_.Handle()) tftpPane_.Refresh();
}

int MainWindow::LeftWidth() const {
    if(leftPanelAnimatedWidth_>=0)return leftPanelAnimatedWidth_;
    if(leftPanelCollapsed_)return Ui::CollapsedRightWidth+Ui::Gap;
    return ExpandedLeftWidth();
}
int MainWindow::ExpandedLeftWidth() const {
    RECT r{};if(window_)GetClientRect(window_,&r);
    const int available=r.right-(LiveMonitorPage()?Ui::MinRightWidth:Ui::MinCenterWidth)-Ui::MinRightWidth-Ui::Gap*3;
    return std::clamp(leftPanelWidth_,Ui::MinLeftWidth,std::max(Ui::MinLeftWidth,std::min(Ui::Scale(Ui::MaxResizableLeftWidth96),available)));
}
void MainWindow::SetLeftPanelCollapsed(bool collapsed) {
    if(collapsed==leftPanelCollapsed_ && !leftPanelAnimating_) return;
    leftPanelAnimationFrom_=LeftWidth();
    leftPanelCollapsed_=collapsed;
    leftPanelAnimationTo_=collapsed?Ui::CollapsedRightWidth+Ui::Gap:ExpandedLeftWidth();
    leftPanelAnimatedWidth_=leftPanelAnimationFrom_;
    leftPanelAnimationAt_=GetTickCount64();
    leftPanelAnimating_=leftPanelAnimationFrom_!=leftPanelAnimationTo_;
    SetWindowTextW(connectionHeader_,collapsed?L"展开连接栏":L"收起连接栏");
    SaveUiState();
    if(leftPanelAnimating_ && SetTimer(window_,LeftAnimationTimerId,16,nullptr)) {
        BeginFrozenSplitterDrag(true);
        return;
    }
    leftPanelAnimating_=false;leftPanelAnimatedWidth_=-1;
    RECT r{};GetClientRect(window_,&r);LayoutControls(r.right,r.bottom);InvalidateRect(window_,nullptr,FALSE);
}

void MainWindow::SetRightPanelCollapsed(bool collapsed) {
    if (((powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) == collapsed && !rightPanelAnimating_)) return;
    RECT client{}; GetClientRect(window_, &client);
    const auto before =
        GetMainLayoutMetrics(client.right, client.bottom, SidebarWidth(),
                             (powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) || rightPanelAutoCollapsed_,
                             rightPanelAnimatedWidth_, LiveMonitorPage(), LeftWidth());
    (powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) = collapsed;
    const auto after = GetMainLayoutMetrics(
        client.right, client.bottom, SidebarWidth(),
        (powerVisible_ ? powerMonitorCollapsed_ : aiVisible_ ? aiMonitorCollapsed_ : rightPanelCollapsed_) || rightPanelAutoCollapsed_, -1, LiveMonitorPage(), LeftWidth());
    SetWindowTextW(rightPanelToggleButton_, collapsed ? L"展开侧栏" : L"折叠侧栏");
    rightPanelAnimationFrom_=before.rightWidth; rightPanelAnimationTo_=after.rightWidth;
    rightPanelAnimatedWidth_=before.rightWidth; rightPanelAnimationAt_=GetTickCount64();
    rightPanelAnimating_=before.rightWidth!=after.rightWidth;
    SaveUiState();
    if(rightPanelAnimating_ && SetTimer(window_,SideAnimationTimerId,16,nullptr)) {
        BeginFrozenSplitterDrag(true);
        return;
    }
    KillTimer(window_, SideAnimationTimerId);
    rightPanelAnimating_=false;rightPanelAnimatedWidth_=-1;
    SyncTerminalVisibility();
    LayoutControls(client.right,client.bottom);
    InvalidateRect(window_,nullptr,FALSE);
}

XferPane::Target MainWindow::XferTarget() {
    XferPane::Target target;
    if(closing_) {target.unavailable=L"程序正在退出";return target;}
    if(!activeSession_||(activeSession_->mode!=1&&activeSession_->mode!=3)) {
        target.unavailable=L"Xfer 仅用于本地串口或远程串口";return target;
    }
    target.id=activeSession_->id;target.name=activeSession_->name;
    target.connection=std::dynamic_pointer_cast<QueuedConnection>(activeSession_->connection);
    if(!target.connection||!target.connection->IsConnected()||(activeSession_&&(activeSession_->disconnecting||activeSession_->disconnected)))target.unavailable=L"请先连接串口";
    else if(!target.connection->SupportsTransfer())target.unavailable=L"远端版本不支持 Xfer，请先升级远端 SerialCtl";
    else if(powerPane_.KeywordListening(target.id))target.unavailable=L"该串口正在运行电源关键字测试";
    else {
        const auto boot=activeSession_->boot->Status(GetTickCount64());
        if(boot.state=="prepared"||boot.state=="armed"||boot.state=="interrupting")
            target.unavailable=L"启动打断任务正在使用该串口，请先停止或等待进入目标界面";
        else if(macro_.Running())target.unavailable=L"请先完成或停止命令发送任务";
        else if(std::any_of(aiCards_.begin(), aiCards_.end(), [&](const auto& c) {
            return c && c->pane && c->pane->TaskRunning() &&
                   c->pane->AssociatedTarget() == "session-" + std::to_string(target.id);
        }))
            target.unavailable=L"AI 正在使用该串口，请先完成或停止当前 AI 任务";
    }
    return target;
}
void MainWindow::ShowXferPanel() {
    ShowTftpPanel(true);
}

void MainWindow::ShowSftpPanel(bool show,bool preserveXfer) {
    if (show && (!connection_ || selectedMode_ != 0 || !SftpClient::IsAvailable())) show = false;
    const bool targetXfer = (!preserveXfer || show) ? false : xferPanelVisible_;
    const bool targetTftp = (!preserveXfer || show) ? false : tftpPanelVisible_;
    if (sftpPanelVisible_ == show && xferPanelVisible_ == targetXfer && tftpPanelVisible_ == targetTftp) {
        if (!restoringSidebarTab_ && activeSession_ && !boardSmokeVisible_ && !aiVisible_ && !powerVisible_) {
            if (show) activeSession_->sidebarTab = SessionSidebarTab::Sftp;
            else if (!preserveXfer || !xferPanelVisible_) activeSession_->sidebarTab = SessionSidebarTab::Commands;
        }
        return;
    }
    sftpPanelVisible_ = show;
    if(!preserveXfer||show){xferPanelVisible_=false;tftpPanelVisible_=false;}
    if (!restoringSidebarTab_ && activeSession_ && !boardSmokeVisible_ && !aiVisible_ && !powerVisible_) {
        if (show) activeSession_->sidebarTab = SessionSidebarTab::Sftp;
        else if (!preserveXfer || !xferPanelVisible_) activeSession_->sidebarTab = SessionSidebarTab::Commands;
    }
    RECT listRect{};
    GetClientRect(sftpList_, &listRect);
    UiLayoutBatch batch;
    QueueSidebarVisibility(batch, listRect.right - listRect.left);
    batch.Commit();
    InvalidateRect(commandHeader_, nullptr, FALSE);
    InvalidateRect(sftpTabButton_, nullptr, FALSE);
    InvalidateRect(xferTabButton_,nullptr,FALSE);
    RECT client{};
    GetClientRect(window_, &client);
    RECT sidebarDirty{std::max(0L, client.right - SidebarWidth() - Ui::Scale(16)), 0, client.right, client.bottom};
    InvalidateRect(window_, &sidebarDirty, FALSE);
}

void MainWindow::ShowTftpPanel(bool show) {
    const bool targetSftp = show ? false : sftpPanelVisible_;
    if (tftpPanelVisible_ == show && xferPanelVisible_ == show && sftpPanelVisible_ == targetSftp) {
        if (!restoringSidebarTab_ && activeSession_ && !boardSmokeVisible_ && !aiVisible_ && !powerVisible_) {
            activeSession_->sidebarTab = show ? SessionSidebarTab::Xfer : SessionSidebarTab::Commands;
        }
        return;
    }
    tftpPanelVisible_ = show;
    xferPanelVisible_ = show;
    if (show) {
        sftpPanelVisible_ = false;
    }
    if (!restoringSidebarTab_ && activeSession_ && !boardSmokeVisible_ && !aiVisible_ && !powerVisible_) {
        activeSession_->sidebarTab = show ? SessionSidebarTab::Xfer : SessionSidebarTab::Commands;
    }
    RECT r{};
    GetClientRect(commandList_, &r);
    UiLayoutBatch batch;
    QueueSidebarVisibility(batch, r.right);
    batch.Commit();
    tftpPane_.Refresh();
    xferPane_.Refresh();
    for (HWND h : {commandHeader_, sftpTabButton_, xferTabButton_, sharedTransferProgress_})
        InvalidateRect(h, nullptr, FALSE);
    RECT client{};
    GetClientRect(window_, &client);
    RECT sidebarDirty{std::max(0L, client.right - SidebarWidth() - Ui::Scale(16)), 0, client.right, client.bottom};
    InvalidateRect(window_, &sidebarDirty, FALSE);
}

void MainWindow::QueueSidebarVisibility(UiLayoutBatch& batch, int contentWidth) {
    const bool expanded = !boardSmokeVisible_ && !LiveMonitorPage() && !SidebarCollapsed();
    const bool aiExpanded = !boardSmokeVisible_ && aiVisible_ && !SidebarCollapsed();
    const bool show = sftpPanelVisible_;
    batch.Show(rightPanelToggleButton_, boardSmokeVisible_ ? SW_HIDE : SW_SHOW);
    batch.Show(aiCompileTabButton_, aiExpanded ? SW_SHOW : SW_HIDE);
    batch.Show(aiTerminalTabButton_, aiExpanded ? SW_SHOW : SW_HIDE);
    batch.Show(aiChangesTabButton_, aiExpanded ? SW_SHOW : SW_HIDE);
    batch.Show(aiExecCombo_, aiExpanded && aiSidebarTab_ == AiSidebarTab::Compile ? SW_SHOW : SW_HIDE);
    batch.Show(aiExecCopyButton_, aiExpanded && aiSidebarTab_ == AiSidebarTab::Compile ? SW_SHOW : SW_HIDE);
    if (aiChangesPane_.Handle()) {
        batch.Show(aiChangesPane_.Handle(), aiExpanded && aiSidebarTab_ == AiSidebarTab::Changes ? SW_SHOW : SW_HIDE);
    }
    batch.Show(commandHeader_, expanded ? SW_SHOW : SW_HIDE);
    batch.Show(sftpTabButton_, expanded ? SW_SHOW : SW_HIDE);
    batch.Show(xferTabButton_,expanded?SW_SHOW:SW_HIDE);
    const bool showTransfers = expanded && (xferPanelVisible_ || tftpPanelVisible_);
    batch.Show(xferPane_.Handle(), showTransfers ? SW_SHOW : SW_HIDE);
    batch.Show(tftpPane_.Handle(), showTransfers ? SW_SHOW : SW_HIDE);
    batch.Show(sharedTransferProgress_, (showTransfers || (expanded && show)) ? SW_SHOW : SW_HIDE);
    if (showTransfers || (expanded && show)) SetTimer(window_, SharedTransferTimerId, 160, nullptr);
    else KillTimer(window_, SharedTransferTimerId);
    for (HWND control : {commandList_})
        batch.Show(control, expanded && !show && !xferPanelVisible_ && !tftpPanelVisible_ ? SW_SHOW : SW_HIDE);
    for (HWND control : {sftpPath_, sftpNameHeader_, sftpSizeHeader_, sftpList_,
             sftpUpButton_, sftpRefreshButton_,
             sftpUploadButton_, sftpDownloadButton_})
        batch.Show(control, expanded && show ? SW_SHOW : SW_HIDE);
    batch.Show(sftpTransferToggleButton_, SW_HIDE);
    batch.Show(sftpClearTransfersButton_, SW_HIDE);
    const bool modifiedColumn = contentWidth - Ui::OverlayScrollLaneWidth >= Ui::Scale(300);
    batch.Show(sftpModifiedHeader_, expanded && show && modifiedColumn ? SW_SHOW : SW_HIDE);
    batch.Show(sftpTransferList_, expanded && show && sftpTransferExpanded_ ? SW_SHOW : SW_HIDE);
}

std::vector<size_t> MainWindow::SelectedSftpIndices() const {
    std::vector<size_t> result;
    if (!sftpList_) return result;
    const LRESULT count = SendMessageW(sftpList_, LB_GETSELCOUNT, 0, 0);
    if (count <= 0) return result;
    std::vector<int> selected(static_cast<size_t>(count));
    const LRESULT copied = SendMessageW(sftpList_, LB_GETSELITEMS,
        static_cast<WPARAM>(selected.size()), reinterpret_cast<LPARAM>(selected.data()));
    if (copied <= 0) return result;
    for (int index = 0; index < copied; ++index) {
        if (selected[static_cast<size_t>(index)] >= 0 &&
            static_cast<size_t>(selected[static_cast<size_t>(index)]) < sftp_.Entries().size())
            result.push_back(static_cast<size_t>(selected[static_cast<size_t>(index)]));
    }
    return result;
}

void MainWindow::SetSftpBusy(bool busy) {
    const bool available = connection_ && selectedMode_ == 0 && !busy;
    const std::vector<size_t> selected = SelectedSftpIndices();
    const bool fileSelected = std::any_of(selected.begin(), selected.end(), [this](size_t index) {
        return index < sftp_.Entries().size() && !sftp_.Entries()[index].directory &&
            sftp_.Entries()[index].pathSafe;
    });
    EnableWindow(sftpUpButton_, available && sftp_.Directory() != L"/" && sftp_.Directory() != L".");
    EnableWindow(sftpRefreshButton_, available);
    EnableWindow(sftpUploadButton_, available);
    EnableWindow(sftpDownloadButton_, available && fileSelected);
    EnableWindow(sftpList_, available);
    for (HWND button : {sftpUpButton_, sftpRefreshButton_, sftpUploadButton_, sftpDownloadButton_})
        if (button) InvalidateRect(button, nullptr, FALSE);
}

SftpController::Endpoint MainWindow::SftpEndpoint(const SessionState& session) {
    return {session.host, session.port, session.username, session.password};
}

bool MainWindow::RefreshPendingSftpDirectory() {
    if (closing_ || sftp_.Busy() || !activeSession_ || !connection_ || selectedMode_ != 0 ||
        !activeSession_->sftpFollowTerminal) return false;
    auto directory = std::exchange(activeSession_->pendingSftpDirectory, {});
    if (directory.empty() || directory == activeSession_->sftpDirectory) return false;
    RefreshSftp(directory, true);
    return true;
}

void MainWindow::RefreshSftp(const std::wstring& directory, bool followTerminal) {
    if (closing_ || !activeSession_ || !connection_ || selectedMode_ != 0) return;
    if (sftp_.Busy()) {
        if (activeSession_->sftpInitialLoad == SftpInitialLoadState::NotStarted) {
            activeSession_->sftpInitialLoad = SftpInitialLoadState::Pending;
        }
        return;
    }
    if (!connection_->IsAuthenticated()) { SetWindowTextW(sftpPath_, L"请先完成 SSH 登录"); return; }
    if (activeSession_->host.empty()) { SetWindowTextW(sftpPath_, L"SFTP 缺少主机地址，请检查连接配置"); return; }
    if (activeSession_->username.empty()) { SetWindowTextW(sftpPath_, L"SFTP 缺少用户名（点击 SFTP 标签可补充）"); return; }
    const std::wstring requested = directory.empty() ? sftp_.Directory() : directory;
    if (!followTerminal && !directory.empty() && directory != activeSession_->sftpDirectory)
        activeSession_->sftpFollowTerminal = false;
    if (!activeSession_->sftpFollowTerminal) activeSession_->pendingSftpDirectory.clear();
    SetSftpBusy(true);
    SetWindowTextW(sftpPath_, L"正在读取…");
    if (!sftp_.List(activeSession_->id, SftpEndpoint(*activeSession_), requested)) {
        SetSftpBusy(sftp_.Busy());
        activeSession_->sftpInitialLoad = SftpInitialLoadState::Failed;
        activeSession_->sftpLastError = L"无法启动 SFTP 目录读取任务";
        RefreshSftpList();
        AppendStatus(L"无法启动 SFTP 目录读取任务。", true);
    } else if (followTerminal) {
        activeSession_->sftpFollowInFlight = requested;
    }
}

void MainWindow::RefreshSftpList() {
    std::vector<std::wstring> selectedNames;
    for (size_t index : SelectedSftpIndices()) selectedNames.push_back(sftp_.Entries()[index].name);
    sftp_.Sort(activeSession_);
    SendMessageW(sftpList_, LB_RESETCONTENT, 0, 0);
    for (size_t index = 0; index < sftp_.Entries().size(); ++index) {
        const SftpEntry& entry = sftp_.Entries()[index];
        SendMessageW(sftpList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.name.c_str()));
        if (std::find(selectedNames.begin(), selectedNames.end(), entry.name) != selectedNames.end())
            SendMessageW(sftpList_, LB_SETSEL, TRUE, static_cast<LPARAM>(index));
    }
    std::wstring pathLabel = sftp_.Directory();
    if (activeSession_ && selectedMode_ == 0 && sftp_.Entries().empty()) {
        if (!connection_ || !connection_->IsAuthenticated()) {
            pathLabel = L"请先完成 SSH 登录";
        } else if (activeSession_->username.empty()) {
            pathLabel = L"SFTP 缺少用户名（点击 SFTP 标签可补充）";
        } else if (activeSession_->sftpInitialLoad == SftpInitialLoadState::Failed) {
            pathLabel = activeSession_->sftpLastError.empty()
                ? L"读取失败（点击刷新重试）"
                : L"读取失败：" + activeSession_->sftpLastError;
        } else if (activeSession_->sftpInitialLoad == SftpInitialLoadState::NotStarted ||
                   activeSession_->sftpInitialLoad == SftpInitialLoadState::Pending) {
            pathLabel = L"尚未读取目录（点击刷新）";
        } else {
            pathLabel = sftp_.Directory() + L"（空目录）";
        }
    }
    SetWindowTextW(sftpPath_, pathLabel.c_str());
    InvalidateRect(sftpPath_, nullptr, TRUE);
    InvalidateRect(sftpList_, nullptr, TRUE);
    SetSftpBusy(sftp_.Busy());
}

void MainWindow::SetSftpSort(SftpSortColumn column) {
    sftp_.ToggleSort(column); RefreshSftpList();
    for (HWND header : {sftpNameHeader_, sftpSizeHeader_, sftpModifiedHeader_}) InvalidateRect(header, nullptr, FALSE);
}

void MainWindow::EditSftpPath() {
    if (!activeSession_ || selectedMode_ != 0 || sftp_.Busy() || !IsWindowVisible(sftpPath_)) return;
    KillTimer(sftpPath_, 1);
    if (!sftpPathEdit_) {
        RECT area{};
        GetClientRect(sftpPath_, &area);
        sftpPathEdit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
            0, 0, area.right, area.bottom, sftpPath_, nullptr, instance_, nullptr);
        if (!sftpPathEdit_) return;
        SendMessageW(sftpPathEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont_), FALSE);
        SendMessageW(sftpPathEdit_, EM_SETLIMITTEXT, 1024, 0);
        UiStyleField(sftpPathEdit_, &dialogFieldStyle_);
        SetWindowSubclass(sftpPathEdit_, [](HWND edit, UINT msg, WPARAM key, LPARAM arg,
                                           UINT_PTR id, DWORD_PTR data) -> LRESULT {
            auto* self = reinterpret_cast<MainWindow*>(data);
            if (msg == WM_NCDESTROY) self->sftpPathEdit_ = nullptr;
            if (msg == WM_KEYDOWN && (key == VK_RETURN || key == VK_ESCAPE)) {
                self->FinishSftpPathEdit(key == VK_RETURN);
                return 0;
            }
            if (msg == WM_CHAR && (key == VK_RETURN || key == VK_ESCAPE)) return 0;
            if (msg == WM_KILLFOCUS) self->FinishSftpPathEdit(false);
            return DefSubclassProc(edit, msg, key, arg);
        }, 12, reinterpret_cast<DWORD_PTR>(this));
    }
    if (!sftpPathEditSession_) {
        sftpPathEditSession_ = activeSession_->id;
        SetWindowTextW(sftpPathEdit_, sftp_.Directory().c_str());
    }
    ShowWindow(sftpPathEdit_, SW_SHOW);
    SetFocus(sftpPathEdit_);
    SendMessageW(sftpPathEdit_, EM_SETSEL, 0, -1);
}

void MainWindow::FinishSftpPathEdit(bool apply) {
    if (!sftpPathEditSession_ || !sftpPathEdit_) return;
    std::wstring path;
    if (apply && activeSession_ && activeSession_->id == sftpPathEditSession_ && !sftp_.Busy()) {
        path = ControlText(sftpPathEdit_);
        if (path == L"~") path = activeSession_->sftpHomeDirectory;
        else if (path.rfind(L"~/", 0) == 0) path = JoinSftpRemotePath(activeSession_->sftpHomeDirectory, path.substr(2));
        if (path.empty() || path.front() != L'/' || path.find_first_of(L"\r\n\x001A") != std::wstring::npos) {
            AppendStatus(L"请输入绝对路径或 ~/ 路径", true);
            return;
        }
    }
    sftpPathEditSession_ = 0;
    ShowWindow(sftpPathEdit_, SW_HIDE);
    InvalidateRect(sftpPath_, nullptr, FALSE);
    if (!path.empty()) {
        activeSession_->sftpFollowTerminal = false;
        activeSession_->pendingSftpDirectory.clear();
        RefreshSftp(path);
    }
}
void MainWindow::QueryTerminalDirectory(bool installHook) {
    if (!activeSession_ || selectedMode_ != 0 || macro_.RunningIndex() >= 0) return;
    const auto sessionId = activeSession_->id;
    const wchar_t* prompt = installHook ? L"请确认终端已回到空闲 Bash/Zsh 提示符。将为当前 Shell 安装目录通知，不修改远端配置文件。继续？" : L"请确认终端已回到空闲 Shell 提示符。将在此终端执行 pwd 并更新 SFTP 路径。继续？";
    if (MessageBoxW(window_, prompt, L"获取终端目录", MB_OKCANCEL | MB_ICONQUESTION) != IDOK || !activeSession_ || activeSession_->id != sessionId) return;
    // Runs in the original interactive shell: a separate SSH process would report the wrong directory.
    std::wstring command = LR"shell(__serialctl_cwd() { printf '\033]7;file://localhost%s\007' "$(pwd -P | sed 's/%/%25/g')"; }; )shell";
    if (installHook) command += LR"shell(if [ -n "$BASH_VERSION" ]; then case "$(declare -p PROMPT_COMMAND 2>/dev/null)" in 'declare -a '*) [[ " ${PROMPT_COMMAND[*]} " == *' __serialctl_cwd '* ]] || PROMPT_COMMAND+=(__serialctl_cwd);; *) case ";${PROMPT_COMMAND-};" in *';__serialctl_cwd;'*) ;; *) PROMPT_COMMAND="${PROMPT_COMMAND:+$PROMPT_COMMAND; }__serialctl_cwd";; esac;; esac; elif [ -n "$ZSH_VERSION" ]; then (( ${precmd_functions[(Ie)__serialctl_cwd]} )) || precmd_functions+=(__serialctl_cwd); else printf 'Shell unsupported: use manual path\n'; fi; )shell";
    command += L"__serialctl_cwd\r";
    activeSession_->sftpFollowTerminal = true;
    activeSession_->failedSftpFollowDirectory.clear();
    const auto bytes = WideToMultiByte(command, CP_UTF8);
    SendBytesToActive(Bytes(bytes.begin(), bytes.end()), false);
}
void MainWindow::SftpColumnWidths(int width, int& name, int& size, int& modified) const {
    modified = width >= Ui::Scale(300) ? Ui::Scale(104) : 0;
    const int remaining = std::max(Ui::Scale(128), width - modified);
    name = std::clamp(sftpNameWidth_, Ui::Scale(80), remaining - Ui::Scale(48));
    size = remaining - name;
}
LRESULT CALLBACK MainWindow::SftpHeaderSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    RECT rect{}; GetClientRect(window, &rect);
    const bool edge = GET_X_LPARAM(lParam) >= rect.right - Ui::Space;
    if (message == WM_LBUTTONDOWN && edge) {
        self->sftpColumnDragging_ = GetDlgCtrlID(window) == IdSftpNameHeader ? 1 : 2;
        POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; ClientToScreen(window, &p); self->sftpColumnDragX_ = p.x;
        RECT name{}; GetClientRect(self->sftpNameHeader_, &name); self->sftpColumnDragWidth_ = name.right;
        SetCapture(window); return 0;
    }
    if (message == WM_MOUSEMOVE && self->sftpColumnDragging_) {
        POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}; ClientToScreen(window, &p);
        const int nextWidth =
            std::max(Ui::Scale(80), self->sftpColumnDragWidth_ + (static_cast<int>(p.x) - self->sftpColumnDragX_) *
                                                                     (self->sftpColumnDragging_ == 1 ? 1 : -1));
        if (nextWidth == self->sftpNameWidth_)
            return 0;
        self->sftpNameWidth_ = nextWidth;
        RECT list{}, header{}; GetWindowRect(self->sftpList_, &list);
        GetWindowRect(self->sftpNameHeader_, &header);
        MapWindowPoints(HWND_DESKTOP, self->window_, reinterpret_cast<POINT*>(&list), 2);
        MapWindowPoints(HWND_DESKTOP, self->window_, reinterpret_cast<POINT*>(&header), 2);
        int name, size, modified; self->SftpColumnWidths(list.right - list.left - Ui::OverlayScrollLaneWidth, name, size, modified);
        UiLayoutBatch batch;
        batch.Move(self->sftpNameHeader_, list.left, header.top, name, Ui::CompactHeight);
        batch.Move(self->sftpSizeHeader_, list.left + name, header.top, size, Ui::CompactHeight);
        batch.Move(self->sftpModifiedHeader_, list.left + name + size, header.top, modified, Ui::CompactHeight);
        batch.Commit();
        RECT redraw{list.left, header.top, list.right, header.bottom};
        InvalidateRect(self->window_, &redraw, FALSE);
        for (HWND headerControl : {self->sftpNameHeader_, self->sftpSizeHeader_, self->sftpModifiedHeader_})
            InvalidateRect(headerControl, nullptr, FALSE);
        return 0;
    }
    if ((message == WM_LBUTTONUP || message == WM_CAPTURECHANGED) && self->sftpColumnDragging_) {
        self->sftpColumnDragging_ = 0; if (GetCapture() == window) ReleaseCapture();
        InvalidateRect(self->sftpList_, nullptr, FALSE);
        self->SaveUiState(); return 0;
    }
    if (message == WM_SETCURSOR) { POINT p{}; GetCursorPos(&p); ScreenToClient(window, &p); if (p.x >= rect.right - Ui::Space) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; } }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, SftpHeaderSubclassProc, id);
    return DefSubclassProc(window, message, wParam, lParam);
}

void MainWindow::NavigateSftp(size_t index) {
    if (sftp_.Busy() || index >= sftp_.Entries().size()) return;
    const SftpEntry& entry = sftp_.Entries()[index];
    if ((entry.directory || entry.symlink) && !entry.pathSafe) {
        AppendStatus(L"该远端名称包含无法安全写入 SFTP 命令的字符。", true);
    } else if (entry.directory || entry.symlink)
        RefreshSftp(JoinSftpRemotePath(sftp_.Directory(), entry.name));
    else DownloadSftp();
}

void MainWindow::NavigateSftpBreadcrumb(POINT point) {
    if (sftp_.Busy()) return;
    for (const SftpBreadcrumbHit& hit : sftpBreadcrumbHits_) {
        if (PointInRect(hit.rect, point) && hit.path != sftp_.Directory()) {
            RefreshSftp(hit.path);
            return;
        }
    }
}

void MainWindow::ShowSftpContextMenu(POINT screenPoint) {
    if (!sftpList_) return;
    POINT clientPoint = screenPoint;
    ScreenToClient(sftpList_, &clientPoint);
    const DWORD hit = static_cast<DWORD>(SendMessageW(sftpList_, LB_ITEMFROMPOINT, 0,
        MAKELPARAM(clientPoint.x, clientPoint.y)));
    if (!HIWORD(hit) && LOWORD(hit) < sftp_.Entries().size()) {
        const int index = LOWORD(hit);
        if (!SendMessageW(sftpList_, LB_GETSEL, index, 0)) {
            SendMessageW(sftpList_, LB_SETSEL, FALSE, -1);
            SendMessageW(sftpList_, LB_SETSEL, TRUE, index);
        }
        SendMessageW(sftpList_, LB_SETCARETINDEX, index, FALSE);
        SetSftpBusy(sftp_.Busy());
    }
    const std::vector<size_t> selected = SelectedSftpIndices();
    const bool available = connection_ && selectedMode_ == 0 && !sftp_.Busy();
    const bool one = selected.size() == 1;
    const bool allPathSafe = !selected.empty() &&
        std::all_of(selected.begin(), selected.end(), [this](size_t index) {
            return sftp_.Entries()[index].pathSafe;
        });
    const bool allModeSafe = !selected.empty() &&
        std::all_of(selected.begin(), selected.end(), [this](size_t index) {
            return sftp_.Entries()[index].pathSafe && !sftp_.Entries()[index].symlink;
        });
    const bool anyFiles = std::any_of(selected.begin(), selected.end(), [this](size_t index) {
        return !sftp_.Entries()[index].directory && sftp_.Entries()[index].pathSafe;
    });
    const bool oneDirectory = one &&
        sftp_.Entries()[selected.front()].pathSafe &&
        (sftp_.Entries()[selected.front()].directory || sftp_.Entries()[selected.front()].symlink);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    HBRUSH menuBrush = CreateSolidBrush(Colors(darkMode_).panel);
    MENUINFO info{sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = menuBrush;
    SetMenuInfo(menu, &info);
    static const wchar_t downloadLabel[] = L"下载";
    static const wchar_t uploadLabel[] = L"上传文件…";
    static const wchar_t mkdirLabel[] = L"新建文件夹…";
    static const wchar_t renameLabel[] = L"重命名…";
    static const wchar_t deleteLabel[] = L"删除";
    static const wchar_t refreshLabel[] = L"刷新";
    static const wchar_t copyLabel[] = L"复制远端路径";
    static const wchar_t enterLabel[] = L"在终端进入此目录";
    static const wchar_t modeLabel[] = L"修改权限…";
    static const wchar_t pathLabel[] = L"输入路径（可粘贴 pwd）…";
    static const wchar_t followLabel[] = L"跟随终端目录";
    static const wchar_t pwdLabel[] = L"从当前终端获取目录…";
    static const wchar_t hookLabel[] = L"启用当前 Shell 目录通知…";
    AppendMenuW(menu, MF_OWNERDRAW | (!available ? MF_GRAYED : 0), IdMenuSftpPath, pathLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!activeSession_ ? MF_GRAYED : 0) | (activeSession_ && activeSession_->sftpFollowTerminal ? MF_CHECKED : 0), IdMenuSftpFollow, followLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || macro_.RunningIndex() >= 0 ? MF_GRAYED : 0), IdMenuSftpPwd, pwdLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || macro_.RunningIndex() >= 0 ? MF_GRAYED : 0), IdMenuSftpHook, hookLabel);
    AppendMenuW(menu, MF_SEPARATOR | MF_OWNERDRAW, 0, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || !anyFiles ? MF_GRAYED : 0),
        IdMenuSftpDownload, downloadLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available ? MF_GRAYED : 0), IdMenuSftpUpload, uploadLabel);
    AppendMenuW(menu, MF_SEPARATOR | MF_OWNERDRAW, 0, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW | (!available ? MF_GRAYED : 0),
        IdMenuSftpCreateDirectory, mkdirLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || !one || !allPathSafe ? MF_GRAYED : 0),
        IdMenuSftpRename, renameLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || !allPathSafe ? MF_GRAYED : 0),
        IdMenuSftpDelete, deleteLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || !allModeSafe ? MF_GRAYED : 0),
        IdMenuSftpChangeMode, modeLabel);
    AppendMenuW(menu, MF_SEPARATOR | MF_OWNERDRAW, 0, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW | (selected.empty() ? MF_GRAYED : 0),
        IdMenuSftpCopyPath, copyLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available || !oneDirectory ? MF_GRAYED : 0),
        IdMenuSftpEnterDirectory, enterLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!available ? MF_GRAYED : 0), IdMenuSftpRefresh, refreshLabel);

    SetForegroundWindow(window_);
    const UINT command = UiPopupMenu::Track(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_LEFTALIGN,screenPoint.x,screenPoint.y,window_,UiFieldStyle{&darkMode_,uiFont_,Ui::Dpi});
    DestroyMenu(menu);
    DeleteObject(menuBrush);
    PostMessageW(window_, WM_NULL, 0, 0);
    switch (command) {
    case IdMenuSftpPath: EditSftpPath(); break;
    case IdMenuSftpFollow:
        if (activeSession_) {
            activeSession_->sftpFollowTerminal = !activeSession_->sftpFollowTerminal;
            activeSession_->pendingSftpDirectory.clear();
            if (activeSession_->sftpFollowTerminal) {
                activeSession_->failedSftpFollowDirectory.clear();
                SyncSftpDirectoryFromTerminal(*activeSession_);
            }
        }
        break;
    case IdMenuSftpPwd: QueryTerminalDirectory(false); break;
    case IdMenuSftpHook: QueryTerminalDirectory(true); break;
    case IdMenuSftpDownload: DownloadSftp(); break;
    case IdMenuSftpUpload: UploadSftp(); break;
    case IdMenuSftpCreateDirectory: CreateSftpDirectory(); break;
    case IdMenuSftpRename: RenameSelectedSftpEntry(); break;
    case IdMenuSftpDelete: DeleteSelectedSftpEntries(); break;
    case IdMenuSftpChangeMode: ChangeSelectedSftpMode(); break;
    case IdMenuSftpCopyPath: CopySelectedSftpPaths(); break;
    case IdMenuSftpEnterDirectory: EnterSelectedSftpDirectoryInTerminal(); break;
    case IdMenuSftpRefresh: RefreshSftp(sftp_.Directory()); break;
    default: break;
    }
}

void MainWindow::ShowSftpTransferContextMenu(POINT screenPoint) {
    POINT clientPoint = screenPoint;
    ScreenToClient(sftpTransferList_, &clientPoint);
    const DWORD hit = static_cast<DWORD>(SendMessageW(sftpTransferList_, LB_ITEMFROMPOINT, 0,
        MAKELPARAM(clientPoint.x, clientPoint.y)));
    if (!HIWORD(hit) && LOWORD(hit) < sftp_.Transfers().size())
        SendMessageW(sftpTransferList_, LB_SETCURSEL, LOWORD(hit), 0);
    const LRESULT selected = SendMessageW(sftpTransferList_, LB_GETCURSEL, 0, 0);
    const bool valid = selected != LB_ERR && static_cast<size_t>(selected) < sftp_.Transfers().size();
    const SftpTransferState state = valid ? sftp_.Transfers()[static_cast<size_t>(selected)].state :
        SftpTransferState::Completed;
    const bool anyFinished = std::any_of(sftp_.Transfers().begin(), sftp_.Transfers().end(),
        [](const SftpTransferItem& item) {
            return item.state == SftpTransferState::Completed ||
                item.state == SftpTransferState::Failed ||
                item.state == SftpTransferState::Canceled;
        });
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    HBRUSH menuBrush = CreateSolidBrush(Colors(darkMode_).panel);
    MENUINFO info{sizeof(info)};
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = menuBrush;
    SetMenuInfo(menu, &info);
    static const wchar_t cancelLabel[] = L"取消传输";
    static const wchar_t retryLabel[] = L"重试";
    static const wchar_t clearLabel[] = L"清理已结束记录";
    AppendMenuW(menu, MF_OWNERDRAW | (!valid || (state != SftpTransferState::Queued &&
        state != SftpTransferState::Running) ? MF_GRAYED : 0), IdMenuTransferCancel, cancelLabel);
    AppendMenuW(menu, MF_OWNERDRAW | (!valid || (state != SftpTransferState::Failed &&
        state != SftpTransferState::Canceled) ? MF_GRAYED : 0), IdMenuTransferRetry, retryLabel);
    AppendMenuW(menu, MF_SEPARATOR | MF_OWNERDRAW, 0, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW | (!anyFinished ? MF_GRAYED : 0),
        IdMenuTransferClearFinished, clearLabel);
    SetForegroundWindow(window_);
    const UINT command = UiPopupMenu::Track(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_LEFTALIGN,screenPoint.x,screenPoint.y,window_,UiFieldStyle{&darkMode_,uiFont_,Ui::Dpi});
    DestroyMenu(menu);
    DeleteObject(menuBrush);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command == IdMenuTransferCancel && valid)
        CancelSftpTransfer(sftp_.Transfers()[static_cast<size_t>(selected)].id);
    else if (command == IdMenuTransferRetry && valid)
        RetrySftpTransfer(sftp_.Transfers()[static_cast<size_t>(selected)].id);
    else if (command == IdMenuTransferClearFinished)
        ClearFinishedSftpTransfers();
}

void MainWindow::HandleSftpDrop(HDROP drop) {
    if (!drop) return;
    if (sftp_.Busy() || !activeSession_ || !connection_ || selectedMode_ != 0) {
        DragFinish(drop);
        return;
    }
    POINT point{};
    DragQueryPoint(drop, &point);
    std::wstring remoteDirectory = sftp_.Directory();
    const DWORD hit = static_cast<DWORD>(SendMessageW(sftpList_, LB_ITEMFROMPOINT, 0,
        MAKELPARAM(point.x, point.y)));
    if (!HIWORD(hit) && LOWORD(hit) < sftp_.Entries().size()) {
        const SftpEntry& entry = sftp_.Entries()[LOWORD(hit)];
        if (entry.directory && entry.pathSafe)
            remoteDirectory = JoinSftpRemotePath(sftp_.Directory(), entry.name);
    }
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    unsigned int queued = 0;
    unsigned int rejected = 0;
    for (UINT index = 0; index < count; ++index) {
        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
        std::vector<wchar_t> path(static_cast<size_t>(length) + 1);
        DragQueryFileW(drop, index, path.data(), static_cast<UINT>(path.size()));
        const DWORD attributes = GetFileAttributesW(path.data());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            ++rejected;
            continue;
        }
        if (StartSftpUpload(path.data(), remoteDirectory)) ++queued;
    }
    DragFinish(drop);
    if (queued > 0) AppendStatus(L"已加入 " + std::to_wstring(queued) + L" 个上传任务", false);
    if (rejected > 0) AppendStatus(L"暂不支持直接上传文件夹，已跳过 " +
        std::to_wstring(rejected) + L" 项", true);
}

void MainWindow::UploadSftp() {
    if (sftp_.Busy() || !activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto destination = sftp_.Directory();
    std::vector<wchar_t> paths(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window_;
    dialog.lpstrFilter = L"所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = paths.data();
    dialog.nMaxFile = static_cast<DWORD>(paths.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&dialog) || !activeSession_ || activeSession_->id != sessionId) return;
    const std::wstring first = paths.data();
    const wchar_t* next = paths.data() + first.size() + 1;
    if (*next == L'\0') {
        StartSftpUpload(first, destination);
        return;
    }
    while (*next) {
        const std::wstring name = next;
        StartSftpUpload(JoinLocalPath(first, name), destination);
        next += name.size() + 1;
    }
}

void MainWindow::DownloadSftp() {
    if (sftp_.Busy() || !activeSession_) return;
    std::vector<size_t> selected = SelectedSftpIndices();
    const auto entries = sftp_.Entries();
    const size_t beforePathValidation = selected.size();
    selected.erase(std::remove_if(selected.begin(), selected.end(), [&entries](size_t index) {
        return entries[index].directory || !entries[index].pathSafe;
    }), selected.end());
    if (selected.size() != beforePathValidation)
        AppendStatus(L"已跳过不能安全下载的远端项目。", true);
    if (selected.empty() || !activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto sourceDirectory = sftp_.Directory();
    if (selected.size() == 1) {
        const SftpEntry entry = entries[selected.front()];
        std::vector<wchar_t> path(std::max<size_t>(MAX_PATH, entry.name.size() + 1), L'\0');
        std::copy(entry.name.begin(), entry.name.end(), path.begin());
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window_;
        dialog.lpstrFilter = L"所有文件 (*.*)\0*.*\0";
        dialog.lpstrFile = path.data();
        dialog.nMaxFile = static_cast<DWORD>(path.size());
        dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetSaveFileNameW(&dialog) && activeSession_ && activeSession_->id == sessionId) {
            const bool exists = GetFileAttributesW(path.data()) != INVALID_FILE_ATTRIBUTES;
            StartSftpDownload(JoinSftpRemotePath(sourceDirectory, entry.name),
                path.data(), entry.size, exists);
        }
        return;
    }

    const size_t selectedBeforeValidation = selected.size();
    selected.erase(std::remove_if(selected.begin(), selected.end(), [&entries](size_t index) {
        return !IsSafeAutomaticLocalFileName(entries[index].name);
    }), selected.end());
    if (selected.empty()) {
        AppendStatus(L"所选远端文件名均不能安全保存到 Windows，请逐个下载并指定本地文件名。", true);
        return;
    }
    if (selected.size() != selectedBeforeValidation) {
        AppendStatus(L"已跳过 " + std::to_wstring(selectedBeforeValidation - selected.size()) +
            L" 个不适合自动保存到 Windows 的远端文件名。", true);
    }

    BROWSEINFOW browse{};
    browse.hwndOwner = window_;
    browse.lpszTitle = L"选择保存多个下载文件的文件夹";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_EDITBOX;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
    if (!item) return;
    wchar_t directory[MAX_PATH]{};
    const bool resolved = SHGetPathFromIDListW(item, directory) != FALSE;
    CoTaskMemFree(item);
    if (!resolved || !activeSession_ || activeSession_->id != sessionId) return;
    std::vector<size_t> uniqueSelected;
    std::vector<std::wstring> localPaths;
    std::vector<bool> overwriteAuthorized;
    localPaths.reserve(selected.size());
    uniqueSelected.reserve(selected.size());
    overwriteAuthorized.reserve(selected.size());
    size_t duplicateTargets = 0;
    for (size_t index : selected) {
        const std::wstring localPath = JoinLocalPath(directory, entries[index].name);
        const bool duplicate = std::any_of(localPaths.begin(), localPaths.end(),
            [&localPath](const std::wstring& existing) {
                return ExistingLocalPathsReferToSameFile(existing, localPath);
            });
        if (duplicate) {
            ++duplicateTargets;
            continue;
        }
        uniqueSelected.push_back(index);
        localPaths.push_back(localPath);
        const bool exists = GetFileAttributesW(localPath.c_str()) != INVALID_FILE_ATTRIBUTES;
        overwriteAuthorized.push_back(exists);
    }
    selected = std::move(uniqueSelected);
    if (duplicateTargets > 0)
        AppendStatus(L"已跳过 " + std::to_wstring(duplicateTargets) +
            L" 个在 Windows 中会映射到同一路径的文件。", true);
    if (selected.empty()) return;
    for (size_t position = 0; position < selected.size(); ++position) {
        const size_t index = selected[position];
        const SftpEntry& entry = entries[index];
        StartSftpDownload(JoinSftpRemotePath(sourceDirectory, entry.name),
            localPaths[position], entry.size, overwriteAuthorized[position]);
    }
}

bool MainWindow::StartSftpUpload(const std::wstring& localPath, const std::wstring& remoteDirectory) {
    if (!activeSession_ || localPath.empty()) return false;
    std::wstring error;
    if (!sftp_.EnqueueUpload(activeSession_->id, localPath, remoteDirectory, error)) { AppendStatus(error, true); return false; }
    RefreshSftpTransferList();
    RECT client{}; GetClientRect(window_, &client); LayoutControls(client.right, client.bottom);
    StartNextSftpTransfer(); return true;
}

void MainWindow::StartSftpDownload(const std::wstring& remotePath, const std::wstring& localPath,
    std::uint64_t expectedSize, bool replaceExisting) {
    if (!activeSession_ || remotePath.empty() || localPath.empty()) return;
    std::wstring error;
    if (!sftp_.EnqueueDownload(activeSession_->id, remotePath, localPath, expectedSize, replaceExisting, error)) {
        AppendStatus(error, true); return;
    }
    RefreshSftpTransferList();
    RECT client{}; GetClientRect(window_, &client); LayoutControls(client.right, client.bottom);
    StartNextSftpTransfer();
}

void MainWindow::StartNextSftpTransfer() {
    if (closing_ || sftp_.ActiveTransfer()) return;
    for (;;) {
        const auto* queued = sftp_.Next();
        if (!queued) {
            RefreshSftpTransferList();
            const auto refresh = sftp_.TakeRefresh();
            if (refresh.first && !sftp_.Busy() && activeSession_ && activeSession_->id == refresh.first &&
                sftp_.Directory() == refresh.second) RefreshSftp(refresh.second);
            return;
        }
        const auto task = *queued;
        const auto* session = FindSession(task.sessionId);
        if (!session) { sftp_.Cancel(task.id, L"连接已断开"); continue; }
        const auto endpoint = SftpEndpoint(*session);
        if (task.replaceExisting && !task.skipOverwritePrompt) {
            const bool upload = task.direction == SftpTransferDirection::Upload;
            const auto target = upload ? JoinSftpRemotePath(task.remotePath, task.name) : task.localPath;
            const auto prompt = (upload ? L"远端文件已存在，是否安全替换？\n\n" : L"本地文件已存在，是否覆盖？\n\n") + target;
            if (MessageBoxW(window_, prompt.c_str(), upload ? L"确认替换" : L"确认覆盖",
                            MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) {
                sftp_.Cancel(task.id, L"用户取消覆盖"); continue;
            }
        }
        if (!FindSession(task.sessionId)) { sftp_.Cancel(task.id, L"连接已断开"); continue; }
        if (!sftp_.Begin(task.id, endpoint)) { RefreshSftpTransferList(); continue; }
        RefreshSftpTransferList(); return;
    }
}

void MainWindow::CancelSftpTransfer(std::uint64_t transferId) {
    const auto& items = sftp_.Transfers();
    const auto found = std::find_if(items.begin(), items.end(), [transferId](const auto& item) { return item.id == transferId; });
    if (found == items.end()) return;
    const auto state = found->state;
    sftp_.Cancel(transferId);
    if (state == SftpTransferState::Queued) { RefreshSftpTransferList(); StartNextSftpTransfer(); }
    else if (state == SftpTransferState::Running) InvalidateRect(sftpTransferList_, nullptr, FALSE);
}

void MainWindow::RetrySftpTransfer(std::uint64_t transferId) {
    const auto& items = sftp_.Transfers();
    const auto found = std::find_if(items.begin(), items.end(), [transferId](const auto& item) { return item.id == transferId; });
    if (found == items.end() || (found->state != SftpTransferState::Failed && found->state != SftpTransferState::Canceled)) return;
    const auto oldTask = *found;

    const auto* originalSession = FindSession(oldTask.sessionId);
    const bool originalOnline = originalSession && originalSession->connection && originalSession->connection->IsConnected() &&
                                !originalSession->disconnecting && !originalSession->disconnected;
    if (originalOnline) {
        sftp_.Retry(transferId, true);
        RefreshSftpTransferList();
        StartNextSftpTransfer();
        return;
    }

    const SessionState* candidateSession = nullptr;
    if (activeSession_ && activeSession_->mode == 0 && activeSession_->connection && activeSession_->connection->IsConnected() &&
        !activeSession_->disconnecting && !activeSession_->disconnected) {
        candidateSession = activeSession_;
    } else {
        for (const auto& s : sessions_) {
            if (s && s->mode == 0 && s->connection && s->connection->IsConnected() && !s->disconnecting && !s->disconnected) {
                candidateSession = s.get();
                break;
            }
        }
    }

    if (!candidateSession) {
        AppendStatus(L"原 SSH 会话已关闭，请先连接目标 SSH 会话后再重试。", true);
        MessageBoxW(window_, L"原 SSH 会话已关闭，请先连接目标 SSH 会话后再重试。", L"SFTP 传输重试", MB_OK | MB_ICONINFORMATION);
        return;
    }

    const bool isUpload = oldTask.direction == SftpTransferDirection::Upload;
    const std::wstring targetInfo = candidateSession->username + L"@" + candidateSession->host + L":" + std::to_wstring(candidateSession->port);
    std::wstring message = L"原 SSH 会话已关闭。\n是否在当前 SSH 连接上重新创建一条新传输任务？\n\n";
    message += L"目标会话: " + targetInfo + L"\n";
    message += L"传输方向: " + std::wstring(isUpload ? L"上传至远端" : L"下载至本地") + L"\n";
    message += L"本地路径: " + oldTask.localPath + L"\n";
    message += L"远端路径: " + oldTask.remotePath + (isUpload ? (L"/" + oldTask.name) : L"") + L"\n";
    message += L"覆盖策略: " + std::wstring(oldTask.replaceExisting ? L"覆盖已有文件" : L"不覆盖");

    if (MessageBoxW(window_, message.c_str(), L"重新创建 SFTP 传输", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) {
        return;
    }

    std::wstring error;
    std::uint64_t newId = 0;
    if (isUpload) {
        newId = sftp_.EnqueueUpload(candidateSession->id, oldTask.localPath, oldTask.remotePath, error);
    } else {
        newId = sftp_.EnqueueDownload(candidateSession->id, oldTask.remotePath, oldTask.localPath, oldTask.total, oldTask.replaceExisting, error);
    }

    if (!newId) {
        AppendStatus(error.empty() ? L"无法重新创建 SFTP 传输任务。" : error, true);
        return;
    }

    RefreshSftpTransferList();
    RECT client{};
    GetClientRect(window_, &client);
    LayoutControls(client.right, client.bottom);
    StartNextSftpTransfer();
}

void MainWindow::ClearFinishedSftpTransfers() { sftp_.ClearFinished(); RefreshSftpTransferList(); }

void MainWindow::RefreshSftpTransferList() {
    if (!sftpTransferList_) return;
    SendMessageW(sftpTransferList_, LB_RESETCONTENT, 0, 0);
    int queued = 0;
    int running = 0;
    int finished = 0;
    for (const SftpTransferItem& item : sftp_.Transfers()) {
        SendMessageW(sftpTransferList_, LB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(item.name.c_str()));
        if (item.state == SftpTransferState::Queued) ++queued;
        else if (item.state == SftpTransferState::Running) ++running;
        else ++finished;
    }
    std::wstring title = L"传输";
    if (running > 0) title += L" · " + std::to_wstring(running) + L" 进行中";
    if (queued > 0) title += L" · " + std::to_wstring(queued) + L" 等待";
    if (running == 0 && queued == 0 && !sftp_.Transfers().empty())
        title += L" · " + std::to_wstring(sftp_.Transfers().size()) + L" 条记录";
    SetWindowTextW(sftpTransferToggleButton_, title.c_str());
    if (running) SetTimer(window_, SftpProgressTimerId, 120, nullptr);
    else KillTimer(window_, SftpProgressTimerId);
    EnableWindow(sftpClearTransfersButton_, finished > 0);
    InvalidateRect(sftpTransferToggleButton_, nullptr, FALSE);
    InvalidateRect(sftpClearTransfersButton_, nullptr, FALSE);
    InvalidateRect(sftpTransferList_, nullptr, TRUE);
}

void MainWindow::HandleSftpProgress(LPARAM) {
    const auto update = sftp_.TakeProgress();
    if (update && sftp_.ApplyProgress(*update)) InvalidateRect(sftpTransferList_, nullptr, FALSE);
}

void MainWindow::CreateSftpDirectory() {
    if (!activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto sourceDirectory = sftp_.Directory();
    if (sftp_.Busy()) return;
    std::wstring name;
    if (PromptSftpValue(L"新建文件夹", L"文件夹名称", L"",
            SftpInputPurpose::Name, name))
        if (activeSession_ && activeSession_->id == sessionId) StartSftpMutation(SftpMutationKind::CreateDirectory,
            {JoinSftpRemotePath(sourceDirectory, name)});
}

void MainWindow::RenameSelectedSftpEntry() {
    if (!activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto sourceDirectory = sftp_.Directory();
    const std::vector<size_t> selected = SelectedSftpIndices();
    if (sftp_.Busy() || selected.size() != 1 || !sftp_.Entries()[selected.front()].pathSafe) return;
    const SftpEntry entry = sftp_.Entries()[selected.front()];
    std::wstring name;
    if (PromptSftpValue(L"重命名", L"新名称", entry.name,
            SftpInputPurpose::Name, name) && name != entry.name) {
        if (std::any_of(sftp_.Entries().begin(), sftp_.Entries().end(),
                [&name](const SftpEntry& other) { return other.name == name; })) {
            AppendStatus(L"远端已存在同名项目。", true);
            return;
        }
        if (activeSession_ && activeSession_->id == sessionId) StartSftpMutation(SftpMutationKind::Rename,
            {JoinSftpRemotePath(sourceDirectory, entry.name),
             JoinSftpRemotePath(sourceDirectory, name)});
    }
}

void MainWindow::DeleteSelectedSftpEntries() {
    if (!activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto sourceDirectory = sftp_.Directory();
    const std::vector<size_t> selected = SelectedSftpIndices();
    if (sftp_.Busy() || selected.empty()) return;
    if (std::any_of(selected.begin(), selected.end(), [this](size_t index) {
            return !sftp_.Entries()[index].pathSafe || sftp_.Entries()[index].symlink;
        })) {
        AppendStatus(L"所选项目含有无法安全修改权限的名称或符号链接。", true);
        return;
    }
    std::vector<std::wstring> paths;
    std::vector<bool> directories;
    std::wstring prompt = L"确定删除以下远端项目？\n\n";
    for (size_t index : selected) {
        const SftpEntry& entry = sftp_.Entries()[index];
        const std::wstring path = JoinSftpRemotePath(sourceDirectory, entry.name);
        paths.push_back(path);
        directories.push_back(entry.directory);
        prompt += path + L"\n";
    }
    if (std::any_of(directories.begin(), directories.end(), [](bool value) { return value; }))
        prompt += L"\n文件夹仅在为空时才能删除。";
    if (MessageBoxW(window_, prompt.c_str(), L"删除远端项目",
            MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK)
        if (activeSession_ && activeSession_->id == sessionId) StartSftpMutation(SftpMutationKind::Delete, paths, L"", directories);
}

void MainWindow::ChangeSelectedSftpMode() {
    if (!activeSession_) return;
    const auto sessionId = activeSession_->id;
    const auto sourceDirectory = sftp_.Directory();
    const std::vector<size_t> selected = SelectedSftpIndices();
    if (sftp_.Busy() || selected.empty()) return;
    if (std::any_of(selected.begin(), selected.end(), [this](size_t index) {
            return !sftp_.Entries()[index].pathSafe;
        })) {
        AppendStatus(L"所选项目含有无法安全操作的远端名称。", true);
        return;
    }
    std::wstring mode = L"644";
    if (selected.size() == 1 && sftp_.Entries()[selected.front()].directory) mode = L"755";
    std::vector<std::wstring> paths;
    for (size_t index : selected)
        paths.push_back(JoinSftpRemotePath(sourceDirectory, sftp_.Entries()[index].name));
    if (!PromptSftpValue(L"修改权限", L"权限（八进制，如 644）", mode,
            SftpInputPurpose::Mode, mode)) return;
    if (activeSession_ && activeSession_->id == sessionId) StartSftpMutation(SftpMutationKind::ChangeMode, paths, mode);
}

void MainWindow::CopySelectedSftpPaths() {
    const std::vector<size_t> selected = SelectedSftpIndices();
    std::wstring text;
    for (size_t index : selected) {
        if (!text.empty()) text += L"\r\n";
        text += JoinSftpRemotePath(sftp_.Directory(), sftp_.Entries()[index].name);
    }
    if (SetClipboardText(window_, text)) AppendStatus(L"远端路径已复制", false);
}

void MainWindow::EnterSelectedSftpDirectoryInTerminal() {
    const std::vector<size_t> selected = SelectedSftpIndices();
    if (selected.size() != 1 || !activeSession_) return;
    const SftpEntry entry = sftp_.Entries()[selected.front()];
    if ((!entry.directory && !entry.symlink) || !entry.pathSafe) return;
    const std::wstring path = JoinSftpRemotePath(sftp_.Directory(), entry.name);
    const std::wstring text = L"cd -- " + QuoteShellArgument(path) + SelectedLineEnding();
    const std::string encoded = EncodeTerminalText(text);
    const Bytes bytes(encoded.begin(), encoded.end());
    if (SendBytesToActive(bytes, false))
        AppendStatus(L"已在终端进入该目录", false);
}

void MainWindow::StartSftpMutation(SftpMutationKind kind,
    const std::vector<std::wstring>& paths, const std::wstring& value, const std::vector<bool>& directories) {
    if (closing_ || sftp_.Busy() || !activeSession_ || paths.empty()) return;
    SetSftpBusy(true);
    AppendStatus(L"正在执行 SFTP 操作…", false);
    if (!sftp_.Mutate(activeSession_->id, SftpEndpoint(*activeSession_), kind, paths, value, directories)) {
        SetSftpBusy(sftp_.Busy()); AppendStatus(L"无法启动 SFTP 文件操作。", true);
    }
}

bool MainWindow::PromptSftpValue(const std::wstring& title, const std::wstring& label,
    const std::wstring& initialValue, SftpInputPurpose purpose, std::wstring& value, HWND owner) {
    pendingSftpInputTitle_ = title;
    pendingSftpInputLabel_ = label;
    pendingSftpInputValue_ = initialValue;
    pendingSftpInputError_.clear();
    pendingSftpInputPurpose_ = purpose;
    if (UiDialogBoxOwned(instance_, MAKEINTRESOURCEW(IDD_SFTP_INPUT), owner ? owner : window_, SftpInputDialogProc,
                         reinterpret_cast<LPARAM>(this)) != IDOK)
        return false;
    value = pendingSftpInputValue_;
    return true;
}

void MainWindow::HandleSftpMessage(LPARAM) {
    auto result = sftp_.TakeResult();
    if (!result) return;
    const bool transfer = result->kind == SftpMessageKind::Upload ||
        result->kind == SftpMessageKind::Download;
    if (transfer) {
        sftp_.Finish(*result, nullptr, false);
        SessionState* session = FindSession(result->sessionId);
        if (session == activeSession_) {
            const std::wstring action = result->kind == SftpMessageKind::Upload ? L"上传" : L"下载";
            AppendStatus(result->success ? L"文件" + action + L"完成" :
                (result->error.empty() ? L"文件" + action + L"失败" : result->error),
                !result->success && !result->canceled);
        } else if (session && session->logger) {
            session->logger->WriteStatus(result->success ? L"SFTP 传输完成" : result->error);
        }
        RefreshSftpTransferList();
        StartNextSftpTransfer();
        RefreshPendingSftpDirectory();
        return;
    }

    SessionState* session = FindSession(result->sessionId);
    const bool learnedHomeDirectory = sftp_.Finish(*result, session, session && session == activeSession_);
    SetSftpBusy(sftp_.Busy());
    if (!session) {
        if (activeSession_ && selectedMode_ == 0 && !sftp_.Busy() && !RefreshPendingSftpDirectory())
            RefreshSftp(activeSession_->sftpDirectory);
        return;
    }
    const bool active = session == activeSession_;
    const auto followDirectory = result->kind == SftpMessageKind::List ?
        std::exchange(session->sftpFollowInFlight, {}) : std::wstring{};
    if (!result->success) {
        const std::wstring message = result->error.empty() ? L"SFTP 操作失败" : result->error;
        if (result->kind == SftpMessageKind::List) {
            session->sftpInitialLoad = SftpInitialLoadState::Failed;
            session->sftpLastError = message;
        }
        if (!followDirectory.empty() && !result->canceled && followDirectory == session->terminalDirectory) {
            session->failedSftpFollowDirectory = followDirectory;
        }
        if (active) {
            if (sftpPanelVisible_) RefreshSftpList();
            if (!followDirectory.empty() && !result->canceled) {
                AppendStatus(L"终端目录在当前 SFTP 会话中不可访问（" + followDirectory + L"）：" + message, true);
            } else {
                AppendStatus(message, true);
            }
        } else if (session->logger) session->logger->WriteStatus(message);
        if (!RefreshPendingSftpDirectory() && active && result->kind == SftpMessageKind::Mutation) {
            RefreshSftp(sftp_.Directory());
        } else if (activeSession_ && selectedMode_ == 0 && !sftp_.Busy() &&
                   activeSession_->sftpInitialLoad == SftpInitialLoadState::Pending) {
            activeSession_->sftpInitialLoad = SftpInitialLoadState::NotStarted;
            RefreshSftp(activeSession_->sftpDirectory);
        }
        return;
    }
    if (result->kind == SftpMessageKind::List) {
        session->sftpInitialLoad = SftpInitialLoadState::Loaded;
        session->sftpLastError.clear();
        if (session->sftpDirectory == session->failedSftpFollowDirectory)
            session->failedSftpFollowDirectory.clear();
        if (active) {
            RefreshSftpList();
            AppendStatus(sftp_.Entries().empty() ? L"SFTP 目录已刷新（目录为空）" : L"SFTP 目录已刷新", false);
        }
        if (learnedHomeDirectory && session->pendingSftpDirectory.empty())
            SyncSftpDirectoryFromTerminal(*session);
        if (!RefreshPendingSftpDirectory() && activeSession_ && selectedMode_ == 0 && !sftp_.Busy() &&
            (!active || activeSession_->sftpInitialLoad == SftpInitialLoadState::Pending)) {
            if (activeSession_->sftpInitialLoad == SftpInitialLoadState::Pending)
                activeSession_->sftpInitialLoad = SftpInitialLoadState::NotStarted;
            RefreshSftp(activeSession_->sftpDirectory);
        }
    } else if (result->kind == SftpMessageKind::Mutation && active) {
        AppendStatus(L"SFTP 操作完成", false);
        if (!RefreshPendingSftpDirectory()) RefreshSftp(sftp_.Directory());
    } else {
        RefreshPendingSftpDirectory();
    }
}

INT_PTR CALLBACK MainWindow::SftpInputDialogProc(
    HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        self = reinterpret_cast<MainWindow*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
        ApplyDarkTitleBar(dialog, self->darkMode_);
        for (HWND child = GetWindow(dialog, GW_CHILD); child;
             child = GetWindow(child, GW_HWNDNEXT)) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(self->uiFont_), TRUE);
            wchar_t className[32]{};
            GetClassNameW(child, className, static_cast<int>(std::size(className)));
            if (_wcsicmp(className, L"Edit") == 0) {
                PrepareDialogEditField(dialog, child, self);
                SetWindowSubclass(child, DialogControlSubclassProc, 1,
                    reinterpret_cast<DWORD_PTR>(self));
            } else if (_wcsicmp(className, L"Button") == 0) {
                SetWindowSubclass(child, ButtonSubclassProc, 1,
                    reinterpret_cast<DWORD_PTR>(self));
            }
        }
        SetWindowTextW(dialog, self->pendingSftpInputTitle_.c_str());
        SetDlgItemTextW(dialog, IDC_SFTP_INPUT_LABEL, self->pendingSftpInputLabel_.c_str());
        SetDlgItemTextW(dialog, IDC_SFTP_INPUT, self->pendingSftpInputValue_.c_str());
        SetDlgItemTextW(dialog, IDC_SFTP_INPUT_ERROR, L"");
        FitDialogLabels(dialog);
        SendDlgItemMessageW(dialog, IDC_SFTP_INPUT, EM_LIMITTEXT,
            self->pendingSftpInputPurpose_ == SftpInputPurpose::Mode ? 4
            : self->pendingSftpInputPurpose_ == SftpInputPurpose::Path ? 1024
            : self->pendingSftpInputPurpose_ == SftpInputPurpose::CardTitle ? 64
                                                                           : 255, 0);
        SendDlgItemMessageW(dialog, IDC_SFTP_INPUT, EM_SETMARGINS,
            EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        CenterOnOwner(dialog, self->window_);
        SetFocus(GetDlgItem(dialog, IDC_SFTP_INPUT));
        SendDlgItemMessageW(dialog, IDC_SFTP_INPUT, EM_SETSEL, 0, -1);
        return FALSE;
    }
    if (!self) return FALSE;
    if (message == WM_ERASEBKGND) {
        RECT client{};
        GetClientRect(dialog, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, self->panelBrush_);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC ||
        message == WM_CTLCOLOREDIT || message == WM_CTLCOLORBTN) {
        const Palette colors = Colors(self->darkMode_);
        HDC dc = reinterpret_cast<HDC>(wParam);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetDlgCtrlID(control) == IDC_SFTP_INPUT_ERROR ?
            colors.danger : colors.text);
        if (message == WM_CTLCOLOREDIT) {
            SetBkColor(dc, colors.terminal);
            return reinterpret_cast<INT_PTR>(self->terminalBrush_);
        }
        SetBkColor(dc, colors.panel);
        return reinterpret_cast<INT_PTR>(self->panelBrush_);
    }
    if (message == WM_DRAWITEM) {
        self->DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_CLOSE) {
        UiEndOwnedDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const int id = LOWORD(wParam);
        if (id == IDC_SFTP_INPUT && HIWORD(wParam) == EN_CHANGE) {
            const std::wstring rawValue = ControlText(GetDlgItem(dialog, IDC_SFTP_INPUT));
            const std::wstring value = self->pendingSftpInputPurpose_ == SftpInputPurpose::Mode ?
                Trim(rawValue) : rawValue;
            bool valid = !value.empty();
            if (self->pendingSftpInputPurpose_ == SftpInputPurpose::Mode) {
                valid = (value.size() == 3 || value.size() == 4) &&
                    std::all_of(value.begin(), value.end(), [](wchar_t character) {
                        return character >= L'0' && character <= L'7';
                    });
            } else if (self->pendingSftpInputPurpose_ == SftpInputPurpose::Path) {
                valid = !value.empty() && value.find_first_of(L"\r\n\x001A") == std::wstring::npos && (value.front() == L'/' || value == L"~" || value.rfind(L"~/", 0) == 0);
            } else if (self->pendingSftpInputPurpose_ == SftpInputPurpose::CardTitle) {
                valid = value.find_first_of(L"\r\n\x001A") == std::wstring::npos;
            } else {
                valid = !value.empty() && value != L"." && value != L".." &&
                    value.find_first_of(L"/\r\n\x001A") == std::wstring::npos;
            }
            EnableWindow(GetDlgItem(dialog, IDOK), valid);
            SetDlgItemTextW(dialog, IDC_SFTP_INPUT_ERROR, L"");
        FitDialogLabels(dialog);
            InvalidateRect(GetDlgItem(dialog, IDOK), nullptr, FALSE);
            InvalidateRect(GetDlgItem(dialog, IDC_SFTP_INPUT_ERROR), nullptr, TRUE);
            return TRUE;
        }
        if (id == IDOK) {
            const std::wstring rawValue = ControlText(GetDlgItem(dialog, IDC_SFTP_INPUT));
            const std::wstring value = self->pendingSftpInputPurpose_ == SftpInputPurpose::Mode ?
                Trim(rawValue) : rawValue;
            std::wstring error;
            if (self->pendingSftpInputPurpose_ == SftpInputPurpose::Mode) {
                if ((value.size() != 3 && value.size() != 4) ||
                    !std::all_of(value.begin(), value.end(), [](wchar_t character) {
                        return character >= L'0' && character <= L'7';
                    }))
                    error = L"请输入三位或四位八进制权限，例如 644。";
            } else if (self->pendingSftpInputPurpose_ == SftpInputPurpose::Path) {
                if (value.empty() || value.find_first_of(L"\r\n\x001A") != std::wstring::npos || !(value.front() == L'/' || value == L"~" || value.rfind(L"~/", 0) == 0)) error = L"请输入绝对路径或 ~/ 路径";
            } else if (self->pendingSftpInputPurpose_ == SftpInputPurpose::CardTitle) {
                if (value.find_first_of(L"\r\n\x001A") != std::wstring::npos) error = L"卡片名称不能包含换行或控制字符。";
            } else if (value.empty()) {
                error = L"名称不能为空。";
            } else if (value == L"." || value == L".." ||
                value.find_first_of(L"/\r\n\x001A") != std::wstring::npos) {
                error = L"名称不能是 .、..，也不能包含 /、换行或 Ctrl-Z。";
            }
            if (!error.empty()) {
                SetDlgItemTextW(dialog, IDC_SFTP_INPUT_ERROR, error.c_str());
                InvalidateRect(GetDlgItem(dialog, IDC_SFTP_INPUT_ERROR), nullptr, TRUE);
                return TRUE;
            }
            self->pendingSftpInputValue_ = value;
            UiEndOwnedDialog(dialog, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            UiEndOwnedDialog(dialog, IDCANCEL);
            return TRUE;
        }
    }
    return FALSE;
}

std::wstring MainWindow::DefaultCommandsPath() const {
#ifdef SERIALCTL_AI_TESTING
    if (!fixtureConfigDirectory_.empty()) return JoinLocalPath(fixtureConfigDirectory_, L"commands.txt");
#endif
    wchar_t appData[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appData))) return L"commands.txt";
    std::wstring directory = std::wstring(appData) + L"\\SerialCtl";
    SHCreateDirectoryExW(nullptr, directory.c_str(), nullptr);
    return directory + L"\\commands.txt";
}

std::wstring MainWindow::InitialCommandDirectory() {
    if (!commandDirectory_.empty()) return commandDirectory_;
    const std::wstring statePath = DirectoryOf(DefaultCommandsPath()) + L"\\last-directory.txt";
    FILE* file = nullptr;
    if (_wfopen_s(&file, statePath.c_str(), L"rb") == 0 && file) {
        fseek(file, 0, SEEK_END);
        const long size = ftell(file);
        fseek(file, 0, SEEK_SET);
        if (size < 0 || size > 4 * 1024 * 1024) { fclose(file); return {}; }
    std::string bytes(static_cast<size_t>(size), '\0');
        if (!bytes.empty() && fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) { fclose(file); return {}; }
        fclose(file);
        commandDirectory_ = Trim(MultiByteToWide(
            reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), CP_UTF8));
        const DWORD attributes = GetFileAttributesW(commandDirectory_.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return commandDirectory_;
        commandDirectory_.clear();
    }
    wchar_t modulePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath))))
        commandDirectory_ = DirectoryOf(modulePath);
    return commandDirectory_;
}

void MainWindow::RememberCommandDirectory(const std::wstring& selectedPath) {
    commandDirectory_ = DirectoryOf(selectedPath);
    if (commandDirectory_.empty()) return;
    const std::wstring statePath = DirectoryOf(DefaultCommandsPath()) + L"\\last-directory.txt";
    FILE* file = nullptr;
    if (_wfopen_s(&file, statePath.c_str(), L"wb") != 0 || !file) return;
    const std::string bytes = WideToMultiByte(commandDirectory_, CP_UTF8);
    fwrite(bytes.data(), 1, bytes.size(), file);
    fclose(file);
}

std::wstring MainWindow::NotebookPath() const { return DirectoryOf(DefaultCommandsPath()) + L"\\command-notebook.txt"; }
void MainWindow::LoadCommands() {
    std::wstring text, error;
    if (GetFileAttributesW(NotebookPath().c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!ReadCommandDocument(NotebookPath(), text, error)) { macro_.ProtectFile(true); AppendStatus(error, true); return; }
    } else {
        if (GetFileAttributesW(DefaultCommandsPath().c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (!ReadCommandDocument(DefaultCommandsPath(), text, error)) { macro_.ProtectFile(true); AppendStatus(error, true); return; }
            // Legacy syntax remains readable and is never sent as a device command.
        } else text = L"# 帮助\r\nhelp\r\n\r\n# 启动信息\r\nprintenv\r\nmmc list\r\n";
        if (!WriteCommandDocument(NotebookPath(), text, error)) { macro_.ProtectFile(true); AppendStatus(error,true); }
    }
    notebook_.SetText(text);
}
bool MainWindow::SaveCommands() {
    if (macro_.FileProtected()) { AppendStatus(L"命令文件读取失败，原文件已保护；请导入有效文件",true); return false; }
    std::wstring error;
    if (!WriteCommandDocument(NotebookPath(), notebook_.Text(), error)) { AppendStatus(error,true); return false; }
    commandSourcePath_ = NotebookPath();
    notebook_.SetName(L"命令笔记.txt");
    notebook_.Saved(); macro_.MarkSaved(); UpdateCommandActions(); AppendStatus(L"命令笔记已保存",false); return true;
}
void MainWindow::MarkCommandsDirty() { macro_.MarkDirty(); UpdateCommandActions(); }
bool MainWindow::LoadCommandsFromFile(const std::wstring& path,std::wstring& error) {return macro_.LoadFile(path,error);}
bool MainWindow::SaveCommandsToFile(const std::wstring& path,std::wstring& error) const {return WriteCommandDocument(path,notebook_.Text(),error);}
void MainWindow::RefreshCommandList() { UpdateCommandActions(); }
void MainWindow::UpdateCommandActions() {
    if (!commandList_) return;
    const auto transfer=xfer_.State();
    notebook_.State(activeSession_ && !activeSession_->disconnecting && !activeSession_->disconnected &&
        connection_ && connection_->IsConnected() && connection_->IsAuthenticated() && !(transfer.busy && transfer.session == activeSession_->id),
        macro_.Running());
}

void MainWindow::UpdateCommandDrag(POINT point, bool edgeScroll) {
    if (draggingCommandIndex_ < 0 || !commandDragGhost_) return;
    RECT client{}; GetClientRect(commandList_, &client);
    const bool wasInside = commandDragInside_;
    commandDragInside_ = PointInRect(client, point);
    bool scrolled = false;
    if (edgeScroll && commandDragInside_) {
        const int top = static_cast<int>(SendMessageW(commandList_, LB_GETTOPINDEX, 0, 0));
        const int rowHeight = std::max(1, static_cast<int>(SendMessageW(commandList_, LB_GETITEMHEIGHT, 0, 0)));
        const int visibleRows = std::max(1, static_cast<int>(client.bottom / rowHeight));
        const int lastTop = std::max(0, static_cast<int>(macro_.Items().size()) - visibleRows);
        const int next = point.y < Ui::Scale(28) ? std::max(0, top - 1) :
            point.y > client.bottom - Ui::Scale(28) ? std::min(lastTop, top + 1) : top;
        if (next != top) {
            SendMessageW(commandList_, LB_SETTOPINDEX, next, 0);
            scrolled = true;
        }
    }
    const int previousInsertion = commandInsertIndex_;
    const int previousDrop = commandDropIndex_;
    if (commandDragInside_ && !macro_.Items().empty()) {
        const DWORD hit = static_cast<DWORD>(SendMessageW(commandList_, LB_ITEMFROMPOINT, 0,
            MAKELPARAM(point.x, point.y)));
        const int row = std::min<int>(LOWORD(hit), static_cast<int>(macro_.Items().size()) - 1);
        RECT item{};
        if (SendMessageW(commandList_, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
            commandInsertIndex_ = row + (point.y >= (item.top + item.bottom) / 2 ? 1 : 0);
            commandDropIndex_ = commandInsertIndex_ - (commandInsertIndex_ > draggingCommandIndex_ ? 1 : 0);
            commandDropIndex_ = std::clamp(commandDropIndex_, 0, static_cast<int>(macro_.Items().size()) - 1);
        }
    }
    POINT screen = point;
    ClientToScreen(commandList_, &screen);
    RECT old{}; GetWindowRect(commandDragGhost_, &old);
    const int x = screen.x - commandDragGrab_.x, y = screen.y - commandDragGrab_.y;
    if (!IsWindowVisible(commandDragGhost_) || old.left != x || old.top != y) {
        SetWindowPos(commandDragGhost_, HWND_TOP, x, y, 0, 0,
            SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    if (wasInside != commandDragInside_ || previousDrop != commandDropIndex_)
        InvalidateRect(commandDragGhost_, nullptr, FALSE);
    if (scrolled) {
        InvalidateRect(commandList_, nullptr, FALSE);
    } else if (previousInsertion != commandInsertIndex_ || wasInside != commandDragInside_) {
        for (int insertion : {previousInsertion, commandInsertIndex_}) {
            if (insertion < 0 || macro_.Items().empty()) continue;
            RECT row{};
            const int index = std::min(insertion, static_cast<int>(macro_.Items().size()) - 1);
            if (SendMessageW(commandList_, LB_GETITEMRECT, index, reinterpret_cast<LPARAM>(&row)) != LB_ERR)
                InvalidateRect(commandList_, &row, FALSE);
        }
    }
}

void MainWindow::EndCommandDrag(bool commit) {
    if (draggingCommandIndex_ < 0 && pendingCommandDragIndex_ < 0) return;
    const int from = draggingCommandIndex_, to = commandDropIndex_;
    draggingCommandIndex_ = commandDropIndex_ = pendingCommandDragIndex_ = commandInsertIndex_ = -1;
    KillTimer(commandList_, CommandDragTimerId);
    if (commandDragGhost_) { DestroyWindow(commandDragGhost_); commandDragGhost_ = nullptr; }
    if (GetCapture() == commandList_) ReleaseCapture();
    if (commit && from >= 0 && to >= 0) MoveCommand(static_cast<size_t>(from), static_cast<size_t>(to));
    InvalidateRect(commandList_, nullptr, FALSE);
}

void MainWindow::MoveCommand(size_t from, size_t to) {
    if (!macro_.Move(from, to)) return;
    RefreshCommandList();
    SendMessageW(commandList_, LB_SETCURSEL, static_cast<WPARAM>(to), 0);
    UpdateCommandActions();
    AppendStatus(L"命令顺序已更新", false);
}

void MainWindow::ImportCommands() {
    if (macro_.RunningIndex() >= 0) return;
    wchar_t path[MAX_PATH]{};
    const std::wstring initialDirectory = InitialCommandDirectory();
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window_;
    dialog.lpstrFilter = L"命令文本 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.lpstrInitialDir = initialDirectory.empty() ? nullptr : initialDirectory.c_str();
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return;
    ImportCommandFile(path);
}

void MainWindow::ImportCommandFile(const std::wstring& path) {
    if (macro_.RunningIndex() >= 0 || path.empty()) return;
    if (macro_.Dirty() || notebook_.Dirty()) {
        const int choice = MessageBoxW(window_, L"当前命令尚未保存。导入前是否保存？", L"导入命令", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (choice == IDCANCEL || (choice == IDYES && !SaveCommands())) return;
    }
    RememberCommandDirectory(path);
    std::wstring error;
    std::wstring text;
    if (!ReadCommandDocument(path, text, error)) { AppendStatus(error, true); return; }
    if (macro_.FileProtected()) {
        const auto backup = NotebookPath() + L".unreadable-" + std::to_wstring(GetTickCount64()) + L".bak";
        if (GetFileAttributesW(NotebookPath().c_str()) != INVALID_FILE_ATTRIBUTES && !CopyFileW(NotebookPath().c_str(),backup.c_str(),TRUE)) { AppendStatus(L"无法备份原笔记，尚未允许覆盖",true); return; }
        macro_.ProtectFile(false);
    }
    notebook_.SetText(text,true);
    commandSourcePath_ = path;
    notebook_.SetName(path.substr(path.find_last_of(L"\\/")+1));
    RefreshCommandList();
    AppendStatus(L"已导入常用命令。", false);
}

void MainWindow::ExportCommands() {
    wchar_t path[MAX_PATH] = L"常用命令.txt";
    const std::wstring initialDirectory = InitialCommandDirectory();
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window_;
    dialog.lpstrFilter = L"命令文本 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.lpstrInitialDir = initialDirectory.empty() ? nullptr : initialDirectory.c_str();
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return;
    RememberCommandDirectory(path);
    std::wstring error;
    if (!SaveCommandsToFile(path, error)) { AppendStatus(error, true); return; }
    AppendStatus(L"常用命令已导出。", false);
}

void MainWindow::CreateCommandDialogStep(HWND dialog, const std::wstring& text) {
    const size_t index = commandDialogStepEdits_.size();
    HWND edit = nullptr;
    HWND remove = nullptr;
    if (index == 0) {
        edit = GetDlgItem(dialog, IDC_COMMAND_TEXT);
        remove = GetDlgItem(dialog, IDC_COMMAND_REMOVE_BASE);
    } else {
        edit = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 1, 1, dialog,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_COMMAND_STEP_BASE + index)),
            instance_, nullptr);
        remove = CreateWindowExW(0, L"BUTTON", L"删除",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 1, 1, dialog,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_COMMAND_REMOVE_BASE + index)),
            instance_, nullptr);
        SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        SendMessageW(remove, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
        PrepareDialogEditField(dialog, edit, this);
        SetWindowSubclass(edit, DialogControlSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
        SetWindowSubclass(remove, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    SendMessageW(edit, EM_LIMITTEXT, 4096, 0);
    SetWindowTextW(edit, text.c_str());
    commandDialogStepEdits_.push_back(edit);
    commandDialogRemoveButtons_.push_back(remove);
}

void MainWindow::ResetCommandDialogSteps(HWND dialog, const std::vector<std::wstring>& commands) {
    for (size_t index = 1; index < commandDialogStepEdits_.size(); ++index) {
        HWND frame = reinterpret_cast<HWND>(GetPropW(commandDialogStepEdits_[index], Ui::FieldFrameProperty));
        if (frame) DestroyWindow(frame);
        DestroyWindow(commandDialogStepEdits_[index]);
        DestroyWindow(commandDialogRemoveButtons_[index]);
    }
    commandDialogStepEdits_.clear();
    commandDialogRemoveButtons_.clear();
    if (commands.empty()) {
        CreateCommandDialogStep(dialog, L"");
    } else {
        for (const std::wstring& command : commands) CreateCommandDialogStep(dialog, command);
    }
}

void MainWindow::LayoutCommandDialog(HWND dialog) {
    UiRedrawScope redraw(dialog);
    UiDialogViewport::Reset(dialog);
    constexpr int DialogWidth = 238;
    constexpr int Margin = 12;
    constexpr int StepTop = 58;
    constexpr int StepStride = 18;
    constexpr int FieldWidth = 174;
    constexpr int ActionLeft = 194;
    constexpr int ActionWidth = 32;
    const int stepCount = static_cast<int>(commandDialogStepEdits_.size());
    const bool macro = stepCount > 1;

    MoveDialogItemDlu(dialog, IDC_COMMAND_NAME, Margin, 22, DialogWidth - Margin * 2, 14);
    for (int index = 0; index < stepCount; ++index) {
        const int y = StepTop + index * StepStride;
        const int columnLeft = 0;
        MoveDialogItemDlu(dialog, GetDlgCtrlID(commandDialogStepEdits_[static_cast<size_t>(index)]),
            Margin + columnLeft, y, macro ? FieldWidth : 214, 14);
        MoveDialogItemDlu(dialog, GetDlgCtrlID(commandDialogRemoveButtons_[static_cast<size_t>(index)]),
            ActionLeft + columnLeft, y, ActionWidth, 14);
        ShowWindow(commandDialogRemoveButtons_[static_cast<size_t>(index)], macro ? SW_SHOW : SW_HIDE);

        HWND field = reinterpret_cast<HWND>(GetPropW(
            commandDialogStepEdits_[static_cast<size_t>(index)], Ui::FieldFrameProperty));
        if (field) {
            RECT fieldRect{};
            RECT buttonRect{};
            GetWindowRect(field, &fieldRect);
            GetWindowRect(commandDialogRemoveButtons_[static_cast<size_t>(index)], &buttonRect);
            MapWindowPoints(HWND_DESKTOP, dialog, reinterpret_cast<POINT*>(&fieldRect), 2);
            SetWindowPos(commandDialogRemoveButtons_[static_cast<size_t>(index)], nullptr,
                fieldRect.right + Ui::Space, fieldRect.top, buttonRect.right - buttonRect.left,
                fieldRect.bottom - fieldRect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    const int addY = StepTop + stepCount * StepStride;
    MoveDialogItemDlu(dialog, IDC_COMMAND_ADD_STEP, Margin, addY, 72, 14);
    const int intervalLabelY = addY + 22;
    const int intervalFieldY = intervalLabelY + 12;
    ShowDialogItem(dialog, IDC_COMMAND_INTERVAL_LABEL, macro);
    ShowDialogItem(dialog, IDC_COMMAND_INTERVAL, macro);
    if (macro) {
        MoveDialogItemDlu(dialog, IDC_COMMAND_INTERVAL_LABEL, Margin, intervalLabelY, 110, 10);
        MoveDialogItemDlu(dialog, IDC_COMMAND_INTERVAL, Margin, intervalFieldY, 214, 14);
    }
    const int errorY = macro ? intervalFieldY + 18 : addY + 22;
    const int buttonY = errorY + 20;
    MoveDialogItemDlu(dialog, IDC_COMMAND_ERROR, Margin, errorY, 214, 18);
    MoveDialogItemDlu(dialog, IDCANCEL, DialogWidth - 156, buttonY, 68, 18);
    MoveDialogItemDlu(dialog, IDOK, DialogWidth - 80, buttonY, 68, 18);
    ResizeDialogClientDlu(dialog, DialogWidth, buttonY + 26);
    FitDialogLabels(dialog);
    UiDialogViewport::Fit(dialog, Ui::Dpi);
    EnableWindow(GetDlgItem(dialog, IDC_COMMAND_ADD_STEP),
        commandDialogStepEdits_.size() < MaximumCommandSteps);
    InvalidateRect(GetDlgItem(dialog, IDC_COMMAND_ADD_STEP), nullptr, FALSE);
    RedrawWindow(dialog, nullptr, nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void MainWindow::UpdateCommandDialogValidation(HWND dialog) {
    bool valid = !commandDialogStepEdits_.empty();
    for (HWND edit : commandDialogStepEdits_)
        valid = valid && !Trim(ControlText(edit)).empty();
    if (commandDialogStepEdits_.size() > 1) {
        const DWORD interval = ParsePositive(Trim(ControlText(GetDlgItem(dialog, IDC_COMMAND_INTERVAL))));
        valid = valid && interval > 0 && interval <= MaximumCommandIntervalMs;
    }
    EnableWindow(GetDlgItem(dialog, IDOK), valid);
    InvalidateRect(GetDlgItem(dialog, IDOK), nullptr, FALSE);
}

INT_PTR CALLBACK MainWindow::CommandDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG) {
        self = reinterpret_cast<MainWindow*>(lParam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(self));
        ApplyDarkTitleBar(dialog, self->darkMode_);
        for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(self->uiFont_), TRUE);
            wchar_t className[32]{};
            GetClassNameW(child, className, static_cast<int>(std::size(className)));
            if (_wcsicmp(className, L"Edit") == 0) {
                PrepareDialogEditField(dialog, child, self);
                SetWindowSubclass(child, DialogControlSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
                SetWindowPos(child, nullptr, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            } else if (_wcsicmp(className, L"Button") == 0) {
                SetWindowSubclass(child, ButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(self));
            }
        }
        SendDlgItemMessageW(dialog, IDC_COMMAND_NAME, EM_LIMITTEXT, 128, 0);
        SendDlgItemMessageW(dialog, IDC_COMMAND_INTERVAL, EM_LIMITTEXT, 5, 0);
        SetDlgItemTextW(dialog, IDC_COMMAND_NAME, self->pendingCommand_.name.c_str());
        SetDlgItemTextW(dialog, IDC_COMMAND_INTERVAL,
            std::to_wstring(self->pendingCommand_.intervalMs).c_str());
        SetDlgItemTextW(dialog, IDC_COMMAND_ERROR, L"");
        SetWindowTextW(dialog, self->editingCommandIndex_ >= 0 ? L"编辑常用命令" : L"添加常用命令");
        self->ResetCommandDialogSteps(dialog, self->pendingCommand_.commands);
        self->LayoutCommandDialog(dialog);
        self->UpdateCommandDialogValidation(dialog);
        CenterOnOwner(dialog, self->window_);
        return TRUE;
    }
    if (!self) return FALSE;
    if (message == WM_ERASEBKGND) {
        RECT client{};
        GetClientRect(dialog, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client, self->panelBrush_);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT ||
        message == WM_CTLCOLORBTN) {
        const Palette colors = Colors(self->darkMode_);
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, TRANSPARENT);
        const HWND control = reinterpret_cast<HWND>(lParam);
        SetTextColor(dc, GetDlgCtrlID(control) == IDC_COMMAND_ERROR ? colors.danger : colors.text);
        if (message == WM_CTLCOLOREDIT) {
            SetBkColor(dc, colors.terminal);
            return reinterpret_cast<INT_PTR>(self->terminalBrush_);
        }
        SetBkColor(dc, colors.panel);
        return reinterpret_cast<INT_PTR>(self->panelBrush_);
    }
    if (message == WM_DRAWITEM) {
        self->DrawOwnerItem(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_CLOSE) {
        UiEndOwnedDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        const HWND source = reinterpret_cast<HWND>(lParam);
        const bool stepEdit = std::find(self->commandDialogStepEdits_.begin(),
            self->commandDialogStepEdits_.end(), source) != self->commandDialogStepEdits_.end();
        if (notification == EN_CHANGE && (stepEdit || id == IDC_COMMAND_INTERVAL)) {
            SetDlgItemTextW(dialog, IDC_COMMAND_ERROR, L"");
            self->UpdateCommandDialogValidation(dialog);
            InvalidateRect(GetDlgItem(dialog, IDC_COMMAND_ERROR), nullptr, TRUE);
            return TRUE;
        }
        if (id == IDC_COMMAND_ADD_STEP && notification == BN_CLICKED) {
            if (self->commandDialogStepEdits_.size() >= MaximumCommandSteps) return TRUE;
            self->CreateCommandDialogStep(dialog, L"");
            self->LayoutCommandDialog(dialog);
            self->UpdateCommandDialogValidation(dialog);
            CenterOnOwner(dialog, self->window_);
            SetFocus(self->commandDialogStepEdits_.back());
            return TRUE;
        }
        if (id >= IDC_COMMAND_REMOVE_BASE &&
            id < IDC_COMMAND_REMOVE_BASE + static_cast<int>(MaximumCommandSteps) &&
            notification == BN_CLICKED) {
            const size_t index = static_cast<size_t>(id - IDC_COMMAND_REMOVE_BASE);
            if (self->commandDialogStepEdits_.size() <= 1 || index >= self->commandDialogStepEdits_.size())
                return TRUE;
            std::vector<std::wstring> commands;
            commands.reserve(self->commandDialogStepEdits_.size() - 1);
            for (size_t step = 0; step < self->commandDialogStepEdits_.size(); ++step) {
                if (step != index) commands.push_back(ControlText(self->commandDialogStepEdits_[step]));
            }
            self->ResetCommandDialogSteps(dialog, commands);
            self->LayoutCommandDialog(dialog);
            self->UpdateCommandDialogValidation(dialog);
            CenterOnOwner(dialog, self->window_);
            SetFocus(self->commandDialogStepEdits_[std::min(index, self->commandDialogStepEdits_.size() - 1)]);
            return TRUE;
        }
        if (id == IDOK) {
            std::vector<std::wstring> commands;
            commands.reserve(self->commandDialogStepEdits_.size());
            for (size_t index = 0; index < self->commandDialogStepEdits_.size(); ++index) {
                std::wstring command = Trim(ControlText(self->commandDialogStepEdits_[index]));
                if (command.empty()) {
                    SetDlgItemTextW(dialog, IDC_COMMAND_ERROR,
                        (L"第 " + std::to_wstring(index + 1) + L" 条指令不能为空。").c_str());
                    SetFocus(self->commandDialogStepEdits_[index]);
                    InvalidateRect(GetDlgItem(dialog, IDC_COMMAND_ERROR), nullptr, TRUE);
                    return TRUE;
                }
                commands.push_back(std::move(command));
            }
            std::uint32_t intervalMs = DefaultCommandIntervalMs;
            if (commands.size() > 1) {
                const DWORD value = ParsePositive(Trim(ControlText(GetDlgItem(dialog, IDC_COMMAND_INTERVAL))));
                if (value == 0 || value > MaximumCommandIntervalMs) {
                    SetDlgItemTextW(dialog, IDC_COMMAND_ERROR, L"指令间隔必须是 1 到 60000 毫秒。");
                    SetFocus(GetDlgItem(dialog, IDC_COMMAND_INTERVAL));
                    InvalidateRect(GetDlgItem(dialog, IDC_COMMAND_ERROR), nullptr, TRUE);
                    return TRUE;
                }
                intervalMs = value;
            }
            self->pendingCommand_.name = Trim(ControlText(GetDlgItem(dialog, IDC_COMMAND_NAME)));
            self->pendingCommand_.commands = std::move(commands);
            self->pendingCommand_.intervalMs = intervalMs;
            if (self->pendingCommand_.name.empty())
                self->pendingCommand_.name = self->pendingCommand_.commands.front();
            UiEndOwnedDialog(dialog, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            UiEndOwnedDialog(dialog, IDCANCEL);
            return TRUE;
        }
    }
    if (message == WM_DESTROY) {
        self->commandDialogStepEdits_.clear();
        self->commandDialogRemoveButtons_.clear();
    }
    return FALSE;
}

void MainWindow::AddCommand() {
    if (macro_.RunningIndex() >= 0) return;
    pendingCommand_ = {};
    pendingCommand_.commands.push_back(L"");
    pendingCommand_.intervalMs = DefaultCommandIntervalMs;
    editingCommandIndex_ = -1;
    if (UiDialogBoxOwned(instance_, MAKEINTRESOURCEW(IDD_COMMAND), window_, CommandDialogProc,
                         reinterpret_cast<LPARAM>(this)) == IDOK) {
        macro_.Append(pendingCommand_);
        MarkCommandsDirty();
        RefreshCommandList();
        SendMessageW(commandList_, LB_SETCURSEL, macro_.Items().size() - 1, 0);
        UpdateCommandActions();
    }
}

void MainWindow::EditCommand(size_t index) {
    if (macro_.RunningIndex() >= 0 || index >= macro_.Items().size()) return;
    pendingCommand_ = macro_.Items()[index];
    editingCommandIndex_ = static_cast<int>(index);
    if (UiDialogBoxOwned(instance_, MAKEINTRESOURCEW(IDD_COMMAND), window_, CommandDialogProc,
                         reinterpret_cast<LPARAM>(this)) == IDOK) {
        macro_.Update(index, pendingCommand_);
        MarkCommandsDirty();
        RefreshCommandList();
        SendMessageW(commandList_, LB_SETCURSEL, index, 0);
        UpdateCommandActions();
    }
    editingCommandIndex_ = -1;
}

void MainWindow::DeleteSelectedCommand() {
    if (macro_.RunningIndex() >= 0) return;
    const LRESULT selected = SendMessageW(commandList_, LB_GETCURSEL, 0, 0);
    if (selected == LB_ERR) return;
    macro_.Erase(static_cast<size_t>(selected));
    MarkCommandsDirty();
    RefreshCommandList();
}

std::wstring MainWindow::ControlText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
    GetWindowTextW(control, buffer.data(), static_cast<int>(buffer.size()));
    return std::wstring(buffer.data(), static_cast<size_t>(length));
}

void MainWindow::SetControlText(HWND control, const std::wstring& text) {
    SetWindowTextW(control, text.c_str());
}

} // namespace serialctl

namespace serialctl {
Json MainWindow::ApiResources() {
    auto resources = sessionService_.Resources();
    resources.push_back({{"id", "power-1"},
                         {"name", "IT6332A"},
                         {"kind", "power"},
                         {"connected", powerService_.State()["connected"]},
                         {"operations", {"power.get", "power.output"}}});
    return {{"resources", resources}};
}
Json MainWindow::ApiRequest(const std::string &op, const std::string &resource, const Json &params) {
    if(op=="transfer.release_owner") {sessionService_.ReleaseTransfers(params.value("source",std::string()));return {{"released",true}};}
    if (op == RemotePowerReleaseOp) {
        powerService_.CancelRemotePending(params.at("source"));
        return {{"released", true}};
    }
    if (closing_)
        return {{"error", {{"code", "APPLICATION_CLOSING"}, {"message", "Application closing"}}}};
    if (op == RemotePowerStateOp || op == RemotePowerPairOp || op == RemotePowerSubmitOp || op == RemotePowerActionOp) {
        const auto source = params.at("source").get<std::string>();
        if (!PowerService::ConnectionAvailable())
            return {{"error", u8"请在电源所在电脑本地解锁 Test。"}};
        auto state = powerService_.State();
        const auto backend = state.value("backend", std::string());
        if (!state.value("connected", false) || !state.contains("connectionId") || (backend != "usb" && backend != "serial"))
            return {{"error", u8"远端没有已连接的串口电源。"}};
        const auto expectedCode = state.value("pairingCode", std::string());
        if (op == RemotePowerPairOp) {
            const bool idMatch = params.value("connectionId", std::string()) == state.value("connectionId", std::string());
            const bool codeMatch = !expectedCode.empty() && params.value("pairingCode", std::string()) == expectedCode;
            if (!idMatch || !codeMatch)
                return {{"paired", false}, {"error", u8"配对码错误，请核对电源界面显示的配对码。"}};
            return {{"paired", true}};
        }
        if (op == RemotePowerActionOp) {
            if (!expectedCode.empty() && params.value("pairingCode", std::string()) != expectedCode)
                return {{"action", {{"state", "failed"}, {"error", u8"配对码无效或已过期，请重新连接。"}}}};
            auto action = powerService_.Action(params.at("id"));
            if (action.value("command", Json::object()).value("source", std::string()) != source)
                return {{"error", "Remote power action not found"}};
            return {{"action", std::move(action)}};
        }
        if (op == RemotePowerStateOp) {
            for (const char *key : {"logPath", "csvPath", "lastConnectDiagnostic", "lastDisconnectActionId", "pairingCode"})
                state.erase(key);
            return {{"powerState", std::move(state)}};
        }
        if (!expectedCode.empty() && params.value("pairingCode", std::string()) != expectedCode)
            return {{"action", {{"error", u8"配对码无效或已过期，请重新连接。"}}}};
        auto command = params.at("command");
        command.erase("requestId");
        command.erase("_connectionId");
        command.erase("_connectionMode");
        command["source"] = source;
        auto action = powerService_.Submit(command, params.at("connectionId"), params.at("mode"));
        return {{"action", std::move(action)}};
    }
    if (op == "resources")
        return ApiResources();
    if (op == "session.get")
        return sessionService_.State(resource);
    if (op == "input")
        return sessionService_.Input(resource, Decode64(params.at("data").get<std::string>()),
                                     params.value("source", "network"));
    if(op=="transfer.begin"||op=="transfer.write"||op=="transfer.end")
        return sessionService_.Transfer(op,resource,params.at("source").get<std::string>()+"/"+params.at("token").get<std::string>(),
            op=="transfer.write"?Decode64(params.at("data").get<std::string>()):Bytes{});
    auto request = std::make_shared<ApiMessage>();
    request->method = op;
    request->path = resource;
    request->body = params;
    auto future = request->result.get_future();
    auto *pointer = new ApiRequestMessage(request);
    if (!PostMessageW(window_, MessageApi, 0, reinterpret_cast<LPARAM>(pointer))) {
        delete pointer;
        return {{"error", {{"code", "APPLICATION_CLOSING"}}}};
    }
    if (future.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
        int expected = 0;
        if (request->state.compare_exchange_strong(expected, 2))
            return {{"error", {{"code", "UI_BUSY_CANCELED"}, {"message", "Not executed"}}}};
        future.wait();
    }
    return future.get();
}
Json MainWindow::ExecuteApiRequest(const std::string &op, const std::string &resource, const Json &params) {
    if (closing_)
        return {{"error", {{"code", "APPLICATION_CLOSING"}}}};
    if (op == "action.get")
        return powerService_.Action(params.at("id"));
    if (op == "power.get" && resource == "power-1") {
        auto state = powerService_.State();
        for (const char *key : {"logPath", "csvPath", "lastConnectDiagnostic", "lastDisconnectActionId", "pairingCode"})
            state.erase(key);
        state["selectedChannels"] = powerPane_.SelectedChannels();
        return state;
    }
    if (op == "power.output" && resource == "power-1") {
        Json command = params;
        command["type"] = "output";
        command["source"] = "network";
        command["channels"] = powerPane_.SelectedChannels();
        return powerService_.Submit(command);
    }
    return {{"error", {{"code", "OPERATION_DENIED"}}}};
}

Json MainWindow::DispatchMcpToUi(const std::string& method, const Json& params, bool http) {
    if (closing_.load() || (http && mcpStopping_.load())) return {{"error", "Application or MCP server stopping"}};
    auto ctx = std::make_shared<McpDispatchContext>();
    ctx->method = method;
    ctx->params = params;
    auto future = ctx->response.get_future();
    auto holder = new std::shared_ptr<McpDispatchContext>(ctx);
    if (!PostMessageW(window_, MessageMcpDispatch, 0, reinterpret_cast<LPARAM>(holder))) {
        delete holder;
        return {{"error", "MCP UI dispatch unavailable"}};
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (future.wait_for(std::chrono::milliseconds(25)) != std::future_status::ready) {
        if (closing_.load() || (http && mcpStopping_.load()) || std::chrono::steady_clock::now() >= deadline) {
            int expected = 0;
            if (ctx->state.compare_exchange_strong(expected, 2))
                return {{"error", "MCP request canceled before execution"}};
            // Execution already started on the UI thread. Preserve its actual
            // result; never report a canceled command that may change a device.
        }
    }
    return future.get();
}

void MainWindow::StartMcpIpc() {
    if (mcpIpcServer_ && mcpIpcServer_->IsRunning()) return;
    mcpIpcServer_ = std::make_unique<mcp::McpIpcServer>(mcp::DefaultMcpPipeName);
    std::shared_ptr<mcp::McpDispatcher> dispatcher(CreateMcpDispatcher(false));
    mcpIpcServer_->Start([this, dispatcher](const std::string& requestStr) -> std::string {
        try {
            Json req = Json::parse(requestStr);
            std::string method = req.value("method", "");
            Json params = req.value("params", Json::object());

            if (method == "ping") {
                return "{\"status\":\"ok\"}";
            }
            if (method == "app.activate") {
                PostMessageW(window_, WM_SYSCOMMAND, SC_RESTORE, 0);
                SetForegroundWindow(window_);
                return "{\"ok\":true}";
            }

            if (method == "internal.mcp_stdio" && !closing_.load())
                return dispatcher->Dispatch("127.0.0.1", params.at("request").get<std::string>());
            return DispatchMcpToUi(method, params, false).dump();
        } catch (...) {
            return "{\"error\":\"IPC dispatch error\"}";
        }
    });
}

void MainWindow::StopMcpIpc() {
    if (mcpIpcServer_) {
        mcpIpcServer_->Stop();
        mcpIpcServer_.reset();
    }
}

std::unique_ptr<mcp::McpDispatcher> MainWindow::CreateMcpDispatcher(
    bool http, std::shared_ptr<ai::LocalWorkspaceService> workspaceOverride) {
    auto dispatcher = std::make_unique<mcp::McpDispatcher>();
    dispatcher->SetGuiStatusChecker([this] { return !closing_.load(); });
    dispatcher->SetGuiLauncher([this](bool focus, std::string& error) {
        if (closing_.load()) {
            error = "SerialCtl is closing";
            return false;
        }
        if (focus) PostMessageW(window_, WM_SYSCOMMAND, SC_RESTORE, 0);
        return true;
    });
    dispatcher->SetPowerContextProvider([this, http](bool& testUnlocked, Json& selectedChannels) {
        if (closing_.load() || !window_ || !IsWindow(window_)) return;
        if (GetCurrentThreadId() == GetWindowThreadProcessId(window_, nullptr)) {
            testUnlocked = PowerService::ConnectionAvailable();
            selectedChannels = powerPane_.SelectedChannels();
            return;
        }
        const auto response = DispatchMcpToUi("internal.power_context", Json::object(), http);
        if (response.is_object()) {
            testUnlocked = response.value("testUnlocked", false);
            if (response.contains("selectedChannels") && response["selectedChannels"].is_array())
                selectedChannels = response["selectedChannels"];
        }
    });
    dispatcher->SetGuiExecutor([this, http](const std::string& method, const Json& params) {
        if (closing_.load() || !window_ || !IsWindow(window_)) {
            return Json{{"error", "Application closing"}};
        }
        if (GetCurrentThreadId() == GetWindowThreadProcessId(window_, nullptr)) {
            return McpExecute(method, params);
        }
        return DispatchMcpToUi(method, params, http);
    });
    dispatcher->SetTestUnlocked(PowerService::ConnectionAvailable());
    dispatcher->SetGuiSelectedChannels(powerPane_.SelectedChannels());
    dispatcher->SetServiceConfigurator([this, http](const Json& args) {
        if (GetCurrentThreadId() == GetWindowThreadProcessId(window_, nullptr))
            return McpExecute("app.service_configure", args);
        return DispatchMcpToUi("app.service_configure", args, http);
    });
    if (workspaceOverride) {
        dispatcher->SetWorkspaceExecutor([ws = std::move(workspaceOverride)](const std::string& method, const Json& params) {
            return ws ? ws->ExecuteTool(method, params) : Json{{"error", "Local workspace service unavailable"}};
        });
    } else {
        dispatcher->SetWorkspaceExecutor([this](const std::string& method, const Json& params) {
            std::shared_ptr<ai::LocalWorkspaceService> ws;
            {
                std::lock_guard<std::mutex> lock(activeMcpWorkspaceMutex_);
                ws = activeMcpWorkspace_ ? activeMcpWorkspace_ : localWorkspace_;
            }
            return ws ? ws->ExecuteTool(method, params) : Json{{"error", "Local workspace service unavailable"}};
        });
    }
    return dispatcher;
}

void MainWindow::StartEmbeddedMcpServer() {
    mcpStartError_.clear();
    if (mcpEmbeddedServer_ && mcpEmbeddedServer_->IsRunning()) return;
    if (!mcpDispatcher_) mcpDispatcher_ = CreateMcpDispatcher(true);

    const bool nonLoopback = (mcpBindIp_ != "127.0.0.1" && mcpBindIp_ != "localhost" && mcpBindIp_ != "::1");
    if (nonLoopback && mcpAuthToken_.empty()) {
        std::array<unsigned char, 24> raw{};
        bool randomOk = false;
        HCRYPTPROV provider = 0;
        if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
            randomOk = CryptGenRandom(provider, static_cast<DWORD>(raw.size()), raw.data()) != FALSE;
            CryptReleaseContext(provider, 0);
        }
        if (!randomOk) {
            const std::uint64_t a = GetTickCount64() ^ static_cast<std::uint64_t>(GetCurrentProcessId());
            const std::uint64_t b = reinterpret_cast<std::uintptr_t>(this) ^ 0x9e3779b97f4a7c15ULL;
            const std::uint64_t c = (a * 0xbf58476d1ce4e5b9ULL) ^ b;
            std::memcpy(raw.data(), &a, 8);
            std::memcpy(raw.data() + 8, &b, 8);
            std::memcpy(raw.data() + 16, &c, 8);
        }
        static constexpr char hex[] = "0123456789abcdef";
        mcpAuthToken_.clear();
        for (unsigned char byte : raw) {
            mcpAuthToken_.push_back(hex[byte >> 4]);
            mcpAuthToken_.push_back(hex[byte & 0x0f]);
        }
        SaveUiState();
    }

    mcpStopping_.store(false);
    mcpEmbeddedServer_ = std::make_unique<mcp::McpHttpServer>();
    if (nonLoopback && !mcpAuthToken_.empty())
        mcpEmbeddedServer_->SetAuthToken(mcpAuthToken_);
    std::wstring err;
    if (!mcpEmbeddedServer_->Start(mcpBindIp_, mcpPort_,
        [this](const std::string& ip, const std::string& body) {
            return mcpDispatcher_->Dispatch(ip, body);
        },
        [this]() {
            return mcpDispatcher_->CallTool("127.0.0.1", "app.health", Json::object()).dump();
        },
        err)) {
        mcpEmbeddedServer_.reset();
        mcpStartError_ = err;
        AppendStatus(L"MCP HTTP 监听失败：" + err, true);
    }
}

void MainWindow::StopEmbeddedMcpServer() {
    const bool anyCardLoopback = std::any_of(aiCards_.begin(), aiCards_.end(), [](const auto& card) {
        return card && card->loopbackMcpServer && card->loopbackMcpServer->IsRunning();
    });
    if (!anyCardLoopback) mcpStopping_.store(true);
    if (mcpEmbeddedServer_) {
        mcpEmbeddedServer_->Stop();
        mcpEmbeddedServer_.reset();
    }
}

uint16_t MainWindow::EnsureAiCardMcpPort(std::uint64_t cardId) {
    if (closing_.load()) return 0;
    auto* card = FindAiCard(cardId);
    if (!card) return 0;
    mcpStopping_.store(false);
    if (card->loopbackMcpServer && card->loopbackMcpServer->IsRunning()) {
        return card->loopbackMcpServer->Port();
    }
    if (!card->loopbackMcpDispatcher) {
        card->loopbackMcpDispatcher = CreateMcpDispatcher(true, card->localWorkspace);
    }
    card->loopbackMcpServer = std::make_unique<mcp::McpHttpServer>();
    std::wstring err;
    if (!card->loopbackMcpServer->Start(
            "127.0.0.1", 0,
            [dispatcher = card->loopbackMcpDispatcher.get()](const std::string& ip, const std::string& body) {
                return dispatcher->Dispatch(ip, body);
            },
            [dispatcher = card->loopbackMcpDispatcher.get()]() {
                return dispatcher->CallTool("127.0.0.1", "app.health", Json::object()).dump();
            },
            err, true)) {
        card->loopbackMcpServer.reset();
        AppendStatus(L"AI 内部本地 MCP 监听失败：" + err, true);
        return 0;
    }
    return card->loopbackMcpServer->Port();
}

namespace {

struct SshRemoteSnapshotConfig {
    std::wstring host;
    uint16_t port = 22;
    std::wstring username;
    std::wstring password;
    std::wstring remotePath;
    std::wstring hostKey;
};

struct SnapshotHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~SnapshotHandle() {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    SnapshotHandle() = default;
    SnapshotHandle(const SnapshotHandle&) = delete;
    SnapshotHandle& operator=(const SnapshotHandle&) = delete;
};

bool CaptureRemoteSshCommand(SshRemoteSnapshotConfig config, const std::wstring& command, size_t maxOutputBytes,
                             DWORD timeoutMs, std::string& output, std::wstring& error,
                             const std::atomic<bool>* cancelled, const BoardSmokeTest::Output& onOutput = {}) {
    output.clear();
    if (config.remotePath.empty() || config.remotePath[0] != L'/' ||
        std::any_of(config.remotePath.begin(), config.remotePath.end(), [](wchar_t ch) { return ch < 32; })) {
        error = L"远程路径必须是以 '/' 开头的绝对 POSIX 路径，且不能包含控制字符";
        return false;
    }
    if (config.host.empty() || config.host.front() == L'-' || config.username.empty()) {
        error = L"SSH 主机或用户名无效";
        return false;
    }
    if (config.hostKey.empty()) config.hostKey = TrustedPuttyHostKey(config.host, config.port);
    if (config.hostKey.empty()) {
        error = L"远程发布需要先在 SerialCtl 中核验该 SSH 主机的身份";
        return false;
    }

    std::vector<wchar_t> module(32768);
    const auto count = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!count || count >= module.size()) {
        error = L"无法定位配套 plink.exe";
        return false;
    }
    const auto plink = std::filesystem::path(std::wstring(module.data(), count)).parent_path() / L"plink.exe";

    PasswordPipe password;
    if (!config.password.empty() && !password.Open(config.password, error)) return false;

    std::wstring cmdLine = QuoteCommandLineArgument(plink.native()) +
        L" -batch -ssh -T -no-antispoof -no-sanitise-stdout -P " + std::to_wstring(config.port) +
        L" -l " + QuoteCommandLineArgument(config.username);
    if (!password.Name().empty()) cmdLine += L" -pwfile " + QuoteCommandLineArgument(password.Name());
    if (!config.hostKey.empty()) cmdLine += L" -hostkey " + QuoteCommandLineArgument(config.hostKey);
    cmdLine += L" " + QuoteCommandLineArgument(config.host) + L" " + QuoteCommandLineArgument(command);

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    SnapshotHandle nullDevice;
    nullDevice.value = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE reader = nullptr, writer = nullptr;
    if (nullDevice.value == INVALID_HANDLE_VALUE || !CreatePipe(&reader, &writer, &inherit, 65536)) {
        error = L"无法创建 plink 输入输出通道";
        return false;
    }
    SnapshotHandle readEnd, writeEnd;
    readEnd.value = reader;
    writeEnd.value = writer;
    RestrictedProcessStartup startup;
    if (!SetHandleInheritable(reader, false, L"plink 输出", error) ||
        !startup.Initialize(nullDevice.value, writer, onOutput ? writer : nullDevice.value, {}, error)) {
        return false;
    }
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(plink.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, startup.StartupInfo(), &child)) {
        error = L"无法启动配套 plink.exe";
        return false;
    }
    CloseHandle(child.hThread);
    SnapshotHandle childProcess;
    childProcess.value = child.hProcess;
    CloseHandle(std::exchange(writeEnd.value, INVALID_HANDLE_VALUE));

    std::array<char, 4096> buffer{};
    const auto deadline = GetTickCount64() + timeoutMs;
    bool exited = false;
    bool overflow = false;
    DWORD exitCode = 1;
    while (GetTickCount64() < deadline && !(cancelled && *cancelled)) {
        if (!config.password.empty()) {
            password.Poll();
            if (password.Failed()) break;
        }
        DWORD available = 0, read = 0;
        if (PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr) && available) {
            const DWORD want = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!ReadFile(readEnd.value, buffer.data(), want, &read, nullptr) || !read) break;
            if (output.size() + read > maxOutputBytes) {
                overflow = true;
                break;
            }
            output.append(buffer.data(), read);
            if (onOutput) onOutput(std::string(buffer.data(), read));
            continue;
        }
        if (WaitForSingleObject(childProcess.value, 0) == WAIT_OBJECT_0) {
            if (PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr) && available) continue;
            exited = true;
            break;
        }
        Sleep(10);
    }
    if (!exited) {
        TerminateProcess(childProcess.value, 1);
        WaitForSingleObject(childProcess.value, 1000);
        error = overflow ? L"SSH 返回数据超出限制" :
                cancelled && *cancelled ? L"远程 SSH 命令已停止" : L"SSH 检查超时";
        return false;
    }
    if (!GetExitCodeProcess(childProcess.value, &exitCode)) {
        error = L"无法获取 SSH 检查结果";
        return false;
    }
    if (exitCode == 0) return true;
    error = L"远程 SSH 命令未完成，退出码 " + std::to_wstring(exitCode);
    return false;
}

} // namespace

void MainWindow::ShowBoardSmokePage(bool connect) {
    if (!boardSmokePane_.Handle()) return;
    // The sidebar entry identifies the page, not the selected build server.
    const auto entry = std::find_if(aiCards_.begin(), aiCards_.end(),
        [](const auto& candidate) { return candidate && candidate->boardSmoke; });
    auto* card = entry == aiCards_.end() ? nullptr : entry->get();
    if (!card && aiCards_.size() < 12) {
        card = CreateAiCard();
        if (card) card->boardSmoke = true;
    }
    if (macro_.Running()) StopCommandSequence(CommandSequenceEnd::Interrupted, L"切换到测试工作栏");
    if (leftPanelCollapsed_) SetLeftPanelCollapsed(false);
    if (!boardSmokeVisible_) UiResetActionCooldown(disconnectButton_, IdDisconnect);
    boardSmokeVisible_ = true;
    aiVisible_ = powerVisible_ = false;
    KillTimer(window_, SideAnimationTimerId);
    rightPanelAnimating_ = false;
    rightPanelAnimatedWidth_ = -1;
    if (!boardSmokeTest_.Running()) {
        boardSmokeAddresses_ = TftpServer::EnumerateLocalIps();
        boardSmokeAddresses_.erase(std::remove_if(boardSmokeAddresses_.begin(), boardSmokeAddresses_.end(),
            [](const auto& address) { return address.empty() || address == "0.0.0.0" || address.rfind("127.", 0) == 0; }),
            boardSmokeAddresses_.end());
        if (std::find(boardSmokeAddresses_.begin(), boardSmokeAddresses_.end(), boardSmokeAddress_) == boardSmokeAddresses_.end())
            boardSmokeAddress_ = boardSmokeAddresses_.empty() ? std::string{} : boardSmokeAddresses_.front();
    }
    RefreshConnectionList();
    RECT bounds{};
    GetClientRect(window_, &bounds);
    LayoutControls(bounds.right, bounds.bottom);
    SyncTerminalVisibility();
    InvalidateRect(window_, nullptr, FALSE);
    if (connect && card && (!boardSmokeAiId_ || card->id == boardSmokeAiId_) && card->pane &&
        !card->pane->Connected() && !boardSmokeTest_.Running()) {
        card->pane->ShowConnection();
        RefreshConnectionList();
    }
}

void MainWindow::LeaveBoardSmokePage() {
    if (!boardSmokeVisible_) return;
    const HWND focused = GetFocus();
    const bool restoreFocus = !focused || focused == terminal_ || focused == boardSmokePane_.Handle() ||
        IsChild(boardSmokePane_.Handle(), focused);
    {
        UiRedrawScope redraw(window_);
        boardSmokeVisible_ = false;
        terminalViewport_.InvalidateRenderFrames();
        ClearTerminalSelection();
        CloseTerminalSearch(false);
        const auto session = std::find_if(sessions_.begin(), sessions_.end(),
            [this](const auto& row) { return row.get() == activeSession_; });
        if (session != sessions_.end()) {
            SwitchSession(static_cast<size_t>(session - sessions_.begin()), SessionFocus::Preserve);
        } else {
            terminalViewport_.Clear();
            ShowSftpPanel(false);
            SetConnectedUi(false);
            RefreshConnectionList();
            SyncTerminalVisibility();
            RECT bounds{};
            GetClientRect(window_, &bounds);
            LayoutControls(bounds.right, bounds.bottom);
        }
    }
    if (restoreFocus && IsWindowVisible(terminal_)) SetFocus(terminal_);
}

void MainWindow::RefreshBoardSmokeTargets() {
    if (!boardSmokePane_.Handle()) return;
    std::vector<BoardSmokePane::Choice> servers, serials, powers, interfaces;
    for (const auto& candidate : aiCards_) {
        if (!candidate || !candidate->pane || !candidate->pane->Connected()) continue;
        std::wstring host, user, password;
        std::uint16_t port = 0;
        if (candidate->pane->RemoteAiSshEndpoint(host, port, user, password))
            servers.emplace_back(candidate->id, user + L"@" + host + (port == 22 ? L"" : L":" + std::to_wstring(port)));
    }
    for (const auto& session : sessions_)
        if (session && (session->mode == 1 || session->mode == 3) && !session->disconnecting && !session->disconnected &&
            session->connection && session->connection->IsConnected())
            serials.emplace_back(session->id, ConnectionCardTitle(*session));
    const auto* card = FindAiCard(boardSmokeAiId_);
    std::wstring host, username, password;
    std::uint16_t port = 0;
    const bool aiConnected = card && card->pane && card->pane->Connected();
    const bool remote = aiConnected && card->pane->RemoteAiSshEndpoint(host, port, username, password);
    auto* serial = FindSession(boardSmokeSerialId_);
    const bool serialReady = serial && (serial->mode == 1 || serial->mode == 3) &&
        !serial->disconnecting && !serial->disconnected && serial->connection && serial->connection->IsConnected();
    const auto power = powerService_.State();
    const bool powerAvailable = PowerService::ConnectionAvailable() && power.value("connected", false) &&
                                power.value("mode", std::string()) == "independent";
    if (powerAvailable) {
        for (int channel = 1; channel <= 3; ++channel) {
            const auto& item = power.at("channels").at(channel - 1);
            auto label = L"IT6332A · CH" + std::to_wstring(channel);
            if (!item.value("paramsConfirmed", false)) label += L" · 未保存";
            powers.emplace_back(channel, std::move(label));
        }
    }
    const bool powerReady = powerAvailable && boardSmokeChannel_ >= 1 && boardSmokeChannel_ <= 3 &&
                            !boardSmokePowerId_.empty() && power.value("connectionId", std::string()) == boardSmokePowerId_ &&
                            !power.value("readbackStale", false);
    const bool parametersReady = powerReady && boardSmokeChannel_ >= 1 && boardSmokeChannel_ <= 3 &&
        power.at("channels").at(boardSmokeChannel_ - 1).value("paramsConfirmed", false);
    std::uint64_t selectedInterface = 0;
    for (size_t i = 0; i < boardSmokeAddresses_.size(); ++i) {
        const auto& address = boardSmokeAddresses_[i];
        interfaces.emplace_back(i + 1, std::wstring(address.begin(), address.end()));
        if (address == boardSmokeAddress_) selectedInterface = i + 1;
    }
    boardSmokePane_.Choices(0, servers, boardSmokeAiId_);
    boardSmokePane_.Choices(1, serials, boardSmokeSerialId_);
    boardSmokePane_.Choices(2, powers, powerReady ? boardSmokeChannel_ : 0);
    boardSmokePane_.Choices(3, interfaces, selectedInterface);
    std::wstring blocker;
    if (!remote) blocker = L"请选择已连接的远端 SSH AI 构建服务器";
    else if (!serialReady) blocker = L"选择已连接的串口";
    else if (!powerReady) blocker = L"选择本机电源的独立通道";
    else if (!parametersReady) blocker = L"请先在电源页设置并保存所选通道的电压和限流";
    else if (const auto& output = power.at("channels").at(boardSmokeChannel_ - 1).at("output");
             !output.is_boolean() || output.get<bool>()) blocker = L"所选通道须确认关闭";
    else if (!selectedInterface) blocker = L"选择传输网卡";
    else if (tftpServer_ && tftpServer_->IsListening()) blocker = L"请先停止普通 TFTP 服务";
    boardSmokePane_.Targets(serialReady ? ConnectionCardTitle(*serial) : L"", blocker);
}

void MainWindow::StartBoardSmokeTest(const std::wstring& repo, const std::wstring& ref, BoardSmokeTest::Phase phase) {
    if (!boardSmokeVisible_ || boardSmokeTest_.Running()) return;
    if (phase != BoardSmokeTest::Phase::Count && !BoardSmokeTest::CanRunSingle(phase)) return;
    BoardSmokeTest::Input input;
    input.singlePhase = phase;
    input.analysisPrompt = boardSmokePane_.AnalysisPrompt();
    input.repo = WideToMultiByte(repo, CP_UTF8);
    input.ref = ref.empty() ? "HEAD" : WideToMultiByte(ref, CP_UTF8);
    if (phase != BoardSmokeTest::Phase::Environment && !BoardSmokeTest::ValidSource(input.repo, input.ref)) {
        boardSmokePane_.Notice(L"请填写 HTTPS GitLab 仓库地址和有效的分支或提交。");
        return;
    }
    const auto* card = FindAiCard(boardSmokeAiId_);
    if (!card || !card->pane || !card->pane->Connected() ||
        !card->pane->RemoteAiSshEndpoint(input.sshHost, input.sshPort, input.sshUser, input.sshPassword)) {
        boardSmokePane_.Notice(L"请先通过现有 AI 连接设置连接远程服务器。");
        return;
    }
    const SshRemoteSnapshotConfig ssh{input.sshHost, input.sshPort, input.sshUser, input.sshPassword, L"/tmp", {}};
    input.remote = [ssh](const std::wstring& command, DWORD timeout, std::string& output, std::wstring& error,
                         const std::atomic_bool& cancel, const BoardSmokeTest::Output& progress) {
        return CaptureRemoteSshCommand(ssh, command, 8 * 1024 * 1024, timeout, output, error, &cancel, progress);
    };
    if (phase != BoardSmokeTest::Phase::Count) {
        boardSmokePane_.Notice(L"");
        if (!boardSmokeTest_.Start(std::move(input), powerService_))
            boardSmokePane_.Notice(L"无法启动源码工序");
        else SetTimer(window_, BoardCardActionsTimerId, 180, nullptr);
        return;
    }
    auto* serial = FindSession(boardSmokeSerialId_);
    if (serial && !serial->disconnecting) input.serial = std::dynamic_pointer_cast<QueuedConnection>(serial->connection);
    if (!input.serial || !input.serial->IsConnected() || input.serial->TransferActive()) {
        boardSmokePane_.Notice(L"所选串口已断开或正在传输。");
        return;
    }
    if (!PowerService::ConnectionAvailable() || boardSmokePowerId_.empty()) {
        boardSmokePane_.Notice(L"请确认本机电源 Test 已解锁，并在测试页选择电源通道。");
        return;
    }
    const auto power = powerService_.State();
    if (!power.value("connected", false) || power.value("connectionId", std::string()) != boardSmokePowerId_ ||
        power.value("mode", std::string()) != "independent" || boardSmokeChannel_ < 1 || boardSmokeChannel_ > 3 ||
        !power.at("channels").at(boardSmokeChannel_ - 1).value("paramsConfirmed", false)) {
        boardSmokePane_.Notice(L"请先在电源页设置并保存所选通道的电压和限流，再开始测试。");
        return;
    }
    if (tftpServer_ && tftpServer_->IsListening()) {
        boardSmokePane_.Notice(L"请先停止普通 TFTP 服务，测试将临时使用 UDP 69。");
        return;
    }
    input.tftpAddress = boardSmokeAddress_;
    const auto addresses = TftpServer::EnumerateLocalIps();
    if (input.tftpAddress.rfind("127.", 0) == 0 ||
        std::find(addresses.begin(), addresses.end(), input.tftpAddress) == addresses.end()) {
        boardSmokePane_.Notice(L"请选择板卡可访问的本机网卡。");
        return;
    }
    input.serialLabel = ConnectionCardTitle(*serial);
    input.serialId = serial->id;
    input.receive = [this, id = serial->id, page = input.serial->OutputCodePage()](const Bytes& bytes) {
        PostData(id, bytes, page);
    };
    input.showSerialCommand = [this, id = serial->id](const Bytes& bytes) {
        PostBoardSerialEcho(id, bytes);
    };
    input.powerId = boardSmokePowerId_;
    input.channel = boardSmokeChannel_;
    TouchPowerTestActivity();
    if (!boardSmokeTest_.Start(std::move(input), powerService_))
        boardSmokePane_.Notice(L"无法启动测试，请检查当前连接。");
    else SetTimer(window_, BoardCardActionsTimerId, 180, nullptr);
}

void MainWindow::RunAiRemoteFsForCard(std::uint64_t cardId, const std::string& op, const Json& params,
                                    AiPane::RemoteFsCallback done) {
    if (!done) return;
    if (closing_.load()) {
        done({{"error", "Application closing"}});
        return;
    }
    const auto* card = FindAiCard(cardId);
    const AiPane* cardPane = card ? card->pane.get() : ActiveAiPane();
    const std::string requestedId = params.value("sessionId", std::string());
    SftpController::Endpoint endpoint;
    std::string sid;
    bool haveEndpoint = false;
    auto isSshReady = [](const SessionState* s) {
        return s && s->mode == 0 && !s->disconnecting && !s->disconnected && s->connection && s->connection->IsAuthenticated();
    };
    if (requestedId == "ai-settings") {
        haveEndpoint = cardPane && cardPane->RemoteAiSshEndpoint(endpoint.host, endpoint.port, endpoint.username, endpoint.password);
        if (!haveEndpoint) {
            done({{"error", "当前远程 AI 连接未配置有效 SSH 凭据，无法访问远程工作空间"}});
            return;
        }
        sid = "ai-settings";
    } else {
        SessionState* target = nullptr;
        if (!requestedId.empty()) {
            for (const auto& s : sessions_) {
                if (("session-" + std::to_string(s->id)) == requestedId && isSshReady(s.get())) {
                    target = s.get();
                    break;
                }
            }
        } else if (isSshReady(activeSession_)) {
            target = activeSession_;
        } else {
            for (const auto& s : sessions_) {
                if (isSshReady(s.get())) {
                    target = s.get();
                    break;
                }
            }
        }
        if (target) {
            endpoint = SftpEndpoint(*target);
            sid = "session-" + std::to_string(target->id);
            haveEndpoint = true;
        } else if (requestedId.empty() && cardPane &&
                   cardPane->RemoteAiSshEndpoint(endpoint.host, endpoint.port, endpoint.username, endpoint.password)) {
            sid = "ai-settings";
            haveEndpoint = true;
        }
    }
    if (!haveEndpoint) {
        done({{"error", "未找到已连接的 SSH 终端会话，无法访问远程工作空间"}});
        return;
    }
    if (op != "snapshot" && !SftpClient::IsAvailable()) {
        done({{"error", "当前环境缺少 psftp.exe，无法访问远程工作空间"}});
        return;
    }
    aiRemoteFsWorker_.Retire([this, op, params, endpoint, sid, done = std::move(done)]() mutable {
        auto finish = [&](Json r) {
            if (!closing_.load() && done) done(std::move(r));
        };
        if (closing_.load()) return;

        auto toWide = [](const std::string& utf8) {
            return MultiByteToWide(reinterpret_cast<const uint8_t*>(utf8.data()), utf8.size(), CP_UTF8);
        };
        if (op == "snapshot") {
            const auto directory = toWide(params.value("path", std::string()));
            if (directory.empty() || directory.size() > 4096 || directory.front() != L'/' ||
                std::any_of(directory.begin(), directory.end(), [](wchar_t ch) { return ch < 32; })) {
                finish({{"error", "远程工作区快照需要有效的绝对路径"}});
                return;
            }
            const auto quote = [](std::wstring_view value) {
                std::wstring result = L"'";
                for (const auto ch : value) {
                    if (ch == L'\'') result += L"'\\''";
                    else result += ch;
                }
                return result + L"'";
            };
            std::string raw;
            std::wstring error;
            const auto command = L"python3 -I -B -c " + quote(ai::RemoteSnapshotProgram) + L" " + quote(directory);
            if (!CaptureRemoteSshCommand({endpoint.host, endpoint.port, endpoint.username, endpoint.password, directory, {}},
                                         command, 10 * 1024 * 1024, 6500, raw, error, &closing_)) {
                finish({{"error", WideToMultiByte(error, CP_UTF8)}});
                return;
            }
            auto snapshot = Json::parse(raw, nullptr, false);
            if (!snapshot.is_object() || !snapshot.contains("files") || !snapshot["files"].is_object() ||
                !snapshot.contains("complete") || !snapshot["complete"].is_boolean()) {
                finish({{"error", "远程工作区快照格式无效"}});
                return;
            }
            finish(std::move(snapshot));
            return;
        }
        auto joinRemote = [](const std::wstring& dir, const std::wstring& leaf) {
            if (dir.empty() || dir == L".") return leaf;
            return dir + (dir.back() == L'/' ? L"" : L"/") + leaf;
        };
        auto makeTempDir = [](std::wstring& outDir, std::wstring& err) -> bool {
            wchar_t base[MAX_PATH]{};
            DWORD len = GetTempPathW(MAX_PATH, base);
            if (len == 0 || len >= MAX_PATH) {
                err = L"无法获取系统临时目录";
                return false;
            }
            static std::atomic<uint64_t> seq{1};
            for (int i = 0; i < 16; ++i) {
                const auto candidate = std::wstring(base) + L"serialctl-rfs-" + std::to_wstring(GetCurrentProcessId()) +
                                       L"-" + std::to_wstring(seq.fetch_add(1));
                if (CreateDirectoryW(candidate.c_str(), nullptr)) {
                    outDir = candidate;
                    return true;
                }
            }
            err = L"无法创建临时目录";
            return false;
        };
        auto cleanupTemp = [](const std::wstring& dir, const std::wstring& file) {
            if (!file.empty()) DeleteFileW(file.c_str());
            if (!dir.empty()) RemoveDirectoryW(dir.c_str());
        };
        auto readFileUtf8 = [](const std::wstring& path, std::string& content, std::wstring& err) -> bool {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                err = L"无法读取临时文件";
                return false;
            }
            LARGE_INTEGER sz{};
            if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 262144) {
                CloseHandle(h);
                err = L"AGENTS.md 超过 256 KB 上限";
                return false;
            }
            content.resize(static_cast<size_t>(sz.QuadPart));
            size_t total = 0;
            while (total < content.size()) {
                DWORD got = 0;
                if (!ReadFile(h, content.data() + total, static_cast<DWORD>(content.size() - total), &got, nullptr) || got == 0) {
                    CloseHandle(h);
                    err = L"读取临时文件失败";
                    return false;
                }
                total += got;
            }
            CloseHandle(h);
            if (content.find('\0') != std::string::npos) {
                err = L"AGENTS.md 包含二进制 NUL 字节";
                return false;
            }
            if (!content.empty() && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, content.data(),
                                                        static_cast<int>(content.size()), nullptr, 0) == 0) {
                err = L"AGENTS.md 不是有效的 UTF-8 文本";
                return false;
            }
            return true;
        };
        auto writeFileUtf8 = [](const std::wstring& path, const std::string& content, std::wstring& err) -> bool {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                err = L"无法写入临时文件";
                return false;
            }
            size_t total = 0;
            while (total < content.size()) {
                DWORD written = 0;
                if (!WriteFile(h, content.data() + total, static_cast<DWORD>(content.size() - total), &written, nullptr) || written == 0) {
                    CloseHandle(h);
                    err = L"写入临时文件失败";
                    return false;
                }
                total += written;
            }
            CloseHandle(h);
            return true;
        };

        SftpClient client(endpoint.host, endpoint.port, endpoint.username, endpoint.password);
        const std::string pathUtf8 = params.value("path", std::string("/"));
        const std::wstring dirW = toWide(pathUtf8.empty() ? std::string(".") : pathUtf8);

        if (op == "list") {
            SftpListing listing;
            std::wstring err;
            if (!client.List(dirW, listing, err, &closing_)) {
                finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                return;
            }
            std::string resolvedDir = WideToMultiByte(listing.directory, CP_UTF8);
            if (resolvedDir.empty()) resolvedDir = pathUtf8;
            while (resolvedDir.size() > 1 && resolvedDir.back() == '/') resolvedDir.pop_back();
            Json children = Json::array();
            std::vector<std::string> names;
            for (const auto& entry : listing.entries) {
                if (!entry.directory || entry.name == L"." || entry.name == L"..") continue;
                const auto nameUtf8 = WideToMultiByte(entry.name, CP_UTF8);
                if (nameUtf8.empty() || nameUtf8.find('/') != std::string::npos) continue;
                const std::string full = (resolvedDir == "/" ? std::string("/") : resolvedDir + "/") + nameUtf8;
                if (!ai::ValidRemoteWorkspacePath(full)) continue;
                names.push_back(full);
                if (names.size() >= 500) break;
            }
            std::sort(names.begin(), names.end());
            for (auto& n : names) children.push_back(std::move(n));
            finish({{"ok", true}, {"sessionId", sid}, {"path", resolvedDir}, {"children", std::move(children)}});
            return;
        }

        auto fetchRemoteAgents = [&](std::wstring& outResolvedDir, bool& outExists, std::string& outContent, std::wstring& err) -> bool {
            SftpListing listing;
            if (!client.List(dirW, listing, err, &closing_)) return false;
            outResolvedDir = listing.directory.empty() ? dirW : listing.directory;
            bool found = false;
            bool isDir = false;
            std::uint64_t expectedSize = 0;
            for (const auto& entry : listing.entries) {
                if (entry.name == L"AGENTS.md") {
                    found = true;
                    isDir = entry.directory;
                    expectedSize = entry.size;
                    break;
                }
            }
            if (!found) {
                outExists = false;
                outContent.clear();
                return true;
            }
            if (isDir) {
                err = L"远程 AGENTS.md 是目录";
                return false;
            }
            if (expectedSize > 262144) {
                err = L"远程 AGENTS.md 超过 256 KB 上限";
                return false;
            }
            std::wstring tempDir;
            if (!makeTempDir(tempDir, err)) return false;
            const std::wstring tempFile = tempDir + L"\\AGENTS.md";
            const std::wstring remoteFile = joinRemote(outResolvedDir, L"AGENTS.md");
            const bool ok = client.Download(remoteFile, tempFile, expectedSize, true, err, {}, &closing_) &&
                            readFileUtf8(tempFile, outContent, err);
            cleanupTemp(tempDir, tempFile);
            outExists = ok;
            return ok;
        };

        if (op == "read_agents") {
            std::wstring resolvedDir, err;
            bool exists = false;
            std::string content;
            if (!fetchRemoteAgents(resolvedDir, exists, content, err)) {
                finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                return;
            }
            finish({{"ok", true}, {"exists", exists}, {"content", std::move(content)}});
            return;
        }

        if (op == "write_agents") {
            const bool expectedExists = params.value("expectedExists", false);
            const std::string expectedContent = params.value("expectedContent", std::string());
            const bool nextExists = params.value("nextExists", false);
            const std::string nextContent = params.value("nextContent", std::string());
            std::wstring resolvedDir, err;
            bool curExists = false;
            std::string curContent;
            if (!fetchRemoteAgents(resolvedDir, curExists, curContent, err)) {
                finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                return;
            }
            if (curExists != expectedExists || (curExists && curContent != expectedContent)) {
                finish({{"error", "远程 AGENTS.md 已被其他进程修改，请重新加载后重试"}});
                return;
            }
            const std::wstring remoteFile = joinRemote(resolvedDir, L"AGENTS.md");
            if (!nextExists) {
                if (curExists && !client.Delete({{remoteFile, false}}, err, &closing_)) {
                    finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                    return;
                }
                finish({{"ok", true}});
                return;
            }
            std::wstring tempDir;
            if (!makeTempDir(tempDir, err)) {
                finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                return;
            }
            const std::wstring tempFile = tempDir + L"\\AGENTS.md";
            const bool ok = writeFileUtf8(tempFile, nextContent, err) &&
                            client.Upload(tempFile, resolvedDir, true, err, {}, &closing_);
            cleanupTemp(tempDir, tempFile);
            if (!ok) {
                finish({{"error", WideToMultiByte(err, CP_UTF8)}});
                return;
            }
            finish({{"ok", true}});
            return;
        }

        finish({{"error", "Unsupported remote_fs operation: " + op}});
    });
}

MainWindow::SessionState* MainWindow::ResolveTargetSession(const Json& params, std::string& err) {
    if (params.is_object()) {
        std::string sidStr;
        if (params.contains("sessionId") && params["sessionId"].is_string()) {
            sidStr = params["sessionId"].get<std::string>();
        } else if (params.contains("session_id") && params["session_id"].is_string()) {
            sidStr = params["session_id"].get<std::string>();
        } else if (params.contains("sessionId") && params["sessionId"].is_number()) {
            sidStr = std::to_string(params["sessionId"].get<uint64_t>());
        } else if (params.contains("session_id") && params["session_id"].is_number()) {
            sidStr = std::to_string(params["session_id"].get<uint64_t>());
        }

        if (!sidStr.empty()) {
            for (const auto& s : sessions_) {
                if (("session-" + std::to_string(s->id)) == sidStr || std::to_string(s->id) == sidStr) {
                    if (s->mode == 0 && s->connection && !s->connection->IsAuthenticated()) {
                        err = "SSH authentication is still in progress";
                        return nullptr;
                    }
                    return s.get();
                }
            }
            err = "Session not found: " + sidStr;
            return nullptr;
        }
    }
    if (!activeSession_) {
        err = "No active session";
        return nullptr;
    }
    if (activeSession_->mode == 0 && activeSession_->connection && !activeSession_->connection->IsAuthenticated()) {
        err = "SSH authentication is still in progress";
        return nullptr;
    }
    return activeSession_;
}

Json MainWindow::McpExecute(const std::string& method, const Json& params) {
    auto error = [](const std::string& text) -> Json { return {{"error", text}}; };
    if (closing_ && method != "app.quit") return error("Application closing");

    if (method == "internal.power_context") {
        return {
            {"testUnlocked", PowerService::ConnectionAvailable()},
            {"selectedChannels", powerPane_.SelectedChannels()}
        };
    }
    if (method.rfind("workspace.", 0) == 0) {
        auto ws = ActiveLocalWorkspace();
        return ws ? ws->ExecuteTool(method, params)
                  : error("Local workspace service unavailable");
    }

    // UI-thread security enforcement for both IPC and embedded HTTP callers
    if (method.rfind("power.", 0) == 0 || method == "boot.enter" || method == "power.recover" ||
        (params.is_object() && (params.contains("voltage") || params.contains("current") ||
                                params.contains("scpi") || params.contains("ovp") ||
                                params.contains("ocp")))) {
        auto check = mcp::McpSecurity::ValidatePowerCall(method, params, powerPane_.SelectedChannels(), PowerService::ConnectionAvailable());
        if (!check.allowed) {
            return error(check.errorMessage);
        }
    }
    if (method == "ai.send") {
        auto check = mcp::McpSecurity::ValidateAiRecursion(params);
        if (!check.allowed) {
            return error(check.errorMessage);
        }
    }

    if (method == "app.quit") {
        PostMessageW(window_, WM_CLOSE, 0, 0);
        return {{"ok", true}, {"quitted", true}};
    }
    if (method == "session.list") {
        Json arr = Json::array();
        for (const auto& s : sessions_) {
            const bool conn = s->connection && s->connection->IsConnected();
            arr.push_back({
                {"id", "session-" + std::to_string(s->id)},
                {"name", WideToMultiByte(s->name, CP_UTF8)},
                {"mode", s->mode},
                {"kind", ai::TerminalKind(s->mode)},
                {"connected", conn},
                {"remoteCom", WideToMultiByte(s->remoteCom, CP_UTF8)},
                {"host", WideToMultiByte(s->host, CP_UTF8)},
                {"port", s->port},
                {"codePage", s->codePage}
            });
        }
        return {{"ok", true}, {"sessions", arr}};
    }
    if (method == "session.ports") {
        Json ports = Json::array();
        try {
            auto list = EnumerateSerialPorts();
            for (const auto& p : list) {
                ports.push_back({
                    {"port", WideToMultiByte(p.port, CP_UTF8)},
                    {"friendlyName", WideToMultiByte(p.friendlyName, CP_UTF8)}
                });
            }
        } catch (...) {}
        return {{"ok", true}, {"ports", ports}};
    }
    if (method == "session.switch") {
        std::string sid = params.value("sessionId", "");
        for (size_t i = 0; i < sessions_.size(); ++i) {
            if (("session-" + std::to_string(sessions_[i]->id)) == sid) {
                SwitchSession(i);
                return {{"ok", true}, {"switched", sid}};
            }
        }
        return error("Session not found");
    }
    if (method == "session.reconnect") {
        std::string sid = params.value("sessionId", "");
        for (size_t i = 0; i < sessions_.size(); ++i) {
            if (("session-" + std::to_string(sessions_[i]->id)) == sid) {
                SwitchSession(i);
                Reconnect();
                return {{"ok", true}, {"reconnecting", sid}};
            }
        }
        return error("Session not found");
    }
    if (method == "session.disconnect") {
        std::string sid = params.value("sessionId", "");
        for (const auto& s : sessions_) {
            if (("session-" + std::to_string(s->id)) == sid) {
                if (!s->disconnected && !s->disconnecting) {
                    BeginDisconnect(*s);
                }
                return {{"ok", true}, {"disconnected", sid}};
            }
        }
        return error("Session not found");
    }
    if (method == "session.close") {
        std::string sid = params.value("sessionId", "");
        for (const auto& s : sessions_) {
            if (("session-" + std::to_string(s->id)) == sid) {
                CloseSession(s->id);
                return {{"ok", true}, {"closed", sid}};
            }
        }
        return error("Session not found");
    }
    if (method == "session.disconnect_all") {
        DisconnectAll();
        return {{"ok", true}};
    }
    if (method.rfind("session.connect_", 0) == 0 && pendingSession_)
        return error("Another connection is being established");
    const auto connectCard = [&](const std::string& label) -> Json {
        ConnectFromDialog();
        if (!pendingSession_) return error("Unable to start connection");
        return {{"ok", true}, {"connecting", label}, {"sessionId", "session-" + std::to_string(pendingSession_->id)}};
    };
    if (method == "session.connect_serial") {
        std::string port = params.value("port", "");
        if (port.empty()) return error("port is required");
        pendingMode_ = 1;
        pendingSerial_.portName = MultiByteToWide(reinterpret_cast<const uint8_t*>(port.data()), port.size(), CP_UTF8);
        pendingSerial_.baudRate = params.value("baudRate", 115200);
        pendingSerial_.dataBits = static_cast<BYTE>(params.value("dataBits", 8));
        pendingSerial_.parity = static_cast<BYTE>(params.value("parity", 0));
        pendingSerial_.stopBits = static_cast<BYTE>(params.value("stopBits", 0));
        return connectCard(port);
    }
    if (method == "session.connect_shared_serial") {
        std::string host = params.value("host", "");
        uint16_t port = static_cast<uint16_t>(params.value("port", 0));
        std::string remoteCom = params.value("remoteCom", "");
        if (host.empty() || port == 0 || remoteCom.empty()) return error("host, port, and remoteCom are required");
        pendingMode_ = 3;
        pendingHost_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(host.data()), host.size(), CP_UTF8);
        pendingPort_ = port;
        pendingRemoteSerial_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(remoteCom.data()), remoteCom.size(), CP_UTF8);
        pendingRemoteInstance_ = params.value("instance", "");
        return connectCard(host);
    }
    if (method == "session.connect_ssh") {
        std::string host = params.value("host", "");
        std::string username = params.value("username", "");
        if (host.empty() || username.empty()) return error("host and username are required");
        pendingMode_ = 0;
        pendingHost_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(host.data()), host.size(), CP_UTF8);
        pendingUsername_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(username.data()), username.size(), CP_UTF8);
        std::string password = params.value("password", "");
        pendingPassword_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(password.data()), password.size(), CP_UTF8);
        pendingPort_ = static_cast<uint16_t>(params.value("port", 22));
        pendingSaveSshHistory_ = false;
        pendingHostKeyReverify_ = false;
        pendingEmployeeNumber_.clear();
        return connectCard(host);
    }
    if (method == "session.connect_telnet") {
        std::string host = params.value("host", "");
        if (host.empty()) return error("host is required");
        pendingMode_ = 2;
        pendingHost_ = MultiByteToWide(reinterpret_cast<const uint8_t*>(host.data()), host.size(), CP_UTF8);
        pendingPort_ = static_cast<uint16_t>(params.value("port", 23));
        return connectCard(host);
    }
    if (method == "session.connect_cmd") {
        pendingMode_ = 4;
        return connectCard("cmd");
    }
    if (method == "ssh_history.list") {
        return {{"ok", true}, {"history", mcp::McpSecurity::SanitizeJson(sshHistory_)}};
    }
    if (method == "ssh_history.delete") {
        std::string host = params.value("host", "");
        std::string username = params.value("username", "");
        uint16_t port = static_cast<uint16_t>(params.value("port", 22));
        auto hostW = MultiByteToWide(reinterpret_cast<const uint8_t*>(host.data()), host.size(), CP_UTF8);
        auto userW = MultiByteToWide(reinterpret_cast<const uint8_t*>(username.data()), username.size(), CP_UTF8);
        DWORD credErr = ERROR_SUCCESS;
        bool found = false;
        for (const auto& item : sshHistory_) {
            if (item.value("host", "") == host && item.value("username", "") == username &&
                item.value("port", 22u) == port) { found = true; break; }
        }
        if (!found) return error("SSH history entry not found");
        if (!ForgetSshCredential(SshCredentialTarget(hostW, port, userW), credErr) && credErr != ERROR_NOT_FOUND) {
            return error("Failed to remove saved SSH credential (Windows error " + std::to_string(credErr) + ")");
        }
        Json filtered = Json::array();
        for (const auto& item : sshHistory_) {
            if (item.value("host", "") != host || item.value("username", "") != username ||
                item.value("port", 22u) != port) filtered.push_back(item);
        }
        sshHistory_ = filtered;
        SaveUiState();
        return {{"ok", true}, {"deleted", host}, {"port", port}};
    }
    if (method == "terminal.clear") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        target->terminal.Clear();
        if (!target->terminalParser)
            target->terminalParser = CreateTerminalParser(*target);
        const auto sequence = terminalParser_.Clear(target->terminalParser);
        target->terminalMinimumSequence = (std::max)(target->terminalMinimumSequence, sequence);
        if (target == activeSession_) InvalidateRect(terminal_, nullptr, FALSE);
        return {{"ok", true}};
    }
    if (method == "terminal.send_bytes") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (xfer_.State().busy && xfer_.State().session == target->id) {
            return error("Session is busy with active file transfer (Xfer)");
        }
        std::string hexStr = params.value("hex", "");
        if (hexStr.empty() || hexStr.size() % 2 != 0 || hexStr.size() > 131072 ||
            !std::all_of(hexStr.begin(), hexStr.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            return error("hex must contain 2..131072 hexadecimal characters and have even length");
        }
        Bytes bytes;
        for (size_t i = 0; i < hexStr.size(); i += 2) {
            const std::string byteString = hexStr.substr(i, 2);
            bytes.push_back(static_cast<uint8_t>(std::strtoul(byteString.c_str(), nullptr, 16)));
        }
        if (!target->connection || !target->connection->IsConnected()) return error("Session disconnected");
        std::wstring err;
        if (!target->connection->Send(bytes, err)) return error(WideToMultiByte(err, CP_UTF8));
        return {{"ok", true}, {"sentBytes", bytes.size()}};
    }
    if (method == "terminal.settings") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (params.contains("codePage")) target->codePage = params["codePage"].get<UINT>();
        if (params.contains("lineEnding")) target->lineEndingIndex = params["lineEnding"].get<int>();
        if (params.contains("echo")) localEchoEnabled_ = params["echo"].get<bool>();
        if (params.contains("timestamp")) timestampEnabled_ = params["timestamp"].get<bool>();
        if (params.contains("rawTrace")) target->rawTrace = params["rawTrace"].get<bool>();
        SaveUiState();
        return {{"ok", true}};
    }
    if (method == "macro.list") {
        Json arr = Json::array();
        const auto& items = macro_.Items();
        for (size_t i = 0; i < items.size(); ++i) {
            Json cmdArr = Json::array();
            for (const auto& c : items[i].commands) cmdArr.push_back(WideToMultiByte(c, CP_UTF8));
            arr.push_back({
                {"index", i},
                {"name", WideToMultiByte(items[i].name, CP_UTF8)},
                {"commands", cmdArr},
                {"intervalMs", items[i].intervalMs}
            });
        }
        return {{"ok", true}, {"macros", arr}, {"document", WideToMultiByte(notebook_.Text(), CP_UTF8)}};
    }
    if (method == "macro.set_document") {
        std::string text = params.value("text", "");
        auto wide = MultiByteToWide(reinterpret_cast<const uint8_t*>(text.data()), text.size(), CP_UTF8);
        notebook_.SetText(wide, true);
        SaveCommands();
        return {{"ok", true}};
    }
    if (method == "macro.add") {
        std::string name = params.value("name", "");
        CommandItem item;
        item.name = MultiByteToWide(reinterpret_cast<const uint8_t*>(name.data()), name.size(), CP_UTF8);
        item.intervalMs = params.value("intervalMs", params.value("delayMs", 500));
        if (params.contains("commands") && params["commands"].is_array()) {
            for (const auto& c : params["commands"]) {
                std::string s = c.get<std::string>();
                item.commands.push_back(MultiByteToWide(reinterpret_cast<const uint8_t*>(s.data()), s.size(), CP_UTF8));
            }
        }
        macro_.Append(item);
        SaveCommands();
        RefreshCommandList();
        return {{"ok", true}, {"index", macro_.Items().size() - 1}};
    }
    if (method == "macro.update") {
        size_t index = params.value("index", static_cast<size_t>(0));
        if (index >= macro_.Items().size()) return error("Index out of bounds");
        CommandItem item = macro_.Items()[index];
        if (params.contains("name")) {
            std::string name = params["name"];
            item.name = MultiByteToWide(reinterpret_cast<const uint8_t*>(name.data()), name.size(), CP_UTF8);
        }
        if (params.contains("intervalMs")) item.intervalMs = params["intervalMs"];
        else if (params.contains("delayMs")) item.intervalMs = params["delayMs"];
        if (params.contains("commands") && params["commands"].is_array()) {
            item.commands.clear();
            for (const auto& c : params["commands"]) {
                std::string s = c.get<std::string>();
                item.commands.push_back(MultiByteToWide(reinterpret_cast<const uint8_t*>(s.data()), s.size(), CP_UTF8));
            }
        }
        macro_.Update(index, item);
        SaveCommands();
        RefreshCommandList();
        return {{"ok", true}};
    }
    if (method == "macro.delete") {
        size_t index = params.value("index", static_cast<size_t>(0));
        if (index >= macro_.Items().size()) return error("Index out of bounds");
        macro_.Erase(index);
        SaveCommands();
        RefreshCommandList();
        return {{"ok", true}};
    }
    if (method == "macro.run") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (xfer_.State().busy && xfer_.State().session == target->id) {
            return error("Session is busy with active file transfer (Xfer)");
        }
        if (target != activeSession_) {
            for (size_t i = 0; i < sessions_.size(); ++i) {
                if (sessions_[i].get() == target) {
                    SwitchSession(i);
                    break;
                }
            }
        }
        if (params.contains("index")) {
            size_t index = params["index"];
            if (index < macro_.Items().size()) SendCommand(index);
        } else {
            RunNotebook(notebook_.SelectedCommands());
        }
        return {{"ok", true}, {"running", true}};
    }
    if (method == "macro.stop") {
        StopCommandSequence(CommandSequenceEnd::UserStopped);
        return {{"ok", true}, {"stopped", true}};
    }
    if (method == "macro.status") {
        return {
            {"ok", true},
            {"running", macro_.Running()},
            {"index", macro_.RunningIndex()}
        };
    }
    if (method == "macro.import_file") {
        std::string path = params.value("path", "");
        if (path.empty()) return error("path is required");
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(path.data()), path.size(), CP_UTF8);
        std::wstring err;
        if (!LoadCommandsFromFile(pathW, err)) return error(WideToMultiByte(err, CP_UTF8));
        SaveCommands();
        RefreshCommandList();
        return {{"ok", true}, {"imported", path}};
    }
    if (method == "macro.export_file") {
        std::string path = params.value("path", "");
        if (path.empty()) return error("path is required");
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(path.data()), path.size(), CP_UTF8);
        std::wstring err;
        if (!SaveCommandsToFile(pathW, err)) return error(WideToMultiByte(err, CP_UTF8));
        return {{"ok", true}, {"exported", path}};
    }
    if (method == "sftp.list") {
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        if (targetSession != activeSession_) {
            for (size_t i = 0; i < sessions_.size(); ++i) {
                if (sessions_[i].get() == targetSession) {
                    SwitchSession(i);
                    break;
                }
            }
        }
        Json arr = Json::array();
        for (const auto& f : sftp_.Entries()) {
            arr.push_back({
                {"name", WideToMultiByte(f.name, CP_UTF8)},
                {"directory", f.directory},
                {"size", f.size},
                {"permissions", WideToMultiByte(f.permissions, CP_UTF8)},
                {"modified", WideToMultiByte(f.modifiedText, CP_UTF8)}
            });
        }
        return {{"ok", true}, {"path", WideToMultiByte(sftp_.Directory(), CP_UTF8)}, {"files", arr}};
    }
    if (method == "sftp.cd") {
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        if (targetSession != activeSession_) {
            for (size_t i = 0; i < sessions_.size(); ++i) {
                if (sessions_[i].get() == targetSession) {
                    SwitchSession(i);
                    break;
                }
            }
        }
        std::string path = params.value("path", "");
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(path.data()), path.size(), CP_UTF8);
        RefreshSftp(pathW);
        return {{"ok", true}, {"path", path}};
    }
    if (method == "sftp.mkdir") {
        std::string remotePath = params.value("remotePath", "");
        if (remotePath.empty()) return error("remotePath is required");
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(remotePath.data()), remotePath.size(), CP_UTF8);
        bool ok = sftp_.Mutate(targetSession->id, SftpEndpoint(*targetSession),
                               SftpMutationKind::CreateDirectory, {pathW}, L"", {});
        return {{"ok", ok}, {"created", remotePath}};
    }
    if (method == "sftp.rename") {
        std::string oldPath = params.value("oldPath", "");
        std::string newPath = params.value("newPath", "");
        if (oldPath.empty() || newPath.empty()) return error("oldPath and newPath are required");
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        auto oldW = MultiByteToWide(reinterpret_cast<const uint8_t*>(oldPath.data()), oldPath.size(), CP_UTF8);
        auto newW = MultiByteToWide(reinterpret_cast<const uint8_t*>(newPath.data()), newPath.size(), CP_UTF8);
        bool ok = sftp_.Mutate(targetSession->id, SftpEndpoint(*targetSession),
                               SftpMutationKind::Rename, {oldW, newW}, L"", {});
        return {{"ok", ok}, {"oldPath", oldPath}, {"newPath", newPath}};
    }
    if (method == "sftp.chmod") {
        std::string remotePath = params.value("remotePath", "");
        if (remotePath.empty()) return error("remotePath is required");
        if (!params.contains("mode")) return error("mode is required");
        std::wstring modeText;
        const auto& mode = params["mode"];
        if (mode.is_string()) {
            const std::string digits = mode.get<std::string>();
            if ((digits.size() != 3 && digits.size() != 4) ||
                !std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '7'; })) {
                return error("mode must be an octal string such as \"755\" or \"0755\"");
            }
            modeText.assign(digits.begin(), digits.end());
        } else if (mode.is_number_integer()) {
            const int bits = mode.get<int>();
            if (bits < 0 || bits > 511) return error("numeric mode is decimal POSIX bits (0..511); for octal use string \"0755\"");
            wchar_t digits[16]{};
            swprintf_s(digits, L"%o", static_cast<unsigned>(bits));
            modeText = digits;
        } else {
            return error("mode must be an octal string or integer POSIX permission bits");
        }
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(remotePath.data()), remotePath.size(), CP_UTF8);
        bool ok = sftp_.Mutate(targetSession->id, SftpEndpoint(*targetSession),
                               SftpMutationKind::ChangeMode, {pathW}, modeText, {});
        return {{"ok", ok}, {"remotePath", remotePath}};
    }
    if (method == "sftp.upload") {
        const std::string localPath = params.value("localPath", "");
        const std::string remotePath = params.value("remotePath", "");
        const bool allowOverwrite = params.value("allowOverwrite", false);
        if (localPath.empty() || remotePath.empty()) return error("localPath and remotePath are required");
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (target->mode != 0 || !target->connection || !target->connection->IsConnected())
            return error("Target SSH session is not connected");
        const auto localW = MultiByteToWide(reinterpret_cast<const uint8_t*>(localPath.data()), localPath.size(), CP_UTF8);
        const auto remoteW = MultiByteToWide(reinterpret_cast<const uint8_t*>(remotePath.data()), remotePath.size(), CP_UTF8);
        std::wstring submitError;
        const auto id = sftp_.EnqueueUpload(target->id, localW, remoteW, submitError, allowOverwrite);
        if (!id) return error(submitError.empty() ? "Upload was not queued" : WideToMultiByte(submitError, CP_UTF8));
        RefreshSftpTransferList();
        StartNextSftpTransfer();
        return {{"ok", true}, {"accepted", true}, {"completed", false}, {"transferId", id},
                {"localPath", localPath}, {"remotePath", remotePath}};
    }
    if (method == "sftp.download") {
        const std::string remotePath = params.value("remotePath", "");
        const std::string localPath = params.value("localPath", "");
        const bool allowOverwrite = params.value("allowOverwrite", false);
        if (remotePath.empty() || localPath.empty()) return error("remotePath and localPath are required");
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (target->mode != 0 || !target->connection || !target->connection->IsConnected())
            return error("Target SSH session is not connected");
        const auto remoteW = MultiByteToWide(reinterpret_cast<const uint8_t*>(remotePath.data()), remotePath.size(), CP_UTF8);
        const auto localW = MultiByteToWide(reinterpret_cast<const uint8_t*>(localPath.data()), localPath.size(), CP_UTF8);
        if (!allowOverwrite && GetFileAttributesW(localW.c_str()) != INVALID_FILE_ATTRIBUTES)
            return error("Local destination exists; set allowOverwrite=true to authorize replacement");
        std::wstring submitError;
        const auto id = sftp_.EnqueueDownload(target->id, remoteW, localW, 0, allowOverwrite,
                                               submitError, allowOverwrite);
        if (!id) return error(submitError.empty() ? "Download was not queued" : WideToMultiByte(submitError, CP_UTF8));
        RefreshSftpTransferList();
        StartNextSftpTransfer();
        return {{"ok", true}, {"accepted", true}, {"completed", false}, {"transferId", id},
                {"remotePath", remotePath}, {"localPath", localPath}};
    }
    if (method == "sftp.delete") {
        bool confirm = params.value("confirm", false);
        if (!confirm) {
            return {
                {"error", {
                    {"code", mcp::ErrConfirmationRequired},
                    {"message", "CONFIRMATION_REQUIRED: sftp.delete requires 'confirm: true' parameter."}
                }}
            };
        }
        std::string remotePath = params.value("remotePath", "");
        if (remotePath.empty()) return error("remotePath is required");
        std::string resErr;
        auto* targetSession = ResolveTargetSession(params, resErr);
        if (!targetSession) return error(resErr);
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(remotePath.data()), remotePath.size(), CP_UTF8);
        bool isDir = params.value("directory", false);
        bool ok = sftp_.Mutate(targetSession->id, SftpEndpoint(*targetSession),
                               SftpController::Mutation::Delete, {pathW}, L"", {isDir});
        return {{"ok", ok}, {"deleted", remotePath}};
    }
    if (method == "sftp.transfers") {
        Json arr = Json::array();
        for (const auto& t : sftp_.Transfers()) {
            arr.push_back({
                {"id", t.id},
                {"name", WideToMultiByte(t.name, CP_UTF8)},
                {"localPath", WideToMultiByte(t.localPath, CP_UTF8)},
                {"remotePath", WideToMultiByte(t.remotePath, CP_UTF8)},
                {"direction", t.direction == SftpController::Direction::Upload ? "upload" : "download"},
                {"state", static_cast<int>(t.state)},
                {"transferred", t.transferred},
                {"total", t.total},
                {"percent", t.percent},
                {"error", WideToMultiByte(t.error, CP_UTF8)}
            });
        }
        return {{"ok", true}, {"transfers", arr}};
    }
    if (method == "sftp.cancel_transfer") {
        uint64_t transferId = params.value("transferId", params.value("id", static_cast<uint64_t>(0)));
        if (transferId != 0) {
            CancelSftpTransfer(transferId);
        } else {
            CancelSftpTransfer(sftp_.ActiveTransfer());
        }
        return {{"ok", true}};
    }
    if (method == "sftp.retry_transfer") {
        const uint64_t id = params.value("transferId", params.value("id", static_cast<uint64_t>(0)));
        if (!id) return error("transferId is required");
        const auto& jobs = sftp_.Transfers();
        const auto it = std::find_if(jobs.begin(), jobs.end(), [id](const auto& t) { return t.id == id; });
        if (it == jobs.end() || (it->state != SftpTransferState::Failed && it->state != SftpTransferState::Canceled))
            return error("Transfer not found or not retryable");
        const auto old = *it;
        const bool confirm = params.value("confirm", false);
        auto* original = FindSession(old.sessionId);
        if (original && original->connection && original->connection->IsConnected() &&
            !original->disconnecting && !original->disconnected) {
            if (old.replaceExisting && !old.skipOverwritePrompt && !confirm)
                return {{"error", {{"code", mcp::ErrConfirmationRequired},
                                    {"message", "confirm=true required for overwrite retry"}}}};
            sftp_.Retry(id, true, confirm);
            RefreshSftpTransferList();
            StartNextSftpTransfer();
            return {{"ok", true}, {"accepted", true}, {"completed", false}, {"transferId", id}};
        }
        if (!confirm || !params.contains("sessionId"))
            return {{"error", {{"code", mcp::ErrConfirmationRequired},
                                {"message", "Original SSH session is offline; explicit sessionId and confirm=true are required"}}}};
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr);
        if (target->mode != 0 || !target->connection || !target->connection->IsConnected())
            return error("Replacement SSH session is not connected");
        std::wstring submitError;
        uint64_t nextId = 0;
        if (old.direction == SftpTransferDirection::Upload)
            nextId = sftp_.EnqueueUpload(target->id, old.localPath, old.remotePath, submitError, old.replaceExisting);
        else
            nextId = sftp_.EnqueueDownload(target->id, old.remotePath, old.localPath, old.total,
                                          old.replaceExisting, submitError, old.replaceExisting);
        if (!nextId) return error(submitError.empty() ? "Retry was not queued" : WideToMultiByte(submitError, CP_UTF8));
        RefreshSftpTransferList();
        StartNextSftpTransfer();
        return {{"ok", true}, {"accepted", true}, {"completed", false},
                {"transferId", nextId}, {"previousTransferId", id}};
    }
    if (method == "sftp.clear_transfers") {
        ClearFinishedSftpTransfers();
        return {{"ok", true}};
    }
    if (method == "xfer.status") {
        auto snap = xfer_.State();
        return {
            {"ok", true},
            {"busy", snap.busy},
            {"session", snap.session},
            {"bytes", snap.bytes},
            {"total", snap.total},
            {"success", snap.success},
            {"cancelled", snap.cancelled},
            {"path", WideToMultiByte(snap.path, CP_UTF8)},
            {"note", WideToMultiByte(snap.note, CP_UTF8)}
        };
    }
    if (method == "xfer.start") {
        std::string proto = params.value("protocol", "raw");
        std::string dir = params.value("direction", "send");
        std::string filePath = params.value("filePath", "");
        if (filePath.empty()) return error("filePath is required");
        auto pathW = MultiByteToWide(reinterpret_cast<const uint8_t*>(filePath.data()), filePath.size(), CP_UTF8);
        xfer::Protocol p = xfer::Protocol::Raw;
        if (proto == "xmodem") p = xfer::Protocol::Xmodem;
        else if (proto == "ymodem") p = xfer::Protocol::Ymodem;
        else if (proto == "zmodem") p = xfer::Protocol::Zmodem;
        bool send = (dir != "receive");
        uint64_t expected = params.value("expectedSize", static_cast<uint64_t>(0));

        XferPane::Target target = XferTarget();
        if (!target.unavailable.empty()) return error(WideToMultiByte(target.unavailable, CP_UTF8));

        xfer::TransferController::Request request;
        request.session = target.id;
        request.source = target.name;
        request.path = pathW;
        request.connection = target.connection;
        request.options.protocol = p;
        request.options.direction = send ? xfer::Direction::Send : xfer::Direction::Receive;
        request.options.expectedReceiveBytes = expected;

        std::wstring err;
        bool ok = xfer_.Start(request, err);
        if (!ok) return error(WideToMultiByte(err, CP_UTF8));
        return {{"ok", true}, {"started", true}};
    }
    if (method == "xfer.finish_raw") {
        xfer_.FinishRawReceive();
        return {{"ok", true}};
    }
    if (method == "xfer.cancel") {
        xfer_.Cancel();
        return {{"ok", true}, {"canceled", true}};
    }
    if (method == "ui.status") {
        return {
            {"ok", true},
            {"darkMode", darkMode_},
            {"leftCollapsed", leftPanelCollapsed_},
            {"rightCollapsed", rightPanelCollapsed_},
            {"tftpVisible", tftpPanelVisible_},
            {"sftpVisible", sftpPanelVisible_},
            {"xferVisible", xferPanelVisible_},
            {"aiVisible", aiVisible_},
            {"aiPanel", aiSidebarTab_ == AiSidebarTab::Terminal ? "live_terminal" :
                        aiSidebarTab_ == AiSidebarTab::Compile ? "execution" : "changes"},
            {"aiPreviewSessionId", aiPreviewSessionId_}
        };
    }
    if (method == "ui.theme") {
        bool dark = params.value("dark", true);
        SetThemeMode(dark ? UiThemeMode::Dark : UiThemeMode::Light);
        ApplyTheme();
        return {{"ok", true}, {"darkMode", darkMode_}};
    }
    if (method == "ui.panel") {
        const auto panel = params.value("name", std::string());
        if (panel == "live_terminal" || panel == "execution" || panel == "changes") {
            if (!aiVisible_) ShowAiPage(false);
            SelectAiSidebarTab(panel == "live_terminal" ? AiSidebarTab::Terminal :
                               panel == "execution" ? AiSidebarTab::Compile : AiSidebarTab::Changes, true);
            return {{"ok", true}, {"panel", panel}, {"sessionId", aiPreviewSessionId_}};
        }
        if (panel != "commands" && panel != "sftp" && panel != "xfer" && panel != "tftp" && panel != "transfer")
            return error("Unknown panel");
        if (panel == "sftp" && (!connection_ || !connection_->IsConnected() ||
                                selectedMode_ != 0 || !SftpClient::IsAvailable()))
            return error("SFTP requires a connected SSH session");
        if (panel == "xfer" && (!connection_ || !connection_->IsConnected() ||
                                (selectedMode_ != 1 && selectedMode_ != 3) || !connection_->SupportsTransfer()))
            return error("Xfer requires a connected serial session with file transfer support");
        if (aiVisible_ || powerVisible_) {
            aiVisible_ = false;
            powerVisible_ = false;
            RefreshConnectionList();
            SyncTerminalVisibility();
        }
        SetRightPanelCollapsed(false);
        if (panel == "tftp" || panel == "transfer") ShowTftpPanel(true);
        else if (panel == "sftp") { ShowSftpPanel(true); RefreshSftp(); }
        else if (panel == "xfer") ShowXferPanel();
        else ShowSftpPanel(false);
        RECT client{};
        GetClientRect(window_, &client);
        LayoutControls(client.right, client.bottom);
        return {{"ok", true}, {"panel", panel}};
    }
    if (method == "log.status") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target && (params.contains("sessionId") || params.contains("session_id"))) {
            return error(resErr);
        }
        SessionLogger* logger = target ? target->logger.get() : (activeSession_ ? activeSession_->logger.get() : logger_);
        return {
            {"ok", true},
            {"logging", logger && !logger->Path().empty()},
            {"path", logger ? WideToMultiByte(logger->Path(), CP_UTF8) : ""}
        };
    }
    if (method == "log.export") {
        std::string path = params.value("path", "");
        if (path.empty()) return error("path is required");
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr.empty() ? "No session found to export" : resErr);
        auto logger = target->logger;
        if (!logger || logger->Path().empty()) return error("No session log to export");
        if (logExportJob_) return error("Another log export is already in progress");
        auto destination = MultiByteToWide(reinterpret_cast<const uint8_t*>(path.data()), path.size(), CP_UTF8);
        const auto point = logger->CaptureExportPoint();
        StartLogExport(L"会话日志 · " + target->name, destination, point.bytes,
            [logger, point, destination](std::wstring& err, const std::atomic<bool>* cancel,
                                         const SessionLogger::ExportProgress& progress) {
                return logger->SaveCopy(destination, point, err, cancel, progress);
            });
        return {{"ok", true}, {"exporting", path}, {"bytes", point.bytes}};
    }
    if (method == "log.cancel_export") {
        CancelLogExport();
        return {{"ok", true}};
    }
    if (method == "log.network_diagnostics") {
        const auto performance = performanceMetrics_.Read();
        const auto receive = receiveDispatcher_.Stats();
        const auto parser = terminalParser_.Stats();
        SessionLogger::Statistics logging{};
        for (const auto& session : sessions_) {
            if (!session->logger) continue;
            const auto value = session->logger->Stats();
            logging.pendingBytes += value.pendingBytes;
            logging.highWaterBytes = (std::max)(logging.highWaterBytes, value.highWaterBytes);
            logging.acceptedBytes += value.acceptedBytes;
            logging.completedBytes += value.completedBytes;
            logging.overflowEvents += value.overflowEvents;
        }
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        const auto percentiles = [](const PerformanceMetrics::Percentiles& value) {
            return Json{{"samples", value.samples}, {"p50Usec", value.p50Usec},
                        {"p95Usec", value.p95Usec}, {"p99Usec", value.p99Usec}};
        };
        return {
            {"ok", true},
            {"diagnostics", apiServer_.Diagnostics()},
            {"metrics", apiServer_.Metrics()},
            {"terminalPerformance", {
                {"enabled", performance.enabled},
                {"receiveBytes", performance.receivedBytes},
                {"receiveBytesPerSecond", performance.receiveBytesPerSecond},
                {"receiveQueuePendingBytes", receive.pendingBytes},
                {"receiveQueuePendingItems", receive.pendingItems},
                {"receiveQueueHighWaterBytes", receive.highWaterBytes},
                {"receiveQueueHighWaterItems", receive.highWaterItems},
                {"parseQueuePendingBytes", parser.pendingBytes},
                {"parseQueueHighWaterBytes", parser.highWaterBytes},
                {"decodeLatency", percentiles(performance.decode)},
                {"parseLatency", percentiles(performance.parse)},
                {"paintLatency", percentiles(performance.paint)},
                {"uiResponseLatency", percentiles(performance.uiResponse)},
                {"gdiObjects", GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)},
                {"userObjects", GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS)},
                {"workingSetBytes", memory.WorkingSetSize},
                {"privateBytes", memory.PrivateUsage},
                {"dropOverflowEvents", receive.overflowEvents + parser.overflowEvents + logging.overflowEvents},
                {"receiveNotificationFailures", receive.notificationFailures},
                {"loggerBacklogBytes", logging.pendingBytes},
                {"loggerHighWaterBytes", logging.highWaterBytes},
                {"loggerAcceptedBytes", logging.acceptedBytes},
                {"loggerCompletedBytes", logging.completedBytes},
                {"lastPaintGdiCalls", terminal_ ? reinterpret_cast<UINT_PTR>(
                    GetPropW(terminal_, L"SerialCtl.GdiCalls")) : 0}
            }}
        };
    }
    if (method == "ai.status") {
        const auto* pane = ActiveAiPane();
        return {
            {"ok", true},
            {"connected", pane && pane->Connected()},
            {"visible", aiVisible_},
            {"cardCount", aiCards_.size()}
        };
    }
    if (method == "ai.workspace") {
        const auto* pane = ActiveAiPane();
        return {
            {"ok", true},
            {"instructions", pane ? pane->WorkspacePractices() : std::string()}
        };
    }
    if (method == "ai.send") {
        std::string prompt = params.value("prompt", "");
        if (!ActiveAiPane()) ShowAiPage(false);
        if (auto* pane = ActiveAiPane()) {
            pane->SendPrompt(MultiByteToWide(reinterpret_cast<const uint8_t*>(prompt.data()), prompt.size(), CP_UTF8));
            return {{"ok", true}, {"sent", true}};
        }
        return error("AI card unavailable");
    }
    if (method == "ai.stop") {
        if (auto* pane = ActiveAiPane()) pane->Stop();
        return {{"ok", true}, {"stopped", true}};
    }
    if (method == "power.output") {
        if (!PowerService::ConnectionAvailable()) {
            return error("Power supply operations require local test unlock");
        }
        auto state = powerService_.State();
        if (!state.value("connected", false)) {
            return error("Power supply is not connected");
        }
        const auto selected = powerPane_.SelectedChannels();
        if (!params.contains("channels") || params["channels"] != selected)
            return error("Power channel selection changed; request rejected before execution");
        Json effectiveParams = params;
        effectiveParams["channels"] = selected;
        effectiveParams["identity"] = state.value("identity", std::string());
        effectiveParams["mode"] = state.value("mode", std::string());
        effectiveParams["requestId"] = "mcp-" + std::to_string(++mcpRequestSeq_);
        return AiDeviceRequest("power.output", effectiveParams);
    }
    if (method == "terminal.send_text" || method == "terminal.send_key" || method == "terminal.command") {
        std::string resErr;
        auto* target = ResolveTargetSession(params, resErr);
        if (!target) return error(resErr.empty() ? "Target session not found" : resErr);
        if (xfer_.State().busy && xfer_.State().session == target->id) {
            return error("Target session is busy with file transfer (Xfer)");
        }
        Json effectiveParams = params;
        if (!effectiveParams.contains("sessionId")) {
            effectiveParams["sessionId"] = "session-" + std::to_string(target->id);
        }
        std::string delegated = (method == "terminal.send_text") ? "text" :
                                (method == "terminal.send_key") ? "key" : "command";
        return AiDeviceRequest(delegated, effectiveParams);
    }
    if (method == "app.service_configure") {
        if (!params.is_object()) return {{"error", "Configuration must be an object"}};
        if (params.contains("autoStart")) {
            return {{"error", "MCP auto-start is discontinued; start SerialCtl manually"}};
        }
        uint16_t newPort = mcpPort_;
        std::string newBindIp = mcpBindIp_;
        if (params.contains("port")) {
            if (!params["port"].is_number_integer()) return {{"error", "Invalid port type"}};
            int p = params["port"].get<int>();
            if (p < 1 || p > 65535) return {{"error", "Port must be 1..65535"}};
            newPort = static_cast<uint16_t>(p);
        }
        if (params.contains("bindIp")) {
            if (!params["bindIp"].is_string()) return {{"error", "Invalid bindIp type"}};
            std::string ip = params["bindIp"].get<std::string>();
            sockaddr_in sa{};
            if (ip != "0.0.0.0" && InetPtonA(AF_INET, ip.c_str(), &sa.sin_addr) <= 0) {
                return {{"error", "bindIp must be a valid IPv4 address"}};
            }
            newBindIp = ip;
        }
        // Never call Stop()/join() from a worker serving this HTTP request, nor
        // from the UI thread while an HTTP worker waits synchronously for it.
        // Stage network changes and apply on the next manual GUI launch.
        const uint16_t effectivePort = mcpPort_;
        const std::string effectiveBindIp = mcpBindIp_;
        const bool needsRestart = mcpEmbeddedServer_ && mcpEmbeddedServer_->IsRunning() &&
            (newPort != effectivePort || newBindIp != effectiveBindIp);
        mcpPort_ = newPort;
        mcpBindIp_ = newBindIp;
        SaveUiState();
        return {
            {"ok", true}, {"port", newPort}, {"bindIp", newBindIp},
            {"effectivePort", effectivePort}, {"effectiveBindIp", effectiveBindIp},
            {"restartRequired", needsRestart}, {"autoStart", false}
        };
    }

    // Fall back to AiDeviceRequest for terminal.read, terminal.screen, tftp.*, power.*, etc.
    std::string delegated = method;
    if (method == "terminal.read") delegated = "read";
    else if (method == "terminal.screen") delegated = "screen";
    else if (method == "terminal.observe") delegated = "read";
    else if (method == "boot.enter") delegated = "boot_enter";
    else if (method == "boot.stop") delegated = "boot_stop";
    else if (method == "boot.status") delegated = "boot_status";
    else if (method == "power.recover") delegated = "recover";

    Json effectiveParams = params;
    if ((delegated == "read" || delegated == "screen" || delegated == "boot_enter" ||
         delegated == "boot_stop" || delegated == "boot_status" || delegated == "recover") &&
        !effectiveParams.contains("sessionId")) {
        std::string resErr;
        if (auto* target = ResolveTargetSession(params, resErr)) {
            effectiveParams["sessionId"] = "session-" + std::to_string(target->id);
        } else {
            return error(resErr.empty() ? "Target session not found" : resErr);
        }
    }

    return AiDeviceRequest(delegated, effectiveParams);
}

bool MainWindow::ShowingAiExecTerminal() const {
    return !boardSmokeVisible_ && aiVisible_ && aiSidebarTab_ == AiSidebarTab::Compile;
}

TerminalViewport::State* MainWindow::ActiveTerminalViewState() {
    if (boardSmokeVisible_) return TerminalInputSession();
    if (ShowingAiExecTerminal()) {
        const auto* card = ActiveAiCard();
        return (!card || card->execHistory.empty()) ? nullptr : &aiExecTerminalState_;
    }
    if (aiVisible_) {
        if (aiSidebarTab_ != AiSidebarTab::Terminal || aiPreviewSessionId_.empty()) {
            return nullptr;
        }
        return (activeSession_ && "session-" + std::to_string(activeSession_->id) == aiPreviewSessionId_)
            ? activeSession_ : nullptr;
    }
    if (powerVisible_ && (!activeSession_ || powerMonitorSession_ != "session-" + std::to_string(activeSession_->id)))
        return nullptr;
    return activeSession_;
}

const TerminalViewport::State* MainWindow::ActiveTerminalViewState() const {
    return const_cast<MainWindow*>(this)->ActiveTerminalViewState();
}

void MainWindow::SelectAiSidebarTab(AiSidebarTab tab, bool userInitiated) {
    auto* card = ActiveAiCard();
    if (userInitiated && card && card->pane && card->pane->TaskRunning()) {
        card->userOverrodeRightViewInTurn = true;
    }
    const bool changed = (aiSidebarTab_ != tab);
    aiSidebarTab_ = tab;
    if (card) card->sidebarTab = tab;
    if (changed) {
        terminalViewport_.InvalidateRenderFrames();
        terminalViewport_.ClearSelection();
        if (terminalSearchBar_.Visible()) RefreshTerminalSearch(false);
        else terminalViewport_.ClearSearchHighlights();
    }
    if (aiVisible_ && aiMonitorCollapsed_ && userInitiated) {
        SetRightPanelCollapsed(false);
    }
    if (aiVisible_) {
        if (tab == AiSidebarTab::Terminal) {
            SyncAiTerminal();
        } else {
            SyncTerminalVisibility();
            RECT r{};
            GetClientRect(window_, &r);
            LayoutControls(r.right, r.bottom);
            if (tab == AiSidebarTab::Changes && aiChangesPane_.Handle()) {
                InvalidateRect(aiChangesPane_.Handle(), nullptr, FALSE);
            } else if (terminal_) {
                InvalidateRect(terminal_, nullptr, FALSE);
            }
        }
    }
    for (HWND btn : {aiCompileTabButton_, aiTerminalTabButton_, aiChangesTabButton_}) {
        if (btn) InvalidateRect(btn, nullptr, FALSE);
    }
}

void MainWindow::UpdateAiChangesTabBadge() {
    if (!aiChangesTabButton_) return;
    size_t count = 0;
    if (aiChangesPane_.Handle()) {
        count = aiChangesPane_.CurrentTurnSeq() > 0
            ? aiChangesPane_.CurrentTurnCount()
            : aiChangesPane_.TotalCount();
    } else if (const auto* pane = ActiveAiPane()) {
        const auto& changes = pane->FileChanges();
        const auto turnSeq = pane->CurrentTurnSeq();
        for (const auto& change : changes) {
            if (ai::IsBuildOrIntermediateArtifactPath(change.path)) continue;
            if (turnSeq == 0 || change.turnSeq == turnSeq) ++count;
        }
    }
    const std::wstring text = L"修改";
    (void)count;
    wchar_t current[32]{};
    GetWindowTextW(aiChangesTabButton_, current, 32);
    if (text != current) {
        SetWindowTextW(aiChangesTabButton_, text.c_str());
        if (window_ && aiVisible_ && !SidebarCollapsed()) {
            RECT r{};
            GetClientRect(window_, &r);
            LayoutControls(r.right, r.bottom);
        } else {
            InvalidateRect(aiChangesTabButton_, nullptr, FALSE);
        }
    }
}

void MainWindow::EnsureAiExecParser() {
    if (!aiExecParser_) {
        aiExecParser_ = terminalParser_.Create(kAiExecSessionId, aiExecTerminalState_.terminal, {});
    }
    const int cols = std::max(20, terminalViewport_.Metrics().columns);
    const int rows = std::max(2, terminalViewport_.Metrics().rows);
    const auto seq = terminalParser_.Resize(aiExecParser_, cols, rows, aiMonitorWrap_);
    aiExecMinimumSequence_ = (std::max)(aiExecMinimumSequence_, seq);
}

void MainWindow::ResetAiExecTerminalToEntry(const AiExecHistoryEntry& entry) {
    EnsureAiExecParser();
    const auto clearSeq = terminalParser_.Clear(aiExecParser_);
    aiExecMinimumSequence_ = (std::max)(aiExecMinimumSequence_, clearSeq);
    aiExecTerminalState_.terminal.Clear();
    aiExecTerminalState_.terminalScrollOffset = 0;
    aiExecTerminalState_.terminalHorizontalOffset = 0;
    aiExecTerminalState_.terminalHasNewOutput = false;
    terminalViewport_.ClearSelection();

    std::string header = "\x1b[90m$ " + entry.command;
    if (!entry.cwd.empty()) header += "   [" + entry.cwd + "]";
    header += "\x1b[0m\r\n";

    std::string body = ai::NormalizeLineEndingsForTerminal(entry.rawLog);
    if (!entry.running) {
        if (!body.empty() && body.back() != '\n') body += "\r\n";
        if (entry.cancelled) {
            body += "\x1b[33m[已取消]\x1b[0m\r\n";
        } else if (entry.timedOut) {
            body += "\x1b[33m[已超时]\x1b[0m\r\n";
        } else if (!entry.failed && entry.exitCode == 0) {
            body += "\x1b[32m[完成 · exit 0]\x1b[0m\r\n";
        } else {
            body += "\x1b[31m[失败 · exit " + std::to_string(entry.exitCode) + "]\x1b[0m\r\n";
        }
    }
    std::string combined = header + body;
    auto wide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(combined.data()), combined.size(), CP_UTF8);
    if (!wide.empty()) {
        terminalParser_.EnqueueText(aiExecParser_, std::move(wide), {});
    }
    if (ShowingAiExecTerminal() && terminal_) {
        InvalidateRect(terminal_, nullptr, FALSE);
    }
}

void MainWindow::RefreshAiExecCombo() {
    if (!aiExecCombo_) return;
    SendMessageW(aiExecCombo_, CB_RESETCONTENT, 0, 0);
    const auto* card = ActiveAiCard();
    if (!card || card->execHistory.empty()) {
        SendMessageW(aiExecCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"暂无执行命令"));
        SendMessageW(aiExecCombo_, CB_SETCURSEL, 0, 0);
        EnableWindow(aiExecCombo_, FALSE);
        if (aiExecCopyButton_) EnableWindow(aiExecCopyButton_, FALSE);
        return;
    }
    EnableWindow(aiExecCombo_, TRUE);
    if (aiExecCopyButton_) EnableWindow(aiExecCopyButton_, TRUE);
    int selectedIndex = 0;
    int comboIndex = 0;
    for (auto it = card->execHistory.rbegin(); it != card->execHistory.rend(); ++it, ++comboIndex) {
        std::string label;
        if (it->running) label = "[运行中] ";
        else if (it->cancelled) label = "[已取消] ";
        else if (it->timedOut) label = "[超时] ";
        else label = (!it->failed && it->exitCode == 0)
            ? "[完成] "
            : "[失败 " + std::to_string(it->exitCode) + "] ";
        std::string cmd = it->command;
        for (char& ch : cmd) {
            if (ch == '\r' || ch == '\n') ch = ' ';
        }
        if (cmd.size() > 72) cmd = cmd.substr(0, 69) + "...";
        label += cmd;
        auto wide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(label.data()), label.size(), CP_UTF8);
        SendMessageW(aiExecCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
        if (it->execId == card->execSelectedId) selectedIndex = comboIndex;
    }
    SendMessageW(aiExecCombo_, CB_SETCURSEL, selectedIndex, 0);
}

void MainWindow::CopyAiExecOutput() {
    const auto* card = ActiveAiCard();
    if (!card || card->execHistory.empty()) return;
    std::wstring text = terminalViewport_.SelectionText(aiExecTerminalState_, true);
    if (text.empty()) {
        for (const auto& entry : card->execHistory) {
            if (entry.execId == card->execSelectedId) {
                const std::string normalized = "$ " + entry.command + "\r\n" +
                    ai::NormalizeLineEndingsForTerminal(entry.rawLog);
                text = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(normalized.data()), normalized.size(), CP_UTF8);
                break;
            }
        }
    }
    CopyTextToClipboard(window_, text, L"已复制全部命令输出");
}

void MainWindow::HandleAiTurnStarted(std::uint64_t turnSeq) {
    HandleAiTurnStarted(activeAiCardId_, turnSeq);
}

void MainWindow::HandleAiTurnStarted(std::uint64_t cardId, std::uint64_t turnSeq) {
    auto* card = FindAiCard(cardId);
    if (!card) return;
    card->userOverrodeRightViewInTurn = false;
    card->unreadComplete = false;
    card->unreadError = false;
    card->fileChangesTurnSeq = turnSeq;
    if (card->id != activeAiCardId_) return;
    if (aiChangesPane_.Handle()) aiChangesPane_.SetCurrentTurnSeq(turnSeq);
    UpdateAiChangesTabBadge();
}

void MainWindow::HandleAiExecEvent(const ai::ExecProgressEvent& ev) {
    HandleAiExecEvent(activeAiCardId_, ev);
}

void MainWindow::HandleAiExecEvent(std::uint64_t cardId, const ai::ExecProgressEvent& ev) {
    auto* card = FindAiCard(cardId);
    if (!card) return;
    const bool isActive = (card->id == activeAiCardId_);
    auto findEntry = [card](const std::string& id) -> AiExecHistoryEntry* {
        for (auto& item : card->execHistory) {
            if (item.execId == id) return &item;
        }
        return nullptr;
    };
    if (ev.phase == ai::ExecProgressEvent::Phase::Started) {
        AiExecHistoryEntry* entry = findEntry(ev.execId);
        if (!entry) {
            if (card->execHistory.size() >= 64) {
                card->execHistory.erase(card->execHistory.begin());
            }
            card->execHistory.push_back({});
            entry = &card->execHistory.back();
        }
        entry->execId = ev.execId;
        entry->command = ev.command;
        entry->cwd = ev.cwd;
        entry->rawLog.clear();
        entry->utf8Carry.clear();
        entry->running = true;
        entry->failed = false;
        entry->timedOut = false;
        entry->cancelled = false;
        entry->exitCode = 0;
        entry->durationMs = 0;

        if (card->execSelectedId.empty() || !findEntry(card->execSelectedId))
            card->execSelectedId = ev.execId;
        if (!isActive) return;

        RefreshAiExecCombo();
        if (card->execSelectedId == ev.execId)
            ResetAiExecTerminalToEntry(*entry);
        return;
    }

    AiExecHistoryEntry* entry = findEntry(ev.execId);
    if (!entry) return;

    if (ev.phase == ai::ExecProgressEvent::Phase::OutputDelta) {
        constexpr size_t kMaxStoredOutputBytes = 512 * 1024;
        entry->rawLog.append(ev.chunk);
        if (entry->rawLog.size() > kMaxStoredOutputBytes) {
            const size_t drop = entry->rawLog.size() - kMaxStoredOutputBytes;
            const size_t nl = entry->rawLog.find('\n', drop);
            entry->rawLog.erase(0, nl == std::string::npos ? drop : nl + 1);
        }
        if (isActive && ev.execId == card->execSelectedId) {
            EnsureAiExecParser();
            std::string chunk = entry->utf8Carry + ev.chunk;
            entry->utf8Carry.clear();
            // Hold back an incomplete trailing UTF-8 sequence across chunk boundaries.
            size_t validLen = chunk.size();
            for (size_t back = 1; back <= std::min<size_t>(3, chunk.size()); ++back) {
                const unsigned char byte = static_cast<unsigned char>(chunk[chunk.size() - back]);
                if (byte < 0x80) break;
                if ((byte & 0xC0) == 0xC0) {
                    const size_t expected = (byte & 0xE0) == 0xC0 ? 2 : (byte & 0xF0) == 0xE0 ? 3 : 4;
                    if (back < expected) validLen = chunk.size() - back;
                    break;
                }
            }
            if (validLen < chunk.size()) {
                entry->utf8Carry = chunk.substr(validLen);
                chunk.resize(validLen);
            }
            const std::string normalized = ai::NormalizeLineEndingsForTerminal(chunk);
            auto wide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(normalized.data()), normalized.size(), CP_UTF8);
            if (!wide.empty()) {
                terminalParser_.EnqueueText(aiExecParser_, std::move(wide), {});
            }
        }
        return;
    }

    if (ev.phase == ai::ExecProgressEvent::Phase::Completed) {
        entry->running = false;
        entry->failed = ev.failed;
        entry->timedOut = ev.timedOut;
        entry->cancelled = ev.cancelled;
        entry->exitCode = ev.exitCode;
        entry->durationMs = ev.durationMs;
        if (!isActive) return;
        if (!entry->utf8Carry.empty() && ev.execId == card->execSelectedId) {
            EnsureAiExecParser();
            std::string flushed = std::move(entry->utf8Carry);
            entry->utf8Carry.clear();
            const std::string normalized = ai::NormalizeLineEndingsForTerminal(flushed);
            auto wide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(normalized.data()), normalized.size(), CP_UTF8);
            if (!wide.empty()) terminalParser_.EnqueueText(aiExecParser_, std::move(wide), {});
        } else {
            entry->utf8Carry.clear();
        }
        RefreshAiExecCombo();
        if (ev.execId == card->execSelectedId) {
            EnsureAiExecParser();
            std::string footer;
            if (!entry->rawLog.empty() && entry->rawLog.back() != '\n') footer += "\r\n";
            if (ev.cancelled) {
                footer += "\x1b[33m[已取消]\x1b[0m\r\n";
            } else if (ev.timedOut) {
                footer += "\x1b[33m[已超时]\x1b[0m\r\n";
            } else if (!ev.failed && ev.exitCode == 0) {
                footer += "\x1b[32m[完成 · exit 0]\x1b[0m\r\n";
            } else {
                footer += "\x1b[31m[失败 · exit " + std::to_string(ev.exitCode) + "]\x1b[0m\r\n";
            }
            auto wide = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(footer.data()), footer.size(), CP_UTF8);
            if (!wide.empty()) terminalParser_.EnqueueText(aiExecParser_, std::move(wide), {});
        }
    }
}

void MainWindow::FocusAiExecInSidebar(const std::string& execId) {
    FocusAiExecInSidebar(activeAiCardId_, execId);
}

void MainWindow::FocusAiExecInSidebar(std::uint64_t cardId, const std::string& execId) {
    auto* card = FindAiCard(cardId);
    if (!card) return;
    const AiExecHistoryEntry* found = nullptr;
    for (const auto& entry : card->execHistory) {
        if (entry.execId == execId) {
            found = &entry;
            break;
        }
    }
    if (!found) {
        if (card->id == activeAiCardId_)
            AppendStatus(L"未找到该命令的输出记录", true);
        return;
    }
    card->userOverrodeRightViewInTurn = false;
    card->execSelectedId = execId;
    card->sidebarTab = AiSidebarTab::Compile;
    if (card->id != activeAiCardId_) return;
    aiSidebarTab_ = AiSidebarTab::Compile;
    RefreshAiExecCombo();
    ResetAiExecTerminalToEntry(*found);
    if (aiVisible_) {
        if (aiMonitorCollapsed_) SetRightPanelCollapsed(false);
        RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
        for (HWND btn : {aiCompileTabButton_, aiTerminalTabButton_, aiChangesTabButton_}) {
            if (btn) InvalidateRect(btn, nullptr, FALSE);
        }
    }
}

void MainWindow::HandleAiFileChanges(const std::vector<ai::FileChangeRecord>& records,
                                     std::uint64_t turnSeq,
                                     const std::string& focusChangeId,
                                     bool autoSwitch) {
    HandleAiFileChanges(activeAiCardId_, records, turnSeq, focusChangeId, autoSwitch);
}

void MainWindow::HandleAiFileChanges(std::uint64_t cardId,
                                     const std::vector<ai::FileChangeRecord>& records,
                                     std::uint64_t turnSeq,
                                     const std::string& focusChangeId,
                                     bool autoSwitch) {
    auto* card = FindAiCard(cardId);
    if (!card) return;
    card->fileChanges = records;
    card->fileChangesTurnSeq = turnSeq;
    if (!focusChangeId.empty()) card->fileChangesFocusId = focusChangeId;
    else if (records.empty() && turnSeq == 0) card->fileChangesFocusId.clear();
    const bool isActive = (card->id == activeAiCardId_);
    const bool shouldSwitch = !focusChangeId.empty() || (autoSwitch && !card->userOverrodeRightViewInTurn);
    if (shouldSwitch) {
        if (!focusChangeId.empty() && card->pane && card->pane->TaskRunning()) {
            card->userOverrodeRightViewInTurn = true;
        }
        card->sidebarTab = AiSidebarTab::Changes;
    }
    if (!isActive) return;

    if (aiChangesPane_.Handle()) {
        aiChangesPane_.SetChanges(records, turnSeq, focusChangeId);
    }
    UpdateAiChangesTabBadge();
    if (shouldSwitch) {
        aiSidebarTab_ = AiSidebarTab::Changes;
        if (aiVisible_ && aiMonitorCollapsed_) SetRightPanelCollapsed(false);
        if (!focusChangeId.empty() && aiChangesPane_.Handle()) {
            aiChangesPane_.FocusChange(focusChangeId);
        }
        if (aiVisible_) {
            RECT r{}; GetClientRect(window_, &r); LayoutControls(r.right, r.bottom);
            for (HWND btn : {aiCompileTabButton_, aiTerminalTabButton_, aiChangesTabButton_}) {
                if (btn) InvalidateRect(btn, nullptr, FALSE);
            }
        }
    }
}

} // namespace serialctl

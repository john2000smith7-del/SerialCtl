#pragma once
#include "BootInterrupt.h"

#include "AiPane.h"
#include "AiChangesPane.h"
#include "AiPetPane.h"
#include "ApiServer.h"
#include "CmdLineEditor.h"
#include "Connection.h"
#include "PowerPane.h"
#include "BoardSmokePane.h"
#include "SerialPorts.h"
#include "SessionLogger.h"
#include "SessionService.h"
#include "SftpClient.h"
#include "SftpController.h"
#include "SftpModel.h"
#include "TerminalDecoder.h"
#include "TerminalModel.h"
#include "TerminalParseScheduler.h"
#include "TerminalViewport.h"
#include "TerminalSearchBar.h"
#include "PaintBuffer.h"
#include "PerformanceMetrics.h"
#include "BackgroundCleanup.h"
#include "CommandMacroController.h"
#include "CommandNotebook.h"
#include "AiDeviceBridge.h"
#include "UiSettingsWriter.h"
#include "SerialShortcut.h"
#include "SshConnectionHistory.h"
#include "XferPane.h"
#include "TftpServer.h"
#include "TftpPane.h"
#include "LocalWorkspace.h"
#include "ToolbarIcons.h"
#include "SessionReceiveDispatcher.h"
#include "McpIpc.h"
#include "McpHttpServer.h"
#include "McpDispatcher.h"
#include <deque>
#include <functional>
#include <future>

#include <atomic>
#include <cstdint>
#include <memory>
#include <map>
#include <set>
#include <mutex>
#include <shellapi.h>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace serialctl {
namespace update { struct UpdateResult; }

class UiLayoutBatch;

class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    bool Create(HINSTANCE instance, int showCommand);
    void StartStartupUpdate();
    bool PreTranslate(MSG& message);
    HWND Handle() const { return window_; }
    bool Closing() const { return closing_.load(); }

private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
    std::wstring fixtureConfigDirectory_;
    std::function<ULONGLONG()> commandClock_; // Deterministic input timing in native UI tests only.
#endif
    enum class SessionFocus { Terminal, Preserve, AiPreview, PowerPreview };
    using SftpTransferDirection = SftpController::Direction;
    using SftpTransferState = SftpController::TransferState;
    using SftpMutationKind = SftpController::Mutation;
    enum class SftpInputPurpose { Name, Mode, Path, CardTitle };
    enum class NavItemKind { Session, Power, AiCard, Board };
    enum class CardAction : UINT { Close = 1, Reconnect, Disconnect, Rename };
    static constexpr int IdDisconnectAll = 302;
    struct NavItem {
        NavItemKind kind = NavItemKind::Session;
        std::uint64_t id = 0;
    };

    struct SettingsDialogState {
        MainWindow* owner = nullptr;
        std::uint64_t sessionId = 0;
        int initialEncoding = 0;
        wchar_t exportTip[2048]{};
        shortcuts::Bindings bindings = shortcuts::Defaults;
        std::array<std::vector<HWND>, 3> pages;
        int page = 0;
        int recording = -1;
        bool editingShortcuts = false;
        bool mcpActionUsed = false;
    };

    enum class LogExportOrigin { Other, ManualSessionSave };
    struct LogExportJob {
        std::atomic<bool> cancel{false}, done{false}, copying{false};
        std::atomic<std::uint64_t> copied{0}, total{0};
        std::wstring source, destination, error;
        LogExportOrigin origin = LogExportOrigin::Other;
        bool success = false;
        bool SavedManualSessionLog() const {
            return success && origin == LogExportOrigin::ManualSessionSave;
        }
    };
    using LogExportTask = std::function<bool(std::wstring &, const std::atomic<bool> *,
                                            const SessionLogger::ExportProgress &)>;

    using SftpTransferItem = SftpController::Transfer;

    struct SftpBreadcrumbHit {
        RECT rect{};
        std::wstring path;
    };

    using ReceivedItem = serialctl::ReceivedItem;
    enum class SessionSidebarTab { Default, Commands, Sftp, Xfer };
    enum class SftpInitialLoadState { NotStarted, Pending, Loaded, Failed };
    struct SessionState : AiDeviceBridge::State, TerminalViewport::State, SftpController::Session {
        SessionSidebarTab sidebarTab = SessionSidebarTab::Default;
        SftpInitialLoadState sftpInitialLoad = SftpInitialLoadState::NotStarted;
        std::wstring sftpLastError;
        bool disconnected = false, disconnecting = false, closeAfterStop = false;
        std::shared_ptr<std::atomic_bool> cleanupDone;
        std::unique_ptr<BackgroundCleanup> serialCleanup;
        std::wstring disconnectCommandOutcome;
        std::wstring disconnectFailure;
        SerialSettings serialSettings;
        std::string remoteInstance;
        std::wstring lastStatus;
        bool lastStatusIsError = false, unreadStatus = false;
        SYSTEMTIME statusTime{};
        std::uint64_t id = 0;
        int mode = -1;
        std::wstring name;
        std::wstring cardAlias;
        std::shared_ptr<IConnection> connection;
        std::shared_ptr<SessionLogger> logger;
        std::shared_ptr<TerminalParseScheduler::Context> terminalParser;
        std::uint64_t terminalSnapshotSequence = 0;
        std::uint64_t terminalMinimumSequence = 0;
        unsigned pendingScreenClears = 0;
        int lineEndingIndex = 0;
        UINT codePage = CP_UTF8;
        bool rawTrace = false;
        bool saveSshHistory = false;
        std::wstring employeeNumber;
        std::wstring host;
        std::wstring remoteCom;
        bool udpRaw = false, udpReceived = false;
        std::wstring username;
        std::wstring password;
        std::uint16_t port = 0;
        std::vector<std::uint8_t> localEchoWidths;

    };
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TerminalSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK ButtonSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK DialogControlSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK DialogFieldFrameSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK CommandListSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK CommandDragGhostProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK OverlayListSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK SftpListSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static LRESULT CALLBACK SftpPathSubclassProc(
        HWND window, UINT message, WPARAM wParam, LPARAM lParam,
        UINT_PTR subclassId, DWORD_PTR referenceData);
    static INT_PTR CALLBACK ConnectionDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);
    static INT_PTR CALLBACK CommandDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);
    static INT_PTR CALLBACK SftpInputDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);
    static INT_PTR CALLBACK SettingsDialogProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ShortcutRecordProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static void PrepareDialogEditField(HWND dialog, HWND edit, MainWindow* self);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void StopStartupUpdate();
    void InstallStartupUpdate();
    void RefreshStartupUpdateAction();
    void HideStartupUpdateTip();
    bool CanInstallStartupUpdate() const;

    Json ApiResources();
    Json ApiRequest(const std::string&,const std::string&,const Json&);
    Json ExecuteApiRequest(const std::string&,const std::string&,const Json&);
    void CreateControls();
    void LayoutControls(int width, int height);
    void PaintWindow(HDC dc);
    void DrawOwnerItem(const DRAWITEMSTRUCT& item);
    void ApplyTheme();
    void SetThemeMode(UiThemeMode mode);
    void OpenConnectionDialog(int mode);
    void ConfigureConnectionDialog(HWND dialog, bool initialize = true);
    static void UpdateSerialPortSelector(HWND dialog, bool measureList);
    bool DeleteSshHistoryEntry(HWND dialog, size_t historyIndex);
    void RefreshConnectionHostIdentity(HWND dialog);
    void RefreshSerialPorts(HWND dialog);
    void CompleteSerialPortScan(HWND dialog);
    void DiscoverSharedSerialPorts(HWND dialog);
    bool ReadConnectionDialog(HWND dialog, std::wstring& error, bool connectAll = false);
    void ConnectFromDialog();
    void CompleteConnection(bool success, const std::wstring& error);
    void Disconnect();
    void BeginDisconnect(SessionState&, const std::wstring& failure = {});
    void CloseSession(std::uint64_t, bool preservePage = false);
    void PollSessionCleanup();
    void Reconnect();
    void RefreshConnectionActions();
    std::uint64_t pendingReconnectId_ = 0;
    bool pendingCardReconnect_ = false;
    void ReconnectSession(std::uint64_t id, bool fromCard);
    void DisconnectAll();
    void DisconnectNonAiConnections();
    bool ConfirmActiveTransfers(const wchar_t* actionLabel, bool activeSessionOnly,
                                std::uint64_t targetId = 0) const;
    void TouchPowerTestActivity();
    void SwitchSession(size_t index, SessionFocus focus = SessionFocus::Terminal);
    void ShowPowerPage();
    void ShowBoardSmokePage(bool connect = true);
    void LeaveBoardSmokePage();
    void RefreshBoardSmokeTargets();
    void StartBoardSmokeTest(const std::wstring&, const std::wstring&, BoardSmokeTest::Phase = BoardSmokeTest::Phase::Count);
    void ShowAiPage(bool connect = true);
    Json AiDeviceRequest(const std::string&, const Json&);
    Json AiDeviceRequestForCard(std::uint64_t cardId, const std::string&, const Json&);
    SessionState* FindSession(std::uint64_t id);
    bool SendBytesToActive(const Bytes& data, bool localEcho, const std::wstring& echoedText = {}, std::function<bool()> allowed = {});
    SessionState* TerminalInputSession();
    UINT TerminalInputCodePage(const SessionState&) const;
    bool SendBytesToSession(SessionState&, const Bytes&, bool localEcho, const std::wstring& echoedText = {},
                            std::function<bool()> allowed = {});
    void SendTerminalCharacter(wchar_t character);
    void SendTerminalText(const std::wstring& text);
    void SendTerminalKey(WPARAM key, bool shift, bool control, bool alt);
    void PasteToTerminal();
    void PasteTerminalText(const std::wstring& pasted);
    void PaintTerminal(HDC dc);
    TerminalViewport::Options TerminalViewportOptions() const;
    void UpdateTerminalDimensions();
    void ScrollTerminal(int lines);
    void ScrollTerminalHorizontal(int columns);
    void ScrollTerminalToBottom();
    void ZoomTerminalFont(int steps);
    bool TerminalPointToCell(POINT point, size_t& line, int& column) const;
    void UpdateTerminalSelection(size_t line, int column, bool extend);
    void ClearTerminalSelection();
    void QueueTerminalScreenClear();
    bool HasTerminalSelection() const;
    std::wstring TerminalSelectionText(bool selectAll) const;
    void CopyTerminalSelection(bool selectAll, bool inspectRegister = false);
    void OpenTerminalSearch();
    void CloseTerminalSearch(bool returnFocus = true);
    void ScheduleTerminalSearchRefresh();
    void RefreshTerminalSearch(bool scrollToCurrent);
    void ApplyTerminalSearchResult();
    void StepTerminalSearch(int delta);
    void ScrollTerminalToMatch(const TerminalSearchMatch& match);
    void SendCommand(size_t index);
    void SendNextCommandStep();
    using CommandSequenceEnd = CommandMacroController::End;
    void StopCommandSequence(CommandSequenceEnd end, const std::wstring& detail = {});
    void PostData(std::uint64_t sessionId, const Bytes& data, UINT codePage);
    void PostStatus(std::uint64_t sessionId, const std::wstring& text, bool isError);
    void AppendData(std::uint64_t sessionId, Bytes data, UINT codePage = 0, LONGLONG arrival = 0);
    void PostBoardSerialEcho(std::uint64_t sessionId, const Bytes& utf8);
    void AppendLocalEcho(const ReceivedItem& item);
    void CompleteTerminalParse(std::unique_ptr<TerminalParseScheduler::Update>);
    std::shared_ptr<TerminalParseScheduler::Context> CreateTerminalParser(SessionState&);
    void QueueReceived(ReceivedItem);
    bool PostReceiveNotification();
    void AppendInput(const ReceivedItem &);
    void SyncSftpDirectoryFromTerminal(SessionState& session, bool receivedOscDirectory = false);
    void AppendStatus(const std::wstring& text, bool isError);
    void RefreshStatusDisplay();
    void SaveCurrentLog(HWND owner = nullptr);
#ifdef SERIALCTL_AI_TESTING
    std::function<std::wstring(HWND, const std::wstring&, const wchar_t*)> logSavePickerForTest_;
    std::function<void(const std::wstring&)> openLastLogForTest_;
#endif
    void OpenLastManualLog(HWND owner);
    void RememberManualLogSave(const std::wstring &path);
    static std::wstring ReadManualLogPath(const std::wstring &settings);
    void StartLogExport(const std::wstring &, const std::wstring &, std::uint64_t, LogExportTask,
                        LogExportOrigin origin = LogExportOrigin::Other);
    void ToggleContinuousLogSave(HWND owner);
    void PollLogExport();
    void CancelLogExport();
    void StopLogExport();
    void JoinLogExport();
    void RequestShutdown();
    void WaitForShutdown();
    void FinishShutdown();
    void DrainShutdownMessages();
    void FinishPendingConnection();
    void CancelPendingConnection();
    void SaveNetworkDiagnostics(HWND owner = nullptr);
    void ShowSettings();
    void ExecuteTerminalAction(UINT command, HWND owner = nullptr);
    UINT SelectedCodePage() const;
    std::string EncodeTerminalText(const std::wstring&, UINT page, int mode);
    std::string EncodeTerminalText(const std::wstring &);
    static std::wstring LineEnding(int index);
    std::wstring SelectedLineEnding() const { return LineEnding(lineEndingIndex_); }
    void SetConnectedUi(bool connected);
    struct CardVisualSnapshot {
        NavItemKind kind = NavItemKind::Session;
        uint64_t id = 0;
        ToolbarIcon glyph = ToolbarIcon::Cmd;
        std::wstring title;
        std::wstring stateText;
        bool active = false;
        bool linkConnected = false;
        bool loginPending = false;
        bool unreadError = false;
        bool aiAccent = false;
        bool operator==(const CardVisualSnapshot& o) const {
            return kind == o.kind && id == o.id && glyph == o.glyph && title == o.title &&
                   stateText == o.stateText && active == o.active && linkConnected == o.linkConnected &&
                   loginPending == o.loginPending && unreadError == o.unreadError && aiAccent == o.aiAccent;
        }
        bool operator!=(const CardVisualSnapshot& o) const { return !(*this == o); }
    };
    CardVisualSnapshot BuildCardVisual(const NavItem& nav);
    void RefreshConnectionList();
    static std::wstring ConnectionCardTitle(const SessionState&);

    bool LoadUiState();
    void SaveUiState();
    void LoadTftpState();
    void SetRightPanelCollapsed(bool collapsed);
    void SetLeftPanelCollapsed(bool collapsed);
    int LeftWidth() const;
    int ExpandedLeftWidth() const;
    std::wstring BootProfileKey(const SessionState&) const;
    bool SidebarCollapsed() const;
    int SidebarWidth() const;
    void SyncAiTerminal();
    bool HasRunningAiExec() const;
    void SyncAiTargetBinding();
    enum class AiSidebarTab { Compile, Terminal, Changes };
    struct AiExecHistoryEntry;
    bool ShowingAiExecTerminal() const;
    TerminalViewport::State* ActiveTerminalViewState();
    const TerminalViewport::State* ActiveTerminalViewState() const;
    void SelectAiSidebarTab(AiSidebarTab tab, bool userInitiated = true);
    void UpdateAiChangesTabBadge();
    void EnsureAiExecParser();
    void ResetAiExecTerminalToEntry(const AiExecHistoryEntry &entry);
    void RefreshAiExecCombo();
    bool CopyTextToClipboard(HWND owner, const std::wstring &text, const wchar_t *notice);
    void CopyAiExecOutput();
    void HandleAiTurnStarted(std::uint64_t turnSeq);
    void HandleAiTurnStarted(std::uint64_t cardId, std::uint64_t turnSeq);
    void HandleAiExecEvent(const ai::ExecProgressEvent &event);
    void HandleAiExecEvent(std::uint64_t cardId, const ai::ExecProgressEvent &event);
    void FocusAiExecInSidebar(const std::string &execId);
    void FocusAiExecInSidebar(std::uint64_t cardId, const std::string &execId);
    void HandleAiFileChanges(const std::vector<ai::FileChangeRecord> &records,
                             std::uint64_t turnSeq,
                             const std::string &focusChangeId,
                             bool autoSwitch);
    void HandleAiFileChanges(std::uint64_t cardId,
                             const std::vector<ai::FileChangeRecord> &records,
                             std::uint64_t turnSeq,
                             const std::string &focusChangeId,
                             bool autoSwitch);
    void RefreshPowerTargets();
    std::shared_ptr<PowerKeywordRun> CreatePowerKeywordRun(const PowerKeywordConfig &config);
    void SyncPowerTerminal();
    void SyncTerminalVisibility();
    bool LiveMonitorPage() const { return aiVisible_ || powerVisible_; }

    void ShowSftpPanel(bool show,bool preserveXfer=false);
    void ShowXferPanel();
    void ShowTftpPanel(bool show=true);
    XferPane::Target XferTarget();
    void QueueSidebarVisibility(UiLayoutBatch& batch, int contentWidth);
    void RefreshSftp(const std::wstring& directory = {}, bool followTerminal = false);
    bool RefreshPendingSftpDirectory();
    static SftpController::Endpoint SftpEndpoint(const SessionState&);
    void EditSftpPath();
    void FinishSftpPathEdit(bool apply);
    void ShowCardContextMenu(NavItem item, POINT screenPoint);
    bool CanUseCardAction(NavItem item, CardAction action);
    void RunCardAction(NavItem item, CardAction action);
    std::optional<NavItem> HeaderCard();
    CardAction HeaderDisconnectAction(NavItem item);
    void ClosePowerCard();
    bool closePowerCardAfterDisconnect_ = false;
    std::wstring CardAliasKey(NavItem item);
    static std::wstring SessionAliasKey(const SessionState& session);
    std::wstring ReadCardAlias(const std::wstring& key) const;
    std::map<std::wstring, std::wstring> cardAliases_;
    void QueryTerminalDirectory(bool installHook);
    void SftpColumnWidths(int width, int& name, int& size, int& modified) const;
    static LRESULT CALLBACK SftpHeaderSubclassProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void NavigateSftp(size_t index);
    void NavigateSftpBreadcrumb(POINT point);
    void SetSftpSort(SftpSortColumn column);
    std::vector<size_t> SelectedSftpIndices() const;
    void ShowSftpContextMenu(POINT screenPoint);
    void ShowSftpTransferContextMenu(POINT screenPoint);
    void HandleSftpDrop(HDROP drop);
    void UploadSftp();
    void DownloadSftp();
    bool StartSftpUpload(const std::wstring& localPath,
        const std::wstring& remoteDirectory = {});
    void StartSftpDownload(const std::wstring& remotePath, const std::wstring& localPath,
        std::uint64_t expectedSize, bool replaceExisting);
    void StartNextSftpTransfer();
    void CancelSftpTransfer(std::uint64_t transferId);
    void RetrySftpTransfer(std::uint64_t transferId);
    void ClearFinishedSftpTransfers();
    void RefreshSftpTransferList();
    void HandleSftpProgress(LPARAM value);
    void CreateSftpDirectory();
    void RenameSelectedSftpEntry();
    void DeleteSelectedSftpEntries();
    void ChangeSelectedSftpMode();
    void CopySelectedSftpPaths();
    void EnterSelectedSftpDirectoryInTerminal();
    void StartSftpMutation(SftpMutationKind kind, const std::vector<std::wstring>& paths,
        const std::wstring& value = {}, const std::vector<bool>& directories = {});
    bool PromptSftpValue(const std::wstring& title, const std::wstring& label,
        const std::wstring& initialValue, SftpInputPurpose purpose, std::wstring& value, HWND owner = nullptr);
    void HandleSftpMessage(LPARAM value);
    void SetSftpBusy(bool busy);
    void RefreshSftpList();

    void LoadCommands();
    bool SaveCommands();
    void MarkCommandsDirty();
    bool LoadCommandsFromFile(const std::wstring& path, std::wstring& error);
    bool SaveCommandsToFile(const std::wstring& path, std::wstring& error) const;
    void RefreshCommandList();
    void UpdateCommandActions();
    void EditCommand(size_t index);
    void MoveCommand(size_t from, size_t to);
    void UpdateCommandDrag(POINT point, bool edgeScroll);
    void EndCommandDrag(bool commit);
    void ImportCommandFile(const std::wstring& path);
    void ImportCommands();
    void ExportCommands();
    void AddCommand();
    void DeleteSelectedCommand();
    void CreateCommandDialogStep(HWND dialog, const std::wstring& text);
    void ResetCommandDialogSteps(HWND dialog, const std::vector<std::wstring>& commands);
    void LayoutCommandDialog(HWND dialog);
    void UpdateCommandDialogValidation(HWND dialog);
    std::wstring DefaultCommandsPath() const;
    std::wstring InitialCommandDirectory();
    void RememberCommandDirectory(const std::wstring& selectedPath);

    HWND CreateChild(const wchar_t* type, const wchar_t* text, DWORD style, int id);
    static std::wstring ControlText(HWND control);
    static void SetControlText(HWND control, const std::wstring& text);

    HWND window_ = nullptr;
    HINSTANCE instance_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT terminalFont_ = nullptr;
    HBRUSH windowBrush_ = nullptr;
    HBRUSH panelBrush_ = nullptr;
    HBRUSH terminalBrush_ = nullptr;
    bool darkMode_ = false;
    bool compactNavigation_ = false;
    int compactNavigationWidth_ = 0;
    HWND navigationTooltip_ = nullptr;
    std::wstring navigationTipText_;
    int selectedMode_ = -1;
    int lineEndingIndex_ = 0;
    UINT selectedCodePage_ = CP_UTF8;
    bool localEchoEnabled_ = false;
    bool timestampEnabled_ = true;
    // Missing INI key defaults to the user-requested ASCII shortcut.
    bool serialF2CustomEnabled_ = true;
    shortcuts::Bindings shortcutBindings_ = shortcuts::Defaults;
    wchar_t pendingHighSurrogate_ = 0;
    UiFieldStyle dialogFieldStyle_{&darkMode_, nullptr, 96};

    std::vector<HWND> toolbarButtons_;
    ApiServer apiServer_;
    std::vector<NavItem> connectionListItems_;
    std::vector<CardVisualSnapshot> connectionListVisuals_;
    SessionService sessionService_;
    PowerService powerService_;
    AiDeviceBridge aiDeviceBridge_{powerService_, sessionService_};
    PowerPane powerPane_;
    BoardSmokeTest boardSmokeTest_;
    BoardSmokePane boardSmokePane_;
    AiPetPane aiPet_;
    pet::Settings petSettings_;
    std::wstring uiSettingsPath_;
    std::wstring lastManualLogPath_;
    UiSettingsWriter uiSettingsWriter_;
    bool aiVisible_ = false;
    bool aiMonitorCollapsed_ = false;
    int aiMonitorWidth_ = 360;
    int aiMonitorRatio_ = 500;
    bool aiMonitorWrap_ = false;
    HWND aiWrapButton_ = nullptr;
    HWND aiTerminalHeader_ = nullptr;
    HWND aiCompileTabButton_ = nullptr;
    HWND aiTerminalTabButton_ = nullptr;
    HWND aiChangesTabButton_ = nullptr;
    HWND aiExecCombo_ = nullptr;
    HWND aiExecCopyButton_ = nullptr;
    AiChangesPane aiChangesPane_;
    AiSidebarTab aiSidebarTab_ = AiSidebarTab::Terminal;
    std::string aiPreviewSessionId_;
    struct AiExecHistoryEntry {
        std::string execId;
        std::string command;
        std::string cwd;
        std::string rawLog;
        std::string utf8Carry;
        bool running = true;
        bool failed = false;
        bool timedOut = false;
        bool cancelled = false;
        int exitCode = 0;
        std::uint64_t durationMs = 0;
    };
    struct AiCardState {
        bool boardSmoke = false;
        std::uint64_t id = 0;
        std::wstring customTitle;
        std::unique_ptr<AiPane> pane;
        std::shared_ptr<ai::LocalWorkspaceService> localWorkspace;
        std::unique_ptr<mcp::McpDispatcher> loopbackMcpDispatcher;
        std::unique_ptr<mcp::McpHttpServer> loopbackMcpServer;
        AiSidebarTab sidebarTab = AiSidebarTab::Terminal;
        bool userOverrodeRightViewInTurn = false;
        std::string previewSessionId;
        std::vector<AiExecHistoryEntry> execHistory;
        std::string execSelectedId;
        std::vector<ai::FileChangeRecord> fileChanges;
        std::uint64_t fileChangesTurnSeq = 0;
        std::string fileChangesFocusId;
        bool unreadComplete = false;
        bool unreadError = false;
        bool wasTaskRunning = false;
    };
    std::wstring AiAliasKey(const AiCardState& card) const;
    std::vector<std::unique_ptr<AiCardState>> aiCards_;
    std::uint64_t activeAiCardId_ = 0;
    std::uint64_t nextAiCardId_ = 1;
    std::map<std::string, std::uint64_t> sessionAiWriteOwner_;
    TerminalViewport::State aiExecTerminalState_;
    std::shared_ptr<TerminalParseScheduler::Context> aiExecParser_;
    std::uint64_t aiExecMinimumSequence_ = 0;
    std::uint64_t aiExecSnapshotSequence_ = 0;
    bool aiRemoteConnect_ = false;
    std::uint64_t aiRemoteConnectCardId_ = 0;
    HWND aiButton_ = nullptr;

    AiCardState* FindAiCard(std::uint64_t cardId);
    const AiCardState* FindAiCard(std::uint64_t cardId) const;
    AiCardState* ActiveAiCard();
    const AiCardState* ActiveAiCard() const;
    AiPane* ActiveAiPane();
    const AiPane* ActiveAiPane() const;
    std::shared_ptr<ai::LocalWorkspaceService> ActiveLocalWorkspace() const;
    std::wstring AiCardTitle(const AiCardState& card) const;
    bool AnyAiConnected() const;
    bool AnyAiBusy() const;
    void UpdateAiPetActivity();
    AiCardState* CreateAiCard();
    void OpenNewAiCard();
    void SelectAiCard(std::uint64_t cardId, bool connectIfDisconnected = false);
    void CloseAiCard(std::uint64_t cardId);
    void ShutdownAllAiCards();
    bool powerVisible_ = false;
    bool boardSmokeVisible_ = false;
    std::uint64_t boardSmokeSerialId_ = 0, boardSmokeAiId_ = 0;
    std::uint64_t boardTerminalGeneration_ = 0, boardTerminalInputId_ = 0;
    std::weak_ptr<IConnection> boardTerminalConnection_;
    std::string boardSmokePowerId_;
    std::vector<std::string> boardSmokeAddresses_;
    std::string boardSmokeAddress_;
    int boardSmokeChannel_ = 0;
    bool powerPageOpened_ = false;
    bool powerMonitorCollapsed_ = false, powerMonitorWrap_ = false;
    int powerMonitorRatio_ = 500;
    HWND powerMonitorTarget_ = nullptr;
    std::string powerMonitorSession_;
    std::vector<std::string> powerMonitorIds_;
    std::vector<std::wstring> powerMonitorLabels_;
    HWND cmdButton_ = nullptr, powerButton_ = nullptr;
    ToolbarIcons toolbarIcons_;
    HWND themeButton_ = nullptr;
    HWND settingsButton_ = nullptr;
    HWND updateRestartButton_ = nullptr;
    HWND disconnectButton_ = nullptr;
    HWND reconnectButton_ = nullptr;
    HWND disconnectAllButton_ = nullptr;
    HWND connectionHeader_ = nullptr;
    HWND connectionList_ = nullptr;
    std::vector<std::uint64_t> reconnectAllSessions_;
    bool reconnectAllPower_ = false, reconnectAllActive_ = false;
    void ContinueReconnectAll();
    std::wstring commandSourcePath_;
    bool windowResizing_ = false;
    bool disconnectAllPending_ = false;
    std::string powerDisconnectActionId_;
    std::wstring powerAlert_;
    bool disconnectAllInProgress_ = false;
    HWND terminal_ = nullptr;
    HWND status_ = nullptr;
    HWND statusTip_ = nullptr;
    std::wstring statusText_, displayedStatusText_;
    int statusHeight_ = 0;
    HWND commandHeader_ = nullptr;
    HWND sftpTabButton_ = nullptr;
    HWND xferTabButton_ = nullptr;
    HWND sharedTransferProgress_ = nullptr;
    RECT transferTftpFrame_{}, transferSerialFrame_{};
    size_t transferProgressSelection_ = 0;
    HWND rightPanelToggleButton_ = nullptr;
    CommandNotebook notebook_;
    HWND commandHint_ = nullptr;
    HWND commandList_ = nullptr;
    bool notebookRepeating_ = false;
    std::uint64_t notebookRound_ = 0;
    std::shared_ptr<std::atomic_bool> commandSendPermit_;
    void RunNotebook(std::vector<std::wstring> commands, bool repeat = false);
    std::wstring NotebookPath() const;
    std::wstring lastNotebookPlan_;
    ULONGLONG lastNotebookAt_ = 0;
    std::uint64_t lastNotebookSession_ = 0;
    HWND saveCommandsButton_ = nullptr;
    HWND importButton_ = nullptr;
    HWND exportButton_ = nullptr;
    HWND addCommandButton_ = nullptr;
    bool addCommandCompact_ = false;
    HWND deleteCommandButton_ = nullptr;
    HWND sftpPath_ = nullptr;
    HWND sftpPathEdit_ = nullptr;
    std::uint64_t sftpPathEditSession_ = 0;
    POINT sftpPathClick_{};
    HWND sftpNameHeader_ = nullptr;
    HWND sftpSizeHeader_ = nullptr;
    HWND sftpModifiedHeader_ = nullptr;
    HWND sftpList_ = nullptr;
    HWND sftpTooltip_ = nullptr;
    std::wstring sftpHoverText_;
    HWND sftpTransferToggleButton_ = nullptr;
    HWND sftpTransferList_ = nullptr;
    HWND sftpClearTransfersButton_ = nullptr;
    HWND sftpUpButton_ = nullptr;
    HWND sftpRefreshButton_ = nullptr;
    HWND sftpUploadButton_ = nullptr;
    HWND sftpDownloadButton_ = nullptr;

    std::vector<std::unique_ptr<SessionState>> sessions_;
    SessionState* activeSession_ = nullptr;
    IConnection* connection_ = nullptr;
    SessionLogger* logger_ = nullptr;
    std::shared_ptr<LogExportJob> logExportJob_;
    std::thread logExportThread_;
    std::wstring logExportNotice_;
    std::wstring logExportMainStatus_;
    std::uint64_t nextSessionId_ = 1;
    std::wstring activeConnectionName_;
    CommandMacroController macro_;
    int draggingCommandIndex_ = -1;
    int commandDropIndex_ = -1;
    int pendingCommandDragIndex_ = -1;
    int commandInsertIndex_ = -1;
    bool commandDragInside_ = true;
    POINT commandDragOrigin_{};
    POINT commandDragGrab_{};
    HWND commandDragGhost_ = nullptr;
    int hoveredCommandIndex_ = -1;
    int hoveredCommandAction_ = 0;
    int pressedCommandIndex_ = -1, pressedCommandAction_ = 0;
    int armedCommandIndex_ = -1, armedCommandAction_ = 0;
    HWND scrollingList_ = nullptr;
    bool connectionListKeyboardInput_ = false;
    int scrollingThumbOffset_ = 0;
    int terminalFontHeight_ = 16;
    std::wstring commandDirectory_;
    int rightPanelWidth_ = 360;
    bool rightPanelCollapsed_ = false;
    std::string pendingPowerMonitorSession_;
    std::map<std::wstring,std::pair<std::string,unsigned>> bootPresets_;
    bool leftPanelCollapsed_ = false, leftPanelAnimating_ = false;
    int leftPanelAnimatedWidth_ = -1, leftPanelAnimationFrom_ = 0, leftPanelAnimationTo_ = 0;
    ULONGLONG leftPanelAnimationAt_ = 0;
    bool rightPanelAutoCollapsed_ = false;
    bool rightPanelDragging_ = false, leftPanelDragging_ = false;
    HWND dragFrozenOverlay_ = nullptr;
    HDC dragSnapshotDc_ = nullptr;
    HBITMAP dragSnapshotBmp_ = nullptr;
    HGDIOBJ dragSnapshotOldBmp_ = nullptr;
    int dragSnapshotWidth_ = 0, dragSnapshotHeight_ = 0, dragSnapshotTop_ = 0;
    int dragOrigLeftWidth_ = 0, dragOrigCenterLeft_ = 0, dragOrigCenterRight_ = 0, dragOrigRightLeft_ = 0;
    int boardDragDivider_ = -1;
    RECT boardDragPane_{};
    int boardDragStartDivider_ = 0;
    void BeginFrozenSplitterDrag(bool showOverlay = true);
    void EndFrozenSplitterDrag();
    void PaintFrozenDragOverlay(HDC dc);
    static LRESULT CALLBACK FrozenDragOverlayProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    int leftPanelWidth_ = 190;
    std::wstring clipboardNotice_;
    void ShowClipboardNotice(const std::wstring&);
    bool rightPanelAnimating_ = false;
    int rightPanelAnimatedWidth_ = -1, rightPanelAnimationFrom_ = 0, rightPanelAnimationTo_ = 0;
    ULONGLONG rightPanelAnimationAt_ = 0;
    SftpController sftp_;
    xfer::TransferController xfer_;
    XferPane xferPane_;
    bool xferPanelVisible_ = false;
    bool sftpPanelVisible_ = false;
    bool restoringSidebarTab_ = false;
    std::shared_ptr<TftpServer> tftpServer_;
    TftpPane tftpPane_;
    bool tftpPanelVisible_ = false;
    std::vector<SftpBreadcrumbHit> sftpBreadcrumbHits_;
    int sftpNameWidth_ = 180;
    int sftpColumnDragging_ = 0;
    int sftpColumnDragX_ = 0;
    int sftpColumnDragWidth_ = 0;
    int hoveredSftpBreadcrumb_ = -1;
    bool sftpTransferExpanded_ = false;
    bool statusIsError_ = false;

    std::thread connectionThread_;
    BackgroundCleanup connectionCleanup_;
    PaintBuffer windowPaintBuffer_;
    TerminalViewport terminalViewport_;
    TerminalSearchBar terminalSearchBar_;
    TerminalSearchWorker terminalSearchWorker_;
    const TerminalViewport::State* terminalSearchOwner_ = nullptr;
    std::uint64_t terminalSearchGeneration_ = 0;
    std::uint64_t terminalSearchScheduledRevision_ = 0;
    std::uint64_t terminalSearchAppliedRevision_ = 0;
    std::uint64_t terminalSearchUiRevision_ = 0;
    std::wstring terminalSearchQuery_;
    std::shared_ptr<const std::vector<TerminalSearchMatch>> terminalSearchMatches_;
    int terminalSearchIndex_ = -1;
    bool terminalSearchRefreshPending_ = false;
    bool terminalSearchScrollOnReady_ = false;
    mutable PerformanceMetrics performanceMetrics_;
    TerminalParseScheduler terminalParser_;
    std::atomic_bool connectionCancel_{false};
    bool cancelledConnectionPending_ = false;
    bool connectionResultReady_ = false, connectionResultSuccess_ = false;
    std::wstring connectionResultError_;
    std::unique_ptr<SessionState> pendingSession_;
    std::vector<ReceivedItem> pendingConnectionData_;
    size_t pendingConnectionBytes_ = 0;
    std::atomic<bool> closing_{false};
    std::thread shutdownThread_;
    bool shutdownComplete_ = false;
    std::thread updateThread_;
    std::atomic<bool> updateCancel_{false};
    std::unique_ptr<update::UpdateResult> readyUpdate_;
    SessionReceiveDispatcher receiveDispatcher_;
    bool measurePaint_ = false;
    bool terminalPaintPending_ = false;
    ULONGLONG lastTerminalPaintTick_ = 0;
    ULONGLONG lastSplitterLayoutTick_ = 0;
    bool receiveContinuation_ = false; // UI thread: continue at the next paint opportunity, with no timer delay.
    std::atomic<HWND> receiveWindow_{nullptr};
    std::set<std::uint64_t> loggerErrorsShown_;

    std::thread discoveryThread_;
    std::atomic_bool discoveryCancel_{false};
    std::atomic_bool discoveryFinished_{true};
    unsigned discoveryGeneration_ = 0;
    HWND discoveryDialog_ = nullptr;
    std::uint16_t discoveredSerialPort_ = 0;
    int pendingMode_ = 0;
    bool pendingHostKeyReverify_ = false;
    bool pendingSaveSshHistory_ = false;
    std::wstring loadedSshCredentialTarget_;
    std::wstring pendingEmployeeNumber_;
    Json sshHistory_ = Json::array();
    std::vector<std::wstring> remoteSerialHistory_, remoteSerialBatch_;
    std::wstring remoteSerialBatchHost_;
    std::string remoteSerialBatchInstance_;
    std::uint16_t remoteSerialBatchPort_ = 0;
    size_t discoveredRemoteSerialCount_ = 0;
    void ConnectNextRemoteSerial();
    bool initializingConnectionDialog_ = false;
    SerialSettings pendingSerial_;
    std::wstring pendingHost_;
    std::wstring pendingUsername_;
    std::wstring pendingPassword_;
    std::uint16_t pendingPort_ = 0;
    std::wstring pendingRemoteSerial_, pendingRemoteLabel_;
    std::vector<SerialPortInfo> serialPorts_;
    struct SerialPortScan {
        std::atomic<bool> done{false};
        std::vector<SerialPortInfo> ports;
        std::wstring error;
    };
    std::shared_ptr<SerialPortScan> serialPortScan_;
    std::thread serialPortScanThread_;
    std::string pendingRemoteInstance_;
    CommandItem pendingCommand_;
    std::wstring pendingSftpInputTitle_;
    std::wstring pendingSftpInputLabel_;
    std::wstring pendingSftpInputValue_;
    std::wstring pendingSftpInputError_;
    SftpInputPurpose pendingSftpInputPurpose_ = SftpInputPurpose::Name;
    int editingCommandIndex_ = -1;
    std::vector<HWND> commandDialogStepEdits_;
    std::vector<HWND> commandDialogRemoveButtons_;

    std::unique_ptr<mcp::McpIpcServer> mcpIpcServer_;
    std::unique_ptr<mcp::McpHttpServer> mcpEmbeddedServer_;
    std::unique_ptr<mcp::McpDispatcher> mcpDispatcher_;
    std::shared_ptr<ai::LocalWorkspaceService> localWorkspace_ = std::make_shared<ai::LocalWorkspaceService>();
    mutable std::mutex activeMcpWorkspaceMutex_;
    std::shared_ptr<ai::LocalWorkspaceService> activeMcpWorkspace_;
    BackgroundCleanup aiRemoteFsWorker_;
    std::atomic<bool> mcpStopping_{false};
    bool mcpEnabled_ = true;
    uint16_t mcpPort_ = 7080;
    std::string mcpBindIp_ = "0.0.0.0";
    std::string mcpAuthToken_;
    ULONGLONG powerTestLastActivityTick_ = 0;

    void StartMcpIpc();
    void StopMcpIpc();
    std::unique_ptr<mcp::McpDispatcher> CreateMcpDispatcher(
        bool http, std::shared_ptr<ai::LocalWorkspaceService> workspaceOverride = nullptr);
    void StartEmbeddedMcpServer();
    std::wstring mcpStartError_;
    void StopEmbeddedMcpServer();
    uint16_t EnsureAiCardMcpPort(std::uint64_t cardId);
    void RunAiRemoteFsForCard(std::uint64_t cardId, const std::string& op, const Json& params,
                              AiPane::RemoteFsCallback done);
    Json DispatchMcpToUi(const std::string& method, const Json& params, bool http);
    Json McpExecute(const std::string& method, const Json& params);
    SessionState* ResolveTargetSession(const Json& params, std::string& err);
    uint64_t mcpRequestSeq_ = 0;
};

} // namespace serialctl

#include "MainWindow.h"
#include "SerialConnection.h"
#include "SerialShortcut.h"
#include "GatewayFixture.h"
#include "UiTestEvidence.h"
#include "AiTestRegistry.h"
#include "UiMetrics.h"
#include "Win32Helpers.h"
#include "resource.h"
#include "SshCredentials.h"
#include <gdiplus.h>
#include <iostream>
#include <stdexcept>
#include <shellapi.h>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <chrono>
#include <cstring>

namespace serialctl {
struct ApiServerTestAccess {
    static std::unique_lock<std::mutex> HoldPublication(ApiServer& server) {
        return std::unique_lock<std::mutex>(server.mutex_);
    }
};
namespace {
void Require(bool ok, const char* reason) {
    if (!ok) { std::cerr << "FAILED: " << reason << std::endl; throw std::runtime_error(reason); }
}
struct Transport : IConnection {
    std::atomic_bool connected{true};
    unsigned input = CP_UTF8;
    unsigned writes = 0;
    Bytes sent;
    bool Start(DataCallback, StatusCallback, std::wstring&) override { return true; }
    void Stop() override { connected = false; }
    bool IsConnected() const override { return connected; }
    bool Send(const Bytes& data, std::wstring&) override { ++writes; sent = data; return connected; }
    unsigned InputCodePage() const override { return input; }
    unsigned OutputCodePage() const override { return CP_UTF8; }
};
struct HeldTransport : IConnection {
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic_bool connected{true}, cancelled{false};
    ~HeldTransport() override { if (release) CloseHandle(release); if (entered) CloseHandle(entered); }
    bool Start(DataCallback, StatusCallback, std::wstring&) override { return true; }
    void CancelStart() override { cancelled = true; }
    void Stop() override {
        SetEvent(entered);
        WaitForSingleObject(release, INFINITE);
        connected = false;
    }
    bool IsConnected() const override { return connected; }
    bool Send(const Bytes&, std::wstring&) override { return connected; }
};
Json Wait(PowerService& power, Json action) {
    Require(!action.contains("error"), "Power operation not accepted");
    const auto end = GetTickCount64() + 5000;
    do {
        auto result = power.Action(action.at("id"));
        if (result.value("state", std::string()) != "queued" && result.value("state", std::string()) != "running")
            return result;
        Sleep(10);
    } while (GetTickCount64() < end);
    throw std::runtime_error("Power operation timed out");
}
}
struct AiPaneTestAccess {
    static void SetBusy(AiPane& pane, bool busy) { pane.busy_ = busy; }
    static void Inject(AiPane& pane, const ai::Json& event) { pane.Event(event); }
};
struct AiDeviceTestAccess {
    static void IsolateLogs(const std::filesystem::path& directory) {
        SessionLogger::fixtureLogDirectory_ = directory.wstring();
    }
    static void PrepareWindowFixture() {
        // Set process-local inputs once, before constructing MainWindow or PowerService.
        const auto root = std::filesystem::temp_directory_path() /
            (L"SerialCtlWindowFixture-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        Require(std::filesystem::create_directory(root), "Create unique window fixture directory");
        const auto logs = root / L"logs";
        Require(std::filesystem::create_directory(logs), "Create window fixture log directory");
        const auto settings = root / L"settings.ini";
        Require(WritePrivateProfileStringW(L"Pet", L"Enabled", L"0", settings.c_str()) &&
                WritePrivateProfileStringW(L"Mcp", L"Enabled", L"0", settings.c_str()), "Seed isolated window settings");
        IsolateLogs(logs);
        TftpServer::fixtureOffline_ = true;
        std::wcout << L"Window fixture directory: " << root.wstring() << std::endl;
    }
    static bool CreateFixtureWindow(MainWindow& main) {
        Require(!SessionLogger::fixtureLogDirectory_.empty() && TftpServer::fixtureOffline_,
                "Window fixture isolation was configured before construction");
        const auto root = std::filesystem::path(SessionLogger::fixtureLogDirectory_).parent_path();
        main.fixtureConfigDirectory_ = root.wstring();
        main.powerPane_.fixtureTaskPath_ = (root / L"power-task.ini").wstring();
        if (!main.Create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE)) return false;
        Require(main.uiSettingsPath_ == (root / L"settings.ini").wstring() &&
                std::filesystem::is_regular_file(root / L"command-notebook.txt"), "Window loads settings and creates notebook in fixture directory");
        Require(!main.apiServer_.Running() && !main.mcpIpcServer_ && !main.mcpEmbeddedServer_ &&
                !main.tftpServer_->IsListening() && !main.updateThread_.joinable(), "Window fixture starts no production services");
        return true;
    }
    struct MenuProbe {
        HMENU menu = nullptr;
        std::array<UINT, 4> states{};
        std::array<std::wstring, 4> labels{};
        int count = 0;
        UINT key = VK_ESCAPE;
        unsigned steps = 1;
        std::function<void()> duringMenu;
        static LRESULT CALLBACK Observe(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
            auto& probe = *reinterpret_cast<MenuProbe*>(ref);
            if (m == WM_INITMENUPOPUP) {
                probe.menu = reinterpret_cast<HMENU>(w);
                probe.count = GetMenuItemCount(probe.menu);
                for (UINT i = 0; i < 4; ++i) {
                    wchar_t text[32]{};
                    GetMenuStringW(probe.menu, i, text, 32, MF_BYPOSITION);
                    probe.labels[i] = text;
                    probe.states[i] = GetMenuState(probe.menu, i, MF_BYPOSITION);
                }
                if (probe.duringMenu) probe.duringMenu();
                if (probe.key != VK_ESCAPE) {
                    for (unsigned i = 0; i < probe.steps; ++i) PostMessageW(h, WM_KEYDOWN, probe.key, 0);
                    PostMessageW(h, WM_KEYDOWN, VK_RETURN, 0);
                } else PostMessageW(h, WM_KEYDOWN, VK_ESCAPE, 0);
            }
            return DefSubclassProc(h, m, w, l);
        }
    };
    static void RunConnectionMenu(HWND parent) {
        using Kind = MainWindow::NavItemKind;
        using Action = MainWindow::CardAction;
        wchar_t root[32768]{};
        const auto length = GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR", root, 32768);
        const auto directory = (length && length < 32768 ? std::filesystem::path(root) : std::filesystem::temp_directory_path()) /
            (L"connection-card-menu-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        Require(std::filesystem::create_directories(directory), "isolate menu fixture logs");
        IsolateLogs(directory);
        MainWindow main;
        test::Wsa winsock;
        SessionService shared;
        ApiServer loopback;
        main.window_ = parent;
        main.instance_ = GetModuleHandleW(nullptr);
        main.connectionList_ = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | LBS_NOTIFY,
            0, 0, 300, 300, parent, nullptr, main.instance_, nullptr);
        Require(main.connectionList_ && SetWindowSubclass(main.connectionList_, MainWindow::OverlayListSubclassProc,
                2, reinterpret_cast<DWORD_PTR>(&main)), "create native connection list fixture");
        Require(SetWindowSubclass(parent, FixtureParent, 9207, reinterpret_cast<DWORD_PTR>(&main)), "relay app messages");
        main.uiFont_ = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        main.uiSettingsPath_ = (directory / L"settings.ini").wstring();
        Require(WritePrivateProfileStringW(L"Fixture", L"Retain", L"saved", main.uiSettingsPath_.c_str()), "seed independent settings");
        auto add = [&](std::uint64_t id, const wchar_t* port) {
            auto row = std::make_unique<MainWindow::SessionState>();
            row->id = id;
            row->mode = 1;
            row->name = L"Controlled serial";
            row->serialSettings.portName = port;
            row->serialSettings.friendlyName = L"Fixture adapter";
            row->connection = std::make_shared<Transport>();
            auto* ptr = row.get();
            main.sessions_.push_back(std::move(row));
            return ptr;
        };
        auto* active = add(700, L"COM70");
        auto* target = add(701, L"COM71");
        main.activeSession_ = active;
        auto board = std::make_unique<MainWindow::AiCardState>();
        board->id = 10; board->boardSmoke = true;
        main.aiCards_.push_back(std::move(board));
        auto builder = std::make_unique<MainWindow::AiCardState>();
        builder->id = 11;
        main.aiCards_.push_back(std::move(builder));
        main.boardSmokeAiId_ = 11;
        main.boardSmokeSerialId_ = 701;
        main.boardSmokeVisible_ = true;
        main.RefreshConnectionList();
        ShowWindow(parent, SW_SHOWNOACTIVATE);
        auto menu = [&](int row, bool keyboard, std::array<bool, 4> expected, UINT key = VK_ESCAPE,
                        std::function<void()> changed = {}, unsigned steps = 1) {
            MenuProbe probe;
            probe.key = key;
            probe.steps = steps;
            probe.duringMenu = std::move(changed);
            Require(SetWindowSubclass(parent, MenuProbe::Observe, 9208, reinterpret_cast<DWORD_PTR>(&probe)) != FALSE,
                    "install native menu observation");
            LPARAM position = -1;
            if (!keyboard) {
                RECT rect{};
                SendMessageW(main.connectionList_, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect));
                POINT pt{rect.left + 5, rect.top + 3};
                ClientToScreen(main.connectionList_, &pt);
                position = MAKELPARAM(pt.x, pt.y);
            } else {
                Require(SendMessageW(main.connectionList_, LB_GETCURSEL, 0, 0) == row, "keyboard uses selected row");
            }
            SendMessageW(main.connectionList_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(main.connectionList_), position);
            RemoveWindowSubclass(parent, MenuProbe::Observe, 9208);
            Require(probe.count == 4 && probe.labels == std::array<std::wstring, 4>{L"关闭", L"重连", L"断开", L"重命名"},
                    "actual native popup contains the four exact labels in order");
            for (size_t i = 0; i < expected.size(); ++i)
                Require(expected[i] == !(probe.states[i] & (MF_GRAYED | MF_DISABLED)), "native popup enablement");
        };
        menu(2, true, {true, false, false, true});
        menu(1, false, {true, false, true, true}, VK_DOWN, [&] {
            main.boardSmokeTest_.reservedSerialId_ = target->id;
            main.boardSmokeTest_.running_ = true;
        });
        Require(!target->disconnecting && main.boardSmokeVisible_, "stale close cannot interrupt newly reserved serial");
        menu(1, false, {false, false, false, false});
        menu(3, false, {false, false, false, false});
        menu(0, false, {true, false, true, true});
        main.boardSmokeTest_.running_ = false;
        const auto targetKey = main.SessionAliasKey(*target);
        const auto activeKey = main.SessionAliasKey(*active);
        const auto dialogHook = SetWindowsHookExW(WH_CBT, [](int code, WPARAM w, LPARAM l) -> LRESULT {
            if (code == HCBT_ACTIVATE) {
                const auto dialog = reinterpret_cast<HWND>(w);
                if (GetDlgItem(dialog, IDC_SFTP_INPUT)) {
                    SetDlgItemTextW(dialog, IDC_SFTP_INPUT, L"测试台 \"B\"");
                    PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                }
            }
            return CallNextHookEx(nullptr, code, w, l);
        }, nullptr, GetCurrentThreadId());
        Require(dialogHook != nullptr, "observe native rename dialog");
        menu(1, false, {true, false, true, true}, VK_UP);
        UnhookWindowsHookEx(dialogHook);
        Require(main.ConnectionCardTitle(*target) == L"测试台 \"B\"" &&
                main.ConnectionCardTitle(*active) == L"COM70 · Fixture adapter", "COM display alias is independent");
        main.RunCardAction({Kind::Session, target->id}, Action::Disconnect);
        Require(target->disconnecting && main.activeSession_ == active && main.boardSmokeVisible_,
                "background disconnect preserves the page and active session");
        const auto deadline = GetTickCount64() + 5000;
        while (!target->disconnected && GetTickCount64() < deadline) { main.PollSessionCleanup(); Sleep(1); }
        Require(target->disconnected && main.FindSession(701) == target, "async disconnect retains target card");
        menu(1, false, {true, true, false, true}, VK_DOWN);
        Require(!main.FindSession(701) && main.FindSession(700) == active && main.boardSmokeVisible_, "menu closes only targeted card");
        main.uiSettingsWriter_.Stop();
        Require(!main.uiSettingsWriter_.TakeFailure(), "settings writer flushed without errors");
        MainWindow reopened;
        reopened.uiSettingsPath_ = main.uiSettingsPath_;
        reopened.LoadUiState();
        wchar_t saved[16]{};
        GetPrivateProfileStringW(L"Fixture", L"Retain", L"", saved, 16, reopened.uiSettingsPath_.c_str());
        Require(reopened.ReadCardAlias(targetKey) == L"测试台 \"B\"" && reopened.ReadCardAlias(activeKey).empty() &&
                std::wstring(saved) == L"saved", "disk reload keeps the alias and leaves neighbor/config alone");
        auto serial = add(702, L"COM72");
        serial->mode = 3;
        serial->host = L"127.0.0.1";
        serial->remoteCom = L"COM72";
        serial->disconnected = true;
        auto peer = std::make_shared<Transport>();
        shared.Register({{"id", "session-72"}, {"kind", "serial"}, {"com", "COM72"}, {"name", "COM72"}}, peer);
        std::wstring error;
        Require(loopback.Start([&](const std::string& op, const std::string& id, const Json&) -> Json {
            if (op == "resources") return {{"resources", shared.Resources()}};
            if (op == "session.get") return shared.State(id);
            return {{"error", {{"code", "OPERATION_DENIED"}}}};
        }, error, 17720, 17735, "127.0.0.1"), "start isolated loopback share");
        loopback.SetSessions(shared.Ids());
        serial->port = static_cast<std::uint16_t>(loopback.Port());
        serial->remoteInstance = loopback.Instance();
        serial->cardAlias = L"Remote fixture";
        main.nextSessionId_ = 703;
        main.RefreshConnectionList();
        menu(1, false, {true, true, false, true}, VK_DOWN, {}, 2);
        Require(main.pendingSession_ && main.pendingSession_->remoteInstance == loopback.Instance() &&
                main.pendingSession_->remoteCom == L"COM72" && main.pendingSession_->port == loopback.Port(),
                "menu reconnect retains exact shared endpoint and instance");
        const auto connectedBy = GetTickCount64() + 5000;
        while (main.pendingSession_ && GetTickCount64() < connectedBy) {
            MSG msg{};
            while (PeekMessageW(&msg, parent, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            Sleep(1);
        }
        const auto* connected = main.FindSession(703);
        Require(connected && connected->connection->IsConnected() && connected->cardAlias == L"Remote fixture" &&
                !main.FindSession(702) && main.activeSession_ == active && main.boardSmokeVisible_ &&
                main.boardSmokeAiId_ == 11 && main.boardSmokeSerialId_ == 701,
                "shared reconnect replaces only the target generation without switching view or board bindings");
        main.powerPageOpened_ = true;
        main.RefreshConnectionList();
        menu(2, false, {true, false, false, true}, VK_DOWN);
        Require(!main.powerPageOpened_ && main.boardSmokeVisible_, "close the offline power page without changing views");
        std::cout << "[PASS] Native keyboard and hit-row context menu, ordering, disabled rows, board run recheck, "
                     "background disconnect/close/reconnect and card alias settings reload\n";
        RunConnectionHeader(loopback);
    }
    static void RunConnectionHeader(ApiServer& loopback) {
        PrepareWindowFixture();
        MainWindow main;
        Require(CreateFixtureWindow(main), "Create isolated native header window");
        auto add = [&](std::uint64_t id, bool offline) {
            auto row = std::make_unique<MainWindow::SessionState>();
            row->id = id;
            row->mode = 3;
            row->name = offline ? L"Stopped loopback" : L"Live controlled transport";
            row->host = L"127.0.0.1";
            row->port = loopback.Port();
            row->remoteCom = offline ? L"COM72" : L"COM73";
            row->remoteInstance = loopback.Instance();
            row->disconnected = offline;
            row->logger = std::make_shared<SessionLogger>();
            if (!offline) row->connection = std::make_shared<Transport>();
            main.sessions_.push_back(std::move(row));
        };
        add(800, false);
        add(801, true);
        const auto savedKey = main.SessionAliasKey(*main.FindSession(800));
        main.cardAliases_[savedKey] = L"Saved fixture connection";
        main.SaveUiState();
        main.nextSessionId_ = 802;
        const auto live = main.FindSession(800)->connection;
        auto select = [&](int index) {
            SendMessageW(main.connectionList_, LB_SETCURSEL, index, 0);
            SendMessageW(main.window_, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(main.connectionList_), LBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(main.connectionList_));
        };
        auto click = [&](HWND button) {
            Require(IsWindowVisible(button), "Header control is visible");
            SendMessageW(main.window_, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED),
                         reinterpret_cast<LPARAM>(button));
        };
        auto until = [&](auto ready, const char* why) {
            const auto deadline = GetTickCount64() + 5000;
            while (!ready() && GetTickCount64() < deadline) {
                MSG msg{};
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                Sleep(1);
            }
            Require(ready(), why);
        };
        const auto feedSession = [&](std::uint64_t id, const std::wstring& text) {
            const auto bytes = WideToMultiByte(text, CP_UTF8);
            main.PostData(id, Bytes(bytes.begin(), bytes.end()), CP_UTF8);
            until([&] {
                const auto* session = main.FindSession(id);
                return session && session->terminal.PlainText(false).find(text) != std::wstring::npos;
            }, "controlled output reaches terminal model through the receive parser");
        };
        auto state = [&](bool close, bool disconnectEnabled, bool reconnectEnabled) {
            Require(MainWindow::ControlText(main.disconnectButton_) == (close ? L"关闭卡片" : L"断开连接") &&
                reinterpret_cast<UINT_PTR>(GetPropW(main.disconnectButton_, UiButtonGlyphProperty)) ==
                    static_cast<UINT_PTR>(close ? UiGlyph::Close : UiGlyph::Disconnect) + 1 &&
                (IsWindowEnabled(main.disconnectButton_) != FALSE) == disconnectEnabled &&
                (IsWindowEnabled(main.reconnectButton_) != FALSE) == reconnectEnabled, "Header caption, glyph and enablement follow selected card");
        };
        main.RefreshConnectionList();
        select(0);
        state(false, true, false);
        main.boardSmokeSerialId_ = 801;
        main.boardSmokeTest_.reservedSerialId_ = 801;
        main.boardSmokeTest_.running_ = true;
        select(1);
        state(true, false, false);
        click(main.disconnectButton_);
        click(main.reconnectButton_);
        Require(main.FindSession(801) && !main.pendingSession_ && live->IsConnected(), "Reserved card rejects both header messages");
        select(0);
        state(false, true, false);
        main.boardSmokeVisible_ = true;
        main.RefreshConnectionList();
        state(false, false, false);
        click(main.disconnectButton_);
        Require(live->IsConnected(), "Board page cannot act on its preview or the previous selection");
        select(0);
        const auto disconnectedAt = GetTickCount64();
        click(main.disconnectButton_);
        Require(main.FindSession(800)->disconnecting && !main.FindSession(801)->disconnecting &&
                main.boardSmokeTest_.Running() && main.boardSmokeSerialId_ == 801,
                "An unreserved selected card disconnects without disturbing the reserved card or test");
        until([&] { return main.FindSession(800)->disconnected && !main.connectionCleanup_.Busy(); }, "Selected card stops asynchronously");
        state(true, true, true);
        until([&] { return GetTickCount64() - disconnectedAt >= 260; }, "Allow the close cooldown to expire");
        click(main.disconnectButton_);
        Require(!main.FindSession(800) && main.FindSession(801) && !live->IsConnected(), "Close removes only the stopped card");
        main.uiSettingsWriter_.Stop();
        Require(!main.uiSettingsWriter_.TakeFailure(), "Flush isolated saved alias");
        MainWindow reopened;
        reopened.uiSettingsPath_ = main.uiSettingsPath_;
        reopened.LoadUiState();
        Require(reopened.ReadCardAlias(savedKey) == L"Saved fixture connection", "Header close does not delete the saved connection alias");
        main.boardSmokeTest_.running_ = false;
        add(803, false);
        main.nextSessionId_ = 804;
        main.RefreshConnectionList();
        select(1);
        state(false, true, false);
        select(0);
        state(true, true, true);
        const auto peer = main.FindSession(803)->connection;
        click(main.reconnectButton_);
        Require(main.pendingSession_ && main.pendingReconnectId_ == 801 && main.pendingSession_->host == L"127.0.0.1" &&
                main.pendingSession_->port == loopback.Port() && main.pendingSession_->remoteCom == L"COM72" &&
                main.pendingSession_->remoteInstance == loopback.Instance(), "Header reconnect reuses the selected card's exact endpoint");
        until([&] { return !main.pendingSession_; }, "Selected card reconnects through the existing worker");
        const auto* restored = main.FindSession(804);
        Require(restored && restored == main.activeSession_ && restored == main.sessions_.front().get() &&
                restored->connection->IsConnected() && !main.FindSession(801) && peer->IsConnected() && !main.reconnectAllActive_,
                "Reconnect restores only the selected card in place and does not start a batch");
        state(false, true, false);
        const auto boardId = 50u;
        const auto builderId = 51u;
        auto addCard = [&](std::uint64_t id, bool board) {
            auto card = std::make_unique<MainWindow::AiCardState>();
            card->id = id;
            card->boardSmoke = board;
            main.aiCards_.push_back(std::move(card));
        };
        addCard(boardId, true);
        addCard(builderId, false);
        RECT normal{};
        GetWindowRect(main.terminal_, &normal);
        feedSession(804, L"ORDINARY-ONLY");
        main.boardSmokeAiId_ = builderId;
        main.boardSmokeSerialId_ = 803;
        main.ShowBoardSmokePage(false);
        main.boardSmokePane_.SelectTab(0);
        feedSession(803, L"BOARD-ONLY");
        Require(main.ActiveTerminalViewState() == main.FindSession(803) &&
                main.TerminalSelectionText(true).find(L"BOARD-ONLY") != std::wstring::npos &&
                GetParent(main.terminal_) == main.boardSmokePane_.Handle(), "Board hosts its own distinct live model");
        main.boardSmokeTest_.running_ = true;
        main.RefreshConnectionActions();
        state(true, false, false);
        click(main.disconnectButton_);
        Require(main.boardSmokeVisible_ && main.FindAiCard(boardId), "Header cannot close a running Board card");
        main.boardSmokeTest_.running_ = false;
        main.RunCardAction({MainWindow::NavItemKind::AiCard, builderId}, MainWindow::CardAction::Close);
        Require(!main.FindAiCard(builderId) && main.boardSmokeVisible_ && main.ActiveTerminalViewState() == main.FindSession(803),
                "Closing the build AI leaves the Board terminal alone");
        main.RunCardAction({MainWindow::NavItemKind::Session, 803}, MainWindow::CardAction::Disconnect);
        Require(main.boardSmokeVisible_ && !main.ActiveTerminalViewState() && main.TerminalSelectionText(true).empty(),
                "Losing the Board serial clears its monitor without changing page");
        SetFocus(main.boardSmokePane_.splitter_);
        Require(GetFocus() == main.boardSmokePane_.splitter_, "Native Board control owns focus before closing");
        state(true, true, false);
        click(main.disconnectButton_);
        RECT restoredRect{};
        GetWindowRect(main.terminal_, &restoredRect);
        const auto restoredText = main.TerminalSelectionText(true);
        Require(!main.FindAiCard(boardId) && !main.boardSmokeVisible_ && !IsWindowVisible(main.boardSmokePane_.Handle()) &&
                GetParent(main.terminal_) == main.window_ && IsWindowVisible(main.terminal_) && EqualRect(&normal, &restoredRect) &&
                GetFocus() == main.terminal_ && main.ActiveTerminalViewState() == main.FindSession(804) &&
                restoredText.find(L"ORDINARY-ONLY") != std::wstring::npos && restoredText.find(L"BOARD-ONLY") == std::wstring::npos,
                "Header close restores ordinary terminal parent, bounds, focus and output");
        ui_test::SaveUiEvidence(main.window_, L"board-header-restored-terminal.png");
        addCard(boardId + 2, true);
        main.RunCardAction({MainWindow::NavItemKind::Board, boardId + 2}, MainWindow::CardAction::Close);
        Require(!main.FindAiCard(boardId + 2) && main.ActiveTerminalViewState() == main.FindSession(804) && GetFocus() == main.terminal_,
                "Closing a background Board card preserves the ordinary view");
        until([&] { return main.FindSession(803)->disconnected; }, "Controlled Board transport stops");
        addCard(boardId + 3, true);
        main.ShowBoardSmokePage(false);
        main.CloseSession(803, true);
        main.CloseSession(804, true);
        until([&] { return main.sessions_.empty(); }, "Close controlled ordinary sessions");
        main.RunCardAction({MainWindow::NavItemKind::Board, boardId + 3}, MainWindow::CardAction::Close);
        Require(!main.boardSmokeVisible_ && !main.ActiveTerminalViewState() && IsWindowVisible(main.terminal_) &&
                GetParent(main.terminal_) == main.window_, "Board close with no sessions restores the normal empty terminal");
        std::cout << "[PASS] Native Board exit: protected and background cards, target loss, restored model/geometry/focus, empty state\n";
        main.RequestShutdown(); main.WaitForShutdown(); main.FinishShutdown();
        std::cout << "[PASS] Native header BN_CLICKED: selection, board protection, retained disconnect/close, exact loopback reconnect\n";
    }
    static void RunSerialEcho() {
        TerminalModel plain, echoed;
        const auto plainFirst = plain.Feed(L"first", L"RX1");
        const auto echoFirst = echoed.Feed(L"first", L"RX1");
        const auto interleaved = echoed.FeedLocalEcho(L"\r\n> echo\r\n", L"TX");
        const auto plainLast = plain.Feed(L"-second\nthird", L"RX2");
        const auto echoLast = echoed.Feed(L"-second\nthird", L"RX2");
        Require(interleaved.logText.empty() && plainFirst.logText == L"[RX1] first" &&
                plainLast.logText == L"-second\n[RX2] third" &&
                echoFirst.logText + echoLast.logText == plainFirst.logText + plainLast.logText,
                "local newline must not change RX text or its timestamp boundaries");
        // Relay only the application's queued messages; skip WM_CREATE and all
        // product config/startup, including listeners and hardware enumeration.
        const auto fixture = GetModuleHandleW(nullptr);
        WNDCLASSW cls{};
        cls.hInstance = fixture;
        cls.lpszClassName = L"SerialCtlSerialEchoFixture";
        cls.lpfnWndProc = [](HWND hwnd, UINT message, WPARAM wp, LPARAM lp) -> LRESULT {
            auto* app = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            return app && message >= WM_APP ? app->HandleMessage(message, wp, lp)
                                            : DefWindowProcW(hwnd, message, wp, lp);
        };
        Require(RegisterClassW(&cls) != 0, "register serial echo fixture");
        const HWND hwnd = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                           nullptr, fixture, nullptr);
        Require(hwnd != nullptr, "create message-only serial fixture");
        wchar_t evidence[32768]{};
        const auto n = GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR", evidence, 32768);
        const auto directory = (n && n < 32768 ? std::filesystem::path(evidence) : std::filesystem::temp_directory_path()) /
            (L"serial-echo-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        Require(std::filesystem::create_directories(directory), "isolate fixture logs");
        IsolateLogs(directory);
        MainWindow main;
        struct Relay {
            MainWindow& main;
            HWND hwnd;
            ~Relay() {
                main.receiveWindow_ = nullptr;
                main.terminalParser_.Stop();
                MSG msg{};
                while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                DestroyWindow(hwnd);
            }
        } relay{main, hwnd};
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&main));
        main.receiveWindow_ = hwnd;
        main.timestampEnabled_ = false;
        auto until = [&](auto ready, const char* why) {
            const auto deadline = GetTickCount64() + 5000;
            while (!ready() && GetTickCount64() < deadline) {
                MSG msg{};
                while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                Sleep(1);
            }
            Require(ready(), why);
        };
        main.apiServer_.SetSessions({"session-810", "session-811", "session-812", "session-813", "session-814", "session-815"});
        main.sessions_.push_back(std::make_unique<MainWindow::SessionState>());
        auto* other = main.sessions_.back().get();
        other->id = 899;
        auto check = [&](std::uint64_t id, const char* name, unsigned page, const std::vector<Bytes>& chunks,
                         const std::wstring& expected, bool echo) {
            auto state = std::make_unique<MainWindow::SessionState>();
            auto& session = *state;
            auto wire = std::make_shared<Transport>();
            session.id = id;
            session.mode = 1;
            session.codePage = page;
            session.rawTrace = true;
            session.connection = wire;
            session.logger = std::make_shared<SessionLogger>();
            std::wstring error;
            Require(SessionLogger::DefaultLogDirectory() == directory.wstring() &&
                    session.logger->Start(MultiByteToWide(reinterpret_cast<const std::uint8_t*>(name),
                        std::strlen(name), CP_UTF8), error), "start isolated native RX log");
            const auto path = session.logger->Path();
            main.sessions_.push_back(std::move(state));
            main.boardSmokeTest_.ResetCapture();
            main.boardSmokeTest_.serialId_ = echo ? id : 0;
            Bytes expectedRaw;
            std::uint64_t sequence = 0;
            for (auto& bytes : chunks) {
                if (echo) main.boardSmokeTest_.Observe(id, bytes); // Controlled exclusive-capture callback input.
                main.PostData(id, bytes, page);
                expectedRaw.insert(expectedRaw.end(), bytes.begin(), bytes.end());
                ++sequence;
                until([&] { return session.terminalSnapshotSequence == sequence; }, "receive slice reached model");
                if (echo && sequence == 1) {
                    // Another tab is active; echo and first/last RX still belong to this ID.
                    main.activeSession_ = other;
                    main.PostBoardSerialEcho(id, {'\r','\n','>',' ','A',0x1b,'[','6','n','\r','\n'});
                    ++sequence;
                    until([&] { return session.terminalSnapshotSequence == sequence; }, "echo slice reached model");
                    Require(session.aiOutput.empty() && wire->writes == 0, "echo alone cannot reach AI or write a DSR response");
                    main.activeSession_ = nullptr;
                }
            }
            const auto text = session.terminal.PlainText(false);
            const auto cells = expected.back() == L'\n' ? expected.substr(0, expected.size() - 1) : expected;
            Require(text.find(cells) != std::wstring::npos, "expected scalar in terminal model");
            if (page == 936) Require(text.find(L'\ufffd') == std::wstring::npos, "split GBK must not turn into replacement characters");
            if (echo) {
                const auto local = text.find(L"> A[6n");
                Require(local != std::wstring::npos && local < text.find(cells) &&
                        other->terminal.PlainText(false).find(L"> A") == std::wstring::npos, "echo visible in order on target only");
                Require(main.boardSmokeTest_.rx_ == std::string(expectedRaw.begin(), expectedRaw.end()), "board capture remains device-only");
            }
            std::string observed;
            for (const auto& entry : session.aiOutput) observed += entry.text;
            Require(observed == WideToMultiByte(expected, CP_UTF8), "AI sees exact decoded device text only");
            Require(wire->writes == 0, "local echo made no transport writes");
            const auto target = "session-" + std::to_string(id);
            until([&] { return main.apiServer_.Events(target, 0).at("events").size() >= chunks.size(); }, "device API events published");
            const auto events = main.apiServer_.Events(target, 0).at("events");
            Bytes published;
            for (const auto& event : events) {
                Require(event.at("kind") == "output" && event.at("source") == "device", "API history is device output only");
                const auto bytes = Decode64(event.at("data").get<std::string>());
                published.insert(published.end(), bytes.begin(), bytes.end());
            }
            Require(published == expectedRaw, "API raw output matches original bytes");
            session.logger->Stop();
            Require(session.logger->Error().empty(), "RX log flush completed");
            std::ifstream log(std::filesystem::path(path), std::ios::binary);
            std::string line;
            Bytes raw;
            while (std::getline(log, line)) {
                constexpr std::string_view prefix = "RX Base64 ";
                Require(line.find("TX Base64 ") == std::string::npos && line.find("> A") == std::string::npos,
                        "echo not in TX or decoded RX log");
                const auto start = line.find(prefix);
                if (start == std::string::npos) continue;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto bytes = Decode64(line.substr(start + prefix.size()));
                raw.insert(raw.end(), bytes.begin(), bytes.end());
            }
            Require(!log.bad() && raw == expectedRaw, "RX Base64 log preserves exact raw device bytes");
            std::cout << "[PASS] " << name << " model/AI:";
            for (wchar_t c : expected) std::cout << " U+" << std::hex << static_cast<unsigned>(c);
            std::cout << "; raw log/API matched" << (echo ? "; board capture matched" : "")
                      << "; no writes; log=" << std::filesystem::path(path).u8string() << '\n';
        };
        check(810, "gbk-plain", 936, {{0xd6},{0xd0}}, L"\u4e2d", false);
        check(811, "gbk-echo", 936, {{0xd6},{0xd0}}, L"\u4e2d", true);
        check(812, "ascii-question", CP_UTF8, {{0x3f}}, L"?", false);
        check(813, "literal-replacement", CP_UTF8, {{0xef,0xbf,0xbd}}, L"\ufffd", false);
        check(814, "invalid-utf8", CP_UTF8, {{0xff}}, L"\ufffd", false);
        check(815, "misdeclared-gbk", CP_UTF8, {{0xd6,0xd0,0x0a}}, L"\ufffd\ufffd\n", false);
        main.boardSmokeTest_.serialId_ = 0;
    }
    static void RunAiExecNavigation() {
        test::Wsa sockets;
        MainWindow main;
        Require(CreateFixtureWindow(main), "Create native AI window");
        main.ShowAiPage(false);
        auto* card = main.ActiveAiCard();
        Require(card && card->pane, "Expected native conversation card");
        for (bool collapsed : {false, true}) {
            main.SetRightPanelCollapsed(collapsed);
            main.HandleAiTurnStarted(card->id, collapsed ? 2 : 1);
            const auto oldTab = main.aiSidebarTab_;
            const auto oldCardTab = card->sidebarTab;
            const std::string id = collapsed ? "fixture-collapsed" : "fixture-open";
            AiPaneTestAccess::SetBusy(*card->pane, true);
            ai::Json event = {{"event", "serverTool"}, {"messageId", id}, {"execId", id},
                              {"execKind", "codex"}, {"command", "fixture-not-executed"}};
            const auto assertView = [&] {
                Require(main.aiVisible_ && main.aiMonitorCollapsed_ == collapsed &&
                        main.aiSidebarTab_ == oldTab && card->sidebarTab == oldCardTab,
                        "Command progress changed the active view");
            };
            AiPaneTestAccess::Inject(*card->pane, event);
            assertView();
            Require(!card->execHistory.empty() && card->execHistory.back().execId == id &&
                    card->execHistory.back().running, "Command start did not reach native activity history");
            auto delta = event;
            delta["event"] = "serverToolDelta";
            delta["execDelta"] = true;
            delta["text"] = "synthetic output\n";
            AiPaneTestAccess::Inject(*card->pane, delta);
            assertView();
            event["completed"] = true;
            event["exitCode"] = 0;
            AiPaneTestAccess::Inject(*card->pane, event);
            assertView();
            Require(!card->execHistory.back().running && card->execHistory.back().rawLog == "synthetic output\n",
                    "Output and completion did not reach the recorded command");
            ui_test::SaveUiEvidence(main.window_, collapsed ? L"chat-command-collapsed.png" : L"chat-command-open.png");
        }
        AiPaneTestAccess::SetBusy(*card->pane, false);
        main.FocusAiExecInSidebar("fixture-collapsed");
        Require(main.ShowingAiExecTerminal() && !main.aiMonitorCollapsed_, "Explicit command output must still open");
        ui_test::SaveUiEvidence(main.window_, L"chat-command-manual.png");
        std::cout << "[PASS] Real command events record start/output/end without changing either view; explicit focus opens output\n";
    }
    static void RunSerialRecovery() {
        SerialSettings settings;
        settings.portName = L"NUL"; // OS null device, never a COM port.
        auto serial = std::make_unique<SerialConnection>(settings);
        auto* inner = serial.get();
        auto gate = std::make_shared<HeldTransport>();
        struct Release { HANDLE event; ~Release() { SetEvent(event); } };
        HANDLE opened = INVALID_HANDLE_VALUE;
        inner->device_.afterOpenForTest_ = [&](HANDLE handle) {
            opened = handle;
            SetEvent(gate->entered);
            WaitForSingleObject(gate->release, INFINITE);
        };
        QueuedConnection queue(std::move(serial));
        std::wstring error;
        std::atomic_int callbacks{0};
        auto opening = std::async(std::launch::async, [&] {
            return queue.Start([&](const Bytes&) { ++callbacks; },
                [&](const std::wstring&, bool) { ++callbacks; }, error);
        });
        Release allowOpen{gate->release};
        Require(WaitForSingleObject(gate->entered, 3000) == WAIT_OBJECT_0 && opened != INVALID_HANDLE_VALUE,
                "Production serial open reached a controlled delay with a valid non-COM handle");
        queue.CancelStart();
        std::wstring sendError;
        Require(!queue.IsConnected() && !queue.Send(Bytes{'N'}, sendError) &&
                opening.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout,
                "Cancellation rejects TX without destroying an in-flight driver call");
        // The startup worker owns its error output; do not read it until it returns.
        SetEvent(gate->release);
        Require(!opening.get() && callbacks == 0 && !queue.IsConnected() && !error.empty(),
                "Late open result must not connect or publish receive/status callbacks");
        DWORD flags = 0;
        Require(!GetHandleInformation(opened, &flags) && GetLastError() == ERROR_INVALID_HANDLE,
                "Canceled startup released the opened handle");
        queue.Stop();
        SerialConnection next(settings);
        Require(!next.Start({}, {}, error) && !next.IsConnected() && !error.empty(),
                "Fresh transport reports a genuine GetCommState failure on NUL");
        std::cout << "[PASS] SerialConnection/QueuedConnection: delayed open cancellation, no late callback, handle released, fresh configuration failure\n";

        MainWindow main;
        Require(CreateFixtureWindow(main), "Create serial recovery window");
        auto held = std::make_shared<HeldTransport>();
        Release allowStop{held->release};
        auto other = std::make_shared<Transport>();
        auto add = [&](std::uint64_t id, const std::shared_ptr<IConnection>& wire) {
            auto session = std::make_unique<MainWindow::SessionState>();
            session->id = id;
            session->mode = 1;
            session->name = L"controlled serial";
            session->connection = wire;
            session->logger = std::make_shared<SessionLogger>();
            main.sessionService_.Register({{"id", "session-" + std::to_string(id)}, {"kind", "serial"}}, wire);
            main.sessions_.push_back(std::move(session));
        };
        add(700, held);
        add(701, other);
        main.SwitchSession(0);
        auto pump = [] {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        };
        auto until = [&](auto ready, const char* why) {
            const auto deadline = GetTickCount64() + 5000;
            while (!ready() && GetTickCount64() < deadline) { pump(); Sleep(1); }
            Require(ready(), why);
        };
        main.SwitchSession(1);
        main.timestampEnabled_ = true;
        main.UpdateTerminalDimensions();
        auto& view = *main.activeSession_;
        auto text = [&] { return view.terminal.PlainText(false); };
        auto bytes = [](const std::wstring& value) {
            const auto encoded = WideToMultiByte(value, CP_UTF8);
            return Bytes(encoded.begin(), encoded.end());
        };
        const int columns = main.terminalViewport_.Metrics().columns;
        const std::wstring command = std::wstring(columns - 2, L'x') + L"\u4e2d";
        main.localEchoEnabled_ = true;
        main.SendTerminalCharacter(L'x');
        Require(other->sent == Bytes{'x'}, "Typing transmits one byte without synthetic line break");
        main.PasteTerminalText(command.substr(1));
        Require(other->sent == bytes(command.substr(1)), "Paste preserves exact UTF-8 tail bytes");
        until([&] { return text() == command; }, "Local echo completes one exact-fit line");
        TerminalModel worker;
        std::uint64_t sequence = 0;
        Require(TerminalParseScheduler::CopySnapshot(view.terminalParser, worker, sequence) &&
                view.terminal.Columns() == columns && worker.Columns() == columns &&
                view.terminal.CursorColumn() == columns - 1 && !view.terminal.DisplayLine(0).wrapped,
                "Viewport, UI model and worker agree at exact-fit paste boundary");
        main.localEchoEnabled_ = false;
        main.RunNotebook({command});
        Require(other->sent == bytes(command + L"\r"), "Notebook transmits unchanged command and configured CR");
        Require(text() == command, "With local echo disabled notebook does not inject another displayed command");
        main.PostData(view.id, bytes(L"\r\n" + command + L"Z\r\nR_\x1b[D!"), CP_UTF8);
        const std::wstring expected = command + L"\r\n" + command + L"Z\r\nR!";
        until([&] { return text() == expected; }, "Ordered device echo, hard CR/LF and ANSI cursor edit reach UI");
        Require(view.terminal.DisplayLine(1).wrapped && TerminalSearchEngine::FindAll(view.terminal, L"\u4e2dZ").size() == 1,
                "Search spans the device echo soft wrap");
        main.SwitchSession(0);
        main.rightPanelCollapsed_ = !main.rightPanelCollapsed_;
        main.ZoomTerminalFont(-2);
        main.SwitchSession(1);
        until([&] { return text() == expected && view.terminalSnapshotSequence >= view.terminalMinimumSequence; },
              "Switch, font zoom and sidebar change preserve reflowed input and output");
        Require(TerminalParseScheduler::CopySnapshot(view.terminalParser, worker, sequence) &&
                worker.Columns() == main.terminalViewport_.Metrics().columns &&
                worker.Columns() == view.terminal.Columns() && worker.PlainText(false) == expected,
                "Committed UI and worker grids converge after sidebar/font/session changes");
        std::cout << "[PASS] Controlled serial input: initial columns=" << columns
                  << " resized columns=" << worker.Columns() << " exact TX/RX, hard breaks and ANSI preserved\n";
        main.SwitchSession(0);
        const auto start = GetTickCount64();
        main.AppendData(700, Bytes(4 * 1024 * 1024 + 1, 'x'));
        const auto elapsed = GetTickCount64() - start;
        Require(elapsed < 250 && main.sessions_[0]->disconnecting &&
                main.sessionService_.State("session-700").contains("error"),
                "Parser overflow immediately makes the failed card and its shared resource unavailable");
        Require(WaitForSingleObject(held->entered, 3000) == WAIT_OBJECT_0,
                "Overflow retires the failed transport off the UI thread");
        main.SwitchSession(1);
        Require(main.SendBytesToActive(Bytes{'O','K'}, false) && other->sent == Bytes{'O','K'},
                "Other session can still send while serial cleanup is blocked");
        auto clickHeader = [&](HWND button) {
            SendMessageW(main.window_, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED),
                         reinterpret_cast<LPARAM>(button));
        };
        Require(IsWindowEnabled(main.disconnectButton_), "Live card 701 can disconnect while card 700 is cleaning up");
        clickHeader(main.disconnectButton_);
        until([&] { const auto* card = main.FindSession(701); return card && card->disconnected; },
              "Card 701 is retained and cleans up independently");
        const auto* failed = main.FindSession(700);
        const auto* stopped = main.FindSession(701);
        Require(failed && failed->disconnecting && !failed->disconnected && failed->serialCleanup &&
                failed->cleanupDone && !failed->cleanupDone->load() &&
                stopped && stopped->disconnected && !stopped->disconnecting && !stopped->serialCleanup,
                "Only card 700 still owns an unfinished cleanup");
        Require(main.activeSession_ == stopped && IsWindowEnabled(main.reconnectButton_) &&
                IsWindowEnabled(main.disconnectButton_) && MainWindow::ControlText(main.disconnectButton_) == L"关闭卡片",
                "Stopped card 701 offers its own reconnect and close while card 700 is cleaning up");
        main.SwitchSession(0);
        Require(main.activeSession_ == failed && !IsWindowEnabled(main.reconnectButton_) &&
                !IsWindowEnabled(main.disconnectButton_), "Cleaning card 700 offers neither reconnect nor disconnect/close");
        clickHeader(main.reconnectButton_);
        clickHeader(main.disconnectButton_);
        Require(main.FindSession(700) == failed && failed->disconnecting && !failed->closeAfterStop &&
                !main.pendingSession_ && !main.pendingReconnectId_ && main.FindSession(701) == stopped,
                "Disabled header commands do not queue work or remove either card");
        SetEvent(held->release);
        until([&] { const auto* card = main.FindSession(700); return card && card->disconnected; },
              "Failed card remains in place and finishes cleanup");
        Require(main.activeSession_ == failed && main.FindSession(700) == failed &&
                !failed->disconnecting && !failed->serialCleanup && !failed->cleanupDone &&
                main.FindSession(701) == stopped && stopped->disconnected &&
                IsWindowEnabled(main.reconnectButton_) && IsWindowEnabled(main.disconnectButton_) &&
                MainWindow::ControlText(main.disconnectButton_) == L"关闭卡片" && main.statusIsError_ &&
                main.statusText_.find(L"数据缺口") != std::wstring::npos,
                "Cleanup refreshes the selected card in place and preserves its data-gap diagnostic");
        main.RequestShutdown(); main.WaitForShutdown(); main.FinishShutdown();
        std::cout << "[PASS] Parser overflow -> retained serial card: UI return=" << elapsed
                  << " ms; card 701 sent, cleaned up and offered reconnect independently; "
                     "card 700 stayed disabled until cleanup and retained its diagnostic\n";
    }

    static void RunSettingsShortcuts(HWND parent) {
        MainWindow main;
        main.window_ = parent;
        main.instance_ = GetModuleHandleW(nullptr);
        main.uiFont_ = main.smallFont_ = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        main.mcpEnabled_ = true;
        main.mcpBindIp_ = "127.0.0.1";
        wchar_t tmp[MAX_PATH]{}, ini[MAX_PATH]{};
        Require(GetTempPathW(MAX_PATH, tmp) && GetTempFileNameW(tmp, L"scs", 0, ini), "Create isolated settings INI");
        struct Cleanup { const wchar_t* path; ~Cleanup() { DeleteFileW(path); } } cleanup{ini};
        main.uiSettingsPath_ = ini;
        Require(shortcuts::Read(ini) == shortcuts::Defaults, "Legacy missing keys use defaults");
        Require(shortcuts::Defaults[shortcuts::OpenLastLog] == shortcuts::Chord('O', shortcuts::Ctrl) &&
                shortcuts::Valid(shortcuts::Defaults) && shortcuts::Defaults[shortcuts::Import] == shortcuts::Chord('O', shortcuts::Ctrl),
                "Ctrl+O defaults to separate actions in the terminal and notebook");
        WSADATA wsa{};
        Require(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "Initialize loopback fixture");
        struct SocketGuard {
            SOCKET socket = INVALID_SOCKET;
            ~SocketGuard() { if (socket != INVALID_SOCKET) closesocket(socket); WSACleanup(); }
        } bound;
        bound.socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr{};
        addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int len = sizeof(addr);
        const BOOL exclusive = TRUE;
        Require(bound.socket != INVALID_SOCKET &&
            setsockopt(bound.socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == 0 &&
            bind(bound.socket, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
            listen(bound.socket, 1) == 0 && getsockname(bound.socket, reinterpret_cast<sockaddr*>(&addr), &len) == 0,
            "Occupy isolated loopback endpoint");
        main.mcpPort_ = ntohs(addr.sin_port);
        struct Driver {
            HWND owner;
            std::function<void(HWND)> run;
            std::exception_ptr error;
        } driver{parent};
        static thread_local Driver* current = nullptr;
        const auto timer = +[](HWND, UINT, UINT_PTR id, DWORD) {
            HWND dialog = GetLastActivePopup(current->owner);
            if (dialog == current->owner || !IsWindowVisible(dialog)) return;
            KillTimer(nullptr, id);
            try { current->run(dialog); }
            catch (...) { current->error = std::current_exception(); EndDialog(dialog, IDCANCEL); }
        };
        auto modal = [&](std::function<void(HWND)> run) {
            driver.run = std::move(run);
            current = &driver;
            const auto id = SetTimer(nullptr, 0, 5, timer);
            Require(id != 0, "Schedule native modal driver");
            main.ShowSettings();
            KillTimer(nullptr, id);
            current = nullptr;
            if (driver.error) std::rethrow_exception(driver.error);
        };
        auto key = [](HWND h, unsigned vk, bool ctrl, bool shift = false, bool repeated = false) {
            BYTE original[256]{}, keys[256]{};
            GetKeyboardState(original);
            keys[VK_CONTROL] = ctrl ? 0x80 : 0;
            keys[VK_SHIFT] = shift ? 0x80 : 0;
            SetKeyboardState(keys);
            MSG msg{}; msg.hwnd = h; msg.message = WM_KEYDOWN; msg.wParam = vk;
            msg.lParam = repeated ? (1LL << 30) : 1;
            const auto result = IsDialogMessageW(GetParent(h), &msg);
            SetKeyboardState(original);
            return result;
        };
        ShowWindow(parent, SW_SHOW);
        for (bool dark : {false, true}) {
            main.darkMode_ = dark;
            main.panelBrush_ = CreateSolidBrush(UiTheme(dark).surface);
            main.dialogFieldStyle_ = {&main.darkMode_, main.uiFont_, Ui::Dpi};
            modal([&](HWND h) {
                const auto click = [&](int id) { SendMessageW(GetDlgItem(h, id), BM_CLICK, 0, 0); };
                const auto capture = [&](const wchar_t* page) {
                    const auto name = std::wstring(dark ? L"settings-dark-" : L"settings-light-") + page + L".png";
                    ui_test::SaveUiEvidence(h, name);
                };
                const auto sameRect = [](const RECT& a, const RECT& b) {
                    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
                };
                RECT generalBounds{}, generalOk{}, generalCancel{};
                GetWindowRect(h, &generalBounds);
                GetWindowRect(GetDlgItem(h, IDOK), &generalOk);
                GetWindowRect(GetDlgItem(h, IDCANCEL), &generalCancel);
                Require(generalBounds.right - generalBounds.left > generalBounds.bottom - generalBounds.top,
                        "Settings opens as a horizontal dialog");
                MONITORINFO mon{sizeof(mon)};
                if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mon)) {
                    const int dragX = std::clamp(static_cast<int>(generalBounds.left + 48),
                        static_cast<int>(mon.rcWork.left + 16),
                        std::max(static_cast<int>(mon.rcWork.left + 16),
                                 static_cast<int>(mon.rcWork.right - (generalBounds.right - generalBounds.left) - 16)));
                    const int dragY = std::clamp(static_cast<int>(mon.rcWork.top + 88),
                        static_cast<int>(mon.rcWork.top + 16),
                        std::max(static_cast<int>(mon.rcWork.top + 16),
                                 static_cast<int>(mon.rcWork.bottom - (generalBounds.bottom - generalBounds.top) - 16)));
                    SetWindowPos(h, nullptr, dragX, dragY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    GetWindowRect(h, &generalBounds);
                    GetWindowRect(GetDlgItem(h, IDOK), &generalOk);
                    GetWindowRect(GetDlgItem(h, IDCANCEL), &generalCancel);
                }
                Require(IsWindowVisible(GetDlgItem(h, 2501)) && !IsWindowEnabled(GetDlgItem(h, 2503)) &&
                        !IsWindowVisible(GetDlgItem(h, 2540)) && !IsWindowVisible(GetDlgItem(h, 2570)),
                        "General default, session controls disabled");
                capture(L"general");
                click(2501);
                click(2531);
                RECT keysBounds{}, keysOk{}, keysCancel{};
                GetWindowRect(h, &keysBounds);
                GetWindowRect(GetDlgItem(h, IDOK), &keysOk);
                GetWindowRect(GetDlgItem(h, IDCANCEL), &keysCancel);
                Require(sameRect(generalBounds, keysBounds) && sameRect(generalOk, keysOk) &&
                        sameRect(generalCancel, keysCancel), "Settings dialog and footer must stay fixed on Shortcuts page");
                constexpr int saveKey=2600, clearKey=2601, importKey=2604, lastKeyId=2619;
                Require(IsWindowVisible(GetDlgItem(h, 2570)) && IsWindowVisible(GetDlgItem(h, 2522)) &&
                        !IsWindowEnabled(GetDlgItem(h, saveKey)) && !GetDlgItem(h, 2550) && !GetDlgItem(h, 2571),
                        "One Modify and Reset action and read-only fields before editing");
                RECT firstKey{}, lastKey{}, tabAfter{}, saveAfter{}, editBefore{}, editAfter{};
                GetWindowRect(GetDlgItem(h, saveKey), &firstKey);
                GetWindowRect(GetDlgItem(h, 2570), &editBefore);
                SendMessageW(h, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA * 32), 0);
                GetWindowRect(GetDlgItem(h, lastKeyId), &lastKey);
                GetWindowRect(GetDlgItem(h, 2531), &tabAfter);
                GetWindowRect(GetDlgItem(h, IDOK), &saveAfter);
                GetWindowRect(GetDlgItem(h, 2570), &editAfter);
                Require(lastKey.left == firstKey.left && lastKey.top >= tabAfter.bottom &&
                        lastKey.bottom <= saveAfter.top && EqualRect(&keysOk, &saveAfter) && EqualRect(&editBefore, &editAfter),
                        "Scrolling reveals the last binding while footer actions stay fixed");
                click(2570);
                click(saveKey);
                capture(L"record");
                Require(GetFocus() == GetDlgItem(h, saveKey) &&
                        MainWindow::ControlText(GetDlgItem(h, saveKey)) == L"请按键…", "Click a key field to record");
                Require(key(GetFocus(), VK_ESCAPE, false) && IsWindowVisible(h) &&
                        MainWindow::ControlText(GetDlgItem(h, saveKey)) == L"Ctrl+S", "Escape cancels the active capture");
                click(saveKey);
                Require(key(GetFocus(), 'T', true, true), "Record duplicate binding");
                click(IDOK);
                Require(IsWindowVisible(h) && MainWindow::ControlText(GetDlgItem(h, 2560)).find(L"Ctrl+Shift+T") != std::wstring::npos,
                        "Duplicate binding blocks saving and identifies the conflict");
                click(2522);
                click(saveKey);
                Require(key(GetFocus(), 'K', true), "Record a new Save binding");
                click(importKey);
                Require(key(GetFocus(), 'J', true, true), "Edit a formerly fixed shortcut in the same editing session");
                click(clearKey);
                Require(key(GetFocus(), VK_BACK, false), "Backspace clears the selected binding");
                click(2532);
                RECT mcpBounds{}, mcpOk{}, mcpCancel{};
                GetWindowRect(h, &mcpBounds);
                GetWindowRect(GetDlgItem(h, IDOK), &mcpOk);
                GetWindowRect(GetDlgItem(h, IDCANCEL), &mcpCancel);
                Require(sameRect(generalBounds, mcpBounds) && sameRect(generalOk, mcpOk) &&
                        sameRect(generalCancel, mcpCancel), "Settings dialog and footer must stay fixed on MCP page");
                Require(IsWindowVisible(GetDlgItem(h, IdSettingsMcpEnabled)) && !IsWindowVisible(GetDlgItem(h, 2540)) &&
                        !IsWindowVisible(GetDlgItem(h, 2570)), "MCP page selected");
                capture(L"mcp");
                if (!dark) {
                    click(IdSettingsMcpStart);
                    Require(!main.mcpEmbeddedServer_ && !main.mcpStartError_.empty() &&
                            MainWindow::ControlText(GetDlgItem(h, IdSettingsMcpStatus)).find(main.mcpStartError_) != std::wstring::npos,
                            "Occupied port reports real failure and retains Start");
                    closesocket(bound.socket); bound.socket = INVALID_SOCKET;
                    click(IdSettingsMcpStart);
                    Require(main.mcpEmbeddedServer_ && main.mcpEmbeddedServer_->IsRunning() &&
                            MainWindow::ControlText(GetDlgItem(h, IdSettingsMcpStart)) == L"停止服务", "Start shows actual listener");
                    click(IdSettingsMcpStart);
                    Require(!main.mcpEmbeddedServer_ && MainWindow::ControlText(GetDlgItem(h, IdSettingsMcpStart)) == L"启动服务",
                            "Stop returns to Start");
                }
                click(2530);
                Require(IsDlgButtonChecked(h, 2501) != (main.localEchoEnabled_ ? BST_CHECKED : BST_UNCHECKED), "General draft survived page switches");
                click(2531);
                Require(MainWindow::ControlText(GetDlgItem(h, 2600)) == L"Ctrl+K" &&
                        MainWindow::ControlText(GetDlgItem(h, 2604)) == L"Ctrl+Shift+J", "Shortcut drafts survived page switches");
                click(dark ? IDOK : IDCANCEL);
            });
            if (!dark) Require(main.shortcutBindings_ == shortcuts::Defaults, "Cancel discards bindings");
            DeleteObject(main.panelBrush_); main.panelBrush_ = nullptr;
        }
        Require(main.shortcutBindings_[shortcuts::Save] == shortcuts::Chord('K', shortcuts::Ctrl) &&
                main.shortcutBindings_[shortcuts::ClearScreen] == 0, "Save applies custom and disabled bindings");
        const auto reloadEnd = GetTickCount64() + 2000;
        while (shortcuts::Read(ini) != main.shortcutBindings_ && GetTickCount64() < reloadEnd) Sleep(5);
        Require(shortcuts::Read(ini) == main.shortcutBindings_, "Fresh read preserves explicit zero and custom key");
        Require(main.notebook_.Create(parent, 781), "Create native command editor");
        main.notebook_.Style(false, 96, main.uiFont_, main.uiFont_);
        ShowWindow(main.notebook_.Handle(), SW_SHOW);
        unsigned saves = 0, imports = 0;
        main.notebook_.action = [&](int action) { if (action == 2) ++saves; if (action == 3) ++imports; };
        const auto hwnd = main.notebook_.Editor();
        SetFocus(hwnd);
        auto route = [&](unsigned vk, bool shift = false, bool repeat = false) {
            BYTE original[256]{}, keys[256]{};
            GetKeyboardState(original); keys[VK_CONTROL] = 0x80; keys[VK_SHIFT] = shift ? 0x80 : 0;
            SetKeyboardState(keys);
            MSG msg{}; msg.hwnd = GetFocus(); msg.message = WM_KEYDOWN; msg.wParam = vk;
            msg.lParam = repeat ? (1LL << 30) : 1; msg.time = GetTickCount();
            const bool claimed = main.PreTranslate(msg);
            SetKeyboardState(original);
            return claimed;
        };
        Require(route('K') && route('K', false, true) && !route('K', true) && !route('S') && saves == 1,
                "Editor exact rebind, suppression before translation, no auto-repeat or old path");
        Require(route('O') && imports == 0 && route('J', true) && imports == 1,
                "Notebook import uses the saved reassignment and releases its old binding");
        main.terminal_ = CreateWindowExW(0, L"STATIC", L"Terminal key fixture", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            0, 0, 480, 320, parent, nullptr, main.instance_, nullptr);
        Require(main.terminal_ && SetWindowSubclass(main.terminal_, MainWindow::TerminalSubclassProc, 1,
            reinterpret_cast<DWORD_PTR>(&main)), "Create the native interactive terminal key target");
        Require(!route('T', true) && !route('C', true), "Editor is not a target for terminal-only shortcuts");
        auto session = std::make_unique<MainWindow::SessionState>();
        session->id = 6789;
        session->mode = 2;
        auto transport = std::make_shared<Transport>();
        session->connection = transport;
        session->terminal.Resize(80, 3);
        session->terminal.Feed(L"HISTORY\r\nLIVE 1\r\nLIVE 2\r\nLIVE 3", L"");
        main.activeSession_ = session.get();
        main.connection_ = transport.get();
        main.selectedMode_ = 2;
        main.sessions_.push_back(std::move(session));
        SetFocus(main.terminal_);
        unsigned opened = 0;
        main.openLastLogForTest_ = [&](const std::wstring& path) { ++opened; Require(path == L"fixture.log", "Open shortcut uses remembered path"); };
        main.lastManualLogPath_ = L"fixture.log";
        Require(route('O') && route('O', false, true) && opened == 1, "Terminal Ctrl+O opens once and ignores repeat");
        main.openLastLogForTest_ = {};
        Require(!route('C', true), "Cleared binding does not claim the terminal key");
        Require(route('K', false, true) && !route('S'), "Rebind is shared with interactive terminal");
        const auto folder = std::filesystem::path(tmp).lexically_normal().parent_path();
        const auto savedLog = std::filesystem::path(ini).wstring() + L".log";
        Cleanup cleanupLog{savedLog.c_str()};
        main.lastManualLogPath_ = (folder / L"previous.log").wstring();
        unsigned pickers = 0;
        main.logSavePickerForTest_ = [&](HWND owner, const std::wstring& initial, const wchar_t*) {
            ++pickers;
            Require(owner == parent && std::filesystem::path(initial) == folder, "Terminal Save passes remembered folder and owner");
            return savedLog;
        };
        Require(route('K') && route('K', false, true) && pickers == 1 && main.lastManualLogPath_ == savedLog,
                "Rebound terminal Save opens one picker and remembers actual successful path");
        std::ifstream saved{std::filesystem::path(savedLog), std::ios::binary};
        const std::string savedText{std::istreambuf_iterator<char>(saved), std::istreambuf_iterator<char>()};
        Require(savedText.find("LIVE 3") != std::string::npos, "Saved log contains real terminal output");
        main.shortcutBindings_ = shortcuts::Defaults;
        const auto lastFolder = std::filesystem::path(savedLog).parent_path();
        main.logSavePickerForTest_ = [&](HWND, const std::wstring& initial, const wchar_t*) {
            ++pickers;
            Require(std::filesystem::path(initial) == lastFolder, "Default Ctrl+S reuses last successful folder");
            return std::wstring();
        };
        Require(route('S') && pickers == 2 && main.lastManualLogPath_ == savedLog, "Cancel preserves remembered log path");
        const bool timestamp = main.timestampEnabled_;
        Require(route('T', true) && main.timestampEnabled_ != timestamp && route('T', true, true) &&
                main.timestampEnabled_ != timestamp && transport->writes == 0, "Timestamp toggles once, sends no transport input");
        const DWORD clipboard = GetClipboardSequenceNumber();
        auto& active = *main.activeSession_;
        main.receiveWindow_ = parent;
        for (int i = 0; i < 500; ++i)
            main.QueueReceived({active.id, {'b','u','r','s','t','\r','\n'}, CP_UTF8});
        main.QueueReceived({active.id, {'P','R','E'}, CP_UTF8});
        Require(route('C', true) && route('C', true, true) && active.pendingScreenClears == 1,
                "One clear marker under keyboard repeat");
        main.QueueReceived({active.id, {'P','O','S','T'}, CP_UTF8});
        const auto end = GetTickCount64() + 5000;
        while (main.receiveDispatcher_.HasPending() && GetTickCount64() < end)
            main.HandleMessage(WM_APP + 1, 0, 0);
        while (active.terminal.ScreenText(1000).find(L"POST") == std::wstring::npos && GetTickCount64() < end) {
            MSG msg{};
            while (PeekMessageW(&msg, parent, WM_APP + 27, WM_APP + 27, PM_REMOVE))
                main.HandleMessage(msg.message, msg.wParam, msg.lParam);
            Sleep(1);
        }
        Require(active.terminal.ScreenText(1000).find(L"POST") != std::wstring::npos &&
                active.terminal.PlainText(false).find(L"PRE") == std::wstring::npos &&
                active.terminal.PlainText(false).find(L"HISTORY") == 0 && clipboard == GetClipboardSequenceNumber() &&
                transport->writes == 0, "Clear spans receive and parse FIFO, keeps history, never sends or copies");
        main.receiveWindow_ = nullptr;
        KillTimer(parent, 4013); // The plain fixture owner does not handle the main-window settings timer.
        DestroyWindow(main.terminal_);
        main.terminal_ = nullptr;
        DestroyWindow(main.notebook_.Handle());
        main.window_ = nullptr;
        main.smallFont_ = main.uiFont_ = nullptr;
        std::cout << "[PASS] Native settings in both palettes; no-session, capture, conflicts, reset, clear, cancel, saved reload, editor and terminal routes, remembered log save, receive/parse ordering and isolated MCP transitions\n";
    }
    // Runs without the application's normal startup, real input, or any
    // writes to the user's SerialCtl profile.
    static void RunLogCommandUi(HWND parent) {
        wchar_t dir[MAX_PATH]{}, ini[MAX_PATH]{};
        Require(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"sct", 0, ini), "Create private INI fixture");
        struct IniFile { const wchar_t* path; ~IniFile() { DeleteFileW(path); } } fixture{ini};
        Require(WritePrivateProfileStringW(L"Unrelated", L"Keep", L"7", ini), "Seed legacy ANSI settings");
        Require(MainWindow::ReadManualLogPath(ini).empty(), "Old settings must have no remembered log");
        const auto original = (std::filesystem::path(dir) / L"\u65e5\u5fd7 \u76ee\u5f55" / L"\u2022 \u4f1a\u8bdd 1.log").wstring();
        const auto finalPath = (std::filesystem::path(original).parent_path() / L"\u4f1a\u8bdd 2.log").wstring();
        {
            MainWindow main;
            main.uiSettingsPath_ = ini;
            using Origin = MainWindow::LogExportOrigin;
            auto complete = [&](Origin origin, const std::wstring& path, bool success, bool cancelled) {
                auto job = std::make_shared<MainWindow::LogExportJob>();
                job->destination = path;
                job->origin = origin;
                job->success = success;
                job->cancel = cancelled;
                job->done = true;
                main.logExportJob_ = job;
                main.PollLogExport();
            };
            complete(Origin::ManualSessionSave, original, true, false);
            Require(main.lastManualLogPath_ == original, "Successful manual export must be remembered");
            complete(Origin::Other, finalPath, true, false);
            complete(Origin::ManualSessionSave, finalPath, false, false);
            complete(Origin::ManualSessionSave, finalPath, false, true);
            Require(main.lastManualLogPath_ == original, "Other, failed and cancelled exports must not overwrite the record");
        }
        Require(MainWindow::ReadManualLogPath(ini) == original, "Unicode path must survive ANSI INI write and reload");
        {
            MainWindow main;
            main.uiSettingsPath_ = ini;
            main.RememberManualLogSave(original);
            auto job = std::make_shared<MainWindow::LogExportJob>();
            job->destination = finalPath;
            job->origin = MainWindow::LogExportOrigin::ManualSessionSave;
            job->success = true;
            job->done = true;
            main.logExportJob_ = job;
            main.RequestShutdown();
            main.WaitForShutdown();
            main.shutdownComplete_ = true;
        }
        Require(MainWindow::ReadManualLogPath(ini) == finalPath &&
            GetPrivateProfileIntW(L"Unrelated", L"Keep", 0, ini) == 7,
            "Shutdown must retain the last committed manual export and unrelated settings");

        RunCommandNotebookUi(parent);
        std::cout << "[PASS] Manual log completion gating, ANSI INI Unicode round-trip and shutdown\n";
    }

    static void RunCommandNotebookUi(HWND parent) {
        struct ErrorMode { UINT previous; ~ErrorMode() { SetErrorMode(previous); } } mode{SetErrorMode(SEM_NOGPFAULTERRORBOX)};
        Require(SUCCEEDED(OleInitialize(nullptr)), "Initialize OLE before creating the RichEdit fixture");
        struct OleScope { ~OleScope() { OleUninitialize(); } } ole;
        const auto mono = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      0, 0, NONANTIALIASED_QUALITY, FIXED_PITCH, L"Consolas");
        struct FontOwner { HFONT font; ~FontOwner() { DeleteObject(font); } } fontOwner{mono};
        Require(mono != nullptr, "Create deterministic notebook pixel-test font");
        CommandNotebook notebook;
        Require(notebook.Create(parent, 780), "Create native command notebook");
        struct WindowOwner { HWND window; ~WindowOwner() { DestroyWindow(window); } } windowOwner{notebook.Handle()};
        const auto font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        for (bool dark : {false, true}) {
            notebook.Style(dark, 96, font, font);
            for (int width : {228, 360}) {
                MoveWindow(notebook.Handle(), 0, 0, width, 320, FALSE);
                RECT editor{};
                GetWindowRect(notebook.Editor(), &editor);
                MapWindowPoints(nullptr, notebook.Handle(), reinterpret_cast<POINT*>(&editor), 2);
                Require(editor.left > 0 && editor.right == width - 16 && editor.bottom == 320 - 16,
                    "Editor must fill the former footer except the scrollbar lanes, with a line-number gutter");
                const HWND run = GetDlgItem(notebook.Handle(), 412);
                notebook.State(true, true);
                Require(MainWindow::ControlText(run) == L"\u6682\u505c\u53d1\u9001" && IsWindowEnabled(run),
                    "Running state retains an enabled accessible Stop action");
                notebook.State(false, false);
                Require(!IsWindowEnabled(run), "Run disables without a writable target");
            }
        }
        const auto editor = notebook.Editor();
        ShowWindow(parent, SW_SHOWNOACTIVATE);
        ShowWindow(notebook.Handle(), SW_SHOWNOACTIVATE);
        MoveWindow(notebook.Handle(), 0, 0, 960, 320, FALSE);
        notebook.Style(false, 96, font, mono);
        notebook.SetText(L"\t# \u6574\u884c\r\nmount -t cifs //192.0.2.10/share /mnt // \u5907\u6ce8\tTail\r\n"
                         L"echo \"# // /#\" \\#literal https://host/path#tag /# note\r\n"
                         L"//[::1]/share\r\n[[/macro]]\r\n// whole line");
        const auto before = notebook.Text();
        const auto rows = CommandLines(before);
        Require(rows.size() == 6 && CommandSelection(before, 0, before.size()) == std::vector<std::wstring>{
                    L"mount -t cifs //192.0.2.10/share /mnt",
                    L"echo \"# // /#\" \\#literal https://host/path#tag", L"//[::1]/share"},
                "Colored native document retains exact executable text and filters legacy macro markers");
        const auto point = [&](size_t row, size_t column) {
            POINTL pt{};
            const auto start = SendMessageW(editor, EM_LINEINDEX, row, 0);
            SendMessageW(editor, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&pt), start + column);
            return pt;
        };
        const auto checkInk = [&](bool dark, size_t row, size_t first, size_t last, bool remark) {
            RECT client{};
            GetClientRect(editor, &client);
            const auto dc = GetDC(editor);
            const auto buffer = CreateCompatibleDC(dc);
            const auto bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
            const auto old = SelectObject(buffer, bitmap);
            RedrawWindow(editor, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            const bool captured = BitBlt(buffer, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY) != FALSE;
            const auto start = point(row, first), end = point(row, last);
            const auto palette = UiTheme(dark);
            const COLORREF expected = remark ? palette.muted : palette.text;
            const COLORREF unexpected = remark ? palette.text : palette.muted;
            std::set<COLORREF> observed;
            bool found = false, wrong = false;
            for (LONG y = start.y; y < start.y + notebook.rowHeight_; ++y) {
                for (LONG x = start.x; x < end.x; ++x) {
                    const auto pixel = GetPixel(buffer, x, y);
                    observed.insert(pixel);
                    found |= pixel == expected;
                    wrong |= pixel == unexpected;
                }
            }
            SelectObject(buffer, old);
            DeleteObject(bitmap);
            DeleteDC(buffer);
            ReleaseDC(editor, dc);
            if (!found || wrong) {
                std::cerr << "Notebook pixel span: dark=" << dark << " row=" << row << " columns=" << first << ':'
                          << last << " rect=" << start.x << ',' << start.y << '-' << end.x
                          << " remark=" << remark << " expected=" << std::hex << expected << " observed:";
                for (const auto pixel : observed) std::cerr << ' ' << pixel;
                std::cerr << std::dec << '\n';
            }
            Require(captured && found && !wrong, "Native notebook rendered the wrong ink for a comment or executable span");
        };
        for (bool dark : {false, true}) {
            notebook.Style(dark, 96, font, mono);
            checkInk(dark, 0, 1, 5, true);
            checkInk(dark, 1, 12, 27, false);
            checkInk(dark, 1, 37, 42, true);
            checkInk(dark, 1, 43, 46, true);
            checkInk(dark, 2, 5, 44, false);
            checkInk(dark, 2, 46, 51, true);
            checkInk(dark, 3, 0, 9, false);
            checkInk(dark, 4, 0, 8, false);
            checkInk(dark, 5, 0, 10, true);
            ui_test::SaveUiEvidence(editor, dark ? L"command-comments-dark.png" : L"command-comments-light.png");
        }
        Require(!notebook.Dirty() && !SendMessageW(editor, EM_GETMODIFY, 0, 0) &&
                    !SendMessageW(editor, EM_CANUNDO, 0, 0), "Loading and repaint must leave no undo/dirty state");
        notebook.Selection(0, 1);
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"x "));
        notebook.Selection(2, 3);
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"!"));
        const auto edited = notebook.Text();
        Require(edited.substr(0, 3) == L"x !" && notebook.Dirty() && SendMessageW(editor, EM_GETMODIFY, 0, 0),
                "Native edit changes plain text and dirty state");
        checkInk(true, 0, 2, 3, false);
        Require(SendMessageW(editor, EM_UNDO, 0, 0) && notebook.Text().substr(0, 3) == L"x #" &&
                    SendMessageW(editor, EM_CANREDO, 0, 0), "Undo restores the actual marker, with redo still available");
        notebook.Selection(0, 2);
        notebook.Style(false, 96, font, mono);
        CHARRANGE selection{};
        SendMessageW(editor, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        Require(selection.cpMin == 0 && selection.cpMax == 2 && notebook.Dirty() &&
                    SendMessageW(editor, EM_CANREDO, 0, 0), "Theme change preserves selection, dirty state and redo");
        checkInk(false, 0, 2, 3, true);
        Require(SendMessageW(editor, EM_REDO, 0, 0) && notebook.Text() == edited, "Redo restores plain text");
        notebook.Selection(0, 0);
        checkInk(false, 0, 2, 3, false);
        std::wstring manyRows;
        for (int i = 0; i < 80; ++i) manyRows += L"echo next // note\r\n";
        notebook.SetText(manyRows);
        notebook.SelectLine(50);
        SendMessageW(editor, EM_SCROLLCARET, 0, 0);
        POINT beforeTheme{}, afterTheme{};
        SendMessageW(editor, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&beforeTheme));
        notebook.Style(true, 96, font, mono);
        SendMessageW(editor, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&afterTheme));
        Require(beforeTheme.y > 0 && beforeTheme.x == afterTheme.x && beforeTheme.y == afterTheme.y &&
                    notebook.SelectedCommands() == std::vector<std::wstring>{L"echo next"} && !notebook.Dirty(),
                "Theme change preserves the scrolled viewport, caret command and clean state");
        checkInk(true, 50, 10, 16, true);
        std::cout << "[PASS] Native notebook geometry, comment pixels in both palettes, plain text, scroll and undo/redo state\n";
    }

    static void RunBoardSmokeLayout(HWND parent) {
        BoardSmokeTest test;
        BoardSmokePane pane;
        std::wstring repo, ref;
        Require(pane.Create(parent, test, [&](const auto& url, const auto& revision) {
            repo = url;
            ref = revision;
        }), "Create native board smoke workspace");
        pane.singleRun = [](const auto&, const auto&, BoardSmokeTest::Phase) {};
        SendMessageW(pane.tabs_[1], BM_CLICK, 0, 0);
        Require(SendMessageW(pane.caseList_, LB_GETCOUNT, 0, 0) == 2 &&
                pane.view_.results.empty() && BoardSmokePane::FormatLog(pane.view_).find(L"示例") == std::wstring::npos,
                "Example cards are visible before a run without entering the result or export");
        SendMessageW(pane.tabs_[0], BM_CLICK, 0, 0);
        static thread_local bool promptOpened = false;
        promptOpened = false;
        const auto promptTimer = SetTimer(nullptr, 0, 20, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND dialog, LPARAM) -> BOOL {
                wchar_t title[32]{};
                GetWindowTextW(dialog, title, static_cast<int>(std::size(title)));
                if (wcscmp(title, L"编辑 AI 提示词") != 0) return TRUE;
                const auto edit = GetDlgItem(dialog, 100);
                promptOpened = edit && GetWindowTextLengthW(edit) > 0;
                SetWindowTextW(edit, L"Controlled analysis prompt");
                SendMessageW(dialog, WM_COMMAND, IDOK, 0);
                return FALSE;
            }, 0);
        });
        Require(promptTimer != 0, "Schedule native prompt dialog input");
        pane.selectedStage_ = static_cast<int>(BoardSmokeTest::Phase::Prepare);
        pane.EditPrompt(false);
        KillTimer(nullptr, promptTimer);
        Require(promptOpened && pane.AnalysisPrompt() == L"Controlled analysis prompt",
                "Prompt editor saves text without a connected device");
        const auto font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        for (const auto dpi : {96, 144}) {
            pane.Theme(dpi == 144, dpi, font, font);
            MoveWindow(pane.Handle(), 0, 0, MulDiv(770, dpi, 96), MulDiv(508, dpi, 96), TRUE);
            const auto edit = pane.repo_;
            const auto action = FindWindowExW(pane.Handle(), nullptr, L"Button", L"开始测试");
            const auto report = FindWindowExW(pane.Handle(), nullptr, L"Button", L"测试项");
            Require(edit && action && report && IsWindowEnabled(report), "Native test inputs and early test tab exist");
            pane.Targets(L"COM3", L"请选择电源");
            wchar_t actionLabel[24]{};
            GetWindowTextW(action, actionLabel, static_cast<int>(std::size(actionLabel)));
            Require(IsWindowEnabled(action) && std::wstring(actionLabel) == L"选择工序",
                    "Missing hardware exposes the standalone stages through the main action");
            pane.Targets(L"COM3", L"");
            pane.Choices(1, {{3, L"COM3"}, {4, L"COM4"}}, 3);
            std::uint64_t selected = 0;
            pane.selectionChanged = [&](size_t field, std::uint64_t id) { if (field == 1) selected = id; };
            SendMessageW(pane.selectors_[1], CB_SETCURSEL, 2, 0);
            SendMessageW(pane.Handle(), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(pane.selectors_[1]), CBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(pane.selectors_[1]));
            Require(selected == 4, "Native selector submits stable session ID");
            pane.selectionChanged = {};
            const auto previousDivider = pane.divider_;
            SendMessageW(pane.splitter_, WM_KEYDOWN, VK_RIGHT, 0);
            Require(pane.divider_ > previousDivider, "Divider resizes the live columns with keyboard input");
            SendMessageW(pane.splitter_, WM_KEYDOWN, VK_HOME, 0);
            SetWindowTextW(edit, L"https://gitlab.example.invalid/board/test");
            RECT left{}, right{};
            GetWindowRect(action, &left);
            GetWindowRect(report, &right);
            Require(IsWindowEnabled(action) && left.right < right.left && left.bottom > right.bottom,
                    "Configuration and output controls fit in separate columns");
            SendMessageW(action, BM_CLICK, 0, 0);
            Require(repo == L"https://gitlab.example.invalid/board/test" && ref == L"main",
                    "Start submits the selected workspace inputs");
        }
        {
            using State = BoardSmokeTest::State;
            using Phase = BoardSmokeTest::Phase;
            std::lock_guard<std::mutex> lock(test.viewMutex_);
            test.view_.stage = L"等待板卡命令提示符";
            test.view_.startedAt = GetTickCount64() - 402000;
            test.view_.phases[static_cast<size_t>(Phase::Ready)] = {State::Running, L"等待 board>"};
            test.view_.results.push_back({L"读取版本", L"version", L"commit=本轮提交", {}, State::Waiting, L"src/cli.c:42"});
            BoardSmokeTest::Result gpio;
            gpio.name = L"GPIO";
            gpio.instructions = {{L"set", L"gpio set", L"OK", L"OK", State::Passed, L"src/cli.c:51"},
                                 {L"read", L"gpio read", L"GPIO=1", L"GPIO=0", State::Failed, L"src/cli.c:52"}};
            gpio.state = State::Failed;
            test.view_.results.push_back(std::move(gpio));
            ++test.view_.revision;
            ++test.view_.resultsRevision;
        }
        pane.Refresh();
        SendMessageW(pane.tabs_[1], BM_CLICK, 0, 0);
        Require(!pane.TerminalSelected() && GetWindowLongPtrW(pane.caseList_, GWL_STYLE) & WS_VISIBLE,
                "Cases are available before execution and terminal is deselected");
        SendMessageW(pane.caseList_, LB_SETCURSEL, 1, 0);
        SendMessageW(pane.caseList_, WM_KEYDOWN, VK_RETURN, 0);
        Require(pane.expandedCase_ == 1 && pane.caseRows_ == std::vector<std::pair<size_t, int>>{{0,-1},{1,-1},{1,0},{1,1}},
                "Grouped commands expand in order under their header");
        const auto exported = BoardSmokePane::FormatLog(test.view_);
        Require(exported.find(L"[串口记录]") != std::wstring::npos && exported.find(L"src/cli.c:42") != std::wstring::npos,
                "Saved log includes serial evidence and test sources");
        SendMessageW(pane.tabs_[2], BM_CLICK, 0, 0);
        Require(!pane.TerminalSelected() && GetWindowLongPtrW(pane.log_, GWL_STYLE) & WS_VISIBLE,
                "Server logs have an independent view");
        SendMessageW(pane.tabs_[0], BM_CLICK, 0, 0);
        Require(pane.TerminalSelected(), "Return to the shared terminal");
        {
            BoardSmokeTest worker;
            PowerService power;
            const auto priorAuthorization = PowerService::testEnabled_.exchange(true);
            Require(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
                    "Connect simulated preflight supply");
            Require(Wait(power, power.Submit({{"type", "batch"}, {"mode", "independent"},
                      {"settings", Json::array({Json{{"channels", {1}}, {"voltage", 3.3}, {"current", 1.0}}})}}))["state"] == "completed",
                    "Save simulated preflight parameters");
            auto wire = std::make_unique<Transport>();
            auto* transport = wire.get();
            auto serial = std::make_shared<QueuedConnection>(std::move(wire));
            std::wstring error;
            Require(serial->Start({}, {}, error), "Start isolated serial transport");
            BoardSmokeTest::Input input;
            input.repo = "https://gitlab.example.invalid/board/test";
            input.ref = "main";
            input.serial = serial;
            input.serialId = 1;
            input.powerId = power.State().at("connectionId").get<std::string>();
            const auto addresses = TftpServer::EnumerateLocalIps();
            Require(!addresses.empty(), "Enumerate a local address for the controlled preflight");
            input.tftpAddress = addresses.front();
            input.channel = 1;
            BoardSmokeTest::Input preflight;
            preflight.singlePhase = BoardSmokeTest::Phase::Environment;
            int calls = 0;
            preflight.remote = [&calls](const std::wstring&, DWORD, std::string&, std::wstring&,
                                       const std::atomic_bool&, const BoardSmokeTest::Output&) { ++calls; return true; };
            Require(worker.Start(std::move(preflight), power), "Start single-stage environment check");
            worker.Join();
            BoardSmokeTest::View preflightView;
            worker.Snapshot(preflightView);
            Require(calls == 1 && preflightView.finished &&
                    preflightView.phases[0].state == BoardSmokeTest::State::Passed &&
                    preflightView.phases[1].state == BoardSmokeTest::State::Skipped && transport->writes == 0,
                    "Single-stage environment check does not fetch, deploy or write to serial");
            BoardSmokeTest::Input sourceOnly;
            sourceOnly.repo = input.repo;
            sourceOnly.ref = input.ref;
            sourceOnly.singlePhase = BoardSmokeTest::Phase::Prepare;
            sourceOnly.analysisPrompt = L"Fixture prompt";
            sourceOnly.remote = [](const std::wstring& command, DWORD, std::string&, std::wstring&,
                                   const std::atomic_bool&, const BoardSmokeTest::Output& output) {
                if (!output) return true;
                if (command.find(L"Fixture prompt") == std::wstring::npos) return false;
                output("Git: checked out 0123456789012345678901234567890123456789\n"
                       "AI: analyzing command dispatch from main\n");
                output("SERIALCTL_SMOKE_PLAN {\"version\":{\"command\":\"v\",\"expect\":\"commit={commit}\"},"
                       "\"buildTime\":{\"command\":\"t\",\"expect\":\"built={build_time}\"},"
                       "\"checks\":[{\"name\":\"GPIO\",\"instructions\":[{\"command\":\"set\",\"expect\":\"OK\"},"
                       "{\"command\":\"read\",\"expect\":\"GPIO=1\"}]}]}\n");
                return true;
            };
            Require(worker.Start(std::move(sourceOnly), power), "Start source analysis without a board binding");
            worker.Join();
            BoardSmokeTest::View sourceView;
            worker.Snapshot(sourceView);
            Require(sourceView.finished && sourceView.phases[2].state == BoardSmokeTest::State::Passed &&
                    sourceView.phases[3].state == BoardSmokeTest::State::Skipped && sourceView.results.size() == 3 &&
                    sourceView.results.back().state == BoardSmokeTest::State::Waiting &&
                    sourceView.results.back().instructions.size() == 2 && transport->writes == 0,
                    "Analysis publishes pending grouped cards and stops before deployment");
            input.remote = [](const std::wstring& command, DWORD, std::string&, std::wstring&,
                              const std::atomic_bool& cancel, const BoardSmokeTest::Output& output) {
                if (command.rfind(L"bash -lc", 0) != 0) return true;
                output("Git: checked out 0123456789012345678901234567890123456789\n");
                const Json step{{"command", "version"}, {"expect", "commit={commit}"}, {"source", "src/cli.c:42"}};
                auto plan = Json{{"version", step}, {"buildTime", {{"command", "built"}, {"expect", "built={build_time}"}}},
                                 {"checks", Json::array({{{"name", "GPIO"}, {"command", "gpio read"}, {"expect", "GPIO=1"}}})}};
                output("SERIALCTL_SMOKE_PLAN " + plan.dump() + "\nDocker: selected fixture\n");
                const auto until = GetTickCount64() + 3000;
                while (!cancel && GetTickCount64() < until) Sleep(10);
                return false;
            };
            Require(worker.Start(std::move(input), power), "Start controlled pipeline");
            BoardSmokeTest::View snapshot;
            const auto until = GetTickCount64() + 3000;
            do { worker.Snapshot(snapshot); if (snapshot.results.size() == 3) break; Sleep(10); }
            while (GetTickCount64() < until);
            const bool earlyPlan = snapshot.results.size() == 3 && snapshot.results.front().source == L"src/cli.c:42";
            worker.Cancel();
            worker.Join();
            PowerService::testEnabled_ = priorAuthorization;
            worker.Snapshot(snapshot);
            Require(earlyPlan && snapshot.finished, "Plan is published during compilation and cancellation completes");
            Require(snapshot.phases[static_cast<size_t>(BoardSmokeTest::Phase::Shutdown)].state == BoardSmokeTest::State::Skipped,
                    "No output action is claimed when the run never powered a board");
            Require(std::all_of(snapshot.results.begin(), snapshot.results.end(), [](const auto& row) {
                return row.state == BoardSmokeTest::State::Skipped;
            }) && transport->writes == 0, "Canceled pre-deploy cases stay unexecuted and no physical command is sent");
            serial->Stop();
        }
        {
            using Control = BoardSmokeTest::Control;
            BoardSmokeTest worker;
            BoardSmokeTest::Input input;
            auto serial = std::make_shared<QueuedConnection>(std::make_unique<Transport>());
            std::wstring error;
            Require(serial->Start({}, {}, error), "Start serial fixture for boundary controls");
            input.serial = serial;
            worker.deadline_ = GetTickCount64() + 5000;
            worker.running_ = true;
            worker.TogglePause();
            Require(worker.RunControl() == Control::PauseRequested, "Pause request waits for the worker boundary");
            std::atomic_int outcomes{0};
            const auto boundary = [&] {
                try { worker.PauseAtBoundary(input); outcomes += 1; }
                catch (const std::exception&) { outcomes += 10; }
            };
            const auto waitPaused = [&] {
                const auto until = GetTickCount64() + 1500;
                while (worker.RunControl() != Control::Paused && GetTickCount64() < until) Sleep(1);
                return worker.RunControl() == Control::Paused;
            };
            std::thread first(boundary);
            const bool paused = waitPaused();
            const bool stayedAtBoundary = outcomes.load() == 0;
            if (paused) worker.TogglePause(); else worker.Cancel();
            first.join();
            Require(paused && stayedAtBoundary && outcomes == 1, "Resume releases a paused worker");
            worker.TogglePause();
            std::thread second(boundary);
            const bool pausedAgain = waitPaused();
            worker.RequestCancel();
            second.join();
            Require(pausedAgain && outcomes == 11, "Cancel wakes a paused worker");
            serial->Stop();
        }
        MainWindow main;
        Require(CreateFixtureWindow(main), "Create real workstation window");
        main.ShowBoardSmokePage(false);
        const auto entry = std::find_if(main.aiCards_.begin(), main.aiCards_.end(),
            [](const auto& card) { return card && card->boardSmoke; });
        Require(entry != main.aiCards_.end() && main.AiCardTitle(**entry) == L"板卡测试" && !main.boardSmokeAiId_,
                "Test entry creates a dedicated navigation card without binding a build server");
        const auto* testCard = entry->get();
        const auto testCardId = testCard->id;
        main.ShowAiPage(false);
        Require(main.aiVisible_ && !main.boardSmokeVisible_ && main.activeAiCardId_ != testCardId,
                "AI toolbar selects a separate conversation card");
        main.SelectAiCard(testCardId, false);
        Require(main.boardSmokeVisible_ && !main.aiVisible_ && !IsWindowVisible(testCard->pane->Handle()),
                "Selecting the test card restores the test page without the conversation pane");
        SetWindowPos(main.window_, nullptr, 0, 0, Ui::Scale(1280), Ui::Scale(900), SWP_NOZORDER | SWP_NOACTIVATE);
        main.boardSmokePane_.SelectTab(1);
        SendMessageW(main.boardSmokePane_.caseList_, LB_SETCURSEL, 1, 0);
        SendMessageW(main.boardSmokePane_.caseList_, WM_KEYDOWN, VK_RETURN, 0);
        ui_test::SaveUiEvidence(main.window_, L"board-workstation-example-cards.png");
        main.boardSmokePane_.SelectTab(0);
        auto session = std::make_unique<MainWindow::SessionState>();
        session->id = 900;
        session->mode = 1;
        session->name = L"受控串口 COM4";
        const auto local = std::make_shared<Transport>();
        session->connection = local;
        main.sessionService_.Register({{"id", "session-900"}, {"kind", "serial"}}, local);
        session->logger = std::make_shared<SessionLogger>();
        main.sessions_.push_back(std::move(session));
        main.SwitchSession(0);
        main.boardSmokeSerialId_ = 900;
        main.ShowBoardSmokePage(false);
        main.boardSmokeTest_.view_ = test.view_;
        main.boardSmokeTest_.view_.elapsedMs = 402000;
        main.boardSmokeTest_.view_.log = L"[受控数据]\r\nGit: checked out fixture-commit\r\nDocker: build passed\r\n镜像写入完成，等待新固件命令入口\r\n";
        for (size_t i = 0; i < 3; ++i)
            main.boardSmokeTest_.view_.phases[i] = {BoardSmokeTest::State::Passed, L"受控证据已确认"};
        ++main.boardSmokeTest_.view_.revision;
        main.RefreshConnectionList();
        SetWindowPos(main.window_, nullptr, 0, 0, Ui::Scale(1280), Ui::Scale(900), SWP_NOZORDER | SWP_NOACTIVATE);
        main.boardSmokePane_.Targets(L"受控 COM4", L"受控界面回归数据");
        main.boardSmokePane_.Choices(0, {{1, L"build-fixture"}}, 1);
        main.boardSmokePane_.Choices(2, {{1, L"IT6332A · CH1"}}, 1);
        main.boardSmokePane_.Choices(3, {{1, L"192.0.2.2"}}, 1);
        main.SyncTerminalVisibility();
        const Bytes boot{'B','o','o','t','i','n','g',' ', 'a','p','p','l','i','c','a','t','i','o','n','\r','\n'};
        main.PostData(900, boot, CP_UTF8);
        auto pump = [] {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        };
        const auto ready = GetTickCount64() + 1500;
        while (GetTickCount64() < ready) {
            pump();
            if (main.sessions_.front()->terminal.PlainText(false).find(L"Booting application") != std::wstring::npos) break;
            Sleep(1);
        }
        Require(main.sessions_.front()->terminal.PlainText(false).find(L"Booting application") != std::wstring::npos,
                "Real receive dispatcher and parser deliver live board output to the workstation");
        Require(IsWindowVisible(main.terminal_) && main.ActiveTerminalViewState() == main.sessions_.front().get(),
                "Workstation displays the selected live session through the shared terminal");

        auto addInputFixture = [&](std::uint64_t id) {
            auto fixture = std::make_unique<MainWindow::SessionState>();
            fixture->id = id;
            fixture->mode = 3;
            fixture->name = L"受控远程串口";
            auto transport = std::make_shared<Transport>();
            fixture->connection = transport;
            fixture->logger = std::make_shared<SessionLogger>();
            main.sessions_.push_back(std::move(fixture));
            return transport;
        };
        const auto ordinary = addInputFixture(901);
        const auto board = addInputFixture(902);
        main.SwitchSession(1);
        main.SendTerminalCharacter(L'N');
        Require(ordinary->writes == 1 && ordinary->sent == Bytes{'N'}, "Normal terminal keeps its own input target");
        main.boardSmokeSerialId_ = 902;
        main.sessions_[2]->lineEndingIndex = 2;
        main.sessions_[2]->codePage = 936;
        main.ShowBoardSmokePage(false);
        main.localEchoEnabled_ = false;
        main.serialF2CustomEnabled_ = true;
        SendMessageW(main.terminal_, WM_CHAR, L'中', 0);
        Require(board->writes == 1 && board->sent == Bytes{0xd6, 0xd0} && ordinary->writes == 1,
                "Board typing uses the displayed serial session and its encoding");
        main.PasteTerminalText(L"fixture");
        Require(board->writes == 2 && board->sent == Bytes({'f','i','x','t','u','r','e'}),
                "Paste text is sent exactly once to the displayed serial session");
        SendMessageW(main.terminal_, WM_KEYDOWN, VK_F2, 0);
        const auto customF2 = SerialF2Payload();
        Bytes expectedF2(customF2.begin(), customF2.end());
        const auto ending = MainWindow::LineEnding(2);
        expectedF2.insert(expectedF2.end(), ending.begin(), ending.end());
        Require(board->writes == 3 && board->sent == expectedF2 && ordinary->writes == 1,
                "The manual F2 shortcut uses the board session and its line ending");
        main.boardSmokePane_.SelectTab(1);
        main.PasteTerminalText(L"hidden");
        main.boardSmokePane_.SelectTab(0);
        board->connected = false;
        SendMessageW(main.terminal_, WM_CHAR, L'X', 0);
        main.PasteTerminalText(L"disconnected");
        SendMessageW(main.terminal_, WM_KEYDOWN, VK_F2, 0);
        Require(board->writes == 3 && ordinary->writes == 1, "Hidden or disconnected board input never falls back");
        main.boardSmokePane_.selectionChanged(1, 999);
        SendMessageW(main.terminal_, WM_CHAR, L'X', 0);
        Require(board->writes == 3 && ordinary->writes == 1, "Missing board target does not send to any session");
        main.boardSmokePane_.selectionChanged(1, 901);
        SendMessageW(main.terminal_, WM_CHAR, L'Y', 0);
        Require(ordinary->writes == 2 && ordinary->sent == Bytes{'Y'} && board->writes == 3,
                "After a target change new input reaches only the new displayed session");
        main.SwitchSession(0);
        main.boardSmokeSerialId_ = 900;
        main.ShowBoardSmokePage(false);

        const auto list = main.connectionList_;
        const auto clickRow = [&](MainWindow::NavItemKind kind, std::uint64_t id) {
            const auto row = std::find_if(main.connectionListItems_.begin(), main.connectionListItems_.end(),
                [&](const auto& item) { return item.kind == kind && item.id == id; });
            Require(row != main.connectionListItems_.end(), "Sidebar fixture card exists");
            RECT bounds{};
            Require(SendMessageW(list, LB_GETITEMRECT, row - main.connectionListItems_.begin(),
                                reinterpret_cast<LPARAM>(&bounds)) != LB_ERR, "Read native list row bounds");
            const auto point = MAKELPARAM(bounds.left + 20, (bounds.top + bounds.bottom) / 2);
            SendMessageW(list, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(list, WM_LBUTTONUP, 0, point);
        };
        clickRow(MainWindow::NavItemKind::Session, 900);
        Require(!main.boardSmokeVisible_ && main.ActiveTerminalViewState() == main.FindSession(900) &&
                GetParent(main.terminal_) == main.window_ && IsWindowVisible(main.terminal_) &&
                GetFocus() == main.terminal_, "Clicking the already active serial card leaves Board Test");
        clickRow(MainWindow::NavItemKind::Board, testCardId);
        Require(main.boardSmokeVisible_ && main.boardSmokeSerialId_ == 900 &&
                GetParent(main.terminal_) == main.boardSmokePane_.Handle(), "Test card restores the bound board terminal");

        using Kind = MainWindow::NavItemKind;
        const auto normalAiId = main.activeAiCardId_;
        Require(normalAiId != testCardId && main.FindAiCard(normalAiId), "Ordinary AI card exists");
        const auto selectTarget = [&](size_t field, LRESULT index) {
            const auto combo = main.boardSmokePane_.selectors_[field];
            Require(IsWindowVisible(combo) && SendMessageW(combo, CB_SETCURSEL, index, 0) == index,
                    "In-page target combo is visible and selectable");
            SendMessageW(main.boardSmokePane_.Handle(), WM_COMMAND,
                         MAKEWPARAM(GetDlgCtrlID(combo), CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
        };
        main.boardSmokePane_.Choices(0, {{normalAiId, L"fixture SSH AI"}}, testCardId);
        selectTarget(0, 1);
        Require(main.boardSmokeAiId_ == normalAiId && main.boardSmokeVisible_,
                "Explicit server selection does not turn the normal AI card into Test navigation");
        selectTarget(1, 2); // The second connected serial is the remote fixture (901).
        Require(main.boardSmokeSerialId_ == 901 && main.activeSession_->id == 900,
                "In-page serial selection changes the board view, not the ordinary session");

        // Reserve the board's actual queue using a fake wire. Mark the test running
        // without starting any board workflow, power service or remote operation.
        struct TransferWire final : Transport {
            bool BeginTransferWire(const std::string&, std::wstring&) override { return true; }
        };
        auto lockedWire = std::make_unique<TransferWire>();
        auto* wire = lockedWire.get();
        auto locked = std::make_shared<QueuedConnection>(std::move(lockedWire));
        std::wstring lockError;
        Require(locked->Start({}, {}, lockError) && locked->BeginTransfer("navigation-fixture", {}, lockError),
                "Acquire the production serial transfer lock on a fake wire");
        main.FindSession(901)->connection = locked;
        main.boardSmokePowerId_ = "fixture-power";
        main.boardSmokeChannel_ = 2;
        main.boardSmokeTest_.running_ = true;
        main.boardSmokeTest_.serialId_ = 901;
        main.SyncTerminalVisibility();
        const auto verifyBinding = [&] {
            Require(main.boardSmokeSerialId_ == 901 && main.boardSmokeAiId_ == normalAiId &&
                    main.boardSmokePowerId_ == "fixture-power" && main.boardSmokeChannel_ == 2 &&
                    main.boardSmokeTest_.Running() && main.boardSmokeTest_.serialId_ == 901 &&
                    !main.boardSmokeTest_.canceled_ && locked->IsConnected() && locked->TransferActive(),
                    "Page navigation preserves test bindings, worker state and serial ownership");
        };
        for (int repeat = 0; repeat < 2; ++repeat) {
            clickRow(Kind::Session, 901);
            Require(!main.boardSmokeVisible_ && main.ActiveTerminalViewState() == main.FindSession(901) &&
                    GetFocus() == main.terminal_, "Occupied remote serial still opens its ordinary page");
            SendMessageW(main.terminal_, WM_CHAR, L'X', 0);
            Require(main.statusIsError_ && main.statusText_.find(L"其他输入暂时禁用") != std::wstring::npos,
                    "Ordinary keyboard input receives the existing transfer-lock rejection");
            clickRow(Kind::Board, testCardId);
            verifyBinding();
            Require(main.ActiveTerminalViewState() == main.FindSession(901) && wire->writes == 0,
                    "Return restores board display without any manual bytes reaching its wire");
        }
        SetFocus(list);
        SendMessageW(list, WM_KEYDOWN, VK_HOME, 0);
        Require(!main.boardSmokeVisible_ && main.activeSession_->id == 900 && GetFocus() == list,
                "Keyboard navigation leaves Board Test without stealing sidebar focus");
        SendMessageW(main.terminal_, WM_CHAR, L'L', 0);
        Require(local->writes == 1 && local->sent == Bytes{'L'}, "Independent local serial still accepts input");
        clickRow(Kind::Board, testCardId);
        clickRow(Kind::AiCard, normalAiId);
        Require(main.aiVisible_ && !main.boardSmokeVisible_ && main.activeAiCardId_ == normalAiId &&
                GetParent(main.terminal_) == main.window_, "Ordinary AI card opens AI even when it is the build server");
        verifyBinding();
        main.ShowPowerPage(); // Expose the regular power card; do not connect it.
        clickRow(Kind::Board, testCardId);
        main.boardSmokePane_.SelectTab(1);
        clickRow(Kind::Power, 0);
        Require(main.powerVisible_ && !main.boardSmokeVisible_ && GetParent(main.terminal_) == main.window_,
                "Power card opens the ordinary power page from a hidden board terminal");
        verifyBinding();
        for (const int mode : {0, 4}) {
            auto card = std::make_unique<MainWindow::SessionState>();
            card->id = 910 + mode;
            card->mode = mode;
            card->name = mode == 0 ? L"Fixture SSH" : L"Fixture CMD";
            card->disconnected = true; // No SSH connection, CMD process, or SFTP operation.
            main.sessions_.push_back(std::move(card));
            main.RefreshConnectionList();
            clickRow(Kind::Board, testCardId);
            Require(!IsWindowVisible(main.terminal_), "Board cases remain selected on return");
            clickRow(Kind::Session, 910 + mode);
            Require(!main.boardSmokeVisible_ && main.selectedMode_ == mode && IsWindowVisible(main.terminal_) &&
                    GetParent(main.terminal_) == main.window_, "Ordinary SSH/CMD cards restore the normal terminal host");
            verifyBinding();
        }
        Require(locked->EndTransfer("navigation-fixture", lockError) && wire->writes == 0,
                "Only the original owner can release the fixture lock; board wire stayed untouched");
        main.ShowBoardSmokePage(false);
        main.RunCardAction({Kind::Board, testCardId}, MainWindow::CardAction::Close);
        Require(main.FindAiCard(testCardId) && main.boardSmokeVisible_, "Running Board card cannot close");
        main.boardSmokeTest_.serialId_ = 0;
        main.boardSmokeTest_.running_ = false;
        main.boardSmokePowerId_.clear();
        main.boardSmokeChannel_ = 0;
        main.ShowBoardSmokePage(false);
        main.boardSmokePane_.SelectTab(0);
        selectTarget(1, 1);

        auto& boardPane = main.boardSmokePane_;
        const auto content = boardPane.ContentBounds();
        RECT terminalBounds{};
        GetWindowRect(main.terminal_, &terminalBounds);
        MapWindowPoints(HWND_DESKTOP, boardPane.Handle(), reinterpret_cast<POINT*>(&terminalBounds), 2);
        Require(EqualRect(&content, &terminalBounds) && content.left == boardPane.toolsFrame_.left &&
                    content.right == boardPane.toolsFrame_.right,
                "Terminal and toolbar frames share the exact same horizontal bounds");
        const auto originalDivider = boardPane.Divider();
        const auto grip = boardPane.splitter_;
        SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 40));
        SendMessageW(grip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(44, 40));
        Require(boardPane.Divider() == originalDivider && boardPane.pendingDivider_ > originalDivider,
                "Dragging updates preview without moving real controls");
        SendMessageW(grip, WM_LBUTTONUP, 0, MAKELPARAM(44, 40));
        Require(boardPane.Divider() > originalDivider && main.boardDragDivider_ < 0 && GetCapture() != grip,
                "Release commits the divider and clears the preview");
        SendMessageW(grip, WM_KEYDOWN, VK_HOME, 0);
        ui_test::SaveUiEvidence(main.window_, L"board-workstation-controlled-light.png");
        ui_test::SaveUiEvidence(main.terminal_, L"board-workstation-terminal-control.png");
        main.darkMode_ = true;
        main.ApplyTheme();
        main.boardSmokePane_.SelectTab(1);
        Require(!IsWindowVisible(main.terminal_), "Cases hide the shared terminal");
        ui_test::SaveUiEvidence(main.window_, L"board-workstation-controlled-dark-cases.png");
        main.boardSmokePane_.SelectTab(2);
        ui_test::SaveUiEvidence(main.window_, L"board-workstation-controlled-dark-commands.png");
        SetWindowPos(main.window_, nullptr, 0, 0, Ui::Scale(1024), Ui::Scale(660), SWP_NOZORDER | SWP_NOACTIVATE);
        main.boardSmokePane_.SelectTab(0);
        Require(IsWindowVisible(main.terminal_), "Terminal restores after tab and window size changes");
        ui_test::SaveUiEvidence(main.window_, L"board-workstation-controlled-narrow.png");
        main.SwitchSession(0);
        Require(GetParent(main.terminal_) == main.window_ && IsWindowVisible(main.terminal_),
                "Normal serial page restores the shared terminal parent and visibility");
        RECT ordinaryBounds{};
        GetWindowRect(main.terminal_, &ordinaryBounds);
        main.boardSmokeSerialId_ = 901;
        main.ShowBoardSmokePage(false);
        const auto boardOutput = WideToMultiByte(L"BOARD-ONLY", CP_UTF8);
        main.PostData(901, Bytes(boardOutput.begin(), boardOutput.end()), CP_UTF8);
        const auto boardOutputReady = GetTickCount64() + 5000;
        while (GetTickCount64() < boardOutputReady &&
               main.FindSession(901)->terminal.PlainText(false).find(L"BOARD-ONLY") == std::wstring::npos) {
            pump();
            Sleep(1);
        }
        Require(main.FindSession(901)->terminal.PlainText(false).find(L"BOARD-ONLY") != std::wstring::npos,
                "Controlled board output reaches the terminal model through the receive parser");
        Require(main.ActiveTerminalViewState() == main.FindSession(901) &&
                main.TerminalSelectionText(true).find(L"BOARD-ONLY") != std::wstring::npos,
                "Different controlled contents are visible in the Board terminal");
        main.RunCardAction({Kind::AiCard, normalAiId}, MainWindow::CardAction::Close);
        Require(!main.FindAiCard(normalAiId) && main.boardSmokeVisible_ &&
                GetParent(main.terminal_) == boardPane.Handle(), "Closing the build card keeps the Board page open");
        main.FindSession(901)->disconnected = true;
        main.RefreshConnectionList();
        Require(main.boardSmokeVisible_ && !main.ActiveTerminalViewState() &&
                main.TerminalSelectionText(true).empty(), "Unavailable Board target leaves an empty monitor");
        SetFocus(boardPane.splitter_);
        Require(GetFocus() == boardPane.splitter_ && IsWindowEnabled(main.disconnectButton_),
                "Board focus and enabled close action belong to the selected Board card");
        SendMessageW(main.window_, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(main.disconnectButton_), BN_CLICKED),
                     reinterpret_cast<LPARAM>(main.disconnectButton_));
        RECT restoredBounds{};
        GetWindowRect(main.terminal_, &restoredBounds);
        Require(!main.FindAiCard(testCardId) && !main.boardSmokeVisible_ && !IsWindowVisible(boardPane.Handle()) &&
                GetParent(main.terminal_) == main.window_ && IsWindowVisible(main.terminal_) &&
                EqualRect(&ordinaryBounds, &restoredBounds) && GetFocus() == main.terminal_ &&
                main.ActiveTerminalViewState() == main.FindSession(900) &&
                main.TerminalSelectionText(true).find(L"Booting application") != std::wstring::npos &&
                main.TerminalSelectionText(true).find(L"BOARD-ONLY") == std::wstring::npos,
                "Header close restores ordinary bounds, focus and only ordinary output");
        ui_test::SaveUiEvidence(main.window_, L"board-close-restored-terminal.png");
        main.ShowBoardSmokePage(false);
        const auto backgroundId = main.aiCards_.back()->id;
        main.SwitchSession(1);
        main.RunCardAction({Kind::Board, backgroundId}, MainWindow::CardAction::Close);
        Require(!main.FindAiCard(backgroundId) && !main.boardSmokeVisible_ &&
                main.ActiveTerminalViewState() == main.FindSession(901) && GetFocus() == main.terminal_,
                "Closing an unselected Board card leaves the ordinary session and focus alone");
        main.ShowBoardSmokePage(false);
        const auto emptyId = main.aiCards_.back()->id;
        for (const auto id : {900u, 901u, 902u, 910u, 914u}) {
            auto* row = main.FindSession(id);
            row->disconnected = true;
            main.CloseSession(id, true);
        }
        main.RunCardAction({Kind::Board, emptyId}, MainWindow::CardAction::Close);
        Require(main.sessions_.empty() && !main.boardSmokeVisible_ && !main.ActiveTerminalViewState() &&
                GetParent(main.terminal_) == main.window_ && IsWindowVisible(main.terminal_),
                "Closing Board without ordinary sessions restores the normal empty terminal");
        SendMessageW(main.window_, WM_CLOSE, 0, 0);
        const auto closed = GetTickCount64() + 4000;
        while (IsWindow(main.window_) && GetTickCount64() < closed) { pump(); Sleep(1); }
        Require(!IsWindow(main.window_), "Close controlled workstation without hardware work");
        Require(BoardSmokeTest::ValidSource("https://gitlab.example.invalid/board/test", "topic/test") &&
                !BoardSmokeTest::ValidSource("https://token@gitlab.example.invalid/board/test", "main") &&
                !BoardSmokeTest::ValidSource("https://gitlab.example.invalid/board/test", "--upload-pack"),
                "Board smoke rejects embedded credentials and argument-like revisions");
        std::cout << "[PASS] Board smoke native inputs and layout at 96 and 144 DPI; protected, active and background card closure.\n";
    }

    static void RunTransferPaneLayout(HWND parent) {
        constexpr int dpi = 120;
        const auto font = CreateFontW(-MulDiv(13, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        struct FontOwner { HFONT font; ~FontOwner() { DeleteObject(font); } } fontOwner{font};
        auto server = std::make_shared<TftpServer>();
        xfer::TransferController transfer;
        TftpPane tftp;
        XferPane xfer;
        Require(tftp.Create(parent, server, font, true, dpi) &&
                xfer.Create(parent, transfer, [] { return XferPane::Target{1, L"COM4 · USB Serial Port"}; },
                            font, true, dpi), "Create real transfer controls");
        const auto tftpBody = GetWindow(tftp.Handle(), GW_CHILD);
        const auto xferBody = FindWindowExW(xfer.Handle(), nullptr, L"SerialCtlXferBody", nullptr);
        Require(tftpBody && xferBody, "Find transfer content viewports");
        {
            const auto defaultIpUtf8 = server->DefaultIp();
            const auto defaultIpW = MultiByteToWide(
                reinterpret_cast<const uint8_t*>(defaultIpUtf8.data()), defaultIpUtf8.size(), CP_UTF8);
            Require(tftp.SelectedBindIp() == defaultIpW, "TFTP pane must default bind IP to current PC LAN IP");
            Require(!tftp.IsBindIpExplicit(), "Initial default bind IP must not be marked explicit");
            Require(SendMessageW(GetDlgItem(tftpBody, TftpPane::BindIp), CB_FINDSTRING, static_cast<WPARAM>(-1),
                                 reinterpret_cast<LPARAM>(L"0.0.0.0")) != CB_ERR,
                    "BindIp combo box must retain 0.0.0.0 wildcard entry");
            tftp.ConfigureBindIp(L"0.0.0.0", false);
            Require(tftp.SelectedBindIp() == defaultIpW && !tftp.IsBindIpExplicit(),
                    "Non-explicit legacy 0.0.0.0 must select default PC IP");
            tftp.ConfigureBindIp(L"0.0.0.0", true);
            Require(tftp.SelectedBindIp() == L"0.0.0.0" && tftp.IsBindIpExplicit(),
                    "Explicit 0.0.0.0 choice must select wildcard bind IP");
            tftp.ConfigureBindIp(L"203.0.113.99", true);
            Require(tftp.SelectedBindIp() == defaultIpW && !tftp.IsBindIpExplicit(),
                    "Unavailable saved bind IP must fall back to default PC IP");
        }
        Require(SendMessageW(GetDlgItem(xferBody, XferPane::Mode), CB_SETCURSEL, 1, 0) == 1,
                "Select XMODEM in the native transfer form");
        xfer.Refresh();
        const auto tftpSampleDir = std::filesystem::temp_directory_path() /
            (L"serialctl_tftp_layout_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code dirEc;
        std::filesystem::remove_all(tftpSampleDir, dirEc);
        Require(std::filesystem::create_directories(tftpSampleDir / L"nested_subdir", dirEc),
                "Create temporary TFTP sample directory");
        {
            std::ofstream f1(tftpSampleDir / L"Image", std::ios::binary);
            f1 << "kernel-image-sample";
            std::ofstream f2(tftpSampleDir / L"board.dtb", std::ios::binary);
            f2 << "dtb-sample";
        }
        struct TempDirGuard {
            std::filesystem::path dir;
            ~TempDirGuard() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
        } dirGuard{tftpSampleDir};
        auto readTftpDirItems = [&]() {
            const auto listHwnd = GetDlgItem(tftpBody, TftpPane::DirFilesList);
            std::vector<std::wstring> items;
            const auto count = static_cast<int>(SendMessageW(listHwnd, LB_GETCOUNT, 0, 0));
            for (int i = 0; i < count; ++i) {
                const auto len = static_cast<int>(SendMessageW(listHwnd, LB_GETTEXTLEN, i, 0));
                if (len <= 0) {
                    items.emplace_back();
                    continue;
                }
                std::wstring item(static_cast<size_t>(len) + 1, L'\0');
                const auto copied = static_cast<int>(SendMessageW(
                    listHwnd, LB_GETTEXT, i, reinterpret_cast<LPARAM>(item.data())));
                if (copied >= 0) item.resize(static_cast<size_t>(copied));
                else item.clear();
                items.push_back(std::move(item));
            }
            return items;
        };
        tftp.ConfigureDirectory(tftpSampleDir.wstring());
        Require(server->RootConfig().mode == TftpRootMode::Local, "TFTP local directory configured on server");
        const auto localItems = readTftpDirItems();
        std::wstring listed;
        for (const auto &it : localItems) {
            if (!listed.empty()) listed += L"\n";
            listed += it;
        }
        Require(listed.find(L"Image") != std::wstring::npos && listed.find(L"board.dtb") != std::wstring::npos &&
                listed.find(L"nested_subdir") == std::wstring::npos,
                "TFTP directory listing must auto-list regular files and exclude subdirectories");
        ShowWindow(parent, SW_SHOW);
        const auto noOverlap = [&](HWND body, size_t minControls) {
            std::vector<RECT> visible;
            for (auto child = GetWindow(body, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (!IsWindowVisible(child)) continue;
                RECT bounds{};
                GetWindowRect(child, &bounds);
                for (const auto& prior : visible) {
                    RECT overlap{};
                    Require(!IntersectRect(&overlap, &bounds, &prior), "Visible transfer controls overlap");
                }
                visible.push_back(bounds);
            }
            Require(visible.size() >= minControls, "Transfer form lost its visible controls");
        };
        for (bool dark : {false, true}) {
            tftp.Theme(dark, dpi, font);
            xfer.Theme(dark, dpi, font);
            for (const int width : {350, 430}) {
                ShowWindow(xfer.Handle(), SW_HIDE);
                SetWindowPos(tftp.Handle(), nullptr, 0, 0, width, 680, SWP_NOZORDER | SWP_SHOWWINDOW);
                const auto items = readTftpDirItems();
                std::wstring joined;
                for (const auto &it : items) joined += it + L"\n";
                Require(joined.find(L"Image") != std::wstring::npos &&
                        joined.find(L"board.dtb") != std::wstring::npos,
                        "TFTP directory file list must display regular files");
                noOverlap(tftpBody, 9);
                const auto bindLabelCtrl = GetDlgItem(tftpBody, TftpPane::BindIpLabel);
                Require(bindLabelCtrl != nullptr && GetWindow(tftpBody, GW_CHILD) == bindLabelCtrl,
                        "TFTP pane must start directly with BindIpLabel after removing redundant hints");
                RECT bindLabelScreen{}, bodyScreen{};
                GetWindowRect(bindLabelCtrl, &bindLabelScreen);
                GetWindowRect(tftpBody, &bodyScreen);
                Require(bindLabelScreen.top - bodyScreen.top >= MulDiv(8, dpi, 96),
                        "TFTP top label must maintain clear spacing below tabs");
                ShowWindow(tftp.Handle(), SW_HIDE);
                SetWindowPos(xfer.Handle(), nullptr, 0, 0, width, 680, SWP_NOZORDER | SWP_SHOWWINDOW);
                noOverlap(xferBody, 7);
                for (int id : {XferPane::EngineStatus, XferPane::Source, XferPane::Help})
                    Require(!GetDlgItem(xferBody, id), "Xfer must omit persistent help and engine labels");
            }
            ui_test::SaveUiEvidence(xfer.Handle(), dark ? L"xfer-reflow-dark.png" : L"xfer-reflow-light.png",
                [&](HDC dc) { Require(PrintWindow(xfer.Handle(), dc, PW_CLIENTONLY), "Capture native Xfer pane"); });
            ShowWindow(xfer.Handle(), SW_HIDE);
            ShowWindow(tftp.Handle(), SW_SHOW);
            ui_test::SaveUiEvidence(tftp.Handle(), dark ? L"tftp-reflow-dark.png" : L"tftp-reflow-light.png",
                [&](HDC dc) { Require(PrintWindow(tftp.Handle(), dc, PW_CLIENTONLY), "Capture native TFTP pane"); });
            SendMessageW(tftpBody, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-4 * WHEEL_DELTA)), 0);
            noOverlap(tftpBody, 9);
            ui_test::SaveUiEvidence(tftp.Handle(), dark ? L"tftp-reflow-bottom-dark.png" : L"tftp-reflow-bottom-light.png",
                [&](HDC dc) { Require(PrintWindow(tftp.Handle(), dc, PW_CLIENTONLY), "Capture scrolled native TFTP pane"); });
            SendMessageW(tftpBody, WM_MOUSEWHEEL, MAKEWPARAM(0, 4 * WHEEL_DELTA), 0);
        }
        std::cout << "[PASS] Native TFTP/Xfer layout at narrow and normal widths, both themes, and source switching\n";
    }

    static void RunSerialSelectorLayout(HWND parent) {
        MainWindow main;
        main.instance_ = GetModuleHandleW(nullptr);
        main.window_ = parent;
        const int oldDpi = Ui::Dpi;
        const std::wstring description = L"多通道工业隔离串口转换器：车间控制器维护接口与采集模块";
        for (const int dpi : {96, 120, 144, 192}) {
            Ui::Dpi = dpi;
            main.uiFont_ = CreateFontW(-Ui::Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
            main.dialogFieldStyle_ = {&main.darkMode_, main.uiFont_, dpi};
            for (const int mode : {1, 3}) {
                main.pendingMode_ = mode;
                const auto dialog = CreateDialogParamW(main.instance_, MAKEINTRESOURCEW(IDD_CONNECTION), parent,
                    MainWindow::ConnectionDialogProc, reinterpret_cast<LPARAM>(&main));
                Require(dialog, "Create native serial connection dialog");
                const auto combo = GetDlgItem(dialog, IDC_SERIAL);
                const std::wstring first = L"COM101 · " + description + (mode == 3 ? L" · 115200" : L"");
                const std::wstring second = L"COM102 · " + description + (mode == 3 ? L" · 9600" : L"");
                if (mode == 1) {
                    main.serialPortScan_ = std::make_shared<MainWindow::SerialPortScan>();
                    main.serialPortScan_->ports = {{L"COM101", description + L" (COM101)"},
                                                   {L"COM102", description + L" (COM102)"}, {L"COM7", L""}};
                    main.serialPortScan_->done = true;
                    main.CompleteSerialPortScan(dialog);
                } else {
                    // Populate exactly the COM-first labels returned by controlled remote discovery.
                    SetDlgItemTextW(dialog, IDC_REMOTE_SERIAL_IP, L"192.0.2.10");
                    main.discoveredSerialPort_ = 19090;
                    main.pendingRemoteInstance_ = "selector-fixture";
                    main.discoveredRemoteSerialCount_ = 3;
                    EnableWindow(GetDlgItem(dialog, IDOK), TRUE);
                    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
                    for (const auto* label : {first.c_str(), second.c_str(), L"COM7"})
                        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
                    SendMessageW(combo, CB_SETCURSEL, 0, 0);
                    main.UpdateSerialPortSelector(dialog, true);
                }
                RECT field{}, location{}, peer{}, footer{};
                GetWindowRect(combo, &field);
                GetWindowRect(GetDlgItem(dialog, IDC_SERIAL_LOCATION), &location);
                GetWindowRect(GetDlgItem(dialog, mode == 1 ? IDC_BAUD : IDC_REMOTE_SERIAL_IP), &peer);
                GetWindowRect(GetDlgItem(dialog, IDOK), &footer);
                Require(field.bottom - field.top == Ui::Scale(28) && field.right - field.left > location.right - location.left &&
                        field.bottom < footer.top && (mode == 1 ? location.right < field.left && field.bottom < peer.top
                                                               : field.left == location.left && peer.bottom < field.top),
                        "Wider collapsed port field retains shared height and clears neighboring controls");
                Require(MainWindow::ControlText(combo) == first, "Selected label starts with the exact COM identity");
                const auto dc = GetDC(combo);
                const auto font = SelectObject(dc, main.uiFont_);
                SIZE prefix{}, full{};
                GetTextExtentPoint32W(dc, L"COM101", 6, &prefix);
                GetTextExtentPoint32W(dc, first.c_str(), static_cast<int>(first.size()), &full);
                SelectObject(dc, font);
                ReleaseDC(combo, dc);
                Require(field.right - field.left - Ui::Scale(36) > prefix.cx,
                        "COM prefix fits inside the owner-drawn text area before the chevron");
                const auto dropWidth = SendMessageW(combo, CB_GETDROPPEDWIDTH, 0, 0);
                Require(dropWidth >= full.cx + Ui::Scale(32), "Expanded list leaves room for the full fixture name and scrollbar");
                for (const bool dark : {false, true}) {
                    main.darkMode_ = dark;
                    ShowWindow(dialog, SW_SHOWNOACTIVATE); // Do not dispatch first-paint scan or discovery timers.
                    const auto evidence = L"serial-selector-" + std::to_wstring(mode) + L"-" + std::to_wstring(dpi) +
                                          (dark ? L"-dark" : L"-light");
                    ui_test::SaveUiEvidence(combo, (evidence + L"-field.png").c_str());
                    COMBOBOXINFO info{sizeof(info)};
                    SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
                    RECT list{};
                    Require(GetComboBoxInfo(combo, &info) && IsWindowVisible(info.hwndList) && GetClientRect(info.hwndList, &list) &&
                            list.right >= full.cx + Ui::Scale(24), "Opened native popup honors measured text width");
                    ui_test::SaveUiEvidence(info.hwndList, (evidence + L"-list.png").c_str());
                    SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
                }
                for (const auto& sample : {second, std::wstring(L"COM7")}) {
                    const auto index = sample == second ? 1 : 2;
                    SendMessageW(combo, CB_SETCURSEL, index, 0);
                    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_SERIAL, CBN_SELCHANGE), reinterpret_cast<LPARAM>(combo));
                    Require(MainWindow::ControlText(combo) == sample, "Similar and short labels retain their exact selection");
                    std::wstring error;
                    const auto raw = index == 1 ? L"COM102" : L"COM7";
                    Require(main.ReadConnectionDialog(dialog, error) &&
                            (mode == 1 ? main.pendingSerial_.portName == raw :
                             main.pendingRemoteSerial_ == raw && main.pendingRemoteLabel_ == sample),
                            "Local and remote submit retain the raw COM identifier");
                }
                if (mode == 3) {
                    std::wstring error;
                    Require(main.ReadConnectionDialog(dialog, error, true) && main.remoteSerialBatch_ ==
                            std::vector<std::wstring>{first, second, L"COM7"}, "Connect All retains all remote labels in order");
                }
                DestroyWindow(dialog);
            }
            DeleteObject(main.uiFont_);
            main.uiFont_ = nullptr;
        }
        main.window_ = nullptr;
        Ui::Dpi = oldDpi;
        std::cout << "[PASS] Local/remote native port fields and opened lists; 96/120/144/192 renderer DPI, both palettes.\n";
    }

    static void RunSshSaveLayout(HWND parent) {
        MainWindow main;
        main.instance_ = GetModuleHandleW(nullptr);
        main.window_ = parent;
        main.pendingMode_ = 0;
        main.uiFont_ = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        main.dialogFieldStyle_.font = main.uiFont_;
        const auto dialog = CreateDialogParamW(main.instance_, MAKEINTRESOURCEW(IDD_CONNECTION), parent,
            MainWindow::ConnectionDialogProc, reinterpret_cast<LPARAM>(&main));
        Require(dialog && IsDlgButtonChecked(dialog, IDC_SSH_SAVE) == BST_CHECKED && !GetDlgItem(dialog, 1031),
                "Ordinary SSH must offer one checked save control by default");
        DestroyWindow(dialog);
        main.window_ = nullptr;
        main.uiFont_ = nullptr;
        std::cout << "[PASS] Ordinary SSH single save choice, checked by default\n";
    }

    static void RunSerialCardTitle() {
        MainWindow::SessionState session;
        session.mode = 1;
        session.name = L"USB Serial Port (COM4)";
        session.serialSettings.portName = L"COM4";
        session.serialSettings.friendlyName = session.name;
        Require(MainWindow::ConnectionCardTitle(session) == L"COM4 · USB Serial Port",
                "A local card must put the COM number first without repeating it");
        session.serialSettings.friendlyName = L"com4";
        Require(MainWindow::ConnectionCardTitle(session) == L"COM4", "A bare COM name must appear once");
        session.serialSettings.friendlyName = L"Adapter (RS232)";
        Require(MainWindow::ConnectionCardTitle(session) == L"COM4 · Adapter (RS232)",
                "A description suffix unrelated to the COM number must be retained");
        session.mode = 3;
        session.name = L"COM8 · Remote adapter";
        Require(MainWindow::ConnectionCardTitle(session) == session.name, "Remote card title must remain server-provided");
        std::cout << "[PASS] COM-first connection card captions\n";
    }

    static void RunTerminalAsyncPaint(HWND parent) {
        HWND window = CreateWindowExW(0, L"STATIC", L"Terminal async fixture", WS_CHILD | WS_VISIBLE,
            0, 0, 640, 360, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(window != nullptr, "Create native async terminal fixture");
        ShowWindow(parent, SW_SHOWNOACTIVATE);
        TerminalViewport view;
        TerminalViewport::State state;
        TerminalViewport::Options options;
        options.font = options.smallFont = reinterpret_cast<HFONT>(GetStockObject(ANSI_FIXED_FONT));
        view.Measure(window, options.font, false);
        const int cell = view.Metrics().cellWidth;
        for (bool timestamps : {false, true}) {
            constexpr int columns = 60;
            const int gutter = timestamps ? Ui::TerminalTimestampWidth : 0;
            const int width = Ui::TerminalPadding + gutter + columns * cell + Ui::OverlayScrollLaneWidth;
            Require(SetWindowPos(window, nullptr, 0, 0, width, 360, SWP_NOMOVE | SWP_NOZORDER) != FALSE,
                    "Size wrap fixture to exact cell boundary");
            view.Measure(window, options.font, timestamps);
            std::cout << "wrap: width=" << width << " cell=" << cell << " timestamps=" << timestamps
                      << " visible=" << columns << " measured=" << view.Metrics().columns << std::endl;
            for (const auto& command : {std::wstring(columns, L'x'), std::wstring(columns - 2, L'x') + L"\u4e2d"}) {
                state.terminal.Reset();
                state.terminal.Resize(view.Metrics().columns, view.Metrics().rows);
                state.terminal.Feed(command, L"12:34:56.789");
                Require(!state.terminal.DisplayLine(0).wrapped && state.terminal.CursorColumn() == columns - 1,
                        "Exact-fit ASCII and wide commands stay on the first row");
                state.terminal.Feed(L"z\r\nHARD", L"");
                Require(state.terminal.DisplayLine(0).wrapped, "Next cell soft-wraps at actual right edge");
                state.terminal.Resize(columns + 5, view.Metrics().rows);
                Require(state.terminal.PlainText(false) == command + L"z\r\nHARD",
                        "Widening rejoins soft wraps, not device CR/LF");
            }
        }
        Require(SetWindowPos(window, nullptr, 0, 0, 640, 360, SWP_NOMOVE | SWP_NOZORDER) != FALSE,
                "Restore async paint fixture width");
        state.terminal.Reset();
        view.Measure(window, options.font, false);
        state.terminal.Resize(view.Metrics().columns, view.Metrics().rows);
        PaintBuffer capture;
        const HDC screen = GetDC(window);
        Require(screen != nullptr, "Acquire native terminal DC");
        const HDC dc = capture.Get(screen, 640, 360, Ui::Dpi);
        ReleaseDC(window, screen);
        Require(dc != nullptr, "Create terminal capture buffer");
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        const auto elapsed = [&] {
            return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        };
        const auto marker = [](int n) { return RGB(n, 80, 140); };
        std::array<long long, 256> inputTimes{};
        const auto feed = [&](int n) {
            inputTimes[n] = elapsed();
            state.terminal.Feed(L"\x1b[H\x1b[48;2;" + std::to_wstring(n) + L";80;140m " +
                L"\x1b[0m frame " + std::to_wstring(n), L"");
        };
        const auto paint = [&] {
            ValidateRect(window, nullptr);
            view.Paint(dc, window, &state, options);
            return GetPixel(dc, Ui::TerminalPadding + 2, Ui::TerminalPadding + 2);
        };
        const auto waitReady = [&] {
            const auto end = Clock::now() + std::chrono::seconds(2);
            while (!GetUpdateRect(window, nullptr, FALSE) && Clock::now() < end) Sleep(1);
            Require(GetUpdateRect(window, nullptr, FALSE) != FALSE, "Raster worker must signal a completed frame");
        };
        feed(1);
        Require(paint() == marker(1), "Initial native frame contains its sequence marker");
        feed(2);
        Require(paint() == marker(1), "First changed frame must use production async path");
        int advances = 0, last = 1;
        auto lastAdvance = elapsed();
        std::cout << "async viewport 640x360 renderer_dpi=" << Ui::Dpi
                  << " grid=" << view.Metrics().columns << 'x' << view.Metrics().rows << '\n';
        for (int n = 3; n <= 40; ++n) {
            waitReady();
            feed(n); // The previous frame has completed, but the model is already newer.
            const auto color = paint();
            Require(color == marker(GetRValue(color)), "Painted sequence marker color is intact");
            const int shown = GetRValue(color);
            Require(shown >= last && shown < n, "Displayed sequence cannot regress or be rendered synchronously");
            const auto now = elapsed();
            std::cout << "current=" << n << " shown=" << shown << " elapsed_us=" << now;
            if (shown > last) {
                std::cout << " feed_to_gdi_us=" << now - inputTimes[shown]
                          << " advance_gap_us=" << now - lastAdvance;
                ++advances;
                lastAdvance = now;
            }
            std::cout << '\n';
            last = shown;
        }
        waitReady();
        Require(paint() == marker(40), "Final raster must reach the exact final model without further input");
        const auto final = elapsed();
        std::cout << "final=40 advances_during_feed=" << advances << " final_gap_us=" << final - lastAdvance
                  << " feed_to_gdi_us=" << final - inputTimes[40] << '\n';
        Require(advances == 38, "Every completed compatible frame must advance under deterministic model lead");
        const auto queueThen = [&](int pending, auto change, COLORREF expected, const char* message) {
            feed(pending);
            Require(paint() != marker(pending), "Transition fixture must have asynchronous pixels pending");
            waitReady();
            change();
            Require(paint() == expected, message);
        };
        const auto blank = UiTheme(false).field;
        queueThen(41, [&] { state.terminal.Clear(); }, blank, "Clear must not display pre-clear pixels");
        queueThen(42, [&] { state.terminal.Feed(L"\x1b[?1049h", L""); }, blank,
                  "Entering alternate screen must not display primary pixels");
        queueThen(43, [&] { state.terminal.Feed(L"\x1b[?1049l", L""); }, marker(42),
                  "Leaving alternate screen must not display alternate pixels");
        queueThen(44, [&] { state.terminal.Feed(L"\x1b[?1049h\x1b[?1049l", L""); feed(45); }, marker(45),
                  "Both screen transitions within one feed still invalidate old pixels");
        queueThen(46, [&] { view.Select(0, 0, false); view.Select(0, 1, true); }, UiTheme(false).accentSoft,
                  "Selection must be reflected on the first paint");
        view.ClearSelection();
        Require(paint() == marker(46), "Selection removal restores current pixels");
        queueThen(47, [&] {
            auto matches = std::make_shared<const std::vector<TerminalSearchMatch>>(
                std::initializer_list<TerminalSearchMatch>{{0, 0, 0, 1}});
            view.SetSearchHighlights(&state, std::move(matches), 0, 1);
        }, RGB(255, 212, 59), "Search matches must be reflected on the first paint");
        view.ClearSearchHighlights();
        Require(paint() == marker(47), "Closing search restores current pixels");
        queueThen(48, [&] { ++view.Metrics().cellWidth; }, marker(48),
                  "Grid geometry change must not reuse stale pixels");
        TerminalViewport::State other;
        other.terminal.Resize(view.Metrics().columns, view.Metrics().rows);
        feed(49);
        Require(paint() == marker(48), "Session switch fixture has a pending frame");
        waitReady();
        ValidateRect(window, nullptr);
        view.Paint(dc, window, &other, options);
        Require(GetPixel(dc, Ui::TerminalPadding + 2, Ui::TerminalPadding + 2) == blank,
                "Session switch must not present another session's pending pixels");
        feed(50);
        Require(paint() == marker(50), "Switching back must not present old work");
        queueThen(51, [&] { view.InvalidateRenderFrames(); feed(52); }, marker(52),
                  "Explicit view lifecycle boundary discards completed pixels even for the same state");

        // Leave search highlighting enabled while several pending revisions compete for a single raster slot.
        view.SetSearchHighlights(&state, std::make_shared<const std::vector<TerminalSearchMatch>>(
            std::initializer_list<TerminalSearchMatch>{{0, 1, 0, 2}}), 0, 2);
        Require(paint() == marker(52), "Search-enabled warm frame has its sequence marker");
        last = 52;
        for (int n = 53; n <= 252; ++n) {
            feed(n);
            const auto color = paint();
            const int shown = GetRValue(color);
            Require(color == marker(shown) && shown >= last && shown <= n,
                    "Coalesced frames under search must remain monotonic and belong to the current view");
            last = shown;
        }
        const auto drainEnd = Clock::now() + std::chrono::seconds(2);
        while (last < 252 && Clock::now() < drainEnd) {
            waitReady();
            const auto color = paint();
            const int shown = GetRValue(color);
            Require(color == marker(shown) && shown >= last && shown <= 252,
                    "Draining coalesced frames must not roll back pixels");
            last = shown;
        }
        Require(last == 252 && GetPixel(dc, Ui::TerminalPadding + view.Metrics().cellWidth + 2,
                                        Ui::TerminalPadding + 2) == RGB(255, 212, 59),
                "Final coalesced frame must contain both the exact sequence and the search highlight");
        std::cout << "search_burst_updates=200 final=252 feed_to_gdi_us=" << elapsed() - inputTimes[252] << '\n';
        std::cout << "[PASS] Production asynchronous terminal paint progresses and converges\n";
    }

    static void RunTerminalRegisterUi(HWND parent) {
        HWND terminal = CreateWindowExW(0, L"STATIC", L"Terminal register fixture", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            0, 0, Ui::Scale(480), Ui::Scale(320), parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(terminal != nullptr, "Create the native terminal test surface");
        ShowWindow(parent, SW_SHOW);
        SetFocus(terminal);
        Require(GetFocus() == terminal, "Focus the native terminal test surface");
        TerminalViewport viewport;
        TerminalViewport::State state;
        TerminalViewport::Options options;
        options.font = options.smallFont = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        viewport.Measure(terminal, options.font, false);
        state.terminal.Resize(viewport.Metrics().columns, viewport.Metrics().rows);
        state.terminal.Feed(L"80000005", L"");
        const auto point = [&](int column, int row) {
            return MAKELPARAM(Ui::TerminalPadding + column * viewport.Metrics().cellWidth + 1,
                             Ui::TerminalPadding + row * viewport.Metrics().lineHeight + 1);
        };
        const auto select = [&](int first, int last, int row) {
            viewport.Pointer(terminal, WM_LBUTTONDOWN, point(first, row), &state, options);
            Require(viewport.Pointer(terminal, WM_LBUTTONUP, point(last, row), &state, options) ==
                    TerminalViewport::PointerResult::CopySelection, "Complete a real viewport selection");
            viewport.ShowRegisterPreview(terminal, viewport.SelectionText(state, false));
        };
        PaintBuffer capture;
        const auto render = [&] {
            RECT rect{};
            GetClientRect(terminal, &rect);
            const auto screen = GetDC(terminal);
            const auto dc = capture.Get(screen, rect.right, rect.bottom, Ui::Dpi);
            ReleaseDC(terminal, screen);
            Require(dc != nullptr, "Create a compatible terminal capture");
            viewport.Paint(dc, terminal, &state, options);
            return dc;
        };
        const auto digitPoint = [&](int bit, int groupsPerRow) {
            const int group = (31 - bit) / 8, offset = (31 - bit) % 8;
            const int cell = Ui::Scale(20), gap = Ui::Scale(6), groupPad = Ui::Scale(3);
            const int left = Ui::TerminalPadding + Ui::Scale(10);
            const int top = Ui::TerminalPadding + viewport.Metrics().lineHeight + gap + Ui::Scale(28);
            return POINT{
                left + (group % groupsPerRow) * (8 * cell + 2 * groupPad + gap) + groupPad + offset * cell + 4,
                top + (group / groupsPerRow) * (Ui::Scale(39) + gap) + Ui::Scale(24)};
        };
        const auto digitBackground = [&](HDC dc, int bit, int groupsPerRow) {
            const POINT pt = digitPoint(bit, groupsPerRow);
            return GetPixel(dc, pt.x, pt.y);
        };
        select(7, 0, 0);
        Require(viewport.SelectionText(state, false) == L"80000005" && GetFocus() == terminal,
                "Register inspection keeps the original selected text and terminal focus");
        for (const bool dark : {false, true}) {
            options.dark = dark;
            const auto colors = UiTheme(dark);
            const auto dc = render();
            ui_test::SaveUiEvidence(terminal, dark ? L"terminal-register-dark.png" : L"terminal-register-light.png",
                [&](HDC dc) { viewport.Paint(dc, terminal, &state, options); });
            for (int bit = 0; bit < 32; ++bit) {
                const bool set = bit == 31 || bit == 2 || bit == 0;
                const auto pixel = digitBackground(dc, bit, 2);
                const auto expected = set ? colors.accentSoft : colors.raised;
                if (pixel != expected)
                    std::cerr << "Register bit " << bit << " background " << pixel << ", expected " << expected << '\n';
                Require(pixel == expected,
                        "Two-row preview must highlight the correct bits in both themes");
            }
        }
        viewport.ClearSelection();
        Require(viewport.Pointer(terminal, WM_LBUTTONDBLCLK, point(3, 0), &state, options) ==
                TerminalViewport::PointerResult::CopySelection &&
                viewport.SelectionText(state, false) == L"80000005", "Double-click selects the full hex word");
        viewport.ShowRegisterPreview(terminal, viewport.SelectionText(state, false));
        SetWindowPos(terminal, nullptr, 0, 0, Ui::Scale(220), Ui::Scale(320), SWP_NOZORDER | SWP_NOACTIVATE);
        Require(digitBackground(render(), 0, 1) == UiTheme(true).accentSoft, "Narrow terminals must stack four byte groups");
        ui_test::SaveUiEvidence(terminal, L"terminal-register-narrow.png",
            [&](HDC dc) { viewport.Paint(dc, terminal, &state, options); });
        const POINT bit0 = digitPoint(0, 1);
        const LPARAM bit0Param = MAKELPARAM(bit0.x, bit0.y);
        Require(viewport.Pointer(terminal, WM_LBUTTONDOWN, bit0Param, &state, options) ==
                TerminalViewport::PointerResult::Handled &&
                viewport.Pointer(terminal, WM_LBUTTONUP, bit0Param, &state, options) ==
                TerminalViewport::PointerResult::Handled,
                "Clicking a register bit must keep the card open");
        Require(digitBackground(render(), 0, 1) == UiTheme(true).raised,
                "First click on a set register bit must toggle it off");
        Require(viewport.Pointer(terminal, WM_LBUTTONDBLCLK, bit0Param, &state, options) ==
                TerminalViewport::PointerResult::Handled &&
                viewport.Pointer(terminal, WM_LBUTTONUP, bit0Param, &state, options) ==
                TerminalViewport::PointerResult::Handled,
                "Double-clicking inside the register card must not select underlying text or dismiss the card");
        Require(digitBackground(render(), 0, 1) == UiTheme(true).accentSoft,
                "Rapid second click (WM_LBUTTONDBLCLK) on a register bit must toggle it back on");
        state.terminal.Feed(L"\r\nordinary", L"");
        select(0, 7, 1);
        Require(digitBackground(render(), 0, 1) == UiTheme(true).field, "Ordinary text must dismiss register inspection");
        select(0, 7, 0);
        state.terminal.Feed(L"\x1b[Hchanged", L"");
        Require(digitBackground(render(), 0, 1) == UiTheme(true).field, "Replaced selection must clear stale register bits");
        DestroyWindow(terminal);
        std::cout << "[PASS] Terminal register selection, all 32 bit states, two themes, narrow layout and dismissal\n";
    }

    static inline unsigned hostIdentityUpdates = 0;
    static LRESULT CALLBACK ObserveHostIdentity(int code, WPARAM w, LPARAM l) {
        if (code >= 0) {
            const auto& message = *reinterpret_cast<const CWPSTRUCT*>(l);
            if (message.message == WM_SETTEXT && GetDlgCtrlID(message.hwnd) == IDC_HOST_IDENTITY &&
                message.lParam && *reinterpret_cast<const wchar_t*>(message.lParam))
                ++hostIdentityUpdates;
        }
        return CallNextHookEx(nullptr, code, w, l);
    }
    static LRESULT CALLBACK FixtureParent(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
        if(m==WM_DRAWITEM || m==WM_MEASUREITEM || m==WM_PAINT || m==WM_TIMER ||
           (m>=WM_APP && m<=WM_APP+100) || (m>=WM_CTLCOLORMSGBOX && m<=WM_CTLCOLORSTATIC))
            return reinterpret_cast<MainWindow*>(data)->HandleMessage(m,w,l);
        return DefSubclassProc(h,m,w,l);
    }
    static HWND PowerControl(HWND pane, int id) {
        struct Search { int id; HWND found; } search{id,nullptr};
        EnumChildWindows(pane, [](HWND child,LPARAM param)->BOOL {
            auto &s=*reinterpret_cast<Search*>(param);
            if(GetDlgCtrlID(child)==s.id) { s.found=child; return FALSE; } return TRUE;
        },reinterpret_cast<LPARAM>(&search));
        return search.found;
    }
    static void RunPowerKeywordUi(HWND parent) {
        MainWindow main;
        main.window_ = parent;
        main.instance_ = GetModuleHandleW(nullptr);
        Require(SetWindowSubclass(parent, FixtureParent, 9207, reinterpret_cast<DWORD_PTR>(&main)) != FALSE,
                "Install keyword test window procedure");
        SetWindowPos(parent, nullptr, 0, 0, 1280, 960, SWP_NOZORDER | SWP_NOACTIVATE);
        main.CreateControls();
        main.ShowPowerPage();
        ShowWindow(parent, SW_SHOWNOACTIVATE);
        const auto pane = main.powerPane_.Handle();
        Require(PowerControl(pane, 115) == nullptr, "Standalone keyword subtab must be removed from automation");
        SendMessageW(pane, WM_COMMAND, MAKEWPARAM(91, BN_CLICKED), 0);
        const HWND enableCheck = PowerControl(pane, 141);
        Require(enableCheck && IsWindowVisible(enableCheck), "Automation cycle mode should expose keyword enable option");
        SendMessageW(enableCheck, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(pane, WM_COMMAND, MAKEWPARAM(141, BN_CLICKED), 0);
        const HWND list = PowerControl(pane, 139);
        Require(list && IsWindowVisible(list) && Header_GetItemCount(ListView_GetHeader(list)) == 5,
                "Keyword statistics should show five native columns in automation options");

        // Verify Power right panel ("实时终端") and AI drag overlay match expected backdrops in Light mode.
        main.darkMode_ = false;
        main.ApplyTheme();
        main.LayoutControls(1280, 960);
        {
            RECT targetRect{}, client{};
            GetClientRect(parent, &client);
            GetWindowRect(main.powerMonitorTarget_, &targetRect);
            MapWindowPoints(nullptr, parent, reinterpret_cast<LPPOINT>(&targetRect), 2);
            HDC screen = GetDC(nullptr);
            HDC memDc = CreateCompatibleDC(screen);
            HBITMAP bmp = CreateCompatibleBitmap(screen, client.right, client.bottom);
            HGDIOBJ old = SelectObject(memDc, bmp);
            main.PaintWindow(memDc);
            const COLORREF rightCardBg = GetPixel(memDc, targetRect.left + 8, targetRect.bottom + 16);
            const auto headerBrush = reinterpret_cast<HBRUSH>(main.HandleMessage(
                WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(memDc), reinterpret_cast<LPARAM>(main.aiTerminalHeader_)));
            const COLORREF labelBg = GetBkColor(memDc);
            SelectObject(memDc, old);
            DeleteObject(bmp);
            DeleteDC(memDc);
            ReleaseDC(nullptr, screen);
            Require(headerBrush != nullptr && rightCardBg == UiTheme(false).field &&
                        labelBg == UiTheme(false).field &&
                        UiControlBackdrop(main.powerMonitorTarget_, 0) == UiTheme(false).field,
                    "Power live terminal right panel and label backdrop must both use field surface in Light mode");
        }
        {
            main.ShowAiPage(false);
            main.LayoutControls(1280, 960);
            main.rightPanelDragging_ = true;
            main.BeginFrozenSplitterDrag(false);
            const int origRatio = main.aiMonitorRatio_;
            main.aiMonitorRatio_ = std::min(750, origRatio + 180);
            RECT client{};
            GetClientRect(parent, &client);
            const int overlayHeight = std::max(1, static_cast<int>(client.bottom) - main.dragSnapshotTop_);
            HDC screen = GetDC(nullptr);
            HDC memDc = CreateCompatibleDC(screen);
            HBITMAP bmp = CreateCompatibleBitmap(screen, client.right, overlayHeight);
            HGDIOBJ old = SelectObject(memDc, bmp);
            main.PaintFrozenDragOverlay(memDc);
            const int sampleX = std::max(8, main.dragOrigRightLeft_ - 30);
            const int sampleY = std::max(8, overlayHeight / 2);
            const COLORREF dragFill = GetPixel(memDc, sampleX, sampleY);
            SelectObject(memDc, old);
            DeleteObject(bmp);
            DeleteDC(memDc);
            ReleaseDC(nullptr, screen);
            main.EndFrozenSplitterDrag();
            main.rightPanelDragging_ = false;
            main.aiMonitorRatio_ = origRatio;
            main.ShowPowerPage();
            main.LayoutControls(1280, 960);
            Require(dragFill == UiTheme(false).window && dragFill != RGB(255, 255, 255),
                    "AI right-sidebar frozen drag overlay must use Light window backdrop rather than pure white");
        }

        struct ModalStep {
            int stage = 0;
            bool dark = false;
            ULONGLONG deadline = 0;
            std::exception_ptr error;
        } step;
        static thread_local ModalStep *modal = nullptr;
        modal = &step;
        const auto timer = SetTimer(nullptr, 0, 30, [](HWND, UINT, UINT_PTR, DWORD) {
            struct Windows { HWND config, rule, cmd; } dialogs{};
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM state) -> BOOL {
                auto &result = *reinterpret_cast<Windows *>(state);
                wchar_t cls[16]{};
                GetClassNameW(window, cls, static_cast<int>(std::size(cls)));
                if (wcscmp(cls, L"#32770") != 0) return TRUE;
                if (GetDlgItem(window, 301)) result.config = window;
                if (GetDlgItem(window, 310)) result.rule = window;
                if (GetDlgItem(window, 320)) result.cmd = window;
                return TRUE;
            }, reinterpret_cast<LPARAM>(&dialogs));
            const auto config = dialogs.config, rule = dialogs.rule, cmd = dialogs.cmd;
            auto capture = [](HWND window, const wchar_t *name) {
                ui_test::SaveUiEvidence(window, name, [&](HDC dc) {
                    PrintWindow(window, dc, PW_CLIENTONLY);
                });
            };
            try {
                Require(GetTickCount64() < modal->deadline, "Keyword modal sequence timed out");
                if (modal->stage == 0 && config) {
                    Require(Header_GetItemCount(ListView_GetHeader(GetDlgItem(config, 302))) == 7,
                            "Keyword configuration should show seven native columns");
                    capture(config, modal->dark ? L"keyword-config-dark.png" : L"keyword-config-light.png");
                    modal->stage = 1;
                    PostMessageW(config, WM_COMMAND, MAKEWPARAM(303, BN_CLICKED), 0);
                } else if (modal->stage == 1 && rule) {
                    Require(GetDlgItem(rule, 316) != nullptr, "Rule editor should show detection markers");
                    SetDlgItemTextW(rule, 310, L"DUPLEX FULL");
                    SendMessageW(GetDlgItem(rule, 311), CB_SETCURSEL, 1, 0);
                    SetDlgItemTextW(rule, 312, L"500");
                    capture(rule, modal->dark ? L"keyword-rule-dark.png" : L"keyword-rule-light.png");
                    modal->stage = 2;
                    PostMessageW(rule, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                } else if (modal->stage == 2 && config && !rule && !cmd) {
                    Require(ListView_GetItemCount(GetDlgItem(config, 302)) >= 1,
                            "Confirm adds the rule to the configuration draft");
                    modal->stage = 3;
                    PostMessageW(config, WM_COMMAND, MAKEWPARAM(304, BN_CLICKED), 0);
                } else if (modal->stage == 3 && cmd) {
                    SetDlgItemTextW(cmd, 320, L"run selftest");
                    SetDlgItemTextW(cmd, 322, L"500");
                    SetDlgItemTextW(cmd, 323, L"1000");
                    capture(cmd, modal->dark ? L"keyword-cmd-dark.png" : L"keyword-cmd-light.png");
                    modal->stage = 4;
                    PostMessageW(cmd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
                } else if (modal->stage == 4 && config && !cmd) {
                    Require(ListView_GetItemCount(GetDlgItem(config, 302)) >= 2,
                            "Adding child command should render parent keyword and child command row");
                    modal->stage = 5;
                    PostMessageW(config, WM_CLOSE, 0, 0);
                }
            } catch (...) {
                modal->error = std::current_exception();
                if (cmd) PostMessageW(cmd, WM_CLOSE, 0, 0);
                if (rule) PostMessageW(rule, WM_CLOSE, 0, 0);
                if (config) PostMessageW(config, WM_CLOSE, 0, 0);
            }
        });
        Require(timer != 0, "Create keyword UI fixture timer");
        for (const bool dark : {false, true}) {
            step.stage = 0;
            step.dark = dark;
            step.deadline = GetTickCount64() + 5000;
            main.darkMode_ = dark;
            main.ApplyTheme();
            ui_test::SaveUiEvidence(parent, dark ? L"keyword-power-dark.png" : L"keyword-power-light.png");
            SendMessageW(pane, WM_COMMAND, MAKEWPARAM(138, BN_CLICKED), 0);
            if (step.error) break;
            if (step.stage != 5) break;
        }
        KillTimer(nullptr, timer);
        modal = nullptr;
        if (step.error) std::rethrow_exception(step.error);
        Require(step.stage == 5 && step.dark, "Native keyword configuration, rule, and child command dialogs must open and close");
        RemoveWindowSubclass(parent, FixtureParent, 9207);
        std::cout << "[PASS] Integrated power automation keyword UI, 7-action rules, and child commands in light and dark themes\n";
    }
    static void Run(HWND parent) {
        MainWindow main;
        main.measurePaint_ = true;
        struct WindowLifetime {
            HWND handle;
            ~WindowLifetime() {
                if (IsWindow(handle))
                    DestroyWindow(handle);
            }
        } windowLifetime{parent};
        main.window_ = parent;
        main.receiveWindow_.store(parent, std::memory_order_release);
        main.instance_ = GetModuleHandleW(nullptr);
        HDC screenDc = GetDC(nullptr);
        const int screenDpi = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSX) : 96;
        if (screenDc) ReleaseDC(nullptr, screenDc);
        RECT size{0, 0, std::max(1400, MulDiv(1000, screenDpi, 96)), std::max(850, MulDiv(650, screenDpi, 96))};
        AdjustWindowRectEx(&size, WS_OVERLAPPEDWINDOW, FALSE, 0);
        SetWindowPos(parent, nullptr, 0, 0, size.right - size.left, size.bottom - size.top, SWP_NOZORDER);
        RECT viewport{};
        SetWindowSubclass(parent,FixtureParent,9207,reinterpret_cast<DWORD_PTR>(&main));
        main.CreateControls();
        main.RefreshPowerTargets();
        Require(SendMessageW(main.powerMonitorTarget_,CB_GETCOUNT,0,0)==1 &&
            SendMessageW(main.powerMonitorTarget_,CB_GETCURSEL,0,0)==0,
            "Power terminal selector must show its placeholder before any session is connected");
        SendMessageW(main.commandList_,LB_SETITEMHEIGHT,0,66);
        GetClientRect(parent, &viewport);
        LONG previousNavigationRight = 0;
        for (HWND button : main.toolbarButtons_) {
            RECT bounds{};
            GetWindowRect(button, &bounds);
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&bounds), 2);
            Require(bounds.left > previousNavigationRight && bounds.top > 0 &&
                        bounds.right <= viewport.right && bounds.bottom <= viewport.bottom &&
                        bounds.bottom - bounds.top > 24,
                    "Navigation retains overlapping creation bounds before the main window is shown");
            previousNavigationRight = bounds.right;
        }
        ShowWindow(parent, SW_SHOW);
        GetClientRect(parent, &viewport);
        auto rightActionsInside = [&] {
            for (HWND action : {main.themeButton_, main.rightPanelToggleButton_}) {
                RECT bounds{};
                GetWindowRect(action, &bounds);
                MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&bounds), 2);
                Require(bounds.left >= 0 && bounds.right <= viewport.right && bounds.top >= 0 &&
                            bounds.bottom <= viewport.bottom,
                        "Right-edge actions escaped the current client after resize");
            }
        };
        main.windowResizing_ = true;
        main.HandleMessage(WM_SIZE, SIZE_RESTORED, MAKELPARAM(viewport.right + 80, viewport.bottom + 40));
        rightActionsInside();
        // Simulate an earlier layout completing after the native border moved.
        main.LayoutControls(viewport.right + 80, viewport.bottom + 40);
        main.HandleMessage(WM_EXITSIZEMOVE, 0, 0);
        Require(!main.windowResizing_, "Resize completion did not release deferred terminal reflow");
        rightActionsInside();
        Require(!GetDlgItem(parent, 103), "Serial toolbar retained a separate Remote Serial button");
        main.pendingMode_ = 1;
        main.remoteSerialHistory_ = {L"192.0.2.1", L"192.0.2.2", L"192.0.2.3", L"192.0.2.4", L"192.0.2.5"};
        const auto remote = CreateDialogParamW(main.instance_, MAKEINTRESOURCEW(IDD_CONNECTION), parent,
                                               MainWindow::ConnectionDialogProc, reinterpret_cast<LPARAM>(&main));
        Require(remote != nullptr && SendDlgItemMessageW(remote, IDC_SERIAL_LOCATION, CB_GETCURSEL, 0, 0) == 0,
                "Serial connection dialog must default to Local");
        RECT localWindowBounds{}, localOkBounds{}, localCancelBounds{};
        GetWindowRect(remote, &localWindowBounds);
        GetWindowRect(GetDlgItem(remote, IDOK), &localOkBounds);
        GetWindowRect(GetDlgItem(remote, IDCANCEL), &localCancelBounds);
        SendDlgItemMessageW(remote, IDC_SERIAL_LOCATION, CB_SETCURSEL, 1, 0);
        SendMessageW(remote, WM_COMMAND, MAKEWPARAM(IDC_SERIAL_LOCATION, CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(GetDlgItem(remote, IDC_SERIAL_LOCATION)));
        RECT remoteWindowBounds{}, remoteOkBounds{}, remoteCancelBounds{};
        GetWindowRect(remote, &remoteWindowBounds);
        GetWindowRect(GetDlgItem(remote, IDOK), &remoteOkBounds);
        GetWindowRect(GetDlgItem(remote, IDCANCEL), &remoteCancelBounds);
        Require(EqualRect(&localWindowBounds, &remoteWindowBounds) &&
                EqualRect(&localOkBounds, &remoteOkBounds) &&
                EqualRect(&localCancelBounds, &remoteCancelBounds),
                "Serial dialog size, position, and footer buttons must stay fixed when switching Local/Remote");
        Require(main.pendingMode_ == 3 && !GetDlgItem(remote, 9010) &&
                    !(GetWindowLongPtrW(GetDlgItem(remote, IDC_PORT), GWL_STYLE) & WS_VISIBLE) &&
                    !(GetWindowLongPtrW(GetDlgItem(remote, IDC_HOST), GWL_STYLE) & WS_VISIBLE) &&
                    MainWindow::ControlText(GetDlgItem(remote, IDC_REMOTE_SERIAL_IP)).empty(),
                "Remote serial must show a blank IP field without a manual service port");
        RECT dialogBounds{};
        GetClientRect(remote, &dialogBounds);
        const auto ipCombo = GetDlgItem(remote, IDC_REMOTE_SERIAL_IP);
        const auto connectAll = GetDlgItem(remote, IDC_REMOTE_SERIAL_CONNECT_ALL);
        COMBOBOXINFO ipParts{sizeof(ipParts)};
        Require((GetWindowLongPtrW(ipCombo, GWL_STYLE) & 3) == CBS_DROPDOWN &&
                    GetComboBoxInfo(ipCombo, &ipParts) && ipParts.hwndItem &&
                    SendMessageW(ipCombo, CB_GETCOUNT, 0, 0) == 5,
                "One editable IP combo contains the five recent addresses");
        Require((GetWindowLongPtrW(connectAll, GWL_STYLE) & WS_VISIBLE) && !IsWindowEnabled(connectAll),
                "Remote-only Connect All button waits for discovery");
        for (int id : {IDC_REMOTE_SERIAL_IP, IDC_REMOTE_SERIAL_CONNECT_ALL, IDC_SERIAL, IDC_DIALOG_ERROR, IDCANCEL, IDOK}) {
            RECT control{};
            GetWindowRect(GetDlgItem(remote, id), &control);
            MapWindowPoints(nullptr, remote, reinterpret_cast<POINT *>(&control), 2);
            Require(control.left >= 0 && control.top >= 0 && control.right <= dialogBounds.right &&
                        control.bottom <= dialogBounds.bottom,
                    "Remote discovery controls escape compact dialog");
        }
        unsigned visibleSelectors = 0;
        for (HWND child = GetWindow(remote, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            wchar_t className[32]{};
            GetClassNameW(child, className, 32);
            if (_wcsicmp(className, L"ComboBox") == 0 && (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE))
                ++visibleSelectors;
        }
        Require(visibleSelectors == 3, "Remote dialog shows location, discovered ports and recent IPs");
        const int compactHeight = MulDiv(28, Ui::Dpi, 96);
        for (int id : {IDC_SERIAL_LOCATION, IDC_SERIAL, IDC_REMOTE_SERIAL_IP}) {
            RECT field{};
            GetWindowRect(GetDlgItem(remote, id), &field);
            Require(field.bottom - field.top == compactHeight, "Remote dropdown must retain the scaled 28 px field height");
        }
        RECT hostField{}, remotePort{};
        GetWindowRect(ipCombo, &hostField);
        GetWindowRect(GetDlgItem(remote, IDC_SERIAL), &remotePort);
        RECT remoteLocation{};
        GetWindowRect(GetDlgItem(remote, IDC_SERIAL_LOCATION), &remoteLocation);
        Require(remoteLocation.top == hostField.top && remoteLocation.right < hostField.left,
                "Remote connection mode and IP field share the first row");
        Require(hostField.bottom - hostField.top == compactHeight && remotePort.left == remoteLocation.left &&
                    remotePort.right == hostField.right && remotePort.top > hostField.bottom,
                "Remote port spans both columns below the location and IP fields");
        ShowWindow(remote, SW_SHOW);
        for (const bool dark : {false, true}) {
            main.darkMode_ = dark;
            main.ApplyTheme();
            ui_test::SaveUiEvidence(remote, dark ? L"v205-remote-dark.png" : L"v205-remote-light.png");
        }
        main.darkMode_ = false;
        main.ApplyTheme();
        {
            test::Wsa sockets;
            test::Fixture gateway(7000, 7015);
            SendMessageW(ipCombo, CB_SETCURSEL, 0, 0);
            SendMessageW(remote, WM_COMMAND, MAKEWPARAM(IDC_REMOTE_SERIAL_IP, CBN_SELENDOK),
                         reinterpret_cast<LPARAM>(ipCombo));
            Require(MainWindow::ControlText(ipCombo) == L"192.0.2.1" && !IsWindowEnabled(connectAll),
                    "Choosing history fills the editable IP without connecting");
            SendMessageW(ipParts.hwndItem, EM_SETSEL, 0, -1);
            SendMessageW(ipParts.hwndItem, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"127.0.0.1"));
            Require(MainWindow::ControlText(ipCombo) == L"127.0.0.1", "IP can be edited in the history combo");
            auto query = [&] {
                main.DiscoverSharedSerialPorts(remote);
                if (main.discoveryThread_.joinable()) main.discoveryThread_.join();
                MSG notification{};
                while (PeekMessageW(&notification, parent, WM_APP, WM_APP + 100, PM_REMOVE))
                    main.HandleMessage(notification.message, notification.wParam, notification.lParam);
            };
            query();
            Require(IsWindowEnabled(GetDlgItem(remote, IDOK)) && IsWindowEnabled(connectAll) &&
                        !main.pendingRemoteInstance_.empty() && SendDlgItemMessageW(remote, IDC_SERIAL, CB_GETCOUNT, 0, 0) == 2,
                    "Native remote dialog failed to discover the controlled SerialCtl COM3/COM5 service");
            std::wstring error;
            Require(main.ReadConnectionDialog(remote, error) && main.pendingRemoteSerial_ == L"COM3" &&
                        main.pendingPort_ == gateway.server.Port(),
                    "Native remote dialog did not pin the discovered SerialCtl port");
            Require(main.ReadConnectionDialog(remote, error, true) && main.remoteSerialBatch_.size() == 2 &&
                        main.remoteSerialBatch_[0].find(L"COM3") == 0 && main.remoteSerialBatch_[1].find(L"COM5") == 0,
                    "Open All selects only the discovered ports in order");
            const auto pumpUntil = [&](auto ready, const char* message) {
                const auto deadline = GetTickCount64() + 5000;
                while (!ready() && GetTickCount64() < deadline) {
                    MSG msg{};
                    while (PeekMessageW(&msg, parent, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
                    Sleep(5);
                }
                Require(ready(), message);
            };
            main.ConnectNextRemoteSerial();
            pumpUntil([&] { return !main.pendingSession_ && main.remoteSerialBatch_.empty(); },
                      "Remote serial batch did not finish");
            Require(main.sessions_.size() == 2 && main.sessions_[0]->remoteCom == L"COM3" &&
                        main.sessions_[1]->remoteCom == L"COM5" &&
                        main.sessions_[0]->connection->IsConnected() && main.sessions_[1]->connection->IsConnected(),
                    "Open All connects both loopback fixture ports");
            Require(main.remoteSerialHistory_.size() == 5 && main.remoteSerialHistory_.front() == L"127.0.0.1" &&
                        main.remoteSerialHistory_.back() == L"192.0.2.4",
                    "Two successes on the same IP retain one recent entry and evict the oldest IP");
            main.DisconnectAll();
            pumpUntil([&] { return !main.connectionCleanup_.Busy() &&
                std::all_of(main.sessions_.begin(), main.sessions_.end(), [](const auto& session) { return session->disconnected; }); },
                "Remote serial batch cleanup did not finish");
            main.DisconnectAll();
            Require(main.sessions_.empty(), "Remote serial batch fixture left a connection card");
            gateway.server.Stop();
            query();
            Require(!IsWindowEnabled(GetDlgItem(remote, IDOK)) && !IsWindowEnabled(connectAll) && main.pendingRemoteInstance_.empty() &&
                        MainWindow::ControlText(GetDlgItem(remote, IDC_SERIAL)) == L"未发现可连接的串口" &&
                        !main.ReadConnectionDialog(remote, error),
                    "Missing SerialCtl service fabricated a connectable UDP fallback");
        }
        main.discoveryCancel_ = true;
        main.discoveryDialog_ = nullptr;
        DestroyWindow(remote);
        main.pendingMode_ = 1;
        const auto local = CreateDialogParamW(main.instance_, MAKEINTRESOURCEW(IDD_CONNECTION), parent,
                                              MainWindow::ConnectionDialogProc, reinterpret_cast<LPARAM>(&main));
        Require(local != nullptr, "Local serial dialog missing");
        Require(!main.serialPortScan_, "Serial enumeration started before the form was shown");
        Require(!IsWindowEnabled(GetDlgItem(local, IDOK)) &&
                    IsWindowEnabled(GetDlgItem(local, IDCANCEL)),
                "Pending serial lookup must allow Cancel and prevent an invalid connection");
        Require(MainWindow::ControlText(GetDlgItem(local, IDC_BAUD)) == L"115200" &&
                SendDlgItemMessageW(local, IDC_DATABITS, CB_GETCURSEL, 0, 0) == 3 &&
                SendDlgItemMessageW(local, IDC_PARITY, CB_GETCURSEL, 0, 0) == 0 &&
                SendDlgItemMessageW(local, IDC_STOPBITS, CB_GETCURSEL, 0, 0) == 0 &&
                SendDlgItemMessageW(local, IDC_FLOW, CB_GETCURSEL, 0, 0) == 0,
                "Local serial form lost its 115200/8N1/no-flow defaults");
        for (const auto dialog : {local}) {
            RECT bounds{}, selector{}, location{};
            GetClientRect(dialog, &bounds);
            for (const int remoteId : {IDC_REMOTE_SERIAL_IP, IDC_REMOTE_SERIAL_CONNECT_ALL})
                Require(!(GetWindowLongPtrW(GetDlgItem(dialog, remoteId), GWL_STYLE) & WS_VISIBLE),
                        "Local serial mode hides both remote-only controls");
            GetWindowRect(GetDlgItem(dialog, IDC_SERIAL), &selector);
            GetWindowRect(GetDlgItem(dialog, IDC_SERIAL_LOCATION), &location);
            Require(selector.top == location.top && location.right < selector.left &&
                        selector.right - selector.left > location.right - location.left,
                    "Local mode and serial selectors share one row, favoring port display width");
            for (const int id : {IDC_SERIAL_LOCATION, IDC_SERIAL, IDC_BAUD, IDC_DATABITS, IDC_PARITY, IDC_STOPBITS, IDC_FLOW}) {
                RECT field{};
                GetWindowRect(GetDlgItem(dialog, id), &field);
                Require(field.bottom - field.top == compactHeight, "Collapsed serial dropdown must be 28 px scaled to the test DPI");
                MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT *>(&field), 2);
                Require(field.bottom <= bounds.bottom, "Serial field escapes resized dialog");
            }
        }
        for (const bool dark : {false, true}) {
            main.darkMode_ = dark;
            main.ApplyTheme();
            ShowWindow(local, SW_SHOW);
            ui_test::SaveUiEvidence(local, dark ? L"dialog-serial-dark.png" : L"dialog-serial-light.png");
        }
        UpdateWindow(local);
        MSG firstPaintJob{};
        Require(PeekMessageW(&firstPaintJob, local, UiFirstPaintReady, UiFirstPaintReady, PM_REMOVE) != FALSE,
                "Local form did not schedule its scan after the first paint");
        DispatchMessageW(&firstPaintJob);
        Require(main.serialPortScan_ != nullptr, "Visible serial form did not start background enumeration");
        DestroyWindow(local);
        // Each connection form must keep its own usable defaults even when
        // setup work for the other modes is omitted. Never open a connection.
        for (const int mode : {0, 2}) {
            main.pendingMode_ = mode;
            hostIdentityUpdates = 0;
            struct Hook {
                HHOOK handle = SetWindowsHookExW(WH_CALLWNDPROC, ObserveHostIdentity, nullptr, GetCurrentThreadId());
                ~Hook() { if (handle) UnhookWindowsHookEx(handle); }
            } hook;
            Require(hook.handle != nullptr, "Cannot observe connection identity updates");
            const auto network = CreateDialogParamW(main.instance_, MAKEINTRESOURCEW(IDD_CONNECTION), parent,
                MainWindow::ConnectionDialogProc, reinterpret_cast<LPARAM>(&main));
            Require(network != nullptr, "Network connection dialog missing");
            Require(!main.initializingConnectionDialog_, "Connection initialization flag was not released");
            Require(hostIdentityUpdates == (mode == 0 ? 1u : 0u),
                    "Host/port defaults must produce only one final SSH identity refresh");
            Require(MainWindow::ControlText(GetDlgItem(network, IDC_HOST)) == L"127.0.0.1" &&
                    MainWindow::ControlText(GetDlgItem(network, IDC_PORT)) == (mode == 0 ? L"22" : L"23"),
                    "Connection mode lost its default host or port");
            Require(!IsWindowVisible(GetDlgItem(network, IDC_SERIAL)) &&
                    !IsWindowVisible(GetDlgItem(network, IDC_BAUD)),
                    "Network form exposes unrelated serial fields");
            std::wstring error;
            if (mode == 0) {
                // Initialization must suppress partial host/port queries;
                // edits made after initialization must still refresh status.
                main.initializingConnectionDialog_ = true;
                SetDlgItemTextW(network, IDC_HOST, L"serialctl-fixture.invalid");
                SetDlgItemTextW(network, IDC_PORT, L"2222");
                main.initializingConnectionDialog_ = false;
                Require(hostIdentityUpdates == 1, "Partial initialization refreshed host identity");
                SendMessageW(network, WM_COMMAND, MAKEWPARAM(IDC_HOST, EN_CHANGE),
                    reinterpret_cast<LPARAM>(GetDlgItem(network, IDC_HOST)));
                Require(hostIdentityUpdates == 2 &&
                        MainWindow::ControlText(GetDlgItem(network, IDC_HOST_IDENTITY)) == L"连接时核验主机身份",
                        "Live SSH host edits no longer refresh identity status");
                SetDlgItemTextW(network, IDC_PORT, L"0");
                Require(hostIdentityUpdates > 2 &&
                        MainWindow::ControlText(GetDlgItem(network, IDC_HOST_IDENTITY)) == L"连接时核验主机身份",
                        "Invalid live port lost its unverified identity status");
                SetDlgItemTextW(network, IDC_HOST, L"127.0.0.1");
                SetDlgItemTextW(network, IDC_PORT, L"22");
                Require(main.ReadConnectionDialog(network, error) && main.pendingUsername_.empty(),
                        "SSH accepts an empty username for interactive login");
                SetDlgItemTextW(network, IDC_USER, L"fixture");
                SetDlgItemTextW(network, IDC_PASSWORD, L"fixture-password");
                const auto host=L"serialctl-history-ui-"+std::to_wstring(GetCurrentProcessId())+L".invalid";
                const auto target=SshCredentialTarget(host,2222,L"fixture");
                struct CleanupCredential {
                    std::wstring target;
                    ~CleanupCredential(){DWORD ignored=0;ForgetSshCredential(target,ignored);}
                } credentialCleanup{target};
                DWORD credentialError=0;
                Require(SaveSshCredential(target,L"fixture",L"controlled-history-password",credentialError),
                        "Cannot seed isolated history credential");
                const auto savedHistory=main.sshHistory_;
                struct RestoreHistory {Json& value;Json old;~RestoreHistory(){value=std::move(old);}} restoreHistory{main.sshHistory_,savedHistory};
                main.sshHistory_=Json::array({{{"host",WideToMultiByte(host,CP_UTF8)},{"port",2222},{"username","fixture"},{"lastSuccess",1}}});
                for(int changed:{IDC_PORT,IDC_HOST,IDC_USER}) {
                    SendMessageW(network,WM_APP+210,0,0); // Production deferred history-selection handler.
                    Require(MainWindow::ControlText(GetDlgItem(network,IDC_PASSWORD))==L"controlled-history-password"&&
                            IsDlgButtonChecked(network,IDC_SSH_SAVE)==BST_CHECKED && !GetDlgItem(network,1031),
                            "SSH history did not refill actual Windows credential");
                    Require((GetWindowLongPtrW(GetDlgItem(network,IDC_PASSWORD),GWL_STYLE)&ES_PASSWORD)!=0,
                            "SSH history password must remain masked");
                    SetDlgItemTextW(network,changed,changed==IDC_PORT?L"2223":changed==IDC_HOST?L"other.invalid":L"other-user");
                    Require(MainWindow::ControlText(GetDlgItem(network,IDC_PASSWORD)).empty(),
                            "SSH password was carried across a different host/port/user");
                }
                main.loadedSshCredentialTarget_.clear();
                CheckDlgButton(network,IDC_SSH_SAVE,BST_UNCHECKED);
                SetDlgItemTextW(network,IDC_HOST,L"127.0.0.1");
                SetDlgItemTextW(network,IDC_PORT,L"22");
                SetDlgItemTextW(network,IDC_USER,L"fixture");
                SetDlgItemTextW(network,IDC_PASSWORD,L"fixture-password");
            }
            Require(main.ReadConnectionDialog(network, error) && main.pendingPort_ == (mode == 0 ? 22 : 23),
                    "Network form cannot read its initialized settings");
            for (const bool dark : {false, true}) {
                main.darkMode_ = dark;
                main.ApplyTheme();
                ShowWindow(network, SW_SHOW);
                ui_test::SaveUiEvidence(network, mode == 0 ?
                    (dark ? L"dialog-ssh-dark.png" : L"dialog-ssh-light.png") :
                    (dark ? L"dialog-telnet-dark.png" : L"dialog-telnet-light.png"));
            }
            DestroyWindow(network);
        }
        main.darkMode_ = false;
        main.ApplyTheme();
        // Exercise actual production owner painters, preserving row/page selection separately from a held press.
        auto render = [&](HWND button, UINT state, bool power) {
            RECT rect{};
            GetClientRect(button, &rect);
            HDC screen = GetDC(button), dc = CreateCompatibleDC(screen);
            const int dpi = GetDeviceCaps(screen, LOGPIXELSX);
            // Paint a known-size selector so the palette sample stays clear of
            // centered text at different system DPIs. Layout is checked separately.
            if (power) rect = {0, 0, MulDiv(128, dpi, 96), MulDiv(32, dpi, 96)};
            HBITMAP bitmap = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
            auto old = SelectObject(dc, bitmap);
            DRAWITEMSTRUCT item{};
            item.CtlType = ODT_BUTTON;
            item.CtlID = GetDlgCtrlID(button);
            item.hwndItem = button;
            item.hDC = dc;
            item.rcItem = rect;
            item.itemState = state;
            if (power)
                SendMessageW(main.powerPane_.Handle(), WM_DRAWITEM, item.CtlID, reinterpret_cast<LPARAM>(&item));
            else
                main.DrawOwnerItem(item);
            const auto pixel = GetPixel(dc, power ? MulDiv(8, dpi, 96) : 8, rect.bottom / 2);
            SelectObject(dc, old);
            DeleteObject(bitmap);
            DeleteDC(dc);
            ReleaseDC(button, screen);
            return pixel;
        };
        for (const bool dark : {false, true}) {
            main.darkMode_ = dark;
            main.ApplyTheme();
            main.aiVisible_ = main.powerVisible_ = true;
            for (const auto button : main.toolbarButtons_) {
                const auto normal = render(button, 0, false);
                Require(normal != RGB(31, 79, 216), "Current navigation page latched accent fill");
                Require(render(button, ODS_SELECTED, false) == RGB(31, 79, 216),
                        "Navigation press must be solid deep blue");
                Require(render(button, ODS_FOCUS | ODS_NOFOCUSRECT, false) == normal,
                        "Mouse focus must restore neutral navigation");
            }
            for (int id : {90, 91, 110, 190}) {
                HWND button = PowerControl(main.powerPane_.Handle(), id);
                const auto normal = render(button, 0, true);
                Require(normal != RGB(31, 79, 216), "Power selector latched accent fill");
                const auto down = render(button, ODS_SELECTED, true);
                Require(down == RGB(31, 79, 216), "Power selector press differs from toolbar");
                Require(render(button, ODS_FOCUS | ODS_NOFOCUSRECT, true) == normal,
                        "Power selector mouse focus retained press color");
            }
        }
        const auto commandDraft = main.macro_.Items();
        Require(main.notebook_.Editor() && main.notebook_.DoubleClick(), "Native notebook must offer default body double-click execution");
        main.aiVisible_ = main.powerVisible_ = false;
        main.darkMode_ = false;
        main.ApplyTheme();
        main.pendingMode_ = 0;
        main.rightPanelWidth_ = 320;
        main.rightPanelCollapsed_ = false;
        RECT leftViewport{};GetClientRect(parent,&leftViewport);main.LayoutControls(leftViewport.right,leftViewport.bottom);
        RECT leftBefore{},toggleBefore{},leftAfter{},toggleAfter{};
        GetWindowRect(main.terminal_,&leftBefore);GetWindowRect(main.connectionHeader_,&toggleBefore);
        main.SetLeftPanelCollapsed(true);
        const auto leftDeadline=GetTickCount64()+1000;
        while(main.leftPanelAnimating_ && GetTickCount64()<leftDeadline) {
            MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);} Sleep(1);
        }
        GetWindowRect(main.terminal_,&leftAfter);GetWindowRect(main.connectionHeader_,&toggleAfter);
        Require(!main.leftPanelAnimating_ && !IsWindowVisible(main.connectionList_) && leftAfter.left<leftBefore.left && EqualRect(&toggleBefore,&toggleAfter),
                "Left rail did not free terminal space or moved its toggle during collapse");
        ui_test::SaveUiEvidence(parent,L"v215-left-rail-light.png");
        main.darkMode_=true;main.ApplyTheme();ui_test::SaveUiEvidence(parent,L"v215-left-rail-dark.png");
        main.darkMode_=false;main.ApplyTheme();
        main.SetLeftPanelCollapsed(false);
        const auto restoreDeadline=GetTickCount64()+1000;
        while(main.leftPanelAnimating_ && GetTickCount64()<restoreDeadline) {
            MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);} Sleep(1);
        }
        Require(IsWindowVisible(main.connectionList_),"Left rail did not restore the connection list");

        std::vector<std::shared_ptr<Transport>> transports;
        for (int mode = 0; mode <= 4; ++mode) {
            auto session = std::make_unique<MainWindow::SessionState>();
            session->id = mode + 1;
            session->mode = mode;
            session->name = L"offline fixture " + std::to_wstring(mode);
            session->lineEndingIndex = mode == 0 ? 1 : 0;
            auto transport = std::make_shared<Transport>();
            if (mode == 4) transport->input = 936;
            session->connection = transport;
            if (mode == 1 || mode == 4)
                main.sessionService_.Register({{"id", "session-" + std::to_string(mode + 1)},
                    {"kind", mode == 4 ? "cmd" : "serial"}}, transport);
            transports.push_back(transport);
            main.sessions_.push_back(std::move(session));
        }
        main.sessions_[3]->udpRaw = true;
        main.sessions_[3]->udpReceived = true;
        const auto udpMetadata = main.AiDeviceRequest("sessions", Json::object());
        Require(udpMetadata[3]["dataReceived"] == true && udpMetadata[3]["peerVerified"] == false,
                "Raw UDP data was mistaken for verified device identity");
        main.sessions_[3]->udpRaw = false;
        const auto sessions = main.AiDeviceRequest("sessions", Json::object());
        Require(sessions.size() == 5, "AI target list omitted an open terminal type");
        // Deliver background parser completions and native paint through the same message loop.
        unsigned dispatched = 0, paints = 0;
        const auto messageOpportunity = [&] {
            MSG next{};
            if (PeekMessageW(&next, nullptr, 0, 0, PM_REMOVE)) {
                ++dispatched;
                if (next.message == WM_PAINT) ++paints;
                TranslateMessage(&next);
                DispatchMessageW(&next);
            } else {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
            }
        };
        const auto pumpUntil = [&](const auto& ready, DWORD timeout) {
            const auto deadline = GetTickCount64() + timeout;
            while (!ready() && GetTickCount64() < deadline) messageOpportunity();
            return ready();
        };
        const auto appendAndWait = [&](MainWindow::SessionState& session, const std::string& output) {
            const auto cursor = session.aiCursor;
            main.AppendData(session.id, Bytes(output.begin(), output.end()), CP_UTF8, 0);
            Require(pumpUntil([&] { return session.aiCursor > cursor; }, 1000),
                    "Terminal parser completion did not reach AI observation");
        };
        for (int mode = 0; mode <= 4; ++mode) {
            const auto id = "session-" + std::to_string(mode + 1);
            Require(sessions[mode]["kind"] == ai::TerminalKind(mode), "Wrong terminal kind");
            const std::string output = "ACTUAL_OUTPUT_" + std::to_string(mode) + "\n";
            appendAndWait(*main.sessions_[mode], output);
            const auto read = main.AiDeviceRequest("read", {{"sessionId", id}, {"lines", 1}});
            Require(read.at("text") == output && read.at("cursor") == 1, "Actual terminal receive was not retained for AI");
            Require(read.at("kind") == ai::TerminalKind(mode), "Read lost terminal kind");
            const std::string command = mode == 4 ? u8"echo 中文" : "echo evidence";
            const auto result = main.AiDeviceRequest("command", {{"sessionId", id}, {"command", command}});
            Require(!result.contains("error") && result["execution"] == "unknown", "Terminal submission incorrectly failed or claimed execution");
            const std::wstring ending = mode == 4 ? L"\r\n" : L"\r";
            auto expected = WideToMultiByte((mode == 4 ? L"echo 中文" : L"echo evidence") + ending, transports[mode]->input);
            Require(transports[mode]->sent == Bytes(expected.begin(), expected.end()), "AI wrote wrong target, encoding or line ending");
        }
        {
            const auto sshId="session-1";
            auto &ssh=*main.sessions_[0];
            ssh.terminal.Feed(L"\x1b[?1049h\x1b[?2004h\x1b[>1u\x1b[2;1H真实 TUI 内容",L"");
            auto text=main.AiDeviceRequest("text",{{"sessionId",sshId},{"text","hello"}});
            Require(!text.contains("error") && transports[0]->sent==Bytes({'\x1b','[','2','0','0','~','h','e','l','l','o','\x1b','[','2','0','1','~'}),"TUI text must bracket paste without auto Enter");
            auto enter=main.AiDeviceRequest("key",{{"sessionId",sshId},{"key","Enter"}});
            const std::string enhanced="\x1b[13u";
            Require(!enter.contains("error") && transports[0]->sent==Bytes(enhanced.begin(),enhanced.end()),"AI real Enter must honor negotiated keyboard mode");
            const auto screen=main.AiDeviceRequest("screen",{{"sessionId",sshId}});
            Require(screen["alternateScreen"]==true && screen["text"].get<std::string>().find(u8"真实 TUI 内容")!=std::string::npos,"AI must read rendered VT screen, not raw ANSI logs");
            Require(main.AiDeviceRequest("text",{{"sessionId",sshId},{"text",std::string(1,3)}}).contains("error"),"Text path must not accept disguised control keys");
            Require(main.AiDeviceRequest("key",{{"sessionId","session-5"},{"key","Enter"}}).contains("error"),"CMD line submission must retain its separate semantics");
            ssh.terminal.Feed(L"\x1b[?1049l",L"");
        }
        main.SwitchSession(4, MainWindow::SessionFocus::Preserve);
        {
            // A real drag/animation changes child bounds many times. Keep the
            // terminal grid stable until the operation finishes, then reflow.
            for (bool MainWindow::*deferred : {&MainWindow::windowResizing_, &MainWindow::rightPanelDragging_,
                                             &MainWindow::rightPanelAnimating_, &MainWindow::leftPanelAnimating_}) {
                RECT bounds{};
                GetWindowRect(main.terminal_, &bounds);
                const int oldColumns = main.terminalViewport_.Metrics().columns;
                const int oldRows = main.terminalViewport_.Metrics().rows;
                const int modelColumns = main.sessions_[4]->terminal.Columns();
                const int modelRows = main.sessions_[4]->terminal.Rows();
                main.*deferred = true;
                Require(SetWindowPos(main.terminal_, nullptr, 0, 0, bounds.right - bounds.left - 200,
                                     bounds.bottom - bounds.top - 60, SWP_NOMOVE | SWP_NOZORDER) != FALSE,
                        "Cannot resize terminal during deferred-reflow fixture");
                main.UpdateTerminalDimensions();
                Require(main.terminalViewport_.Metrics().columns == oldColumns &&
                            main.terminalViewport_.Metrics().rows == oldRows &&
                            main.sessions_[4]->terminal.Columns() == modelColumns &&
                            main.sessions_[4]->terminal.Rows() == modelRows,
                        "Terminal reflow must wait until drag, animation or resize completes");
                main.*deferred = false;
                main.UpdateTerminalDimensions();
                Require(main.terminalViewport_.Metrics().columns != oldColumns &&
                            main.sessions_[4]->terminal.Columns() == main.terminalViewport_.Metrics().columns,
                        "Terminal dimensions must be committed after deferred reflow");
                main.LayoutControls(viewport.right, viewport.bottom);
            }
        }
        {
            const auto originalText=main.notebook_.Text();
            main.notebook_.SetText(L"# 调试\r\necho first\r\necho second\r\n");
            const auto rows=CommandLines(main.notebook_.Text());
            Require(rows.size()==4 && main.notebook_.Text().find(L"echo first")!=std::wstring::npos,"RichEdit text and UTF16 line offsets must be readable");
            main.notebook_.Selection(static_cast<LONG>(rows[1].start+4),static_cast<LONG>(rows[2].start+4));
            Require(main.notebook_.SelectedCommands()==std::vector<std::wstring>{L"echo first",L"echo second"},"Native partial selection must extract complete commands");
            const auto writes=transports[4]->writes;
            main.notebook_.SetInterval(5000);
            main.RunNotebook(main.notebook_.SelectedCommands());
            Require(main.macro_.Running()&&transports[4]->writes==writes+1,"Notebook submits the first selected command immediately");
            main.notebook_.action(1);
            Require(!main.macro_.Running()&&transports[4]->writes==writes+1,"Same single Run action becomes Stop without sending the remaining command");
            Require(main.statusText_.find(L"已停止后续提交")!=std::wstring::npos,"Stop reports accepted count without claiming execution finished");
            Require(!main.notebook_.Repeat(),"Repeat is off by default");
            main.notebook_.SetInterval(500);
            main.notebook_.action(5);
            Require(main.macro_.Running()&&main.notebookRepeating_,"Repeat must stay active after first submission");
            main.notebook_.action(1);
            const auto restartWrites=transports[4]->writes;
            main.notebook_.action(5);
            Require(main.macro_.Running()&&transports[4]->writes==restartWrites+1,"Explicit immediate restart is not blocked by stale double-click suppression");
            const auto repeatDeadline=GetTickCount64()+4000;
            while(transports[4]->writes<restartWrites+3&&GetTickCount64()<repeatDeadline) {
                MSG event{};while(PeekMessageW(&event,nullptr,0,0,PM_REMOVE)){if(event.message!=WM_QUIT){TranslateMessage(&event);DispatchMessageW(&event);}}
                Sleep(1);
            }
            Require(main.macro_.Running()&&transports[4]->writes==restartWrites+3,"Actual WM_TIMER crosses the repeat cycle without completing the task");
            Require(transports[4]->sent==Bytes({'e','c','h','o',' ','f','i','r','s','t','\r','\n'}),"Repeat returns to first full command after second command");
            const auto stopPermit=main.commandSendPermit_;
            main.notebook_.action(1);
            Require(!main.macro_.Running()&&stopPermit&&!stopPermit->load(),"Stop invalidates the unwritten queue generation");
            const auto stoppedWrites=transports[4]->writes;
            main.SendNextCommandStep();
            Require(transports[4]->writes==stoppedWrites,"Late timer after stop cannot submit another line");
            std::wstring manyRows;for(int i=0;i<80;++i)manyRows+=L"echo row-"+std::to_wstring(i)+L"\r\n";
            main.notebook_.SetText(manyRows);main.notebook_.SelectLine(63);
            Require(main.notebook_.SelectedCommands()==std::vector<std::wstring>{L"echo row-63"},"Native paragraph offsets must map to the correct complete row after many CRLF lines");
            // Wheel input must move the real RichEdit viewport even though the
            // notebook deliberately draws its own thin scrollbar (no WS_VSCROLL).
            main.notebook_.Selection(0, 0);
            const auto documentBeforeWheel = main.notebook_.Text();
            POINT wheelTop{0, 0};
            SendMessageW(main.notebook_.Editor(), EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&wheelTop));
            const auto firstVisible = SendMessageW(main.notebook_.Editor(), EM_GETFIRSTVISIBLELINE, 0, 0);
            SendMessageW(main.notebook_.Editor(), WM_MOUSEWHEEL,
                         MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
            const auto afterBodyWheel = SendMessageW(main.notebook_.Editor(), EM_GETFIRSTVISIBLELINE, 0, 0);
            Require(afterBodyWheel > firstVisible, "Notebook body mouse wheel must scroll the RichEdit viewport down");
            SendMessageW(main.notebook_.Handle(), WM_MOUSEWHEEL,
                         MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0);
            const auto afterGutterWheel = SendMessageW(main.notebook_.Editor(), EM_GETFIRSTVISIBLELINE, 0, 0);
            Require(afterGutterWheel > afterBodyWheel, "Notebook gutter mouse wheel must scroll the same viewport");
            SendMessageW(main.notebook_.Editor(), WM_MOUSEWHEEL,
                         MAKEWPARAM(0, static_cast<WORD>(WHEEL_DELTA / 2)), 0);
            Require(SendMessageW(main.notebook_.Editor(), EM_GETFIRSTVISIBLELINE, 0, 0) == afterGutterWheel,
                    "Half-notch wheel delta must be accumulated, not discarded or double-scrolled");
            SendMessageW(main.notebook_.Editor(), WM_MOUSEWHEEL,
                         MAKEWPARAM(0, static_cast<WORD>(WHEEL_DELTA / 2)), 0);
            Require(SendMessageW(main.notebook_.Editor(), EM_GETFIRSTVISIBLELINE, 0, 0) < afterGutterWheel,
                    "Two half-notch wheel deltas must scroll back up");
            Require(main.notebook_.Text() == documentBeforeWheel && transports[4]->writes == stoppedWrites,
                    "Scrolling the notebook must not alter the document or submit commands");
            main.notebook_.SetText(std::wstring(300,L'A')+L"\r\necho end");
            Require(SendMessageW(main.notebook_.Editor(),EM_GETLINECOUNT,0,0)==2,"Long notebook commands must not soft-wrap");
            main.notebook_.Selection(200,200);SendMessageW(main.notebook_.Editor(),EM_SCROLLCARET,0,0);
            POINT scroll{};SendMessageW(main.notebook_.Editor(),EM_GETSCROLLPOS,0,reinterpret_cast<LPARAM>(&scroll));
            Require(scroll.x>0,"Long notebook lines must scroll horizontally to reveal the caret");
            main.notebook_.SetText(L"echo ctrl-enter");main.notebook_.Selection(3,3);
            const auto beforeShortcut=main.notebook_.Text();const auto beforeWrites=transports[4]->writes;
            BYTE originalKeys[256]{},keys[256]{};GetKeyboardState(originalKeys);memcpy(keys,originalKeys,sizeof(keys));keys[VK_CONTROL]=0x80;SetKeyboardState(keys);
            SendMessageW(main.notebook_.Editor(),WM_KEYDOWN,VK_RETURN,0);
            SendMessageW(main.notebook_.Editor(),WM_CHAR,L'\n',0);SetKeyboardState(originalKeys);
            Require(transports[4]->writes==beforeWrites+1&&main.notebook_.Text()==beforeShortcut,"Ctrl+Enter sends the whole caret line without inserting a newline");
            main.notebook_.SetText(L"    echo hit-test    \r\n    \r\n# comment\r\necho last-row");
            main.notebook_.SetDoubleClick(true);
            const auto hitWrites=transports[4]->writes;
            const HWND editor = main.notebook_.Editor();
            const auto position = [&](int row, int offset = 0) {
                POINTL point{};
                const auto start = SendMessageW(editor, EM_LINEINDEX, row, 0);
                SendMessageW(editor, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), start + offset);
                return point;
            };
            const auto click = [&](int x, int y) {
                SendMessageW(editor, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(x, y));
            };
            const auto first = position(0, 4);
            const auto last = position(3);
            RECT editorClient{};
            GetClientRect(editor, &editorClient);
            const int right = editorClient.right - 10;
            click(1, first.y + 1);
            click(right, position(1).y + 1);
            click(right, position(2).y + 1);
            click(right, last.y + 60);
            main.notebook_.SetDoubleClick(false);
            click(right, first.y + 1);
            main.notebook_.SetDoubleClick(true);
            Require(transports[4]->writes == hitWrites,
                    "Indent, blank rows, comments, below-text and disabled double clicks never send");
            click(right, first.y + 1);
            Require(transports[4]->writes == hitWrites + 1, "Right-side double click sends the clicked command once");
            click(right, last.y + 1);
            Require(transports[4]->writes == hitWrites + 2, "Right-side double click also sends the final unterminated command");
            main.notebook_.SetText(L"# 调试\r\necho first\r\necho second\r\n");
            const auto restoredRows=CommandLines(main.notebook_.Text());
            main.notebook_.Selection(static_cast<LONG>(restoredRows[1].start+4),static_cast<LONG>(restoredRows[2].start+4));
            main.notebook_.SetInterval(500);
            for(bool dark:{false,true}){
                main.darkMode_=dark;main.ApplyTheme();
                ui_test::SaveUiEvidence(main.notebook_.Handle(),dark?L"notebook-dark.png":L"notebook-light.png");
                Require(IsWindowVisible(main.notebook_.Editor()),"Theme changes keep the native editable document visible");
            }
            main.notebook_.Saved();
            const auto file=std::filesystem::temp_directory_path()/(L"serialctl-notebook-drop-"+std::to_wstring(GetCurrentProcessId())+L".txt");
            {std::ofstream stream(file);stream<<"# imported\necho imported-only\n";}
            const auto name=file.wstring();auto handle=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(DROPFILES)+(name.size()+2)*sizeof(wchar_t));
            auto data=static_cast<DROPFILES*>(GlobalLock(handle));data->pFiles=sizeof(DROPFILES);data->fWide=TRUE;memcpy(reinterpret_cast<char*>(data)+sizeof(DROPFILES),name.c_str(),(name.size()+1)*sizeof(wchar_t));GlobalUnlock(handle);
            const auto beforeDropWrites=transports[4]->writes;
            SendMessageW(main.notebook_.Editor(),WM_DROPFILES,reinterpret_cast<WPARAM>(handle),0);
            Require(main.notebook_.Text().find(L"echo imported-only")!=std::wstring::npos&&main.notebook_.Dirty()&&transports[4]->writes==beforeDropWrites,"Dropped UTF8 file updates a draft and never executes");
            std::filesystem::remove(file);
            main.notebook_.SetText(originalText);
            main.RunNotebook({L"echo retained-stop",L"echo must-not-be-sent"});
            main.notebook_.action(1);
        }
        main.SwitchSession(1, MainWindow::SessionFocus::Preserve);
        main.SwitchSession(4, MainWindow::SessionFocus::Preserve);
        Require(main.statusText_.find(L"已停止后续提交") != std::wstring::npos,
                "Session switch lost the macro stop reason");
        main.PostStatus(2, L"fixture background disconnect reason", true);
        MSG status{};
        Require(PeekMessageW(&status, parent, WM_APP + 2, WM_APP + 2, PM_REMOVE) != FALSE,
                "Connection status was not queued");
        main.HandleMessage(status.message, status.wParam, status.lParam);
        Require(main.sessions_[1]->unreadStatus && main.sessions_[1]->lastStatusIsError,
                "Background failure was not marked unread");
        main.SwitchSession(1, MainWindow::SessionFocus::Preserve);
        Require(!main.sessions_[1]->unreadStatus &&
                    main.statusText_.find(L"fixture background disconnect reason") != std::wstring::npos,
                "Selecting background session did not restore its failure reason");
        transports[0]->connected = false;
        main.SwitchSession(0, MainWindow::SessionFocus::Preserve);
        Require(!main.sftp_.HasOperationThread(), "Selecting disconnected SSH started a redundant SFTP process");
        transports[0]->connected = true;
        main.macro_.Replace(commandDraft, false);
        main.RefreshCommandList();
        // Reuse the real terminal HWND and session model, not a copied AI log.
        main.ShowAiPage(false);
        Require(main.ActiveAiPane() != nullptr, "Active AI pane missing");
        main.ActiveAiPane()->SelectTarget("session-2");
        main.SyncAiTerminal();
        Require(main.aiVisible_ && main.activeSession_ == main.sessions_[1].get(),
            "AI target binding left the conversation page or selected wrong terminal");
        main.LayoutControls(viewport.right, viewport.bottom);
        Require(!main.aiMonitorCollapsed_, "AI monitor must start expanded");
        main.aiMonitorCollapsed_ = true;
        main.LayoutControls(viewport.right, viewport.bottom);
        Require(!IsWindowVisible(main.terminal_) && !IsWindowVisible(main.aiCompileTabButton_),
            "Collapsed AI monitor exposed terminal or header tabs");
        main.aiMonitorCollapsed_ = false;
        main.aiMonitorRatio_ = 500;
        main.LayoutControls(viewport.right, viewport.bottom);
        RECT ai{}, terminal{}, header{};
        GetWindowRect(main.ActiveAiPane()->Handle(), &ai);
        GetWindowRect(main.terminal_, &terminal);
        GetWindowRect(main.aiCompileTabButton_, &header);
        std::cout << "[GEOMETRY] client=" << viewport.right << "x" << viewport.bottom << " chat=" << ai.right - ai.left
                  << " terminal=" << terminal.right - terminal.left << '\n';
        Require(std::abs((terminal.right - terminal.left) - (ai.right - ai.left)) <= 1,
                "Default AI and terminal widths must be equal");
        Require(!main.sessions_[1]->terminal.LineWrapView(), "AI monitor defaults to long-line projection");
        Require(main.aiSidebarTab_ == MainWindow::AiSidebarTab::Terminal &&
                    IsWindowVisible(main.aiCompileTabButton_) && IsWindowVisible(main.aiTerminalTabButton_) &&
                    IsWindowVisible(main.aiChangesTabButton_) &&
                    IsWindowVisible(main.terminal_) && terminal.left > ai.right && terminal.top >= header.bottom,
            "Expanded monitor did not place actual terminal beside chat under its header");
        RECT termTabRc{}, chgTabRc{}, compTabRc{};
        GetWindowRect(main.aiTerminalTabButton_, &termTabRc);
        GetWindowRect(main.aiChangesTabButton_, &chgTabRc);
        GetWindowRect(main.aiCompileTabButton_, &compTabRc);
        Require(termTabRc.right <= chgTabRc.left && chgTabRc.right <= compTabRc.left,
                "AI sidebar tabs must be ordered Terminal -> Changes -> Compile");
        Require(main.rightPanelWidth_ == 320 && !main.rightPanelCollapsed_,
            "AI monitor changed terminal sidebar preference");
        Require(IsWindowVisible(main.aiPet_.Handle()), "AI desktop companion is not visible");
        RECT dock{}, connectionRows{}, footer{};
        GetWindowRect(main.aiPet_.Handle(), &dock); GetWindowRect(main.connectionList_, &connectionRows);
        GetWindowRect(main.disconnectButton_, &footer);
        Require(!(GetWindowLongPtrW(main.aiPet_.Handle(), GWL_STYLE) & WS_CHILD) &&
                GetWindow(main.aiPet_.Handle(), GW_OWNER) == nullptr,
                "Desktop companion must be unowned so main-window minimization cannot hide it");
        Require(footer.bottom <= connectionRows.top, "Single-card icons remain above the connection list");
        for (const bool dark : {false, true}) {
            main.darkMode_ = dark; main.ApplyTheme();
            ui_test::SaveUiEvidence(parent, dark ? L"v208-ai-pet-main-dark.png" : L"v208-ai-pet-main-light.png");
        }
        main.LayoutControls(viewport.right, 420);
        Require(IsWindowVisible(main.aiPet_.Handle()), "Short main window hid the desktop companion");
        main.LayoutControls(viewport.right, viewport.bottom);
        Require(IsWindowVisible(main.aiPet_.Handle()), "Restored window did not restore pet dock");
        main.darkMode_ = true;
        main.ApplyTheme();
        for (HWND button : {main.aiWrapButton_, main.rightPanelToggleButton_}) {
            RECT rect{};
            GetClientRect(button, &rect);
            HDC screen = GetDC(button), buffer = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, rect.right, rect.bottom);
            auto old = SelectObject(buffer, bitmap);
            for (UINT state : {0u, static_cast<UINT>(ODS_FOCUS | ODS_SELECTED)}) {
                DRAWITEMSTRUCT item{};
                item.CtlType = ODT_BUTTON;
                item.CtlID = GetDlgCtrlID(button);
                item.hwndItem = button;
                item.hDC = buffer;
                item.rcItem = rect;
                item.itemState = state;
                main.DrawOwnerItem(item);
                Require(GetPixel(buffer, 0, 0) == UiTheme(true).surface,
                        "AI monitor button exposed a rectangular sidebar-colored exterior");
            }
            SelectObject(buffer, old);
            DeleteObject(bitmap);
            DeleteDC(buffer);
            ReleaseDC(button, screen);
        }
        main.darkMode_ = false;
        main.ApplyTheme();
        main.aiMonitorRatio_ = 600;
        main.LayoutControls(viewport.right, viewport.bottom);
        RECT resized{}; GetWindowRect(main.terminal_, &resized);
        Require(resized.right - resized.left > terminal.right - terminal.left,
            "Monitor width change did not resize real terminal");
        main.ActiveAiPane()->SelectTarget("session-5"); main.SyncAiTerminal();
        Require(main.aiVisible_ && main.activeSession_ == main.sessions_[4].get(),
            "Changing AI terminal target failed to bind actual CMD session");
        const std::string live = "LIVE_MONITOR_EVIDENCE\n";
        appendAndWait(*main.sessions_[4], live);
        Require(main.AiDeviceRequest("read", {{"sessionId", "session-5"}, {"lines", 1}})["text"] == live,
            "Monitor receive did not share the AI device data source");
        main.ActiveAiPane()->SelectTarget(""); main.SyncAiTerminal();
        Require(main.ActiveTerminalViewState() == nullptr &&
                    main.TerminalViewportOptions().emptyHint == L"请在上方选择已连接的实时终端",
                "Missing AI target exposed another session output");
        main.HandleAiTurnStarted(77);
        ai::ExecProgressEvent execStart{};
        execStart.phase = ai::ExecProgressEvent::Phase::Started;
        execStart.execId = "exec-dev-1";
        execStart.toolName = "run_command";
        execStart.command = "cmake --build build";
        execStart.cwd = "D:/repo";
        main.HandleAiExecEvent(execStart);
        Require(!main.ShowingAiExecTerminal(), "AI command start must not switch sidebar tabs");
        main.FocusAiExecInSidebar("exec-dev-1");
        Require(main.ShowingAiExecTerminal() && main.ActiveTerminalViewState() == &main.aiExecTerminalState_ &&
                    IsWindowVisible(main.terminal_) && IsWindowVisible(main.aiExecCombo_) &&
                    IsWindowVisible(main.aiExecCopyButton_),
                "Explicit command focus must open the Compile live terminal view");
        ai::ExecProgressEvent execDelta{};
        execDelta.phase = ai::ExecProgressEvent::Phase::OutputDelta;
        execDelta.execId = "exec-dev-1";
        execDelta.chunk = "\x1b[32mbuild ok\x1b[0m\n";
        main.HandleAiExecEvent(execDelta);
        ai::ExecProgressEvent execDone{};
        execDone.phase = ai::ExecProgressEvent::Phase::Completed;
        execDone.execId = "exec-dev-1";
        execDone.exitCode = 0;
        execDone.durationMs = 15;
        main.HandleAiExecEvent(execDone);
        const auto execDeadline = GetTickCount64() + 1500;
        bool sawExecText = false;
        while (GetTickCount64() < execDeadline) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (main.TerminalSelectionText(true).find(L"build ok") != std::wstring::npos) {
                sawExecText = true;
                break;
            }
            Sleep(10);
        }
        Require(sawExecText, "Compile terminal parser did not render streamed AI command output");
        ai::FileChangeRecord change{};
        change.changeId = "chg-dev-1";
        change.path = "src/main.cpp";
        change.action = "edit";
        change.addedLines = 2;
        change.removedLines = 1;
        change.turnSeq = 77;
        std::string preview;
        for (int ln = 1; ln <= 40; ++ln) {
            if (ln == 2) preview += "new\nmore\n";
            else if (ln == 20) preview += "middle_needle_token();\n";
            else preview += "int line_" + std::to_string(ln) + " = " + std::to_string(ln) + ";\n";
        }
        change.contentPreview = preview;
        change.diffText = "@@ -1,3 +1,4 @@\n-old\n+new\n+more\n int line_3 = 3;\n@@ -35,2 +36,2 @@\n int line_35 = 35;\n-int old_tail = 0;\n+int line_36 = 36;\n";
        ai::FileChangeRecord artifact{};
        artifact.changeId = "chg-dev-artifact";
        artifact.path = "build/main.o";
        artifact.action = "create";
        artifact.turnSeq = 77;
        main.HandleAiFileChanges({change, artifact}, 77, change.changeId, true);
        Require(main.aiChangesPane_.TotalCount() == 1 &&
                    main.aiChangesPane_.CurrentTurnCount() == 1 &&
                    SendMessageW(GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::FileComboBox), CB_GETCOUNT, 0, 0) == 1,
                "Changes pane must exclude build/intermediate artifacts from file list and counts");
        Require(main.aiSidebarTab_ == MainWindow::AiSidebarTab::Changes &&
                    IsWindowVisible(main.aiChangesPane_.Handle()) && !IsWindowVisible(main.terminal_),
                "AI file change focus did not show Changes pane");
        wchar_t tabLabel[32]{};
        GetWindowTextW(main.aiChangesTabButton_, tabLabel, 32);
        Require(std::wstring(tabLabel) == L"修改", "AI changes tab should stay unlabeled without count");
        RECT termTabRect{}, modeComboRect{}, fileComboRect{}, searchComboRect{}, prevBtnRect{}, nextBtnRect{},
            toggleBtnRect{}, changesHostRect{};
        HWND modeComboHwnd = GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::ModeComboBox);
        HWND prevBtnHwnd = GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::PrevMatchButton);
        HWND nextBtnHwnd = GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::NextMatchButton);
        GetWindowRect(main.aiTerminalTabButton_, &termTabRect);
        GetWindowRect(modeComboHwnd, &modeComboRect);
        GetWindowRect(GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::FileComboBox), &fileComboRect);
        GetWindowRect(GetDlgItem(main.aiChangesPane_.Handle(), AiChangesPane::SearchComboBox), &searchComboRect);
        GetWindowRect(prevBtnHwnd, &prevBtnRect);
        GetWindowRect(nextBtnHwnd, &nextBtnRect);
        GetWindowRect(main.rightPanelToggleButton_, &toggleBtnRect);
        GetWindowRect(main.aiChangesPane_.Handle(), &changesHostRect);
        const auto *compactLabel = reinterpret_cast<const std::wstring *>(GetPropW(modeComboHwnd, L"SerialCtl.CompactLabel"));
        Require(termTabRect.bottom - termTabRect.top == modeComboRect.bottom - modeComboRect.top &&
                    modeComboRect.top == fileComboRect.top && fileComboRect.top == searchComboRect.top &&
                    searchComboRect.top == prevBtnRect.top && prevBtnRect.top == nextBtnRect.top &&
                    modeComboRect.right < fileComboRect.left && fileComboRect.right < searchComboRect.left &&
                    searchComboRect.right < prevBtnRect.left && prevBtnRect.right < nextBtnRect.left &&
                    main.aiChangesPane_.TopCardHeight() == Ui::Scale(6) + Ui::CompactHeight + Ui::Scale(6) &&
                    SendMessageW(modeComboHwnd, CB_GETCOUNT, 0, 0) == 4 &&
                    compactLabel && *compactLabel == L"DIFF" &&
                    !IsWindowEnabled(prevBtnHwnd) && !IsWindowEnabled(nextBtnHwnd) &&
                    toggleBtnRect.right <= changesHostRect.right,
                "AI Changes Row 2 controls must align on one row with DIFF compact label and search nav buttons");
        const auto selectChangesScope = [&](AiChangesPane::Scope scope) {
            SendMessageW(modeComboHwnd, CB_SETCURSEL, static_cast<WPARAM>(scope), 0);
            SendMessageW(main.aiChangesPane_.Handle(), WM_COMMAND,
                         MAKEWPARAM(AiChangesPane::ModeComboBox, CBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(modeComboHwnd));
            Require(main.aiChangesPane_.CurrentScope() == scope, "Changes scope did not follow dropdown selection");
        };
        selectChangesScope(AiChangesPane::Scope::GitStatus);
        Require(*compactLabel == L"Git 状态", "Git status scope must update the compact label");
        selectChangesScope(AiChangesPane::Scope::GitHistory);
        Require(*compactLabel == L"Git 历史", "Git history scope must update the compact label");
        selectChangesScope(AiChangesPane::Scope::CurrentTurn);
        Require(main.aiChangesPane_.SelectedChangeId() == change.changeId,
                "Switching back from Git must restore the AI change list");
        main.aiChangesPane_.SetSearchQuery(L"middle_needle_token");
        Require(main.aiChangesPane_.SearchMatchCount() == 1 &&
                    IsWindowEnabled(prevBtnHwnd) && IsWindowEnabled(nextBtnHwnd),
                "Changes pane search did not find match inside collapsed middle section");
        SendMessageW(main.aiChangesPane_.Handle(), WM_COMMAND, MAKEWPARAM(AiChangesPane::NextMatchButton, BN_CLICKED),
                     reinterpret_cast<LPARAM>(nextBtnHwnd));
        Require(main.aiChangesPane_.SearchMatchCount() == 1 && main.aiChangesPane_.ActiveSearchMatchIndex() == 0,
                "Changes pane search step failed");
        main.aiChangesPane_.SetSearchQuery(L"");
        main.FocusAiExecInSidebar("exec-dev-1");
        Require(main.ShowingAiExecTerminal() && IsWindowVisible(main.terminal_) &&
                    !IsWindowVisible(main.aiChangesPane_.Handle()),
                "Focusing AI exec from card failed to switch back to Compile tab");
        main.SwitchSession(4, MainWindow::SessionFocus::Preserve);
        main.LayoutControls(viewport.right, viewport.bottom);
        GetWindowRect(main.terminal_, &terminal); GetWindowRect(main.ActiveAiPane()->Handle(), &ai);
        Require(!main.aiVisible_ && IsWindowVisible(main.terminal_) && terminal.left == ai.left &&
            !IsWindowVisible(main.aiChangesPane_.Handle()) && !IsWindowVisible(main.aiExecCombo_) &&
            main.rightPanelWidth_ == 320, "Leaving AI failed to restore original terminal layout");
        // A final WM_MOUSEMOVE can be coalesced while output is repainting.
        // The real terminal handler must finish at WM_LBUTTONUP's coordinates.
        bool hadPreviousClipboardText = false;
        std::wstring previousClipboardText;
        if (OpenClipboard(main.terminal_)) {
            if (HANDLE prev = GetClipboardData(CF_UNICODETEXT)) {
                if (const auto* text = static_cast<const wchar_t*>(GlobalLock(prev))) {
                    previousClipboardText.assign(text);
                    hadPreviousClipboardText = true;
                    GlobalUnlock(prev);
                }
            }
            CloseClipboard();
        }
        main.activeSession_->terminal.Reset();
        main.activeSession_->terminal.Feed(L"COPY_HEAD  \r\nHARD_LINE", L"");
        // A normal page refresh now queues paint. Expose this fixture before
        // reading paint-produced geometry; UpdateWindow on an occluded child
        // alone need not paint its visible client region on a hosted desktop.
        SetWindowPos(parent, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(parent);
        RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        InvalidateRect(main.terminal_, nullptr, FALSE);
        UpdateWindow(main.terminal_);
        const auto metric = [&](const wchar_t* name) {
            const int value = static_cast<int>(reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, name)));
            if (value <= 0) std::wcerr << L"Missing metric: " << name << L" visible=" << IsWindowVisible(main.terminal_)
                << L" measure=" << main.measurePaint_ << L" cell=" << main.terminalViewport_.Metrics().cellWidth
                << L" row=" << main.terminalViewport_.Metrics().lineHeight << L'\n';
            Require(value > 0, "Terminal selection test geometry missing");
            return value;
        };
        const int left = metric(L"SerialCtl.TextLeft"), top = metric(L"SerialCtl.TextTop");
        const int cell = metric(L"SerialCtl.CellWidth"), row = metric(L"SerialCtl.LineHeight");
        const auto point = [&](int column, int line) {
            return MAKELPARAM(left + column * cell + cell / 2, top + line * row + row / 2);
        };
        const auto waitForClipboardIdle = [&] {
            // Give clipboard listeners time to consume the previous copy before the next gesture.
            const auto deadline = GetTickCount64() + 500;
            auto quietSince = GetTickCount64();
            auto sequence = GetClipboardSequenceNumber();
            while (GetTickCount64() < deadline) {
                const auto now = GetTickCount64();
                const auto current = GetClipboardSequenceNumber();
                if (GetOpenClipboardWindow() || current != sequence) {
                    quietSince = now;
                    sequence = current;
                } else if (now - quietSince >= 50) {
                    return;
                }
                Sleep(1);
            }
            Require(false, "Clipboard stayed busy before the terminal selection gesture");
        };
        const auto copied = [&] {
            const auto deadline = GetTickCount64() + 100;
            bool opened = OpenClipboard(main.terminal_) != FALSE;
            if (!opened) {
                const auto error = GetLastError();
                const auto blocker = GetOpenClipboardWindow();
                do {
                    Sleep(1);
                    opened = OpenClipboard(main.terminal_) != FALSE;
                } while (!opened && GetTickCount64() < deadline);
                std::cerr << "Clipboard observation contention: error=" << error << " blocker=" << blocker
                          << " opened=" << opened << '\n';
            }
            Require(opened, "Cannot inspect terminal release clipboard");
            const auto owner = GetClipboardOwner();
            const auto data = GetClipboardData(CF_UNICODETEXT);
            const auto text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
            const std::wstring value = text ? text : L"";
            if (text) GlobalUnlock(data);
            CloseClipboard();
            Require(owner == main.terminal_, "Clipboard was not written by the terminal under test");
            return value;
        };
        for (const bool finalMoveDelivered : {false, true}) {
            waitForClipboardIdle();
            const auto beforeCopy = GetClipboardSequenceNumber();
            SendMessageW(main.terminal_, WM_LBUTTONDOWN, MK_LBUTTON, point(0, 0));
            if (finalMoveDelivered)
                SendMessageW(main.terminal_, WM_MOUSEMOVE, MK_LBUTTON, point(7, 1));
            SendMessageW(main.terminal_, WM_LBUTTONUP, 0, point(8, 1));
            Require(GetClipboardSequenceNumber() != beforeCopy, "Terminal selection release did not write the clipboard");
            Require(main.TerminalSelectionText(false) == L"COPY_HEAD  \r\nHARD_LINE" &&
                        copied() == L"COPY_HEAD  \r\nHARD_LINE",
                    "Terminal mouse release omitted its final character after a coalesced move");
        }
        waitForClipboardIdle();
        const auto beforeReverse = GetClipboardSequenceNumber();
        SendMessageW(main.terminal_, WM_LBUTTONDOWN, MK_LBUTTON, point(8, 1));
        SendMessageW(main.terminal_, WM_LBUTTONUP, 0, point(0, 0));
        if (GetClipboardSequenceNumber() == beforeReverse) {
            std::cerr << "Reverse selection clipboard state: owner=" << GetClipboardOwner()
                      << " openBy=" << GetOpenClipboardWindow()
                      << " selectionLength=" << main.TerminalSelectionText(false).size()
                      << " status=" << WideToMultiByte(main.statusText_, CP_UTF8) << '\n';
        }
        Require(GetClipboardSequenceNumber() != beforeReverse, "Reverse terminal selection did not write the clipboard");
        Require(copied() == L"COPY_HEAD  \r\nHARD_LINE", "Reverse terminal release lost hard line breaks");
        const auto beforeClick = GetClipboardSequenceNumber();
        SendMessageW(main.terminal_, WM_LBUTTONDOWN, MK_LBUTTON, point(0, 0));
        SendMessageW(main.terminal_, WM_LBUTTONUP, 0, point(0, 0));
        Require(GetClipboardSequenceNumber() == beforeClick && copied() == L"COPY_HEAD  \r\nHARD_LINE",
                "Ordinary click replaced the selection clipboard");
        main.ClearTerminalSelection();
        if (OpenClipboard(main.terminal_)) {
            EmptyClipboard();
            if (hadPreviousClipboardText) {
                const size_t bytes = (previousClipboardText.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* dst = GlobalLock(mem)) {
                        std::memcpy(dst, previousClipboardText.c_str(), bytes);
                        GlobalUnlock(mem);
                        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
                    } else {
                        GlobalFree(mem);
                    }
                }
            }
            CloseClipboard();
        }
        const auto before = transports[4]->sent;
        Require(main.AiDeviceRequest("command", {{"sessionId", "session-5"}, {"command", "a\nb"}}).contains("error"), "Multiline command bypassed validation");
        Require(transports[4]->sent == before, "Rejected command partially wrote");
        transports[0]->connected = false;
        Require(main.AiDeviceRequest("sessions", {}).size() == 4, "Disconnected terminal still offered");
        Require(main.AiDeviceRequest("read", {{"sessionId", "session-1"}}).contains("error"), "Disconnected terminal read accepted");

        Require(main.powerPane_.Handle() != nullptr, "Cannot create real power pane");
        main.powerMonitorSession_="session-2";
        main.ShowPowerPage();
        Require(main.powerVisible_ && !main.aiVisible_ && IsWindowVisible(main.powerPane_.Handle()) &&
            IsWindowVisible(main.terminal_) && !IsWindowVisible(main.commandList_),"Power page must share the actual selected terminal and hide original sidebar");
        Require(!IsWindowEnabled(PowerControl(main.powerPane_.Handle(), 103)),
                "Unavailable power sampling control must not accept changes that open rejection dialogs");
        RECT powerRect{},liveRect{};
        GetWindowRect(main.powerPane_.Handle(),&powerRect);GetWindowRect(main.terminal_,&liveRect);
        Require(std::abs((powerRect.right-powerRect.left)-(liveRect.right-liveRect.left))<=1,"Power monitor must start at independent 50:50 ratio");
        const auto previousMonitor = main.powerMonitorSession_;
        main.powerMonitorSession_.clear();
        main.LayoutControls(viewport.right, viewport.bottom);
        RECT emptyMonitor{};
        GetWindowRect(main.terminal_, &emptyMonitor);
        Require(IsWindowVisible(main.terminal_) && !main.ActiveTerminalViewState() && EqualRect(&liveRect, &emptyMonitor),
                "Empty power monitor keeps the same terminal frame without binding to the active session");
        main.powerMonitorSession_ = previousMonitor;
        main.LayoutControls(viewport.right, viewport.bottom);
        for(bool dark : {false,true}) {
            main.darkMode_=dark; main.ApplyTheme();
            for(int tab : {90,91,92,93}) {
                SendMessageW(main.powerPane_.Handle(),WM_COMMAND,tab,0);
                ui_test::SaveUiEvidence(parent,L"v207-power-"+std::wstring(dark?L"dark":L"light")+L"-tab-"+std::to_wstring(tab)+L".png");
                const auto footer=PowerControl(main.powerPane_.Handle(),248);
                RECT control{};GetWindowRect(footer,&control);
                Require(control.top>=powerRect.top && control.bottom<=powerRect.bottom,"Power recovery footer escaped the page");
            }
        }
        main.powerMonitorCollapsed_=true;main.LayoutControls(viewport.right,viewport.bottom);
        Require(!IsWindowVisible(main.terminal_),"Collapsed power monitor must not leave terminal overlay");
        main.powerMonitorCollapsed_=false;main.LayoutControls(viewport.right,viewport.bottom);
        for (int i = 0; i < 3; ++i)
            SendMessageW(PowerControl(main.powerPane_.Handle(), 20 + i), BM_SETCHECK, i == 1 ? BST_UNCHECKED : BST_CHECKED, 0);
        Require(Wait(main.powerService_, main.powerService_.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed", "Controlled power backend not connected");
        Require(Wait(main.powerService_, main.powerService_.Submit({
            {"type", "batch"},
            {"mode", "independent"},
            {"settings", Json::array({
                Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}},
                Json{{"channels", {3}}, {"voltage", 3.3}, {"current", 1.0}}
            })}
        }))["state"] == "completed", "Confirm CH1 and CH3 parameters before power ON");
        auto state = main.AiDeviceRequest("power.get", {});
        Require(state["connected"] == true && state["selectedChannels"] == Json::array({1,3}), "Power status/GUI channel selection not exposed");
        Require(!state.contains("logPath") && !state.contains("testWrites"), "Power response leaked unrelated state");
        Json args = {{"enabled", true}, {"channels", state["selectedChannels"]}, {"identity", state["identity"]},
            {"mode", state["mode"]}, {"requestId", "ai-device-fixture-on"}};
        auto on = main.AiDeviceRequest("power.output", args);
        auto confirmed = Wait(main.powerService_, on);
        Require(confirmed["state"] == "completed" && confirmed["channels"][0]["state"] == "confirmed", "Power ON missing actual readback");
        Require(main.AiDeviceRequest("power.action", {{"id", on["id"]}})["state"] == "completed", "Power action cannot be queried");
        auto channels = main.powerService_.State()["channels"];
        Require(channels[0]["output"] == true && channels[1]["output"] == false && channels[2]["output"] == true, "Power affected an unchecked channel");
        SendMessageW(PowerControl(main.powerPane_.Handle(), 20), BM_SETCHECK, BST_UNCHECKED, 0);
        Require(main.AiDeviceRequest("power.output", args).contains("error"), "Changed channel selection was silently redirected");
        Require(main.McpExecute("power.output", {{"enabled", true}, {"channels", Json::array({1,3})}}).contains("error"),
                "MCP must reject a changed GUI selection instead of silently substituting channels");
        SendMessageW(PowerControl(main.powerPane_.Handle(), 20), BM_SETCHECK, BST_CHECKED, 0);
        args["enabled"] = false; args["requestId"] = "ai-device-fixture-off";
        Require(Wait(main.powerService_, main.AiDeviceRequest("power.output", args))["state"] == "completed", "Power OFF failed");
        Require(main.powerService_.State()["channels"][0]["output"] == false && main.powerService_.State()["channels"][2]["output"] == false, "Power OFF readback incorrect");
        Require(main.AiDeviceRequest("power.parameters", {{"voltage", 30}}).contains("error"), "AI gained unrequested parameter operation");
        {
            main.mcpStopping_.store(false);
            auto pending = std::async(std::launch::async, [&] {
                return main.DispatchMcpToUi("session.list", Json::object(), true);
            });
            MSG queued{};
            const auto deadline = GetTickCount64() + 2000;
            while (!PeekMessageW(&queued, parent, WM_APP + 26, WM_APP + 26, PM_NOREMOVE) && GetTickCount64() < deadline) Sleep(1);
            Require(queued.message == WM_APP + 26, "MCP worker failed to queue its UI request");
            const auto started = GetTickCount64();
            main.StopEmbeddedMcpServer();
            Require(pending.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready,
                    "Stopping MCP while UI request pending deadlocked the worker");
            Require(pending.get().contains("error"), "Canceled MCP request reported success");
            Require(GetTickCount64() - started < 500, "MCP stop waited for UI dispatch timeout");
            while (PeekMessageW(&queued, parent, WM_APP + 26, WM_APP + 26, PM_REMOVE)) DispatchMessageW(&queued);
            main.mcpStopping_.store(false);
            std::cout << "PASS: pending MCP UI dispatch cancels without blocking server stop\n";
        }

        {
            main.SwitchSession(1, MainWindow::SessionFocus::Preserve);
            main.LayoutControls(viewport.right, viewport.bottom);
            // A paint-latency measurement needs an exposed native surface.
            // Earlier cases create an independent topmost desktop companion;
            // IsWindowVisible alone does not mean this fixture is unobscured.
            SetWindowPos(parent, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(parent);
            RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            // Exercise the application's ordinary message-loop dispatch, which
            // also delivers RDW_INTERNALPAINT without an invalid client region.
            dispatched = 0;
            paints = 0;
            Json samples = Json::array();
            for (int sample = 0; sample < 16; ++sample) {
                // Hold the REAL gateway publication lock: sustained device
                // reception must return, and paint, before network fan-out.
                auto gate = ApiServerTestAccess::HoldPublication(main.apiServer_);
                const auto marker = "SERIALCTL_PAINT_" + std::string(3 - std::to_string(sample).size(), '0') + std::to_string(sample);
                auto receive = std::async(std::launch::async, [&main, marker] {
                    main.PostData(2, Bytes(marker.begin(), marker.end()), CP_UTF8);
                });
                struct ReleaseBeforeJoin { std::unique_lock<std::mutex>& gate; ~ReleaseBeforeJoin() { if (gate.owns_lock()) gate.unlock(); } } release{gate};
                Require(receive.wait_for(std::chrono::seconds(1)) == std::future_status::ready,
                        "Device receive callback still waits for network publication");
                receive.get();
                MSG notification{};
                const auto deadline = GetTickCount64() + 1000;
                bool posted = false;
                while (!(posted = PeekMessageW(&notification, parent, WM_APP + 1, WM_APP + 1, PM_REMOVE) != FALSE) && GetTickCount64() < deadline)
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_POSTMESSAGE);
                Require(posted, "Local serial display waited for the gateway lock");
                main.HandleMessage(notification.message, notification.wParam, notification.lParam);
                pumpUntil([&] {
                    return reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintProbe")) == sample + 1;
                }, 1000);
                if (reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintProbe")) != sample + 1) {
                    RECT client{}; GetClientRect(main.terminal_, &client);
                    RECT clip{}; HDC surface = GetDC(main.terminal_);
                    const int region = GetClipBox(surface, &clip); ReleaseDC(main.terminal_, surface);
                    std::cerr << "FAILED serial paint state: sample=" << sample
                              << " painted=" << reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintProbe"))
                              << " decoded=" << main.activeSession_->paintProbe
                              << " pendingArrival=" << main.activeSession_->pendingProbeArrival
                              << " active=" << main.activeSession_->id << " queued=" << main.receiveDispatcher_.PendingItemCount()
                              << " visible=" << IsWindowVisible(main.terminal_) << " iconic=" << IsIconic(parent)
                              << " client=" << client.right << 'x' << client.bottom
                              << " clip=" << region << ':' << clip.left << ',' << clip.top << ',' << clip.right << ',' << clip.bottom
                              << " update=" << GetUpdateRect(main.terminal_, nullptr, FALSE) << std::endl;
                }
                Require(reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintProbe")) == sample + 1,
                        "Received serial marker did not reach actual terminal painting before return");
                samples.push_back(reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintUsec")));
                gate.unlock();
            }
            for (int i = 0; i < 32; ++i) main.QueueReceived({3, Bytes(16384, 'b'), CP_UTF8, {}, 0});
            {
                std::lock_guard<std::mutex> lock(main.receiveDispatcher_.mutex_);
                main.receiveDispatcher_.fairness_ = 0;
            }
            LARGE_INTEGER arrival{}; QueryPerformanceCounter(&arrival);
            const std::string visibleMarker = "SERIALCTL_PAINT_200";
            main.QueueReceived({2, Bytes(visibleMarker.begin(), visibleMarker.end()), CP_UTF8, {}, arrival.QuadPart});
            main.HandleMessage(WM_APP + 1, 0, 0);
            Require(pumpUntil([&] {
                        return reinterpret_cast<INT_PTR>(GetPropW(main.terminal_, L"SerialCtl.PaintProbe")) == 201;
                    }, 1000),
                    "Background terminal backlog buried the visible serial echo");
            auto backlogDeadline = GetTickCount64() + 5000;
            while (main.receiveDispatcher_.PendingItemCount() && GetTickCount64() < backlogDeadline) messageOpportunity();
            if (const auto pending = main.receiveDispatcher_.PendingItemCount())
                std::cerr << "FAILED receive continuation state: remaining=" << pending
                          << " continuation=" << main.receiveContinuation_
                          << " notificationFailures=" << main.receiveDispatcher_.Stats().notificationFailures
                          << " dispatched=" << dispatched << " paints=" << paints
                          << " update=" << GetUpdateRect(parent, nullptr, FALSE)
                          << " queueStatus=" << GetQueueStatus(QS_PAINT | QS_POSTMESSAGE) << std::endl;
            Require(!main.receiveDispatcher_.PendingItemCount(), "Visible-session priority starved background terminal output");
            main.activeSession_->terminal.Clear();
            for (int i = 0; i < 64; ++i) main.QueueReceived({2, Bytes(16384, 'x'), CP_UTF8, {}, 0});
            main.HandleMessage(WM_APP + 1, 0, 0);
            Require(!main.receiveDispatcher_.PendingItemCount() || main.receiveContinuation_, "Visible serial backlog reintroduced a receive timer");
            const auto deadline = GetTickCount64() + 5000;
            while (main.receiveDispatcher_.PendingItemCount() && GetTickCount64() < deadline) messageOpportunity();
            Require(!main.receiveDispatcher_.PendingItemCount(), "Paint-driven serial receive continuation stopped making progress");
            const Json evidence{{"callbackToPaintUsec", samples}, {"samples", 16}, {"gatewayLockHeldDuringPaint", true},
                                {"visibleBacklogScheduling", "paint opportunities without a receive timer"},
                                {"scope", "actual Win32 terminal painter and receive handoff with controlled serial bytes; no UART/driver latency claim"}};
            std::cout << evidence.dump() << '\n';
            wchar_t directory[32768]{};
            if (GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR", directory, 32768))
                std::ofstream(std::filesystem::path(directory) / L"serial-realtime-display.json") << evidence.dump(2);
            auto pending = std::make_unique<MainWindow::SessionState>();
            pending->id = 99; pending->mode = 3; pending->name = L"startup replay fixture";
            pending->connection = std::make_shared<Transport>();
            pending->logger = std::make_shared<SessionLogger>();
            main.pendingSession_ = std::move(pending);
            main.connectionCancel_ = false;
            for (int i = 0; i < 64; ++i) main.pendingConnectionData_.push_back({99, Bytes(16384, 'y'), CP_UTF8, {}, 0});
            main.pendingConnectionBytes_ = 64 * 16384;
            const std::string live = "LIVE_AFTER_HISTORY";
            main.QueueReceived({99, Bytes(live.begin(), live.end()), CP_UTF8, {}, 0});
            main.CompleteConnection(true, L"");
            {
                std::lock_guard<std::mutex> lock(main.receiveDispatcher_.mutex_);
                const auto queued = main.receiveDispatcher_.received_.find(99);
                Require(queued != main.receiveDispatcher_.received_.end() && !queued->second.empty() &&
                            main.activeSession_->terminal.HistorySize() == 0,
                        "Connection completion synchronously parsed the entire startup history");
                Require(queued->second.front().data.front() == 'y' &&
                            queued->second.back().data == Bytes(live.begin(), live.end()),
                        "Startup history was reordered behind newer live output");
            }
            const auto replayDeadline = GetTickCount64() + 5000;
            main.HandleMessage(WM_APP + 1, 0, 0);
            while ((main.receiveDispatcher_.PendingItemCount() || main.terminalParser_.Stats().pendingBytes ||
                    main.activeSession_->terminal.PlainText(false).find(L"LIVE_AFTER_HISTORY") == std::wstring::npos) &&
                   GetTickCount64() < replayDeadline)
                messageOpportunity();
            if (main.receiveDispatcher_.PendingItemCount() || main.activeSession_->terminal.PlainText(false).find(L"LIVE_AFTER_HISTORY") == std::wstring::npos) {
                const auto text = main.activeSession_->terminal.PlainText(false);
                std::cerr << "FAILED startup replay state: remaining=" << main.receiveDispatcher_.PendingItemCount()
                          << " continuation=" << main.receiveContinuation_
                          << " notificationFailures=" << main.receiveDispatcher_.Stats().notificationFailures
                          << " update=" << GetUpdateRect(parent, nullptr, FALSE)
                          << " active=" << main.activeSession_->id << " textLength=" << text.size()
                          << " elapsed=" << GetTickCount64() - (replayDeadline - 5000)
                          << " tail=" << WideToMultiByte(text.substr(text.size() > 64 ? text.size() - 64 : 0), CP_UTF8)
                          << std::endl;
            }
            Require(!main.receiveDispatcher_.PendingItemCount() && main.activeSession_->terminal.PlainText(false).find(L"LIVE_AFTER_HISTORY") != std::wstring::npos,
                    "Sliced startup replay lost newer live data");
            SetWindowPos(parent, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        }
        Require(main.AiDeviceRequest("mcp:ui.panel", {{"name", "live_terminal"}}).value("ok", false) &&
                    main.aiVisible_ && main.aiSidebarTab_ == MainWindow::AiSidebarTab::Terminal,
                "Built-in MCP opens the AI live terminal");
        Require(main.AiDeviceRequest("mcp:ui.panel", {{"name", "tftp"}}).value("ok", false) &&
                    !main.aiVisible_ && main.tftpPanelVisible_ && !main.rightPanelCollapsed_,
                "Built-in MCP opens the visible TFTP panel from the AI page");
        Require(IsWindowVisible(main.tftpPane_.Handle()) && IsWindowVisible(main.xferPane_.Handle()) &&
                    IsWindowVisible(main.sharedTransferProgress_) &&
                    main.transferTftpFrame_.bottom < main.transferSerialFrame_.top,
                "Combined transfer page stacks TFTP and serial controls over a shared progress bar");
        RECT transferTab{}, sharedProgress{};
        GetWindowRect(main.xferTabButton_, &transferTab);
        GetWindowRect(main.sharedTransferProgress_, &sharedProgress);
        MapWindowPoints(nullptr, main.window_, reinterpret_cast<POINT*>(&transferTab), 2);
        MapWindowPoints(nullptr, main.window_, reinterpret_cast<POINT*>(&sharedProgress), 2);
        Require(main.transferTftpFrame_.top - transferTab.bottom ==
                    main.transferSerialFrame_.top - main.transferTftpFrame_.bottom &&
                    main.transferSerialFrame_.bottom <= sharedProgress.top &&
                    main.transferSerialFrame_.bottom - main.transferSerialFrame_.top <= Ui::Scale(272),
                "Transfer cards use equal gaps and the serial card does not stretch to the shared progress bar");
        const bool transferTheme = main.darkMode_;
        for (const bool dark : {false, true}) {
            main.darkMode_ = dark;
            main.ApplyTheme();
            ui_test::SaveUiEvidence(main.window_, dark ? L"combined-transfer-dark.png" : L"combined-transfer-light.png");
        }
        main.darkMode_ = transferTheme;
        main.ApplyTheme();
        Require(main.AiDeviceRequest("mcp:ui.panel", {{"name", "invalid"}}).contains("error") &&
                    main.tftpPanelVisible_, "Invalid MCP panel names leave the current panel selected");
        {
            const auto card1Id = main.activeAiCardId_;
            auto* card1 = main.FindAiCard(card1Id);
            Require(card1 != nullptr && card1->pane != nullptr && card1->localWorkspace != nullptr,
                    "Initial AI card must exist before opening a second card");
            const auto card1ExecCount = card1->execHistory.size();
            const std::string card1ExecSelected = card1->execSelectedId;
            auto* card2 = main.CreateAiCard();
            Require(card2 != nullptr && card2->id != 0 && card2->id != card1Id && main.aiCards_.size() >= 2,
                    "CreateAiCard must create a distinct second AI card");
            const auto card2Id = card2->id;
            main.SelectAiCard(card2Id, false);
            Require(main.aiVisible_ && main.activeAiCardId_ == card2Id && main.ActiveAiCard() == card2 &&
                        main.ActiveAiPane() == card2->pane.get() &&
                        main.ActiveLocalWorkspace() == card2->localWorkspace &&
                        card1->localWorkspace != card2->localWorkspace,
                    "Selecting second AI card must switch active pane and LocalWorkspaceService cleanly");
            const uint16_t port1 = main.EnsureAiCardMcpPort(card1Id);
            const uint16_t port2 = main.EnsureAiCardMcpPort(card2Id);
            Require(port1 != 0 && port2 != 0 && port1 != port2,
                    "Multiple AI cards must expose independent loopback MCP ports");

            main.HandleAiTurnStarted(card2Id, 201);
            ai::ExecProgressEvent c2Start{};
            c2Start.phase = ai::ExecProgressEvent::Phase::Started;
            c2Start.execId = "exec-card-2";
            c2Start.toolName = "run_command";
            c2Start.command = "ls -la";
            c2Start.cwd = "D:/repo-card2";
            main.HandleAiExecEvent(card2Id, c2Start);
            ai::ExecProgressEvent c2Done{};
            c2Done.phase = ai::ExecProgressEvent::Phase::Completed;
            c2Done.execId = "exec-card-2";
            c2Done.exitCode = 0;
            main.HandleAiExecEvent(card2Id, c2Done);

            ai::FileChangeRecord change2{};
            change2.changeId = "chg-card-2";
            change2.path = "src/card2.cpp";
            change2.action = "edit";
            change2.addedLines = 1;
            change2.removedLines = 1;
            change2.turnSeq = 201;
            change2.contentPreview = "b\n";
            change2.diffText = "@@ -1 +1 @@\n-a\n+b\n";
            main.HandleAiFileChanges(card2Id, {change2}, 201, "chg-card-2", true);
            Require(main.aiChangesPane_.SelectedChangeId() == "chg-card-2" &&
                        card2->execHistory.size() == 1 && card2->execSelectedId == "exec-card-2",
                    "Second AI card must track its own execHistory and file changes");

            main.SelectAiCard(card1Id, false);
            Require(main.aiChangesPane_.SelectedChangeId() == "chg-dev-1" &&
                        card1->execHistory.size() == card1ExecCount &&
                        card1->execSelectedId == card1ExecSelected,
                    "Switching back to first AI card must restore its prior file changes and exec history");

            main.SelectAiCard(card2Id, false);
            Require(main.aiChangesPane_.SelectedChangeId() == "chg-card-2" &&
                        card2->execSelectedId == "exec-card-2",
                    "Switching back to second AI card must preserve its file changes and exec history");

            const auto leaseTargets = main.AiDeviceRequest("sessions", {});
            Require(leaseTargets.is_array() && !leaseTargets.empty(),
                    "Connected session required for multi-AI write lease test");
            const std::string leaseSid = leaseTargets.front().at("id").get<std::string>();
            AiPaneTestAccess::SetBusy(*card1->pane, true);
            const auto writeCard1 = main.AiDeviceRequestForCard(
                card1Id, "command", {{"sessionId", leaseSid}, {"command", "echo card1"}});
            Require(!writeCard1.contains("error") && main.sessionAiWriteOwner_[leaseSid] == card1Id,
                    "Active AI card command must acquire per-session write lease");
            const auto conflictCard2 = main.AiDeviceRequestForCard(
                card2Id, "command", {{"sessionId", leaseSid}, {"command", "pwd"}});
            Require(conflictCard2.contains("error"),
                    "Second AI card write on leased session must fail while first card is running");
            const auto foreignRelease = main.AiDeviceRequestForCard(
                card2Id, "release", {{"sessionId", leaseSid}});
            Require(!foreignRelease.value("released", true) &&
                        foreignRelease.value("heldByOtherCard", false) &&
                        main.sessionAiWriteOwner_[leaseSid] == card1Id,
                    "Foreign AI card release must not revoke active owner write lease");
            AiPaneTestAccess::SetBusy(*card1->pane, false);
            main.AiDeviceRequestForCard(card1Id, "release", {{"sessionId", leaseSid}});
            Require(main.sessionAiWriteOwner_.count(leaseSid) == 0,
                    "Owner release must clear session write lease");
            const auto writeCard2After = main.AiDeviceRequestForCard(
                card2Id, "command", {{"sessionId", leaseSid}, {"command", "pwd"}});
            Require(!writeCard2After.contains("error"),
                    "Second AI card write must succeed once first card releases write lease");
            main.AiDeviceRequestForCard(card2Id, "release", {{"sessionId", leaseSid}});

            main.CloseAiCard(card2Id);
            const bool hasCard1Nav = std::any_of(
                main.connectionListItems_.begin(), main.connectionListItems_.end(),
                [&](const MainWindow::NavItem& item) {
                    return item.kind == MainWindow::NavItemKind::AiCard && item.id == card1Id;
                });
            const bool hasCard2Nav = std::any_of(
                main.connectionListItems_.begin(), main.connectionListItems_.end(),
                [&](const MainWindow::NavItem& item) {
                    return item.kind == MainWindow::NavItemKind::AiCard && item.id == card2Id;
                });
            Require(main.FindAiCard(card2Id) == nullptr && main.FindAiCard(card1Id) != nullptr &&
                        main.activeAiCardId_ == card1Id && hasCard1Nav && !hasCard2Nav,
                    "CloseAiCard must remove closed card from aiCards_ and nav list while keeping Card 1 active");
        }
        main.powerService_.Shutdown();
        main.ShutdownAllAiCards();
        DestroyWindow(parent);
        for (auto font : {main.uiFont_, main.smallFont_, main.titleFont_, main.terminalFont_}) DeleteObject(font);
    }
    static void RunPowerDisconnect() {
        MainWindow main;
        main.instance_ = GetModuleHandleW(nullptr);
        main.window_ = CreateWindowExW(0, L"STATIC", L"Power disconnect regression", WS_OVERLAPPEDWINDOW,
                                       0, 0, 1200, 800, nullptr, nullptr, main.instance_, nullptr);
        Require(main.window_ != nullptr, "Create native power disconnect window");
        Require(SetWindowSubclass(main.window_, FixtureParent, 9207, reinterpret_cast<DWORD_PTR>(&main)) != FALSE,
                "Install native power fixture window procedure");
        main.CreateControls();
        ShowWindow(main.window_, SW_SHOWNOACTIVATE);
        auto &power = main.powerService_;
        auto until = [&](auto ready, const char *why) {
            const auto deadline = GetTickCount64() + 5000;
            while (!ready() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == WM_QUIT) continue;
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                Sleep(1);
            }
            Require(ready(), why);
        };
        main.ShowPowerPage();
        Require(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
                "Connect the controlled power backend");
        Require(Wait(power, power.Submit({{"type", "batch"},
                                          {"mode", "independent"},
                                          {"settings", Json::array({Json{{"channels", {1}}, {"voltage", 5.0}, {"current", 1.0}}})}}))["state"] == "completed",
                "Confirm CH1 parameters before task");
        Require(Wait(power, power.Submit({{"type", "task"}, {"channels", {1}}, {"onMs", 200}, {"offMs", 60000}, {"count", 1}}))["state"] == "completed",
                "Power task owns CH1");
        {
            std::unique_lock<std::mutex> lock(power.mutex_);
            power.testPauseRequested_ = true;
            power.wake_.notify_all();
            Require(power.wake_.wait_for(lock, std::chrono::seconds(2), [&] { return power.testWorkerPaused_; }),
                    "Pause controlled power backend for fault injection");
        }
        power.FailNextOutputReadbackForTest();
        main.HandleMessage(WM_COMMAND, MAKEWPARAM(MainWindow::IdDisconnectAll, BN_CLICKED), 0);
        const auto actionId = main.powerDisconnectActionId_;
        {
            std::lock_guard<std::mutex> lock(power.mutex_);
            power.testPauseRequested_ = false;
            power.wake_.notify_all();
        }
        Require(!actionId.empty() && main.disconnectAllPending_, "Main window tracks the submitted disconnect action");
        until([&] { return main.powerDisconnectActionId_.empty() && !main.disconnectAllPending_; },
              "Power pane must notify the main window when the actual disconnect action finishes");
        const auto action = power.Action(actionId);
        Require(action["state"] == "failed" && action["unconfirmedChannels"] == Json::array({1}) &&
                main.powerPageOpened_ && !main.powerPane_.HasConnection(),
                "Failed OFF releases transport and retains the disconnected card");
        const auto warning = MainWindow::ControlText(main.status_);
        Require(warning.find(L"输出未知 CH1") != std::wstring::npos, "Main window displays the unknown channel");
        ui_test::SaveUiEvidence(main.window_, L"power-disconnect-card-warning.png");
        main.HandleMessage(WM_COMMAND, MAKEWPARAM(MainWindow::IdDisconnectAll, BN_CLICKED), 0);
        Require(!main.powerPageOpened_ && MainWindow::ControlText(main.status_).find(L"输出未知 CH1") != std::wstring::npos,
                "Second batch action closes the power card but retains its warning");
        main.AppendStatus(L"", false);
        Require(MainWindow::ControlText(main.status_).find(L"输出未知 CH1") != std::wstring::npos,
                "Ordinary status timeout cannot remove the power warning");
        ui_test::SaveUiEvidence(main.window_, L"power-disconnect-after-close.png");
        main.ShowPowerPage();
        SendMessageW(main.powerPane_.Handle(), WM_COMMAND, 92, 0);
        const auto record = power.State()["records"].back();
        Require(main.powerPageOpened_ && record["operation"] == "disconnect" &&
                record["unconfirmedChannels"] == Json::array({1}) && record["offResults"][0]["state"] == "unknown",
                "Reopened power pane retains the failure record and unknown channel");
        for (int step = 0; step < 12; ++step)
            SendMessageW(main.powerPane_.Handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        ui_test::SaveUiEvidence(main.window_, L"power-disconnect-reopened-history.png");
        Require(Wait(power, power.Submit({{"type", "connect"}, {"backend", "simulation"}}))["state"] == "completed",
                "Reconnect obtains fresh power readings");
        until([&] { return main.powerAlert_.empty(); }, "Fresh readback clears the main window warning");
        std::cout << "[PASS] Power disconnect action " << action.dump() << " remains visible after closing and reopening the card; fresh readback clears warning\n";
        main.RequestShutdown();main.WaitForShutdown();main.FinishShutdown();
    }
    static void RunConnections() {
        MainWindow main;
        Require(main.Create(GetModuleHandleW(nullptr),SW_SHOWNOACTIVATE),"Create lifecycle window");
        auto pump=[] {MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){if(m.message!=WM_QUIT){TranslateMessage(&m);DispatchMessageW(&m);}}};
        auto until=[&](auto ready,const char* why) {const auto deadline=GetTickCount64()+5000;while(!ready()&&GetTickCount64()<deadline){pump();Sleep(1);}Require(ready(),why);};
        test::Wsa winsock; test::Fixture gateway(17720,17735);
        auto held=std::make_shared<HeldTransport>();
        struct Release {std::shared_ptr<HeldTransport> p;~Release(){SetEvent(p->release);}} release{held};
        auto row=std::make_unique<MainWindow::SessionState>();
        row->id=700;row->mode=3;row->host=L"127.0.0.1";row->port=gateway.server.Port();
        row->remoteCom=L"COM3";row->name=L"controlled remote COM3";
        row->remoteInstance = gateway.server.Instance();
        row->connection=held;row->logger=std::make_shared<SessionLogger>();
        row->terminal.Feed(L"KEEP_HISTORY\r\n\x1b[",L"");
        main.nextSessionId_=701;main.sessions_.push_back(std::move(row));main.SwitchSession(0);
        main.notebook_.SetInterval(5000);
        main.RunNotebook({L"first-before-disconnect",L"must-not-follow-disconnect"});
        Require(main.macro_.Running()&&main.macro_.Accepted()==1,"Disconnect regression starts after exactly one accepted step");
        const auto start=GetTickCount64();main.Disconnect();
        Require(GetTickCount64()-start<250,"Disconnect must not wait for held transport cleanup");
        Require(main.sessions_.size()==1&&main.sessions_[0]->disconnecting,"Disconnect retains the card during resource cleanup");
        Require(!IsWindowEnabled(main.disconnectButton_)&&!IsWindowEnabled(main.reconnectButton_),"Cleanup prevents duplicate close/reconnect");
        Require(WaitForSingleObject(held->entered,3000)==WAIT_OBJECT_0,"Transport Stop runs on cleanup worker");
        main.Disconnect();Require(main.sessions_.size()==1,"Second click during Stop cannot remove card");
        SetEvent(held->release);
        until([&]{return main.sessions_[0]->disconnected&&!main.connectionCleanup_.Busy();},"Card becomes disconnected only after resource cleanup");
        Require(main.statusIsError_&&main.statusText_.find(L"后续提交已中断（1/2）")!=std::wstring::npos&&
                main.statusText_.find(L"执行状态未知")!=std::wstring::npos,
                "Explicit disconnect cleanup preserves accepted-count and unknown-execution warning");
        main.RefreshConnectionActions();
        Require(IsWindowEnabled(main.reconnectButton_)&&IsWindowEnabled(main.disconnectButton_),"Stopped card enables reconnect and close");
        ui_test::SaveUiEvidence(main.window_,L"connection-retained-native.png");
        const auto oldId=main.sessions_[0]->id;
        // A canceled startup must leave the same disconnected card intact.
        auto cancelStart=std::make_shared<HeldTransport>();
        struct ReleaseCancel {std::shared_ptr<HeldTransport> p;~ReleaseCancel(){SetEvent(p->release);}} releaseCancel{cancelStart};
        auto pending=std::make_unique<MainWindow::SessionState>();
        pending->id=799;pending->mode=3;pending->connection=cancelStart;pending->logger=std::make_shared<SessionLogger>();
        main.sessionService_.Register({{"id","session-799"},{"kind","serial"}},cancelStart);
        main.pendingSession_=std::move(pending);main.pendingReconnectId_=oldId;
        main.connectionThread_=std::thread([cancelStart]{SetEvent(cancelStart->entered);WaitForSingleObject(cancelStart->release,INFINITE);});
        Require(WaitForSingleObject(cancelStart->entered,3000)==WAIT_OBJECT_0,"Controlled reconnect worker is waiting");
        main.Disconnect();
        Require(cancelStart->cancelled&&main.cancelledConnectionPending_,"Header disconnect requests cancellation of pending reconnect");
        SetEvent(cancelStart->release);
        until([&]{return !main.pendingSession_&&!main.connectionCleanup_.Busy();},"Canceled reconnect owns cleanup until worker exits");
        Require(main.sessionService_.State("session-799").contains("error"),
                "Canceled startup must revoke its pre-registered shared resource");
        Require(main.sessions_.size()==1&&main.sessions_[0]->id==oldId&&main.sessions_[0]->disconnected,"Cancel preserves original card and history");
        until([&]{return IsWindowEnabled(main.reconnectButton_)!=FALSE;},"Canceled reconnect enables its action without another user event");
        main.Reconnect();Require(main.pendingSession_&&main.pendingReconnectId_==oldId,"Reconnect begins in the retained card");
        until([&]{return !main.pendingSession_;},"Loopback remote serial reconnect completes");
        Require(main.sessions_.size()==1&&main.sessions_[0]->id!=oldId&&main.sessions_[0]->connection->IsConnected(),"Reconnect replaces only transport generation in same position");
        Require(main.sessions_[0]->terminal.PlainText(true).find(L"KEEP_HISTORY")!=std::wstring::npos,"Reconnect retains prior terminal history");
        main.PostStatus(oldId,L"obsolete failure",true);pump();
        Require(main.sessions_[0]->connection->IsConnected()&&main.sessions_[0]->lastStatus!=L"obsolete failure","Old callbacks do not change new generation");
        Require(main.SendBytesToActive(Bytes{'O','K'},false),"New generation accepts terminal input");
        until([&]{return main.sessions_[0]->terminal.PlainText(true).find(L"OK")!=std::wstring::npos;},"New output parses after old partial CSI was reset");
        main.Disconnect();until([&]{return main.sessions_[0]->disconnected&&!main.connectionCleanup_.Busy();},"Reconnect disconnect releases new transport");
        main.Disconnect();Require(main.sessions_.empty(),"Second disconnect action closes a stopped card");
        // Three independent cards: first click releases resources, second closes cards.
        for(unsigned i=0;i<3;++i){auto item=std::make_unique<MainWindow::SessionState>();item->id=800+i;item->mode=3;item->name=L"batch";
            item->host = L"127.0.0.1";
            item->port = static_cast<std::uint16_t>(gateway.server.Port());
            item->remoteCom = L"COM" + std::to_wstring(3 + i);
            item->remoteInstance = gateway.server.Instance();
            item->connection=std::make_shared<Transport>();item->logger=std::make_shared<SessionLogger>();main.sessions_.push_back(std::move(item));}
        main.SwitchSession(0);main.RunNotebook({L"first-before-all-disconnect",L"must-not-follow-all-disconnect"});
        Require(main.macro_.Running()&&main.macro_.Accepted()==1,"All-disconnect starts after one accepted step");
        const auto* retainedAi = main.CreateAiCard();
        Require(retainedAi != nullptr, "Create AI card for batch disconnect/close");
        const auto retainedAiId = retainedAi->id;
        AiPaneTestAccess::SetBusy(*retainedAi->pane, true);
        const auto batchDisconnectedAt = GetTickCount64();
        main.HandleMessage(WM_COMMAND, MAKEWPARAM(MainWindow::IdDisconnectAll, BN_CLICKED), 0);
        Require(main.sessions_.size()==3,"All-disconnect retains every terminal card");
        Require(main.FindAiCard(retainedAiId) && !main.FindAiCard(retainedAiId)->pane->TaskRunning(),
                "Batch disconnect stops AI task and retains card until second click");
        until([&]{return !main.connectionCleanup_.Busy()&&std::all_of(main.sessions_.begin(),main.sessions_.end(),[](const auto& item){return item->disconnected;});},"All resources finish cleanup");
        Require(main.statusIsError_&&main.statusText_.find(L"后续提交已中断（1/2）")!=std::wstring::npos,
                "All-disconnect cleanup preserves macro interruption instead of generic success");
        main.RefreshConnectionActions();Require(IsWindowEnabled(main.disconnectButton_) && IsWindowEnabled(main.reconnectButton_),"Selected card controls reflect completed batch cleanup");
        until([&]{return GetTickCount64() - batchDisconnectedAt >= 260;},"Allow batch close cooldown to expire");
        main.HandleMessage(WM_COMMAND, MAKEWPARAM(MainWindow::IdDisconnectAll, BN_CLICKED), 0);
        Require(main.sessions_.empty() && !main.FindAiCard(retainedAiId) && main.aiCards_.empty(),
                "Second batch action closes all stopped cards including AI");
        auto exited=std::make_shared<Transport>();
        auto processRow=std::make_unique<MainWindow::SessionState>();
        processRow->id=900;processRow->mode=4;processRow->name=L"natural exit";
        processRow->connection=exited;processRow->logger=std::make_shared<SessionLogger>();
        main.sessions_.push_back(std::move(processRow));main.SwitchSession(0);
        main.sessionService_.Register({{"id","session-900"},{"kind","cmd"}},exited);
        main.RunNotebook({L"exit",L"must-not-follow-natural-exit"});
        Require(main.macro_.Accepted()==1,"Natural-exit regression accepts only its first step");
        exited->connected=false;main.PostStatus(900,L"CMD 已结束",false);
        until([&]{return main.sessions_[0]->disconnected&&!main.connectionCleanup_.Busy();},"Natural exit releases transport");
        Require(main.statusIsError_&&main.statusText_.find(L"后续提交已中断（1/2）")!=std::wstring::npos&&
                main.sessions_[0]->lastStatus.find(L"执行状态未知")!=std::wstring::npos&&exited->writes==1,
                "Natural exit status and cleanup preserve warning and prevent the second step");
        main.CloseSession(900);
        main.RequestShutdown();main.WaitForShutdown();main.FinishShutdown();
        const Json report{{"heldStopNonblocking",true},{"disconnectRetainsCard",true},{"loopbackReconnect",true},
                          {"reconnectCancellation",true},{"freshGeneration",true},{"historyRetained",true},{"oldCallbackIgnored",true},{"twoStageAllClose",true},
                          {"naturalAndExplicitDisconnectPreserveMacroOutcome",true},
                          {"scope","native window, controlled blocking transport and production loopback gateway; no COM hardware claim"}};
        wchar_t dir[32768]{};if(GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR",dir,32768))std::ofstream(std::filesystem::path(dir)/L"connection-lifecycle-native.json")<<report.dump(2);
        std::cout<<report.dump()<<'\n';
    }
    static void RunShutdown() {
        test::Wsa sockets;
        MainWindow main;
        Require(main.Create(GetModuleHandleW(nullptr), SW_SHOWNOACTIVATE), "Create native shutdown window");
        const HWND window = main.window_;
        auto startup = std::make_shared<HeldTransport>();
        auto announced = std::make_shared<HeldTransport>();
        auto pending = std::make_shared<HeldTransport>();
        auto active = std::make_shared<HeldTransport>();
        Require(startup->release && startup->entered && announced->release && announced->entered &&
                pending->release && pending->entered &&
                active->release && active->entered, "Create shutdown gates");
        struct ReleaseGates {
            std::shared_ptr<HeldTransport> startup, announced, pending, active;
            ~ReleaseGates() { SetEvent(startup->release); SetEvent(announced->release);
                              SetEvent(pending->release); SetEvent(active->release); }
        } release{startup, announced, pending, active};
        auto session = std::make_unique<MainWindow::SessionState>();
        session->id = 500; session->mode = 3; session->name = L"held startup";
        session->connection = pending; session->logger = std::make_shared<SessionLogger>();
        main.pendingSession_ = std::move(session);
        main.connectionThread_ = std::thread([startup] {
            SetEvent(startup->entered);
            WaitForSingleObject(startup->release, INFINITE);
            // Simulate success immediately before cancellation was observed.
        });
        Require(WaitForSingleObject(startup->entered, 3000) == WAIT_OBJECT_0, "Held startup did not begin");
        const auto disconnectStarted = GetTickCount64();
        main.DisconnectAll();
        const auto disconnectMs = GetTickCount64() - disconnectStarted;
        Require(disconnectMs < 250, "Disconnect all waited for the held connection thread");
        Require(pending->cancelled && main.pendingSession_ && main.cancelledConnectionPending_,
                "Pending connection was freed before its worker finished");
        SetEvent(startup->release);
        auto pump = [] {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) continue;
                TranslateMessage(&message); DispatchMessageW(&message);
            }
        };
        const auto cancelledDeadline = GetTickCount64() + 5000;
        while (main.pendingSession_ && GetTickCount64() < cancelledDeadline) { pump(); Sleep(1); }
        Require(!main.pendingSession_ && !main.connectionThread_.joinable(),
                "Canceled connection was not reclaimed after its worker finished");
        Require(WaitForSingleObject(pending->entered, 3000) == WAIT_OBJECT_0 && pending->connected,
                "Racing successful startup was not stopped by owned background cleanup");
        pump();
        Require(IsWindow(window), "Pending connection cleanup blocked or destroyed the window");
        SetEvent(pending->release);

        session = std::make_unique<MainWindow::SessionState>();
        session->id = 502; session->mode = 3; session->name = L"held completion";
        session->connection = std::make_shared<Transport>();
        session->logger = std::make_shared<SessionLogger>();
        main.pendingSession_ = std::move(session);
        main.connectionThread_ = std::thread([announced] {
            SetEvent(announced->entered);
            WaitForSingleObject(announced->release, INFINITE);
        });
        Require(WaitForSingleObject(announced->entered, 3000) == WAIT_OBJECT_0, "Held completion did not begin");
        main.connectionResultReady_ = true;
        main.connectionResultSuccess_ = false;
        const auto completionStarted = GetTickCount64();
        main.FinishPendingConnection();
        const auto completionMs = GetTickCount64() - completionStarted;
        Require(completionMs < 250 && main.pendingSession_, "Connection notification joined an unfinished worker");
        SetEvent(announced->release);
        const auto completionDeadline = GetTickCount64() + 5000;
        while (main.pendingSession_ && GetTickCount64() < completionDeadline) { pump(); Sleep(1); }
        Require(!main.pendingSession_ && !main.connectionThread_.joinable(),
                "Connection completion did not resume after worker exit");

        session = std::make_unique<MainWindow::SessionState>();
        session->id = 501; session->mode = 1; session->name = L"held live transport";
        session->connection = active; session->logger = std::make_shared<SessionLogger>();
        main.sessions_.push_back(std::move(session));
        const auto closeStarted = GetTickCount64();
        SendMessageW(window, WM_CLOSE, 0, 0);
        const auto closeMs = GetTickCount64() - closeStarted;
        Require(closeMs < 250, "Window close waited for the held transport");
        Require(main.Closing() && IsWindow(window) && !IsWindowVisible(window),
                "Window was destroyed before the held transport was reclaimed");
        Require(WaitForSingleObject(active->entered, 3000) == WAIT_OBJECT_0, "Shutdown worker did not stop transport");
        PostMessageW(window, WM_NULL, 0, 0);
        pump();
        Require(IsWindow(window) && active->connected, "Shutdown destroyed the window while the worker was held");
        SendMessageW(window, WM_CLOSE, 0, 0);
        Require(IsWindow(window), "Repeated close destroyed the window during cleanup");
        SetEvent(active->release);
        const auto closeDeadline = GetTickCount64() + 5000;
        while (IsWindow(window) && GetTickCount64() < closeDeadline) { pump(); Sleep(1); }
        Require(!IsWindow(window) && !active->connected && main.shutdownComplete_,
                "Window or transport survived completed shutdown");
        const Json evidence{{"disconnectAllMs", disconnectMs}, {"connectionCompletionMs", completionMs},
                            {"closeHandlerMs", closeMs},
                            {"pendingStartupHeld", true}, {"transportStopHeld", true},
                            {"scope", "native window and message loop with controlled blocking transports; no hardware latency claim"}};
        std::cout << evidence.dump() << '\n';
        wchar_t directory[32768]{};
        if (GetEnvironmentVariableW(L"SERIALCTL_EVIDENCE_DIR", directory, 32768))
            std::ofstream(std::filesystem::path(directory) / L"shutdown-responsiveness.json") << evidence.dump(2);
    }
};
}
int main(int argc, char **argv) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES}; InitCommonControlsEx(&controls);
    Gdiplus::GdiplusStartupInput startup; ULONG_PTR token{}; Gdiplus::GdiplusStartup(&token, &startup, nullptr);
    HWND parent = CreateWindowExW(0,L"STATIC",L"AI device callback fixture",WS_OVERLAPPEDWINDOW,0,0,1000,700,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    int result = 0;
    try {
        const std::string_view mode = argc < 2 ? "" : argv[1];
        std::unique_ptr<serialctl::ui_test::AiTestRegistry> registry;
        if (mode == "--ai-exec-navigation" || mode == "--board-smoke-layout" || mode == "--serial-recovery") {
            registry = std::make_unique<serialctl::ui_test::AiTestRegistry>();
            serialctl::AiDeviceTestAccess::PrepareWindowFixture();
        }
        if (mode == "--serial-echo") serialctl::AiDeviceTestAccess::RunSerialEcho();
        else if (mode == "--connection-menu") serialctl::AiDeviceTestAccess::RunConnectionMenu(parent);
        else if (mode == "--log-command-ui") serialctl::AiDeviceTestAccess::RunLogCommandUi(parent);
        else if (mode == "--command-notebook-ui") serialctl::AiDeviceTestAccess::RunCommandNotebookUi(parent);
        else if (mode == "--settings-shortcuts") serialctl::AiDeviceTestAccess::RunSettingsShortcuts(parent);
        else if (mode == "--transfer-layout") serialctl::AiDeviceTestAccess::RunTransferPaneLayout(parent);
        else if (mode == "--board-smoke-layout") serialctl::AiDeviceTestAccess::RunBoardSmokeLayout(parent);
        else if (mode == "--ai-exec-navigation") serialctl::AiDeviceTestAccess::RunAiExecNavigation();
        else if (mode == "--ssh-save-layout") serialctl::AiDeviceTestAccess::RunSshSaveLayout(parent);
        else if (mode == "--serial-selector-layout") serialctl::AiDeviceTestAccess::RunSerialSelectorLayout(parent);
        else if (mode == "--serial-card-title") serialctl::AiDeviceTestAccess::RunSerialCardTitle();
        else if (mode == "--terminal-register") serialctl::AiDeviceTestAccess::RunTerminalRegisterUi(parent);
        else if (mode == "--terminal-async-paint") serialctl::AiDeviceTestAccess::RunTerminalAsyncPaint(parent);
        else if (mode == "--serial-recovery") serialctl::AiDeviceTestAccess::RunSerialRecovery();
        else if (mode == "--power-keywords") serialctl::AiDeviceTestAccess::RunPowerKeywordUi(parent);
        else serialctl::AiDeviceTestAccess::RunPowerDisconnect();
        if (mode.empty()) {
            serialctl::AiDeviceTestAccess::Run(parent);
            serialctl::AiDeviceTestAccess::RunConnections();
            serialctl::AiDeviceTestAccess::RunShutdown();
            std::cout << "[PASS] Actual desktop AI callback and asynchronous connection/shutdown lifecycle; controlled transports, no physical devices\n";
        }
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; result = 1; }
    DestroyWindow(parent); Gdiplus::GdiplusShutdown(token); return result;
}

#include "PlinkConnection.h"
#include "ChildProcess.h"
#include "PuttyHostKey.h"
#include "Win32Helpers.h"
#include "FilePaths.h"

#include <algorithm>
#include <array>
#include <utility>

namespace serialctl {

PlinkConnection::PlinkConnection(
    std::wstring host,
    std::uint16_t port,
    std::wstring username,
    std::wstring password,
    int terminalColumns,
    int terminalRows, HostKeyConfirmation confirm, bool reverifyHostKey)
    : host_(std::move(host)),
      port_(port),
      username_(std::move(username)),
      password_(std::move(password)),
      confirmHostKey_(std::move(confirm)),
      reverifyHostKey_(reverifyHostKey),
      protocol_(Protocol::Ssh),
      terminalColumns_(std::max(20, terminalColumns)),
      terminalRows_(std::max(4, terminalRows)) {}

PlinkConnection::PlinkConnection(
    std::wstring host,
    std::uint16_t port,
    int terminalColumns,
    int terminalRows,
    Protocol protocol)
    : host_(std::move(host)),
      port_(port),
      protocol_(protocol),
      terminalColumns_(std::max(20, terminalColumns)),
      terminalRows_(std::max(4, terminalRows)) {}

PlinkConnection::~PlinkConnection() {
    Stop();
    if (stopEvent_) CloseHandle(stopEvent_);
}

bool PlinkConnection::Start(DataCallback onData, StatusCallback onStatus, std::wstring& error) {
    const bool isTelnet = protocol_ == Protocol::Telnet;
    stopping_ = false;
    authenticated_ = false;
    usernamePrompt_ = !isTelnet && username_.empty();
    const bool interactive = !isTelnet && (username_.empty() || password_.empty());
    if (!stopEvent_) { error = isTelnet ? L"创建 Telnet 取消事件失败" : L"创建 SSH 取消事件失败"; return false; }
    ResetEvent(stopEvent_);
    const std::wstring plink = FindPlink();
    if (plink.empty()) {
        error = L"未找到 plink.exe。请将官方 PuTTY plink.exe 放在 serialctl.exe 同一目录。";
        return false;
    }
    bool reverify = reverifyHostKey_;
    for (int attempt = 0; attempt < (isTelnet ? 1 : 2); ++attempt) {
        hostKey_.clear();
        if (!isTelnet && !ResolvePuttyHostKey(plink, host_, port_, username_, password_,
                hostKey_, error, &cancelStarting_, confirmHostKey_, reverify, 0, interactive)) {
            return false;
        }
        passwordPipe_.Reset();
        if (!isTelnet && !password_.empty() && !passwordPipe_.Open(password_, error)) return false;

        SECURITY_ATTRIBUTES security{};
        security.nLength = sizeof(security);
        security.bInheritHandle = TRUE;
        HANDLE outputWrite = nullptr;
        HANDLE inputRead = nullptr;
        if (!CreateChildIoPipe(outputRead_, outputWrite, false) ||
            !CreateChildIoPipe(inputWrite_, inputRead, true)) {
            error = L"创建 SSH 管道失败：" + Win32ErrorMessage();
            if (outputRead_) CloseHandle(outputRead_);
            if (outputWrite) CloseHandle(outputWrite);
            if (inputRead) CloseHandle(inputRead);
            if (inputWrite_) CloseHandle(inputWrite_);
            outputRead_ = inputWrite_ = nullptr;
            return false;
        }
        if (!SetHandleInheritable(outputRead_, false,
                L"设置 SSH 输出管道读取端继承属性失败", error) ||
            !SetHandleInheritable(inputWrite_, false,
                L"设置 SSH 输入管道写入端继承属性失败", error)) {
            CloseHandle(outputRead_);
            CloseHandle(outputWrite);
            CloseHandle(inputRead);
            CloseHandle(inputWrite_);
            outputRead_ = inputWrite_ = nullptr;
            return false;
        }

        if (!CreateResizeChannel(error)) {
            CloseHandle(outputRead_);
            CloseHandle(outputWrite);
            CloseHandle(inputRead);
            CloseHandle(inputWrite_);
            outputRead_ = inputWrite_ = nullptr;
            return false;
        }

        const bool hasPuttySession = CreatePuttySession();
        std::wstring command = QuoteCommandLineArgument(plink);
        if (hasPuttySession) command += L" -load " + QuoteCommandLineArgument(puttySessionName_);
        if (isTelnet) {
            command += L" -v -telnet -no-antispoof -no-sanitise-stdout -no-sanitise-stderr -P " +
                std::to_wstring(port_);
        } else {
            command += (interactive ? L" -legacy-stdio-prompts -v -ssh -t -no-antispoof -no-sanitise-stdout -no-sanitise-stderr -P " :
                           L" -batch -v -ssh -t -no-antispoof -no-sanitise-stdout -no-sanitise-stderr -P ") +
                std::to_wstring(port_);
            if (!username_.empty()) command += L" -l " + QuoteCommandLineArgument(username_);
        }
        command += L" -serialctl-resize-event " +
            std::to_wstring(reinterpret_cast<UINT_PTR>(resizeEvent_)) +
            L" -serialctl-resize-map " +
            std::to_wstring(reinterpret_cast<UINT_PTR>(resizeMapping_));
        if (!isTelnet && !password_.empty()) {
            command += L" -pwfile " + QuoteCommandLineArgument(passwordPipe_.Name());
        }
        if (!isTelnet && !hostKey_.empty())
            command += L" -hostkey " + QuoteCommandLineArgument(hostKey_);
        command += L" " + QuoteCommandLineArgument(host_);
        std::vector<wchar_t> commandBuffer(command.begin(), command.end());
        commandBuffer.push_back(L'\0');

        // With a PTY, remote shell output stays on stdout. Keep PuTTY's local
        // verbose diagnostics separate: its accepted-shell event confirms this
        // actual interactive session, rather than merely a successful login probe.
        HANDLE diagnosticWrite = nullptr;
        if (!CreatePipe(&diagnosticRead_, &diagnosticWrite, &security, 65536) ||
            !SetHandleInheritable(diagnosticRead_, false, L"设置 SSH 诊断管道失败", error)) {
            if (diagnosticWrite) CloseHandle(diagnosticWrite);
            CloseHandle(inputRead); CloseHandle(outputWrite); Stop();
            return false;
        }
        RestrictedProcessStartup startup;
        if (!startup.Initialize(inputRead, outputWrite, diagnosticWrite,
                {resizeEvent_, resizeMapping_}, error)) {
            CloseHandle(diagnosticWrite);
            CloseHandle(diagnosticRead_); diagnosticRead_ = nullptr;
            DeletePuttySession();
            CloseResizeChannel();
            CloseHandle(inputRead);
            CloseHandle(outputWrite);
            CloseHandle(outputRead_);
            CloseHandle(inputWrite_);
            outputRead_ = inputWrite_ = nullptr;
            return false;
        }
        PROCESS_INFORMATION processInfo{};
        const BOOL created = CreateProcessW(
            plink.c_str(),
            commandBuffer.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
            nullptr,
            nullptr,
            startup.StartupInfo(),
            &processInfo);
        const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
        CloseHandle(inputRead);
        CloseHandle(outputWrite);
        CloseHandle(diagnosticWrite);

        if (!created) {
            DeletePuttySession();
            CloseResizeChannel();
            CloseHandle(diagnosticRead_); diagnosticRead_ = nullptr;
            error = L"启动 plink.exe 失败：" + Win32ErrorMessage(createError);
            CloseHandle(outputRead_);
            CloseHandle(inputWrite_);
            outputRead_ = inputWrite_ = nullptr;
            return false;
        }

        process_ = processInfo.hProcess;
        processThread_ = processInfo.hThread;
        const auto deadline = GetTickCount64() + 15000;
        std::string diagnostics;
        bool shellReady = false;
        bool hostKeyRetry = false;
        while (!shellReady) {
            passwordPipe_.Poll();
            auto drainDiagnostics = [&] {
                for (;;) {
                    DWORD available = 0;
                    if (!PeekNamedPipe(diagnosticRead_, nullptr, 0, nullptr, &available, nullptr) || !available) break;
                    std::array<char, 4096> buffer{};
                    DWORD read = 0;
                    if (!ReadFile(diagnosticRead_, buffer.data(),
                                  std::min<DWORD>(available, static_cast<DWORD>(buffer.size())), &read, nullptr) ||
                        !read)
                        break;
                    diagnostics.append(buffer.data(), read);
                    if (diagnostics.size() > 256 * 1024) break;
                }
            };
            drainDiagnostics();
            shellReady = isTelnet
                ? (diagnostics.find("Connected to ") != std::string::npos)
                : (diagnostics.find("Started a shell/command") != std::string::npos);
            if (shellReady) break;
            DWORD outputAvailable = 0;
            if ((interactive || isTelnet) && PeekNamedPipe(outputRead_, nullptr, 0, nullptr, &outputAvailable, nullptr) && outputAvailable) {
                if (isTelnet) shellReady = true;
                break;
            }
            const bool exited = WaitForSingleObject(process_, 10) != WAIT_TIMEOUT;
            if (exited) {
                drainDiagnostics();
                shellReady = isTelnet
                    ? (diagnostics.find("Connected to ") != std::string::npos)
                    : (diagnostics.find("Started a shell/command") != std::string::npos);
                if (shellReady) break;
            }
            if (diagnostics.size() > 256 * 1024 || (!isTelnet && passwordPipe_.Failed()) || cancelStarting_ ||
                GetTickCount64() >= deadline || exited) {
                const auto fatal = diagnostics.rfind("FATAL ERROR:");
                const auto detail = fatal == std::string::npos
                    ? diagnostics.substr(diagnostics.size() > 800 ? diagnostics.size() - 800 : 0)
                    : diagnostics.substr(fatal);
                const std::wstring detailWide =
                    MultiByteToWide(reinterpret_cast<const uint8_t*>(detail.data()), detail.size(), CP_UTF8);
                if (!isTelnet && !cancelStarting_ && attempt == 0 && IsPuttyHostKeyFailure(detailWide)) {
                    Stop();
                    stopping_ = false;
                    ResetEvent(stopEvent_);
                    reverify = true;
                    hostKeyRetry = true;
                    break;
                }
                if (cancelStarting_) error = isTelnet ? L"Telnet 连接已取消" : L"SSH 登录已取消";
                else if (!isTelnet && IsPuttyAuthenticationFailure(detailWide))
                    error = username_.empty()
                        ? L"SSH 认证失败。服务器可能要求用户名；请填写用户名或检查已配置的认证方式。"
                        : L"SSH 认证失败，请检查用户名、密码或服务器认证方式。";
                else
                    error = (isTelnet ? L"Telnet 会话未成功建立：" : L"SSH 会话未成功建立：") + detailWide;
                Stop();
                return false;
            }
        }
        if (!hostKeyRetry) { authenticated_ = shellReady; break; }
    }
    onData_ = std::move(onData);
    onStatus_ = std::move(onStatus);
    connected_ = true;
    diagnosticThread_ = std::thread(&PlinkConnection::DiagnosticLoop, this);
    readThread_ = std::thread(&PlinkConnection::ReadLoop, this);
    if (onStatus_) {
        onStatus_(isTelnet ? (L"Telnet 已连接：" + host_ + L":" + std::to_wstring(port_))
                           : ((authenticated_ ? L"SSH 已登录：" : L"SSH 登录中：") + host_ + L":" + std::to_wstring(port_)),
                  false);
    }
    return true;
}

void PlinkConnection::Stop() {
    // Signal before taking any I/O mutex. Both overlapped operations observe
    // this persistent event even if cancellation races their submission.
    stopping_ = true;
    connected_ = false;
    if (stopEvent_) SetEvent(stopEvent_);
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        if (HANDLE writeHandle = std::exchange(inputWrite_, nullptr)) {
            CloseHandle(writeHandle);
        }
    }

    if (process_) {
        if (WaitForSingleObject(process_, 100) == WAIT_TIMEOUT) {
            TerminateProcess(process_, 0);
            WaitForSingleObject(process_, 1000);
        }
    }

    if (readThread_.joinable()) readThread_.join();
    if (diagnosticThread_.joinable()) diagnosticThread_.join();
    if (diagnosticRead_) { CloseHandle(diagnosticRead_); diagnosticRead_ = nullptr; }

    // 5) Only now release the handles the reader thread may have been using.
    if (outputRead_) {
        CloseHandle(outputRead_);
        outputRead_ = nullptr;
    }
    if (processThread_) {
        CloseHandle(processThread_);
        processThread_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        if (process_) {
            CloseHandle(process_);
            process_ = nullptr;
        }
    }
    CloseResizeChannel();
    DeletePuttySession();
    passwordPipe_.Reset();
    if (!authenticationInput_.empty()) SecureZeroMemory(authenticationInput_.data(), authenticationInput_.size());
    authenticationInput_.clear();
    authenticationLastWasCr_ = false;
    authenticated_ = false;
    onData_ = {};
    onStatus_ = {};
}

Bytes PlinkConnection::PrepareInput(const Bytes& data) {
    if (!authenticated_ && usernamePrompt_ &&
        std::any_of(data.begin(), data.end(), [](auto c) { return c == '\r' || c == '\n'; }))
        usernamePrompt_ = false;
    return data;
}

bool PlinkConnection::Send(const Bytes& data, std::wstring& error) {
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!connected_ || !inputWrite_) {
        error = L"SSH 尚未连接";
        return false;
    }
    Bytes send = data;
    const bool authInput = !authenticated_;
    if (authInput) {
        send.clear();
        for (auto c : data) {
            if (c == '\n' && authenticationLastWasCr_) { authenticationLastWasCr_ = false; continue; }
            authenticationLastWasCr_ = c == '\r';
            if (c == '\r' || c == '\n') {
                send.insert(send.end(), authenticationInput_.begin(), authenticationInput_.end());
                send.push_back('\n');
                if (!authenticationInput_.empty()) SecureZeroMemory(authenticationInput_.data(), authenticationInput_.size());
                authenticationInput_.clear();
                usernamePrompt_ = false;
            } else if (c == '\b' || c == 127) {
                if (!authenticationInput_.empty()) { authenticationInput_.back() = 0; authenticationInput_.pop_back(); }
            } else if (c >= 32 && authenticationInput_.size() < 4096) authenticationInput_.push_back(c);
        }
    }
    size_t offset = 0;
    while (offset < send.size()) {
        DWORD written = 0;
        if (!writeIo_.Transfer(inputWrite_, send.data() + offset,
                static_cast<DWORD>(send.size() - offset), true, stopEvent_, written) || !written) {
            if (authInput && !send.empty()) SecureZeroMemory(send.data(), send.size());
            error = L"SSH 写入失败，执行状态未知：" + Win32ErrorMessage();
            return false;
        }
        offset += written;
    }
    if (authInput && !send.empty()) SecureZeroMemory(send.data(), send.size());
    return true;
}

bool PlinkConnection::IsConnected() const {
    return connected_.load();
}

void PlinkConnection::ResizeTerminal(int columns, int rows) {
    std::lock_guard<std::mutex> lock(resizeMutex_);
    terminalColumns_ = std::max(20, columns);
    terminalRows_ = std::max(4, rows);
    if (!resizeState_ || !resizeEvent_) return;
    InterlockedExchange(&resizeState_[0], terminalColumns_);
    InterlockedExchange(&resizeState_[1], terminalRows_);
    SetEvent(resizeEvent_);
}

void PlinkConnection::DiagnosticLoop() {
    std::array<char, 4096> bytes{};
    std::string tail;
    DWORD read = 0;
    while (!stopping_ && ReadFile(diagnosticRead_, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) && read) {
        tail.append(bytes.data(), read);
        if (protocol_ == Protocol::Ssh && !authenticated_ && tail.find("Started a shell/command") != std::string::npos) {
            authenticated_ = true;
            if (onStatus_) onStatus_(L"SSH 已登录", false);
        }
        if (tail.size() > 8192) tail.erase(0, tail.size()-8192);
        const auto fatal = tail.find("FATAL ERROR:");
        if (fatal != std::string::npos && onStatus_) {
            auto detail = tail.substr(fatal);
            onStatus_(MultiByteToWide(reinterpret_cast<const uint8_t*>(detail.data()), detail.size(), CP_UTF8), true);
            tail.clear();
        }
    }
}
void PlinkConnection::ReadLoop() {
    std::array<std::uint8_t, 4096> buffer{};
    while (!stopping_) {
        DWORD read = 0;
        if (!readIo_.Transfer(outputRead_, buffer.data(), static_cast<DWORD>(buffer.size()), false, stopEvent_, read) || read == 0) {
            break;
        }
        if (onData_) {
            onData_(Bytes(buffer.begin(), buffer.begin() + read));
        }
    }
    connected_ = false;
    if (!stopping_ && onStatus_) {
        DWORD exitCode = 0;
        if (process_) {
            GetExitCodeProcess(process_, &exitCode);
        }
        onStatus_((protocol_ == Protocol::Telnet ? L"Telnet 进程已结束，退出码 " : L"SSH 进程已结束，退出码 ") +
                      std::to_wstring(exitCode), exitCode != 0);
    }
}

std::wstring PlinkConnection::FindPlink() {
    std::wstring directory = ModuleFilePath();
    if (directory.empty()) return {};
    const size_t slash = directory.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        directory.resize(slash + 1);
    } else {
        directory.clear();
    }
    const std::wstring candidate = ExtendedFilePath(directory + L"plink.exe");
    return !candidate.empty() && GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES ? candidate : std::wstring{};
}

bool PlinkConnection::CreateResizeChannel(std::wstring& error) {
    CloseResizeChannel();
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    resizeEvent_ = CreateEventW(&security, FALSE, FALSE, nullptr);
    resizeMapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &security,
        PAGE_READWRITE, 0, sizeof(LONG) * 2, nullptr);
    if (resizeEvent_ && resizeMapping_) {
        resizeState_ = static_cast<volatile LONG*>(MapViewOfFile(
            resizeMapping_, FILE_MAP_WRITE, 0, 0, sizeof(LONG) * 2));
    }
    if (!resizeEvent_ || !resizeMapping_ || !resizeState_) {
        error = L"创建 SSH 终端尺寸通道失败：" + Win32ErrorMessage();
        CloseResizeChannel();
        return false;
    }
    InterlockedExchange(&resizeState_[0], terminalColumns_);
    InterlockedExchange(&resizeState_[1], terminalRows_);
    return true;
}

void PlinkConnection::CloseResizeChannel() {
    std::lock_guard<std::mutex> lock(resizeMutex_);
    if (resizeState_) {
        UnmapViewOfFile(const_cast<LONG*>(resizeState_));
        resizeState_ = nullptr;
    }
    if (resizeMapping_) {
        CloseHandle(resizeMapping_);
        resizeMapping_ = nullptr;
    }
    if (resizeEvent_) {
        CloseHandle(resizeEvent_);
        resizeEvent_ = nullptr;
    }
}

bool PlinkConnection::CreatePuttySession() {
    puttySessionName_ = L"SerialCtl-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(reinterpret_cast<UINT_PTR>(this));
    const std::wstring path = L"Software\\SimonTatham\\PuTTY\\Sessions\\" + puttySessionName_;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        puttySessionName_.clear();
        return false;
    }
    const DWORD width = static_cast<DWORD>(terminalColumns_);
    const DWORD height = static_cast<DWORD>(terminalRows_);
    const DWORD keepalive=1, pingInterval=0;
    static const wchar_t terminalType[] = L"xterm-256color";
    const bool success =
        RegSetValueExW(key, L"TCPKeepalives", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&keepalive), sizeof(keepalive)) == ERROR_SUCCESS &&
        RegSetValueExW(key, L"PingInterval", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&pingInterval), sizeof(pingInterval)) == ERROR_SUCCESS &&
        RegSetValueExW(key, L"PingIntervalSecs", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&pingInterval), sizeof(pingInterval)) == ERROR_SUCCESS &&
        RegSetValueExW(key, L"TermWidth", 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&width), sizeof(width)) == ERROR_SUCCESS &&
        RegSetValueExW(key, L"TermHeight", 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&height), sizeof(height)) == ERROR_SUCCESS &&
        RegSetValueExW(key, L"TerminalType", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(terminalType), sizeof(terminalType)) == ERROR_SUCCESS;
    RegCloseKey(key);
    if (!success) DeletePuttySession();
    return success;
}

void PlinkConnection::DeletePuttySession() {
    if (puttySessionName_.empty()) return;
    const std::wstring path = L"Software\\SimonTatham\\PuTTY\\Sessions\\" + puttySessionName_;
    RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str());
    puttySessionName_.clear();
}

} // namespace serialctl

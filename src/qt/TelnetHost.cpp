// Isolate the original Windows transport and decoder from Qt's UI thread.
// Binary stdin framing is defined in SessionProtocol.h.
// stdout: decoded UTF-8. stderr: connection state and diagnostics.
#include "SerialConnection.h"
#include "SshVault.h"
#include "SftpBridge.h"
#include "SerialPorts.h"
#include "CmdConnection.h"
#include "CmdConsoleBridge.h"
#include "QueuedConnection.h"
#include "PlinkConnection.h"
#include "TerminalDecoder.h"
#include "SessionProtocol.h"
#include "NotebookRun.h"
#include "LogHost.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <cwchar>
#include <shellapi.h>

using namespace serialctl;

struct SshLogin {
    serialctl::qt::SshVault vault;
    SftpController::Endpoint endpoint;
    bool save;
    void clear() {
        auto& password = endpoint.password;
        if (!password.empty()) SecureZeroMemory(password.data(), password.size()*sizeof(wchar_t));
        password.clear();
    }
    ~SshLogin() { clear(); }
};

static bool confirmIdentity(const HostKeyChallenge& challenge) {
    if (challenge.reason == HostKeyReason::FirstConnection && challenge.previousFingerprint.empty())
        return true;
    nlohmann::json keys = {{"old", WideToMultiByte(challenge.previousFingerprint, CP_UTF8)},
                           {"next", WideToMultiByte(challenge.fingerprint, CP_UTF8)}};
    std::fprintf(stderr, "VERIFY %s\n", keys.dump().c_str());
    std::fflush(stderr);
    return std::fgetc(stdin) == 'Y';
}

static int run(std::unique_ptr<IConnection> transport, bool cmd = false, SshLogin* login = nullptr) {
    TerminalDecoder decoder;
    QueuedConnection connection(std::move(transport));
    std::wstring error;
    const auto receive = [&](const Bytes& bytes) {
        auto text = WideToMultiByte(decoder.Decode(bytes, cmd ? connection.OutputCodePage() : CP_UTF8), CP_UTF8);
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fflush(stdout);
    };
    const bool serial = dynamic_cast<SerialConnection*>(connection.Transport()) != nullptr;
    const auto status = [&connection, serial](const std::wstring& message, bool failed) {
        if (failed || !connection.Transport()->IsConnected()) {
            // SerialDevice reports recoverable line errors while the queue remains connected.
            const bool warning = serial && connection.IsConnected();
            std::fprintf(stderr, "%s %s\n", warning ? "WARN" : "ERROR", WideToMultiByte(message, CP_UTF8).c_str());
            std::fflush(stderr);
        }
    };
    if (!connection.Start(receive, status, error)) {
        if (login && IsPuttyAuthenticationFailure(error)) std::fputs("AUTH_FAILED\n", stderr);
        else status(error, true);
        return 1;
    }
    bool saveFailed = false;
    if (login) {
        if (!connection.IsAuthenticated()) return 1;
        if (login->save) saveFailed = !login->vault.save(login->endpoint.password);
    }
    std::fputs("CONNECTED\n", stderr);
    if (saveFailed) std::fputs("SAVE_FAILED\n", stderr);
    std::fflush(stderr);
    namespace wire = serialctl::qt::protocol;
    serialctl::qt::NotebookRun notebook(connection, cmd, login != nullptr);
    serialctl::qt::SftpBridge sftp;
    std::uint32_t length;
    while (std::fread(&length, sizeof length, 1, stdin) == 1) {
        if (login && length == wire::Sftp) {
            std::uint32_t size;
            if (std::fread(&size, sizeof size, 1, stdin) != 1 || size > 1024 * 1024) return 2;
            std::string request(size, '\0');
            if (std::fread(request.data(), 1, size, stdin) != size || !connection.IsAuthenticated()) break;
            sftp.handle(request, login->endpoint);
            continue;
        }
        if (cmd && length == wire::Interrupt) {
            if (connection.Interrupt(error)) {
                notebook.stop();
                std::fputs("INTERRUPTED\n", stderr);
            } else std::fprintf(stderr, "REJECT %s\n", WideToMultiByte(error, CP_UTF8).c_str());
            std::fflush(stderr);
            continue;
        }
        if (length == wire::Begin || length == wire::BeginRepeat) {
            std::uint32_t request[4];
            if (std::fread(request, sizeof request, 1, stdin) != 1 || request[3] > wire::MaxDocument) return 2;
            Bytes data(request[3]);
            if (std::fread(data.data(), 1, data.size(), stdin) != data.size()) break;
            notebook.begin(MultiByteToWide(data.data(), data.size(), CP_UTF8), request[0], request[1], request[2],
                           length == wire::BeginRepeat);
            continue;
        }
        if (length == wire::Next) { notebook.next(); continue; }
        if (length == wire::Stop) { notebook.stop(); continue; }
        if (length == wire::Resize) {
            std::uint32_t grid[2];
            if (std::fread(grid, sizeof grid, 1, stdin) != 1) break;
            connection.ResizeTerminal(grid[0], grid[1]);
            continue;
        }
        if (cmd) {
            std::uint32_t sizes[2];
            if (length != wire::CmdSubmit || std::fread(sizes, sizeof sizes, 1, stdin) != 1 ||
                !sizes[0] || sizes[0] > 1024 * 1024 || sizes[1] > 1024 * 1024) return 2;
            Bytes payload(sizes[0] + sizes[1]);
            if (std::fread(payload.data(), 1, payload.size(), stdin) != payload.size()) break;
            const auto lines = MultiByteToWide(payload.data(), sizes[0], CP_UTF8);
            const auto tail = MultiByteToWide(payload.data() + sizes[0], sizes[1], CP_UTF8);
            const auto page = connection.InputCodePage();
            auto data = serialctl::qt::cmdInput(lines, page);
            // Validate incomplete clipboard text too, before any prefix can run.
            if (!tail.empty() && serialctl::qt::cmdInput(lines + tail + L"\r\n", page).empty()) data.clear();
            if (data.empty()) error = L"当前 CMD 代码页无法表示输入或命令过长";
            if (!data.empty() && connection.Send(data, error)) std::fputs("SUBMITTED\n", stderr);
            else std::fprintf(stderr, "REJECT %s\n", WideToMultiByte(error, CP_UTF8).c_str());
            std::fflush(stderr);
            continue;
        }
        if (length > 1024 * 1024) return 2;
        Bytes data(length);
        if (std::fread(data.data(), 1, length, stdin) != length) break;
        if (!connection.Send(data, error)) {
            status(error, true);
            break;
        }
    }
    return 0;
}

static int listPorts() {
    auto list = nlohmann::json::array();
    for (const auto& info : EnumerateSerialPorts()) {
        list.push_back({{"name", WideToMultiByte(info.port, CP_UTF8)},
                        {"label", WideToMultiByte(SerialPortDisplayName(info), CP_UTF8)}});
    }
    const auto json = list.dump();
    return std::fwrite(json.data(), 1, json.size(), stdout) == json.size() ? 0 : 1;
}

static int openSerial(wchar_t** args) {
    SerialSettings config;
    config.portName = args[2];
    if (config.portName.rfind(L"COM", 0) != 0 || config.portName.size() <= 3 ||
        config.portName.find_first_not_of(L"0123456789", 3) != std::wstring::npos) return 2;
    unsigned long values[5]{};
    for (int i = 0; i < 5; ++i) {
        const std::wstring field(args[i + 3]);
        if (field.empty() || field.find_first_not_of(L"0123456789") != std::wstring::npos) return 2;
        values[i] = std::wcstoul(field.c_str(), nullptr, 10);
    }
    if (!values[0] || values[0] > INT_MAX || values[1] < 5 || values[1] > 8 ||
        values[2] > 2 || values[3] > 2 || values[4] > 2) return 2;
    config.baudRate = values[0];
    config.dataBits = static_cast<BYTE>(values[1]);
    config.parity = static_cast<BYTE>(values[2]);
    config.stopBits = static_cast<BYTE>(values[3]);
    config.flowControl = values[4];
    return run(std::make_unique<SerialConnection>(config));
}

static int openSsh(wchar_t** args) {
    const std::wstring host = args[2], user = args[4];
    const auto port = std::wcstol(args[3], nullptr, 10);
    if (host.empty() || host.front() == L'-' || host.size() > 253 ||
        host.find_first_of(L" \r\n\t@") != std::wstring::npos ||
        port < 1 || port > 65535 || user.empty() || user.size() > 128) return 2;
    SshLogin login{{host, static_cast<unsigned>(port), user}, {host, static_cast<unsigned short>(port), user, {}}, std::wstring(args[7]) == L"1"};
    std::uint32_t size = 0;
    if (std::fread(&size, sizeof size, 1, stdin) != 1 || size > 4096) return 2;
    if (size) {
        Bytes bytes(size);
        const bool complete = std::fread(bytes.data(), 1, size, stdin) == size;
        if (complete) login.endpoint.password = MultiByteToWide(bytes.data(), bytes.size(), CP_UTF8);
        SecureZeroMemory(bytes.data(), bytes.size());
        if (!complete || login.endpoint.password.empty()) return 2;
    } else if (!login.save || !login.vault.load(login.endpoint.password)) {
        std::fputs("NEED_PASSWORD\n", stderr);
        return 1;
    }
    if (login.endpoint.password.find_first_of(L"\r\n") != std::wstring::npos ||
        login.endpoint.password.find(L'\0') != std::wstring::npos) return 2;
    return run(std::make_unique<PlinkConnection>(host, static_cast<unsigned short>(port), user, login.endpoint.password,
        int(std::wcstol(args[5], nullptr, 10)), int(std::wcstol(args[6], nullptr, 10)), confirmIdentity), false, &login);
}

int main() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 2;
    if (count == 2 && std::wstring(args[1]) == L"--serialctl-cmd-bridge")
        return RunCmdConsoleBridge();
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    if (count == 4 && std::wstring(args[1]) == L"--continuous-log")
        return serialctl::qt::runLogHost(args[2], args[3]);
    if (count == 8 && std::wstring(args[1]) == L"--ssh") return openSsh(args);
    if (count == 5 && std::wstring(args[1]) == L"--forget-ssh") {
        serialctl::qt::SshVault vault(args[2], std::wcstoul(args[3], nullptr, 10), args[4]);
        if (!vault.forget()) return 1;
    }
    if ((count == 2 && std::wstring(args[1]) == L"--ssh-history") ||
        (count == 5 && std::wstring(args[1]) == L"--forget-ssh")) {
        const auto json = serialctl::qt::SshVault::history().dump();
        return std::fwrite(json.data(), 1, json.size(), stdout) == json.size() ? 0 : 1;
    }
    if (count == 2 && std::wstring(args[1]) == L"--ports") return listPorts();
    if (count == 8 && std::wstring(args[1]) == L"--serial") return openSerial(args);
    if (count == 2 && std::wstring(args[1]) == L"--cmd") {
        LocalFree(args);
        return run(std::make_unique<CmdConnection>(), true);
    }
    if (count != 5) return 2;
    const auto cols = std::wcstol(args[3], nullptr, 10);
    const auto rows = std::wcstol(args[4], nullptr, 10);
    if (cols < 1 || cols > 32767 || rows < 1 || rows > 32767) return 2;
    const auto port = std::wcstol(args[2], nullptr, 10);
    if (port < 1 || port > 65535) return 2;
    WSADATA startup{};
    if (WSAStartup(MAKEWORD(2, 2), &startup)) return 1;
    const int result = run(std::make_unique<PlinkConnection>(args[1], static_cast<unsigned short>(port),
                                                              cols, rows, PlinkConnection::Protocol::Telnet));
    LocalFree(args);
    WSACleanup();
    return result;
}

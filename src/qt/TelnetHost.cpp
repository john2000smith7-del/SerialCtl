// Isolate the original Windows transport and decoder from Qt's UI thread.
// Binary stdin framing is defined in SessionProtocol.h.
// stdout: decoded UTF-8. stderr: connection state and diagnostics.
#include "SerialConnection.h"
#include "SerialShareHost.h"
#include "TftpHost.h"
#include "KeywordEndpoint.h"
#include "DeviceEndpoint.h"
#include "BoardEndpoint.h"
#include "SharedSerialConnection.h"
#include <ws2tcpip.h>
#include "SshVault.h"
#include "SftpBridge.h"
#include "TransferBridge.h"
#include "XferEngine.h"
#include "SerialPorts.h"
#include "CmdConnection.h"
#include "CmdConsoleBridge.h"
#include "TerminalHostEntry.h"
#include "QueuedConnection.h"
#include "PlinkConnection.h"
#include "TerminalDecoder.h"
#include "SessionProtocol.h"
#include "NotebookRun.h"
#include "LogHost.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <mutex>
#include <cwchar>
#include <shellapi.h>

using namespace serialctl;

struct SshLogin {
    serialctl::qt::SshVault vault;
    SftpController::Endpoint endpoint;
    bool save = false;
    bool skipVault = false;
    bool passwordProvided = false;
    bool fromVault = false;
    bool interactiveAuth = false;
    std::mutex mutex;
    bool announced = false;
    bool lateAuthenticated = false;
    std::string userBuf;
    std::string passBuf;
    std::string submittedUser;
    std::string submittedPass;
    bool lastWasCr = false;

    static void wipe(std::string& s) {
        if (!s.empty()) SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
    static void wipe(std::wstring& s) {
        if (!s.empty()) SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
        s.clear();
    }
    void clearPending() {
        wipe(userBuf);
        wipe(passBuf);
        wipe(submittedUser);
        wipe(submittedPass);
        lastWasCr = false;
    }
    // Mirror PlinkConnection::Send's interactive line buffering so once PuTTY
    // confirms "Started a shell/command", SFTP and remote diff can reuse the
    // session credentials in memory without saving them to disk.
    bool recordInteractiveBytes(const Bytes& data, bool isUsernamePrompt) {
        std::lock_guard<std::mutex> lock(mutex);
        bool erasedUserChar = false;
        bool inUser = isUsernamePrompt;
        for (auto c : data) {
            if (c == '\n' && lastWasCr) { lastWasCr = false; continue; }
            lastWasCr = (c == '\r');
            if (c == '\r' || c == '\n') {
                if (inUser) {
                    wipe(submittedUser);
                    submittedUser = userBuf;
                    wipe(userBuf);
                    inUser = false;
                } else {
                    wipe(submittedPass);
                    submittedPass = passBuf;
                    wipe(passBuf);
                }
            } else if (c == '\b' || c == 127) {
                auto& buf = inUser ? userBuf : passBuf;
                if (!buf.empty()) {
                    buf.back() = '\0';
                    buf.pop_back();
                    if (inUser) erasedUserChar = true;
                }
            } else if (c >= 32) {
                auto& buf = inUser ? userBuf : passBuf;
                if (buf.size() < 4096) buf.push_back(static_cast<char>(c));
            }
        }
        return erasedUserChar;
    }
    std::string promoteInteractiveLocked() {
        if (endpoint.username.empty() && !submittedUser.empty()) {
            endpoint.username = MultiByteToWide(
                reinterpret_cast<const std::uint8_t*>(submittedUser.data()), submittedUser.size(), CP_UTF8);
        }
        if (endpoint.password.empty() && !submittedPass.empty()) {
            endpoint.password = MultiByteToWide(
                reinterpret_cast<const std::uint8_t*>(submittedPass.data()), submittedPass.size(), CP_UTF8);
        }
        clearPending();
        return WideToMultiByte(endpoint.username, CP_UTF8);
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex);
        clearPending();
        wipe(endpoint.password);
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

#include "AuditHost.h"
static int run(std::unique_ptr<IConnection> transport, bool cmd = false, SshLogin* login = nullptr) {
    serialctl::qt::AuditHost audit;
    TerminalDecoder decoder;
    serialctl::qt::TextOptions options;
    options.ending = cmd ? 2 : login ? 1 : 0;
    std::mutex decodeMutex, stdoutMutex;
    std::wstring startWarning;
    serialctl::qt::RawTrace trace;
    serialctl::qt::SerialEndpoint endpoint;
    serialctl::qt::KeywordEndpoint keywords;
    auto owner = std::make_shared<QueuedConnection>(std::move(transport));
    auto& connection = *owner;
    serialctl::qt::DeviceEndpoint device;
    serialctl::qt::BoardEndpoint board;
    struct CancelKeywords { serialctl::qt::KeywordEndpoint& run; ~CancelKeywords() { run.cancel(); } } cancelKeywords{keywords};
    const bool serial = dynamic_cast<SerialConnection*>(connection.Transport()) != nullptr;
    const bool shared = dynamic_cast<SharedSerialConnection*>(connection.Transport()) != nullptr;
    wchar_t initial[16]{};
    const auto count = GetEnvironmentVariableW(L"SERIALCTL_QT_PAGE", initial, 16);
    if (count && count < 16) {
        const auto requested = std::wcstoul(initial, nullptr, 10);
        if (requested == 936 || requested == 20936) options.page = serialctl::qt::TextOptions::resolve(requested);
        else if (requested == 0 && (serial || shared)) options.page = TerminalDecoder::AutoChineseCodePage;
    }
    struct Detach { serialctl::qt::SerialEndpoint& endpoint; ~Detach() { endpoint.detach(); } } detach{endpoint};
    std::wstring error;
    const auto writeStdout = [&](const std::wstring& decoded) {
        if (decoded.empty()) return;
        const auto text = WideToMultiByte(decoded, CP_UTF8);
        std::lock_guard<std::mutex> lock(stdoutMutex);
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fflush(stdout);
    };
    const auto receive = [&](const Bytes& bytes) {
        device.receiveRaw(bytes, owner);
        keywords.feed(bytes);
        trace.record("RX", bytes);
        if (serial) endpoint.output(bytes);
        const auto cmdPage = cmd ? connection.OutputCodePage() : 0;
        std::wstring decoded;
        unsigned detectedChanged = 0;
        {
            std::lock_guard<std::mutex> lock(decodeMutex);
            decoded = decoder.Decode(bytes, cmd ? cmdPage : options.page);
            if (!cmd && options.page == TerminalDecoder::AutoChineseCodePage) {
                const unsigned detected = decoder.DetectedCodePage();
                if (options.detectedPage.exchange(detected) != detected) detectedChanged = detected;
            }
        }
        if (detectedChanged) {
            std::fprintf(stderr, "ENCODING %u\n", detectedChanged);
            std::fflush(stderr);
        }
        device.receive(decoded);
        writeStdout(decoded);
    };
    if (shared) options.maxBytes = 65536;
    const auto status = [&connection, serial, shared, login, &startWarning](const std::wstring& message, bool failed) {
        // The gateway can recover synchronously during Start by subscribing at the current cursor.
        if (shared && !failed && message.rfind(L"HISTORY_GAP", 0) == 0) {
            startWarning = message;
            return;
        }
        if (login && !failed && message == L"SSH 已登录") {
            std::string resolvedUser;
            bool emitNow = false;
            {
                std::lock_guard<std::mutex> lock(login->mutex);
                resolvedUser = login->promoteInteractiveLocked();
                if (login->announced) emitNow = true;
                else login->lateAuthenticated = true;
            }
            if (emitNow) {
                const auto payload = nlohmann::json({{"user", resolvedUser}}).dump();
                std::fprintf(stderr, "AUTHENTICATED %s\n", payload.c_str());
                std::fflush(stderr);
            }
            return;
        }
        if (failed || !connection.Transport()->IsConnected()) {
            // SerialDevice reports recoverable line errors while the queue remains connected.
            const bool warning = serial && connection.IsConnected();
            std::fprintf(stderr, "%s %s\n", warning ? "WARN" : "ERROR", WideToMultiByte(message, CP_UTF8).c_str());
            std::fflush(stderr);
        }
    };
    if (!connection.Start(receive, status, error)) {
        if (login && (login->passwordProvided || login->fromVault) && IsPuttyAuthenticationFailure(error))
            std::fputs("AUTH_FAILED\n", stderr);
        else status(error, true);
        return 1;
    }
    bool saveFailed = false;
    bool initialAuthenticated = true;
    if (login) {
        std::lock_guard<std::mutex> lock(login->mutex);
        initialAuthenticated = connection.IsAuthenticated() || login->lateAuthenticated;
        login->announced = true;
        if (initialAuthenticated) {
            login->promoteInteractiveLocked();
            if (login->save && login->passwordProvided && !login->endpoint.username.empty())
                saveFailed = !login->vault.save(login->endpoint.password);
        } else {
            login->interactiveAuth = true;
        }
    }
    audit.start(serial ? "serial" : shared ? "shared" : cmd ? "cmd" : login ? "ssh" : "telnet");
    std::fputs(initialAuthenticated ? "CONNECTED\n" : "LOGIN_PENDING\n", stderr);
    if (!startWarning.empty()) std::fprintf(stderr, "WARN %s\n", WideToMultiByte(startWarning, CP_UTF8).c_str());
    if (saveFailed) std::fputs("SAVE_FAILED\n", stderr);
    std::fflush(stderr);
    namespace wire = serialctl::qt::protocol;
    serialctl::qt::NotebookRun notebook(connection, cmd, options, trace,
        writeStdout, [&](const std::wstring& decoded) { device.receive(decoded); });
    serialctl::qt::SftpBridge sftp;
    serialctl::qt::TransferBridge transfer;
    std::uint32_t length;
    while (std::fread(&length, sizeof length, 1, stdin) == 1) {
        if (length == wire::ClearAudit) {
            std::fputs(audit.clear() ? "AUDIT OK\n" : "AUDIT ERROR\n", stderr);
            std::fflush(stderr);
            continue;
        }
        if ((serial && length == wire::Share) || length == wire::Keyword || ((serial || shared) && length == wire::Board) || length == wire::Device) {
            std::uint32_t size;
            if (std::fread(&size, sizeof size, 1, stdin) != 1 || !size || size > 1024 * 1024) return 2;
            std::string data(size, 0);
            if (std::fread(data.data(), 1, size, stdin) != size) return 2;
            if (length == wire::Board) {
                board.handle(Json::parse(data),connection,receive,notebook.running());
            } else if (length == wire::Device) {
                device.handle(Json::parse(data),owner,cmd ? 4 : login ? 0 : serial ? 1 : shared ? 3 : 2,
                              options,notebook.running(), writeStdout);
            } else if (length == wire::Keyword) {
                auto keywordOptions = options;
                if (login) keywordOptions.ending = 0; // Win32 CreatePowerKeywordRun uses CR for SSH.
                keywords.handle(Json::parse(data), owner, keywordOptions, cmd);
            } else endpoint.handle(Json::parse(data), owner);
            continue;
        }
        if (length == wire::TraceStart || length == wire::TraceStop) {
            trace.enable(length == wire::TraceStart);
            continue;
        }
        if (length == wire::Options) {
            std::uint32_t fields[3];
            if (std::fread(fields, sizeof fields, 1, stdin) != 1 || fields[1] > 3 || fields[2] > 1 ||
                !(fields[0] == CP_UTF8 || fields[0] == 936 || fields[0] == 20936 || ((cmd || serial || shared) && !fields[0]))) return 2;
            const unsigned page = (!cmd && (serial || shared) && !fields[0])
                ? TerminalDecoder::AutoChineseCodePage
                : serialctl::qt::TextOptions::resolve(fields[0]);
            const auto ending = cmd ? 2u : login ? 1u : fields[1];
            if (page != options.page || options.ending != ending) keywords.cancel();
            if (cmd) connection.OverrideTextCodePage(page);
            {
                std::lock_guard<std::mutex> lock(decodeMutex);
                if (page != options.page) {
                    decoder.Reset();
                    options.detectedPage.store(CP_UTF8);
                }
                options.page = page;
            }
            options.ending = ending;
            options.echo = !cmd && fields[2];
            continue;
        }
        if (!cmd && (length == wire::Text || length == wire::Paste)) {
            std::uint32_t size;
            if (std::fread(&size, sizeof size, 1, stdin) != 1 || !size || size > 1024 * 1024) return 2;
            Bytes input(size), bytes;
            if (std::fread(input.data(), 1, size, stdin) != size) return 2;
            const auto text = MultiByteToWide(input.data(), input.size(), CP_UTF8);
            if (!serialctl::qt::TextOptions::encode(text, options.effectivePage(), bytes)) {
                if (!input.empty()) SecureZeroMemory(input.data(), input.size());
                std::fputs("WARN 当前编码无法无损表示输入，未发送\n", stderr);
                std::fflush(stderr);
                continue;
            }
            const bool sshAuthInput = login && !connection.IsAuthenticated();
            const bool sshUserPrompt = sshAuthInput && connection.IsUsernamePrompt();
            if (length == wire::Paste && !sshAuthInput) {
                const std::string before = "\033[200~", after = "\033[201~";
                bytes.insert(bytes.begin(), before.begin(), before.end());
                bytes.insert(bytes.end(), after.begin(), after.end());
            }
            if (bytes.size() > options.maxBytes) {
                if (!input.empty()) SecureZeroMemory(input.data(), input.size());
                if (!bytes.empty()) SecureZeroMemory(bytes.data(), bytes.size());
                std::fputs("WARN 共享串口单次最多发送 65536 字节，未发送\n", stderr);
                std::fflush(stderr);
                continue;
            }
            if (sshAuthInput) login->recordInteractiveBytes(bytes, sshUserPrompt);
            const bool sent = connection.Send(bytes, error);
            if (sshAuthInput) {
                if (!input.empty()) SecureZeroMemory(input.data(), input.size());
                if (!bytes.empty()) SecureZeroMemory(bytes.data(), bytes.size());
            }
            if (!sent) {
                status(error, true);
                if (serial && connection.IsConnected()) continue;
                break;
            }
            if (serial || shared) audit.sent(bytes.size());
            if (!sshAuthInput) trace.record("TX", bytes);
            if (sshAuthInput) {
                const auto newline = text.find_first_of(L"\r\n");
                // Never echo password prompts or multi-line username+password pastes.
                if (sshUserPrompt && (newline == std::wstring::npos || newline + 1 == text.size())) {
                    std::wstring display = text;
                    if (!display.empty() && display.back() == L'\r') display += L'\n';
                    serialctl::qt::TextOptions::show(display);
                }
            } else if (options.echo) {
                serialctl::qt::TextOptions::show(text);
            }
            continue;
        }
        if ((login && length == wire::Sftp) || ((serial || shared) && length == wire::Transfer)) {
            std::uint32_t size;
            if (std::fread(&size, sizeof size, 1, stdin) != 1 || size > 1024 * 1024) return 2;
            std::string request(size, '\0');
            if (std::fread(request.data(), 1, size, stdin) != size) break;
            if (!connection.IsAuthenticated()) continue;
            if (login) {
                SftpController::Endpoint sftpEndpoint;
                {
                    std::lock_guard<std::mutex> lock(login->mutex);
                    if (login->save && !login->skipVault && !login->interactiveAuth && !login->endpoint.username.empty()) {
                        std::wstring latest;
                        if (login->vault.load(latest) && !latest.empty()) login->endpoint.password = std::move(latest);
                        if (!latest.empty()) SecureZeroMemory(latest.data(), latest.size() * sizeof(wchar_t));
                    }
                    sftpEndpoint = login->endpoint;
                }
                sftp.handle(request, sftpEndpoint);
                if (!sftpEndpoint.password.empty())
                    SecureZeroMemory(sftpEndpoint.password.data(), sftpEndpoint.password.size() * sizeof(wchar_t));
            }
            else transfer.handle(request, owner);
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
            device.resize(grid[0],grid[1]);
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
            const auto echoed = data.empty() ? std::wstring{} : MultiByteToWide(data.data(), data.size(), page);
            if (!data.empty() && connection.SendObserved(data, error, [&] { writeStdout(echoed); })) {
                device.receive(echoed);
                trace.record("TX", data);
                std::fputs("SUBMITTED\n", stderr);
            }
            else std::fprintf(stderr, "REJECT %s\n", WideToMultiByte(error, CP_UTF8).c_str());
            std::fflush(stderr);
            continue;
        }
        if (length > 1024 * 1024) return 2;
        Bytes data(length);
        if (std::fread(data.data(), 1, length, stdin) != length) break;
        const bool sshAuthInput = login && !connection.IsAuthenticated();
        const bool sshUserPrompt = sshAuthInput && connection.IsUsernamePrompt();
        const bool erasedUserChar = sshAuthInput ? login->recordInteractiveBytes(data, sshUserPrompt) : false;
        const bool sent = connection.Send(data, error);
        if (sshAuthInput && !data.empty()) SecureZeroMemory(data.data(), data.size());
        if (!sent) {
            status(error, true);
            if (serial && connection.IsConnected()) continue;
            break;
        }
        if (sshAuthInput) {
            if (sshUserPrompt && erasedUserChar) serialctl::qt::TextOptions::show(L"\b \b");
            continue;
        }
        if (serial || shared) audit.sent(data.size());
        trace.record("TX", data);
    }
    return 0;
}

static int sharedSerial(wchar_t** args, bool discover) {
    IN_ADDR v4{};
    IN6_ADDR v6{};
    if (InetPtonW(AF_INET, args[2], &v4) != 1 && InetPtonW(AF_INET6, args[2], &v6) != 1) return 2;
    if (!discover) {
        const auto port = std::wcstoul(args[3], nullptr, 10);
        if (!port || port > 65535 || !*args[4] || !*args[5]) return 2;
        return run(std::make_unique<SharedSerialConnection>(args[2], static_cast<std::uint16_t>(port),
                                                           args[4], WideToMultiByte(args[5], CP_UTF8)));
    }
    std::uint16_t port = 0;
    std::vector<std::wstring> names, labels;
    std::wstring error;
    std::string instance;
    nlohmann::json result;
    if (SharedSerialConnection::DiscoverAuto(args[2], port, names, error, nullptr, 0, &labels, &instance)) {
        auto ports = nlohmann::json::array();
        for (size_t i = 0; i < names.size(); ++i)
            ports.push_back({{"name", WideToMultiByte(names[i], CP_UTF8)},
                             {"label", WideToMultiByte(i < labels.size() ? labels[i] : names[i], CP_UTF8)}});
        result = {{"port", port}, {"instance", instance}, {"ports", ports}};
    } else {
        result = {{"error", WideToMultiByte(error, CP_UTF8)}};
    }
    const auto json = result.dump();
    return std::fwrite(json.data(), 1, json.size(), stdout) == json.size() ? 0 : 1;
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
    if ((values[3] == 1 && values[1] != 5) || (values[3] == 2 && values[1] == 5)) return 2;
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
        port < 1 || port > 65535 || user.size() > 128 ||
        user.find_first_of(L"\r\n") != std::wstring::npos) return 2;
    const unsigned flags = std::wcstoul(args[7], nullptr, 10);
    SshLogin login{{host, static_cast<unsigned>(port), user}, {host, static_cast<unsigned short>(port), user, {}},
                   (flags & 1u) != 0, (flags & 2u) != 0};
    std::uint32_t size = 0;
    if (std::fread(&size, sizeof size, 1, stdin) != 1 || size > 4096) return 2;
    if (size) {
        Bytes bytes(size);
        const bool complete = std::fread(bytes.data(), 1, size, stdin) == size;
        if (complete) login.endpoint.password = MultiByteToWide(bytes.data(), bytes.size(), CP_UTF8);
        SecureZeroMemory(bytes.data(), bytes.size());
        if (!complete || login.endpoint.password.empty()) return 2;
        login.passwordProvided = true;
    } else if (!login.skipVault && !user.empty() && login.vault.load(login.endpoint.password)) {
        login.fromVault = true;
    }
    if (login.endpoint.password.find_first_of(L"\r\n") != std::wstring::npos ||
        login.endpoint.password.find(L'\0') != std::wstring::npos) return 2;
    return run(std::make_unique<PlinkConnection>(host, static_cast<unsigned short>(port), user, login.endpoint.password,
        int(std::wcstol(args[5], nullptr, 10)), int(std::wcstol(args[6], nullptr, 10)), confirmIdentity), false, &login);
}

#include "McpHost.h"
int serialctl::qt::RunTerminalWorker(int count, wchar_t** args) {
    if (count<2) return 2;
    if (count == 2 && std::wstring(args[1]) == xfer::XferEngineArgument) return xfer::RunXferEngineWorker();
    if (count == 2 && std::wstring(args[1]) == CmdBridgeArgument)
        return RunCmdConsoleBridge();
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    if ((count == 4 && std::wstring(args[1]) == L"--mcp-readonly") ||
        (count == 5 && std::wstring(args[1]) == L"--mcp-server")) {
        wchar_t* end = nullptr;
        const auto port = std::wcstoul(args[2],&end,10);
        WSADATA startup{};
        if (end==args[2] || *end || port>65535 || WSAStartup(MAKEWORD(2,2),&startup)) return 2;
        const bool readOnly = count == 4 || std::wstring(args[4]) == L"ro";
        const auto result = serialctl::qt::runMcp(static_cast<unsigned short>(port), WideToMultiByte(args[3],CP_UTF8), readOnly);
        WSACleanup();
        return result;
    }
    if (count == 3 && std::wstring(args[1]) == L"--tftp-list")
        return serialctl::qt::listTftp(args[2]);
    if (count == 5 && std::wstring(args[1]) == L"--tftp")
        return serialctl::qt::runTftp(args[2], args[3], args[4]);
    if (count == 4 && std::wstring(args[1]) == L"--serial-share") {
        WSADATA startup{};
        if (WSAStartup(MAKEWORD(2, 2), &startup)) return 1;
        const auto code = serialctl::qt::SerialShareHost().run(args[2], std::wstring(args[3]) != L"rw");
        WSACleanup();
        return code;
    }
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
    if ((count == 3 && std::wstring(args[1]) == L"--discover") ||
        (count == 6 && std::wstring(args[1]) == L"--shared")) {
        WSADATA startup{};
        if (WSAStartup(MAKEWORD(2, 2), &startup)) return 1;
        const int code = sharedSerial(args, count == 3);
        WSACleanup();
        return code;
    }
    if (count == 2 && std::wstring(args[1]) == L"--ports") return listPorts();
    if (count == 8 && std::wstring(args[1]) == L"--serial") return openSerial(args);
    if (count == 2 && std::wstring(args[1]) == L"--cmd") {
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
    WSACleanup();
    return result;
}

#ifndef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
int main() {
    int count=0;
    auto args=CommandLineToArgvW(GetCommandLineW(),&count);
    if (!args) return 2;
    const int result=serialctl::qt::RunTerminalWorker(count,args);
    LocalFree(args);
    return result;
}
#endif

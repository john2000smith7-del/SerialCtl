// Isolate the original Windows transport and decoder from Qt's UI thread.
// Binary stdin framing is defined in SessionProtocol.h.
// stdout: decoded UTF-8. stderr: connection state and diagnostics.
#include "CmdConnection.h"
#include "CmdConsoleBridge.h"
#include "QueuedConnection.h"
#include "PlinkConnection.h"
#include "TerminalDecoder.h"
#include "SessionProtocol.h"
#include "NotebookRun.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <cwchar>
#include <shellapi.h>

using namespace serialctl;

static int run(const wchar_t* host, unsigned short port, int cols, int rows) {
    TerminalDecoder decoder;
    const bool cmd = !host;
    std::unique_ptr<IConnection> transport;
    if (cmd) transport = std::make_unique<CmdConnection>();
    else transport = std::make_unique<PlinkConnection>(host, port, cols, rows, PlinkConnection::Protocol::Telnet);
    QueuedConnection connection(std::move(transport));
    std::wstring error;
    const auto receive = [&](const Bytes& bytes) {
        auto text = WideToMultiByte(decoder.Decode(bytes, cmd ? connection.OutputCodePage() : CP_UTF8), CP_UTF8);
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fflush(stdout);
    };
    const auto status = [&connection](const std::wstring& message, bool failed) {
        if (failed || !connection.Transport()->IsConnected()) {
            std::fprintf(stderr, "ERROR %s\n", WideToMultiByte(message, CP_UTF8).c_str());
            std::fflush(stderr);
        }
    };
    if (!connection.Start(receive, status, error)) {
        status(error, true);
        return 1;
    }
    std::fputs("CONNECTED\n", stderr);
    std::fflush(stderr);
    namespace wire = serialctl::qt::protocol;
    serialctl::qt::NotebookRun notebook(connection, cmd);
    std::uint32_t length;
    while (std::fread(&length, sizeof length, 1, stdin) == 1) {
        if (cmd && length == wire::Interrupt) {
            if (connection.Interrupt(error)) {
                notebook.stop();
                std::fputs("INTERRUPTED\n", stderr);
            } else std::fprintf(stderr, "REJECT %s\n", WideToMultiByte(error, CP_UTF8).c_str());
            std::fflush(stderr);
            continue;
        }
        if (length == wire::Begin) {
            std::uint32_t request[4];
            if (std::fread(request, sizeof request, 1, stdin) != 1 || request[3] > wire::MaxDocument) return 2;
            Bytes data(request[3]);
            if (std::fread(data.data(), 1, data.size(), stdin) != data.size()) break;
            notebook.begin(MultiByteToWide(data.data(), data.size(), CP_UTF8), request[0], request[1], request[2]);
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

int main() {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 2;
    if (count == 2 && std::wstring(args[1]) == L"--serialctl-cmd-bridge")
        return RunCmdConsoleBridge();
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    if (count == 2 && std::wstring(args[1]) == L"--cmd") {
        LocalFree(args);
        return run(nullptr, 0, 0, 0);
    }
    if (count != 5) return 2;
    const auto cols = std::wcstol(args[3], nullptr, 10);
    const auto rows = std::wcstol(args[4], nullptr, 10);
    if (cols < 1 || cols > 32767 || rows < 1 || rows > 32767) return 2;
    const auto port = std::wcstol(args[2], nullptr, 10);
    if (port < 1 || port > 65535) return 2;
    WSADATA startup{};
    if (WSAStartup(MAKEWORD(2, 2), &startup)) return 1;
    const int result = run(args[1], static_cast<unsigned short>(port), cols, rows);
    LocalFree(args);
    WSACleanup();
    return result;
}

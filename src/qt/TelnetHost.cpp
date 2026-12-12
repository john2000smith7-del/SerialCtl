// Isolate the original Windows transport and decoder from Qt's UI thread.
// Binary stdin: little-endian byte count + data, or zero + columns + rows.
// stdout: decoded UTF-8. stderr: connection state and diagnostics.
#include "NetworkConnect.h"
#include "QueuedConnection.h"
#include "TcpConnection.h"
#include "TerminalDecoder.h"
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#include <cwchar>
#include <shellapi.h>

using namespace serialctl;

static int run(const wchar_t* host, unsigned short port) {
    TerminalDecoder decoder;
    QueuedConnection connection(std::make_unique<TcpConnection>(host, port, true));
    std::wstring error;
    const auto receive = [&](const Bytes& bytes) {
        auto text = WideToMultiByte(decoder.Decode(bytes, CP_UTF8), CP_UTF8);
        std::fwrite(text.data(), 1, text.size(), stdout);
        std::fflush(stdout);
    };
    const auto status = [](const std::wstring& message, bool failed) {
        if (failed) {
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
    std::uint32_t length;
    while (std::fread(&length, sizeof length, 1, stdin) == 1) {
        if (length == 0) {
            std::uint32_t grid[2];
            if (std::fread(grid, sizeof grid, 1, stdin) != 1) break;
            connection.ResizeTerminal(grid[0], grid[1]);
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
    if (!args || count != 3) return 2;
    if (std::wstring(args[1]) == NetworkResolverArgument)
        return RunNetworkResolver(args[2]);
    const auto port = std::wcstol(args[2], nullptr, 10);
    if (port < 1 || port > 65535) return 2;
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    WSADATA startup{};
    if (WSAStartup(MAKEWORD(2, 2), &startup)) return 1;
    const int result = run(args[1], static_cast<unsigned short>(port));
    LocalFree(args);
    WSACleanup();
    return result;
}

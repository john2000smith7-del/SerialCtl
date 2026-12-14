#pragma once
#include "TftpServer.h"
#include "Win32Helpers.h"
#include <cstdio>

namespace serialctl::qt {
inline int runTftp(const wchar_t* path, const wchar_t* address, const wchar_t* portText) {
    wchar_t* end = nullptr;
    const auto port = std::wcstoul(portText, &end, 10);
    if (!port || port > 65535 || *end || !*path || !*address) return 2;
    TftpServer server(/*readOnly=*/true);
    std::wstring error;
    if (!server.SetLocalRoot(path, error) ||
        !server.Start(WideToMultiByte(address, CP_UTF8), static_cast<uint16_t>(port), error)) {
        std::fprintf(stderr, "%s\n", WideToMultiByte(error, CP_UTF8).c_str());
        return 1;
    }
    std::puts("READY");
    std::fflush(stdout);
    // EOF follows UI shutdown, including a parent process crash.
    while (std::getchar() != EOF) {
        if (!server.IsListening()) return 3;
    }
    server.Stop();
    return 0;
}
}

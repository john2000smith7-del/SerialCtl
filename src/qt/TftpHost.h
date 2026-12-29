#pragma once
#include "TftpServer.h"
#include "Win32Helpers.h"
#include <cstdio>
#include "json.hpp"

namespace serialctl::qt {
inline void tftpReply(const nlohmann::json& msg) {
    const auto data=msg.dump(-1,' ',false,nlohmann::json::error_handler_t::replace);
    std::puts(data.c_str());
    std::fflush(stdout);
}

inline int listTftp(const wchar_t* path) {
    std::wstring error;
    std::vector<TftpDirectoryEntry> entries;
    if (!ListLocalTftpDirectory(path,entries,error)) {
        tftpReply({{"error",WideToMultiByte(error,CP_UTF8)}});
        return 1;
    }
    auto files=nlohmann::json::array();
    for (const auto& entry:entries) {
        if (files.size()>=500) break;
        files.push_back({{"name",entry.name},{"size",entry.size},{"modified",entry.modified}});
    }
    tftpReply({{"files",files},{"count",entries.size()}});
    return 0;
}

inline int runTftp(const wchar_t* path, const wchar_t* address, const wchar_t* portText) {
    wchar_t* end = nullptr;
    const auto port = std::wcstoul(portText, &end, 10);
    if (!port || port > 65535 || *end || !*path || !*address) return 2;
    TftpServer server(/*readOnly=*/false);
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
        const auto snapshot=server.QueryActivity();
        if (snapshot.state==TftpActivityState::Stopped) return 3;
        auto rows=nlohmann::json::array();
        for (const auto& transfer:snapshot.transfers)
            rows.push_back({{"name",transfer.tftpName},{"sent",transfer.sentBytes},{"total",transfer.totalBytes}});
        tftpReply({{"unknown",snapshot.state==TftpActivityState::Unknown},{"transfers",rows}});
    }
    server.Stop();
    return 0;
}
}

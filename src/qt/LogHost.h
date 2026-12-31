#pragma once
#include "SessionLogger.h"
#include "Win32Helpers.h"
#include <cstdio>

namespace serialctl::qt {
// Separate from the transport so that reconnects keep the same log writer.
// Only decoded terminal log text is sent on this pipe, never connection options.
inline int runLogHost(const std::wstring& work, const std::wstring& destination) {
    auto fail = [](const std::wstring& message) {
        std::fprintf(stderr, "%s\n", WideToMultiByte(message, CP_UTF8).c_str());
        return 1;
    };
    if (work.empty() || destination.empty() || !SetEnvironmentVariableW(L"SERIALCTL_LOG_DIR", work.c_str()) ||
        SessionLogger::DefaultLogDirectory() != work) return fail(L"无法使用临时日志目录");
    SessionLogger logger;
    std::wstring error;
    if (!logger.Start(L"Qt", error) || !logger.StartContinuousSave(destination, error)) return fail(error);
    std::puts("READY");
    std::fflush(stdout);
    std::uint32_t length;
    while (std::fread(&length, sizeof length, 1, stdin) == 1) {
        if (length > 256 * 1024) return fail(L"持续日志数据块过大");
        if (length) {
            Bytes chunk(length);
            if (std::fread(chunk.data(), 1, length, stdin) != length) return fail(L"持续日志数据不完整");
            logger.WriteRaw(chunk);
        }
        if (!logger.ContinuousSaving() || !logger.Error().empty()) break;
    }
    logger.StopContinuousSave();
    logger.Stop();
    error = logger.Error();
    if (error.empty()) error = logger.ContinuousSaveError();
    if (!error.empty()) return fail(error);
    return 0;
}
}

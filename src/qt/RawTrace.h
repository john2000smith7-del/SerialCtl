#pragma once
#include "WebSocket.h"
#include <cstdio>
#include <mutex>

namespace serialctl::qt {
// Serialize the stop marker with RX callbacks so Qt can flush the exact recorded prefix.
class RawTrace {
    std::mutex mutex_;
    bool enabled_ = false;
public:
    void enable(bool enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        enabled_ = enabled;
        if (!enabled) {
            std::fputs("TRACE_END\n", stderr);
            std::fflush(stderr);
        }
    }

    void record(const char* direction, const Bytes& bytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!enabled_ || bytes.empty()) return;
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto data = ws::Base64(bytes);
        std::fprintf(stderr, "TRACE %04u-%02u-%02u %02u:%02u:%02u.%03u %s Base64 %s\n",
                     now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                     now.wMilliseconds, direction, data.c_str());
        std::fflush(stderr);
    }
};
}

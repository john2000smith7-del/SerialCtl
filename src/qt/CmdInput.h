#pragma once
#include "SessionService.h"
#include "Win32Helpers.h"

namespace serialctl::qt {
// Match MainWindow's lossless CMD code-page conversion before queueing.
inline Bytes cmdInput(const std::wstring& line, unsigned page) {
    BOOL replacement = FALSE;
    const DWORD flags = page == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    auto used = page == CP_UTF8 ? nullptr : &replacement;
    const int size = WideCharToMultiByte(page, flags, line.data(), int(line.size()), nullptr, 0, nullptr, used);
    if (size <= 0 || size > 65536 || replacement) return {};
    Bytes encoded(size);
    if (!WideCharToMultiByte(page, flags, line.data(), int(line.size()),
                             reinterpret_cast<char*>(encoded.data()), size, nullptr, used) || replacement) return {};
    try {
        auto normalized = SessionService::CmdBatch(encoded);
        if (normalized.size() <= 65536) return normalized;
    } catch (const std::runtime_error&) {
        // Invalid controls, incomplete submission or an overlong line.
    }
    return {};
}
}

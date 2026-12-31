#pragma once
#include "Connection.h"
#include "TerminalDecoder.h"
#include "Win32Helpers.h"
#include "json.hpp"
#include <atomic>
#include <cstdio>

namespace serialctl::qt {
struct TextOptions {
    size_t maxBytes = SIZE_MAX;
    unsigned page = CP_UTF8;
    std::atomic<unsigned> detectedPage{CP_UTF8};
    unsigned ending = 0;
    bool echo = false;

    TextOptions() = default;
    TextOptions(const TextOptions& other)
        : maxBytes(other.maxBytes), page(other.page), detectedPage(other.detectedPage.load()),
          ending(other.ending), echo(other.echo) {}
    TextOptions& operator=(const TextOptions& other) {
        if (this != &other) {
            maxBytes = other.maxBytes;
            page = other.page;
            detectedPage.store(other.detectedPage.load());
            ending = other.ending;
            echo = other.echo;
        }
        return *this;
    }

    unsigned effectivePage() const {
        return page == TerminalDecoder::AutoChineseCodePage ? detectedPage.load() : page;
    }

    static unsigned resolve(unsigned requested) {
        if (requested == 20936 && !IsValidCodePage(requested)) return 936;
        return requested;
    }

    std::wstring suffix() const {
        static const wchar_t* values[] = {L"\r", L"\n", L"\r\n", L""};
        return values[ending];
    }

    static bool encode(const std::wstring& text, unsigned page, Bytes& bytes) {
        const auto encoded = WideToMultiByte(text, page);
        bytes.assign(encoded.begin(), encoded.end());
        return !bytes.empty() && MultiByteToWide(bytes.data(), bytes.size(), page) == text;
    }

    static void show(const std::wstring& text) {
        const auto line = "ECHO " + nlohmann::json({{"text",WideToMultiByte(text,CP_UTF8)}}).dump() + "\n";
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }
};
}

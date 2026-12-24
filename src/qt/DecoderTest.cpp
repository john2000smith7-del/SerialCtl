#include "TerminalDecoder.h"
#include <iostream>
#include <string>
#include <vector>

using serialctl::TerminalDecoder;

namespace {
std::vector<std::uint8_t> toBytes(const std::string& s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

std::vector<std::uint8_t> encodeWide(const std::wstring& w, UINT cp) {
    const auto s = serialctl::WideToMultiByte(w, cp);
    return toBytes(s);
}

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::cerr << "FAIL line " << __LINE__ << ": " << #expr << std::endl;                                       \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)
} // namespace

int main() {
    constexpr UINT Auto = TerminalDecoder::AutoChineseCodePage;

    // 1. Pure UTF-8 Chinese text
    {
        TerminalDecoder dec;
        const std::wstring sample = L"串口启动成功：欢迎使用 SerialCtl 2026\r\n";
        const auto out = dec.Decode(encodeWide(sample, CP_UTF8), Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == CP_UTF8);
    }

    // 2. Pure GBK Chinese text
    {
        TerminalDecoder dec;
        const std::wstring sample = L"串口启动成功：设备温度正常\r\n";
        const auto out = dec.Decode(encodeWide(sample, 936), Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == 936);
    }

    // 3. Split-packet UTF-8 Chinese (1 byte per UART read)
    {
        TerminalDecoder dec;
        const std::wstring sample = L"中文拆包测试OK";
        const auto bytes = encodeWide(sample, CP_UTF8);
        std::wstring out;
        for (std::uint8_t b : bytes) out += dec.Decode({b}, Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == CP_UTF8);
    }

    // 4. Split-packet GBK Chinese (1 byte per UART read)
    {
        TerminalDecoder dec;
        const std::wstring sample = L"中文拆包测试OK";
        const auto bytes = encodeWide(sample, 936);
        std::wstring out;
        for (std::uint8_t b : bytes) out += dec.Decode({b}, Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == 936);
    }

    // 5. GBK characters whose trail byte is ASCII 0x40..0x7E (e.g. 镕 = E9 46, 乁 = 81 41) + adjacent ASCII letters
    {
        TerminalDecoder dec;
        const std::wstring sample = L"镕乁中文ABC 123\r\n";
        const auto out = dec.Decode(encodeWide(sample, 936), Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == 936);
    }

    // 6. Standalone GB2312 Hanzi whose bytes overlap 2-byte UTF-8 Latin-Ext (模 = C4 A3)
    {
        TerminalDecoder dec;
        const std::wstring sample = L"模";
        const auto out = dec.Decode(encodeWide(sample, 936), Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == 936);
    }

    // 7. Mid-session encoding switch: GBK line -> UTF-8 line -> GBK line on the same port
    {
        TerminalDecoder dec;
        const std::wstring gbkLine = L"[BOOT] 引导加载中...\r\n";
        const std::wstring utf8Line = L"[LINUX] 内核启动完成，进入终端\r\n";
        const std::wstring gbkLine2 = L"[MCU] 传感器状态正常\r\n";
        CHECK(dec.Decode(encodeWide(gbkLine, 936), Auto) == gbkLine);
        CHECK(dec.DetectedCodePage() == 936);
        CHECK(dec.Decode(encodeWide(utf8Line, CP_UTF8), Auto) == utf8Line);
        CHECK(dec.DetectedCodePage() == CP_UTF8);
        CHECK(dec.Decode(encodeWide(gbkLine2, 936), Auto) == gbkLine2);
        CHECK(dec.DetectedCodePage() == 936);
    }

    // 8. UTF-8 2-byte symbols (degree/plus-minus) stay UTF-8 in neutral/UTF-8 context
    {
        TerminalDecoder dec;
        const std::wstring sample = L"Temp: 25°C ±1°C\r\n";
        const auto out = dec.Decode(encodeWide(sample, CP_UTF8), Auto);
        CHECK(out == sample);
        CHECK(dec.DetectedCodePage() == CP_UTF8);
    }

    // 9. Bounded progress on long random high-byte garbage (no stall / infinite loop)
    {
        TerminalDecoder dec;
        std::vector<std::uint8_t> noise(1200, 0xE4);
        const auto out = dec.Decode(noise, Auto);
        CHECK(!out.empty());
    }

    std::cout << "PASS TerminalDecoder auto Chinese UTF-8/GBK streaming detection" << std::endl;
    return 0;
}

#include "CommandDocument.h"
#include "FilePaths.h"
#include "Win32Helpers.h"
#include <cstdio>
#include <io.h>
namespace serialctl {
namespace {
bool IsIpv4Literal(std::wstring_view address) {
    for (unsigned part = 0; part < 4; ++part) {
        const auto dot = address.find(L'.');
        if ((dot == address.npos) != (part == 3)) return false;
        const auto octet = address.substr(0, dot);
        if (octet.empty() || octet.size() > 3 || (octet.size() > 1 && octet.front() == L'0'))
            return false;
        unsigned value = 0;
        for (const auto ch : octet) {
            if (ch < L'0' || ch > L'9') return false;
            value = value * 10 + (ch - L'0');
        }
        if (value > 255) return false;
        if (dot != address.npos) address.remove_prefix(dot + 1);
    }
    return true;
}

bool CountIpv6Groups(std::wstring_view text, bool allowIpv4Tail, unsigned &groups) {
    if (text.empty()) return true; // An empty side of :: contributes no explicit groups.
    for (;;) {
        const auto colon = text.find(L':');
        const auto group = text.substr(0, colon);
        if (allowIpv4Tail && colon == text.npos && group.find(L'.') != group.npos) {
            if (!IsIpv4Literal(group)) return false;
            groups += 2;
        } else {
            if (group.empty() || group.size() > 4 ||
                group.find_first_not_of(L"0123456789abcdefABCDEF") != group.npos)
                return false;
            ++groups;
        }
        if (colon == text.npos) return true;
        text.remove_prefix(colon + 1);
    }
}

bool IsIpv6Literal(std::wstring_view address) {
    unsigned groups = 0;
    const auto compression = address.find(L"::");
    if (compression == address.npos)
        return CountIpv6Groups(address, true, groups) && groups == 8;
    // A second :: leaves an empty explicit group and is rejected by the group parser.
    return CountIpv6Groups(address.substr(0, compression), false, groups) &&
           CountIpv6Groups(address.substr(compression + 2), true, groups) && groups < 8;
}

bool HasValidOptionalPortAndBoundary(std::wstring_view suffix) {
    if (suffix.empty()) return true;
    if (suffix.front() == L':') {
        suffix.remove_prefix(1);
        const auto end = suffix.find_first_of(L"/ \t");
        const auto port = suffix.substr(0, end);
        if (port.empty() || port.size() > 5 || port.front() == L'0') return false;
        unsigned value = 0;
        for (const auto ch : port) {
            if (ch < L'0' || ch > L'9') return false;
            value = value * 10 + (ch - L'0');
        }
        if (value == 0 || value > 65535) return false;
        if (end == suffix.npos) return true;
        suffix.remove_prefix(end);
    }
    return suffix.empty() || suffix.front() == L'/' || suffix.front() == L' ' || suffix.front() == L'\t';
}

bool StartsWithIpPath(std::wstring_view text) {
    if (text.empty()) return false;
    if (text.front() == L'[') {
        // 45 characters covers the longest IPv6 literal with a dotted-decimal tail.
        const auto close = text.substr(0, 47).find(L']');
        if (close == text.npos || !IsIpv6Literal(text.substr(1, close - 1))) return false;
        return HasValidOptionalPortAndBoundary(text.substr(close + 1));
    }
    // Check one character beyond the longest IPv4 address to distinguish a delimiter from a suffix.
    const auto head = text.substr(0, 16);
    const auto delim = head.find_first_of(L":/ \t");
    if (!IsIpv4Literal(head.substr(0, delim))) return false;
    return delim == head.npos ? (text.size() <= 15) : HasValidOptionalPortAndBoundary(text.substr(delim));
}
} // namespace

size_t FindCommandRemark(std::wstring_view command) {
    wchar_t quote = 0;
    for (size_t i = 0; i < command.size(); ++i) {
        const wchar_t ch = command[i];
        if (ch == L'\\' && i + 1 < command.size() &&
            (command[i + 1] == L'\\' || command[i + 1] == L'"' ||
             command[i + 1] == L'\'' || command[i + 1] == L'#' || command[i + 1] == L'/')) {
            ++i;
            continue;
        }
        if (quote) {
            if (ch == quote) quote = 0;
            continue;
        }
        if (ch == L'"' || ch == L'\'') {
            quote = ch;
            continue;
        }
        const bool boundary = i == 0 || command[i - 1] == L' ' || command[i - 1] == L'\t';
        const bool slashComment = ch == L'/' && i + 1 < command.size() &&
            (command[i + 1] == L'/' || command[i + 1] == L'#');
        if (boundary && (ch == L'#' || slashComment)) {
            if (slashComment && command[i + 1] == L'/' &&
                StartsWithIpPath(command.substr(i + 2)))
                continue; // Keep the operand but still scan for later remarks.
            return i;
        }
    }
    return std::wstring_view::npos;
}

std::wstring StripCommandRemark(std::wstring command) {
    const auto remark = FindCommandRemark(command);
    if (remark != std::wstring::npos) {
        const auto end = command.find_last_not_of(L" \t", remark == 0 ? 0 : remark - 1);
        command.resize(remark == 0 || end == std::wstring::npos ? 0 : end + 1);
    }
    return command;
}


bool ReadCommandDocument(const std::wstring &path, std::wstring &text, std::wstring &error) {
    FILE *f = nullptr;
    if (_wfopen_s(&f, ExtendedFilePath(path).c_str(), L"rb") || !f) {
        error = L"无法读取命令文件，原内容已保留";
        return false;
    }
    fseek(f, 0, SEEK_END);
    const auto size = ftell(f);
    rewind(f);
    if (size < 0 || size > 4 * 1024 * 1024) {
        fclose(f);
        error = L"命令文件不能超过 4 MB";
        return false;
    }
    std::string raw(static_cast<size_t>(size), '\0');
    const bool read = raw.empty() || fread(raw.data(), 1, raw.size(), f) == raw.size();
    fclose(f);
    if (!read) {
        error = L"命令文件读取不完整";
        return false;
    }
    if (raw.rfind("\xEF\xBB\xBF", 0) == 0)
        raw.erase(0, 3);
    if (raw.find('\0') != std::string::npos ||
        (!raw.empty() &&
         !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), static_cast<int>(raw.size()), nullptr, 0))) {
        error = L"请使用 UTF-8 文本文件（不能包含 NUL）";
        return false;
    }
    auto decoded = MultiByteToWide(reinterpret_cast<const std::uint8_t *>(raw.data()), raw.size(), CP_UTF8);
    for (const wchar_t ch : decoded)
        if (ch < 32 && ch != L'\r' && ch != L'\n' && ch != L'\t') {
            error = L"命令文本包含不支持的控制字符";
            return false;
        }
    text = std::move(decoded);
    return true;
}
bool WriteCommandDocument(const std::wstring &path, const std::wstring &text, std::wstring &error) {
    const auto destination = ExtendedFilePath(path, true);
    const auto slash = destination.find_last_of(L"\\/");
    std::wstring temporary;
    if (slash == std::wstring::npos || !CreateUniqueTemporaryFile(destination.substr(0, slash), temporary)) {
        error = L"无法创建命令文件临时副本";
        return false;
    }
    std::wstring normalized;
    normalized.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') {
            if (i + 1 < text.size() && text[i + 1] == L'\n')
                ++i;
            normalized += L"\r\n";
        } else if (text[i] == L'\n')
            normalized += L"\r\n";
        else
            normalized += text[i];
    }
    const auto raw = WideToMultiByte(normalized, CP_UTF8);
    FILE *f = nullptr;
    if (_wfopen_s(&f, temporary.c_str(), L"wb") || !f) {
        DeleteFileW(temporary.c_str());
        error = L"无法写入命令文件";
        return false;
    }
    bool ok = raw.empty() || fwrite(raw.data(), 1, raw.size(), f) == raw.size();
    if (fflush(f) || _commit(_fileno(f)))
        ok = false;
    if (fclose(f))
        ok = false;
    if (!ok ||
        !MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        error = L"保存失败，原文件已保留";
        return false;
    }
    return true;
}
} // namespace serialctl

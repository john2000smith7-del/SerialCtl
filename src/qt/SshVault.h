#pragma once
#include "Win32Helpers.h"
#include "json.hpp"
#include <wincrypt.h>
#include <algorithm>

namespace serialctl::qt {
// One binary registry value per endpoint. Hex keeps case-sensitive usernames
// distinct even though Windows registry value names are case insensitive.
class SshVault {
    static constexpr auto Path = L"Software\\SerialCtl\\Qt\\SSH\\v1";
    std::wstring name_;
    DATA_BLOB entropy() const {
        return {DWORD(name_.size() * sizeof(wchar_t)), (BYTE*)name_.data()};
    }
public:
    SshVault(std::wstring host, unsigned port, const std::wstring& user) {
        for (auto& c : host) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        const nlohmann::json id = {{"host",WideToMultiByte(host, CP_UTF8)}, {"port",port},
                                   {"user",WideToMultiByte(user, CP_UTF8)}};
        constexpr auto digits = L"0123456789abcdef";
        for (unsigned char byte : id.dump()) {
            name_ += digits[byte >> 4];
            name_ += digits[byte & 15];
        }
    }

    bool save(const std::wstring& password) const {
        if (password.empty() || password.size() > 1024) return false;
        DATA_BLOB data{DWORD(password.size() * sizeof(wchar_t)), (BYTE*)password.data()};
        DATA_BLOB binding = entropy(), cipher{};
        if (!CryptProtectData(&data, L"SerialCtl Qt SSH", &binding, nullptr, nullptr,
                              CRYPTPROTECT_UI_FORBIDDEN, &cipher)) return false;
        HKEY key{};
        bool ok = RegCreateKeyExW(HKEY_CURRENT_USER, Path, 0, nullptr, 0, KEY_SET_VALUE,
                                  nullptr, &key, nullptr) == ERROR_SUCCESS;
        if (ok) {
            ok = RegSetValueExW(key, name_.c_str(), 0, REG_BINARY, cipher.pbData, cipher.cbData) == ERROR_SUCCESS;
            RegCloseKey(key);
        }
        LocalFree(cipher.pbData);
        return ok;
    }

    bool load(std::wstring& password) const {
        std::vector<BYTE> buffer(16384);
        DWORD size = DWORD(buffer.size());
        if (RegGetValueW(HKEY_CURRENT_USER, Path, name_.c_str(), RRF_RT_REG_BINARY, nullptr,
                         buffer.data(), &size) != ERROR_SUCCESS) return false;
        DATA_BLOB cipher{size, buffer.data()}, binding = entropy(), clear{};
        if (!CryptUnprotectData(&cipher, nullptr, &binding, nullptr, nullptr,
                                CRYPTPROTECT_UI_FORBIDDEN, &clear)) return false;
        const bool ok = clear.cbData && clear.cbData <= 1024 * sizeof(wchar_t) && !(clear.cbData % sizeof(wchar_t));
        if (ok) password.assign(reinterpret_cast<wchar_t*>(clear.pbData), clear.cbData / sizeof(wchar_t));
        SecureZeroMemory(clear.pbData, clear.cbData);
        LocalFree(clear.pbData);
        return ok;
    }

    bool forget() const {
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, Path, name_.c_str());
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    // Enumeration never decrypts the password or passes it back to QML.
    static nlohmann::json history() {
        auto rows = nlohmann::json::array();
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, Path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return rows;
        for (DWORD i = 0;; ++i) {
            wchar_t name[8192];
            DWORD count = DWORD(std::size(name)), type = 0;
            auto result = RegEnumValueW(key, i, name, &count, nullptr, &type, nullptr, nullptr);
            if (result == ERROR_MORE_DATA) continue;
            if (result != ERROR_SUCCESS) break;
            if (type != REG_BINARY || count % 2) continue;
            std::string raw;
            for (DWORD j = 0; j < count; j += 2) {
                const wchar_t pair[] = {name[j], name[j+1], 0};
                raw += char(std::wcstoul(pair, nullptr, 16));
            }
            auto row = nlohmann::json::parse(raw, nullptr, false);
            if (!row.is_object() || !row["host"].is_string() || !row["port"].is_number_unsigned() ||
                !row["user"].is_string()) continue;
            rows.push_back({{"host",row["host"]},{"port",row["port"]},{"user",row["user"]}});
        }
        RegCloseKey(key);
        return rows;
    }
};
}

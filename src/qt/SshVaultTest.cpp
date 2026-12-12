#include "SshVault.h"

using serialctl::qt::SshVault;

static int exerciseVault() {
    SshVault first(L"Example.invalid", 22, L"User");
    SshVault same(L"example.invalid", 22, L"User");
    SshVault other(L"example.invalid", 22, L"user");
    SshVault alternate(L"example.invalid", 2222, L"User");
    std::wstring password;
    if (!SshVault::history().empty() || !first.save(L"test-密码")) return 1;
    if (!same.load(password) || password != L"test-密码") return 2;
    if (other.load(password) || alternate.load(password)) return 3;
    if (!other.save(L"second") || !alternate.save(L"third")) return 4;
    if (!same.save(L"replacement") || first.save(L"")) return 5;
    if (!first.load(password) || password != L"replacement") return 6;
    const auto rows = SshVault::history();
    if (rows.size() != 3) return 7;
    for (const auto& row : rows)
        if (row.size() != 3 || !row.contains("host") || !row.contains("port") || !row.contains("user")) return 8;
    if (!same.forget() || first.load(password)) return 9;
    if (!other.load(password) || password != L"second") return 10;
    if (!alternate.load(password) || password != L"third") return 11;
    return other.forget() && alternate.forget() && SshVault::history().empty() ? 0 : 12;
}

int main() {
    const auto path = L"Software\\SerialCtlVaultTest-" + std::to_wstring(GetCurrentProcessId());
    HKEY root{};
    DWORD disposition{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS,
                        nullptr, &root, &disposition) != ERROR_SUCCESS) return 20;
    if (disposition != REG_CREATED_NEW_KEY) {
        RegCloseKey(root);
        return 21;
    }
    int result = 22;
    if (RegOverridePredefKey(HKEY_CURRENT_USER, root) == ERROR_SUCCESS) {
        result = exerciseVault();
        if (RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) != ERROR_SUCCESS) return 23;
    }
    RegCloseKey(root);
    if (RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str()) != ERROR_SUCCESS) return 24;
    return result;
}

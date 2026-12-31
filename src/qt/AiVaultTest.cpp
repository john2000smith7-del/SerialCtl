#include "AiVault.h"
#include <windows.h>

using serialctl::qt::AiVault;

static int exerciseVault() {
    const auto gw1 = AiVault::gateway(QStringLiteral("HTTPS://WWW.HeiyuCode.com/v1/"));
    const auto gwSame = AiVault::gateway(QStringLiteral("https://www.heiyucode.com/v1"));
    const auto gwOther = AiVault::gateway(QStringLiteral("https://api.example.invalid/v1"));
    const auto ssh1 = AiVault::ssh(QStringLiteral("Server.Example.Invalid"), 22, QStringLiteral("Linux"));
    const auto sshSame = AiVault::ssh(QStringLiteral("server.example.invalid"), 22, QStringLiteral("Linux"));
    const auto sshOtherUser = AiVault::ssh(QStringLiteral("server.example.invalid"), 22, QStringLiteral("linux"));
    const auto sshOtherPort = AiVault::ssh(QStringLiteral("server.example.invalid"), 2222, QStringLiteral("Linux"));

    if (!gw1.valid() || !gwSame.valid() || !ssh1.valid()) return 1;
    if (!AiVault::entries(QStringLiteral("gw")).isEmpty() || !AiVault::entries(QStringLiteral("ssh")).isEmpty()) return 2;
    if (gw1.exists() || ssh1.exists()) return 3;

    if (!gw1.save(QStringLiteral("sk-test-密钥-123"))) return 4;
    if (!gwSame.exists() || gwOther.exists()) return 5;
    QString secret;
    if (!gwSame.load(secret) || secret != QStringLiteral("sk-test-密钥-123")) return 6;
    if (gw1.save(QStringLiteral("")) || gw1.save(QStringLiteral("bad\nkey"))) return 7;
    if (!gwOther.save(QStringLiteral("sk-second"))) return 8;

    if (!ssh1.save(QStringLiteral("pass-密码"))) return 9;
    if (!sshSame.exists() || sshOtherUser.exists() || sshOtherPort.exists()) return 10;
    if (!sshSame.load(secret) || secret != QStringLiteral("pass-密码")) return 11;
    if (!sshOtherUser.save(QStringLiteral("pass-lower"))) return 12;

    const auto gws = AiVault::entries(QStringLiteral("gw"));
    const auto sshs = AiVault::entries(QStringLiteral("ssh"));
    if (gws.size() != 2 || sshs.size() != 2) return 13;
    for (const auto& item : gws) {
        const auto m = item.toMap();
        if (m.size() != 1 || m.value(QStringLiteral("url")).toString().isEmpty()) return 14;
    }
    for (const auto& item : sshs) {
        const auto m = item.toMap();
        if (m.size() != 3 || m.value(QStringLiteral("host")).toString().isEmpty()) return 15;
    }

    if (!gwSame.forget() || gw1.exists() || gw1.load(secret)) return 16;
    if (!gwOther.load(secret) || secret != QStringLiteral("sk-second")) return 17;
    if (!sshSame.forget() || ssh1.exists() || !sshOtherUser.exists()) return 18;
    if (!gwOther.forget() || !sshOtherUser.forget()) return 19;
    if (!AiVault::entries(QStringLiteral("gw")).isEmpty() || !AiVault::entries(QStringLiteral("ssh")).isEmpty()) return 20;
    return 0;
}

int main() {
    const auto path = L"Software\\SerialCtlAiVaultTest-" + std::to_wstring(GetCurrentProcessId());
    HKEY root{};
    DWORD disposition{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS,
                        nullptr, &root, &disposition) != ERROR_SUCCESS)
        return 30;
    if (disposition != REG_CREATED_NEW_KEY) {
        RegCloseKey(root);
        return 31;
    }
    int result = 32;
    if (RegOverridePredefKey(HKEY_CURRENT_USER, root) == ERROR_SUCCESS) {
        result = exerciseVault();
        if (RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) != ERROR_SUCCESS) return 33;
    }
    RegCloseKey(root);
    if (RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str()) != ERROR_SUCCESS) return 34;
    return result;
}

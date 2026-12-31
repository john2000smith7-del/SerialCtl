#pragma once
#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#include <vector>
#endif

namespace serialctl::qt {
// Encrypted per-user DPAPI storage for AI API keys and AI SSH passwords under
// HKCU\Software\SerialCtl\Qt\AI\v1, strictly isolated from ordinary SSH
// credentials (SshVault) and never persisted to qt-ui.ini or returned to QML.
class AiVault {
    QByteArray encodedKey_;
    int maxChars_ = 0;

    static QByteArray hexEncode(const QByteArray& raw) {
        return raw.toHex();
    }

    static bool hasForbiddenSecretChars(const QString& value) {
        for (QChar c : value) {
            if (c == QChar('\r') || c == QChar('\n') || c == QChar('\0')) return true;
        }
        return false;
    }

public:
    static QString normalizeGatewayUrl(QString url) {
        url = url.trimmed();
        while (url.size() > 8 && url.endsWith('/')) url.chop(1);
        const QUrl parsed(url);
        if (parsed.isValid() && !parsed.scheme().isEmpty() && !parsed.host().isEmpty()) {
            const auto scheme = parsed.scheme().toLower();
            if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https")) {
                QUrl norm = parsed;
                norm.setScheme(scheme);
                norm.setHost(parsed.host().toLower());
                QString out = norm.toString(QUrl::FullyEncoded);
                while (out.size() > 8 && out.endsWith('/')) out.chop(1);
                return out;
            }
        }
        return url;
    }

    static QString normalizeHost(QString host) {
        host = host.trimmed();
        for (QChar& c : host) {
            if (c >= QChar('A') && c <= QChar('Z')) c = QChar(c.unicode() + ('a' - 'A'));
        }
        return host;
    }

    static AiVault gateway(const QString& rawUrl) {
        AiVault v;
        const QString url = normalizeGatewayUrl(rawUrl);
        if (url.isEmpty() || url.size() > 2048 || hasForbiddenSecretChars(url)) return v;
        QJsonObject id;
        id.insert(QStringLiteral("kind"), QStringLiteral("gw"));
        id.insert(QStringLiteral("url"), url);
        v.encodedKey_ = hexEncode(QJsonDocument(id).toJson(QJsonDocument::Compact));
        v.maxChars_ = 4096;
        return v;
    }

    static AiVault ssh(const QString& rawHost, int port, const QString& rawUser) {
        AiVault v;
        const QString host = normalizeHost(rawHost);
        const QString user = rawUser.trimmed();
        if (host.isEmpty() || host.size() > 253 || port <= 0 || port > 65535 ||
            user.isEmpty() || user.size() > 128 || hasForbiddenSecretChars(host) ||
            hasForbiddenSecretChars(user))
            return v;
        QJsonObject id;
        id.insert(QStringLiteral("host"), host);
        id.insert(QStringLiteral("kind"), QStringLiteral("ssh"));
        id.insert(QStringLiteral("port"), port);
        id.insert(QStringLiteral("user"), user);
        v.encodedKey_ = hexEncode(QJsonDocument(id).toJson(QJsonDocument::Compact));
        v.maxChars_ = 1024;
        return v;
    }

    bool valid() const { return !encodedKey_.isEmpty() && maxChars_ > 0; }

#ifdef Q_OS_WIN
private:
    static constexpr const wchar_t* Path = L"Software\\SerialCtl\\Qt\\AI\\v1";

    std::wstring valueName() const {
        const QString ascii = QString::fromLatin1(encodedKey_);
        return std::wstring(reinterpret_cast<const wchar_t*>(ascii.utf16()), size_t(ascii.size()));
    }

public:
    bool exists() const {
        if (!valid()) return false;
        const auto name = valueName();
        DWORD size = 0;
        const auto res = RegGetValueW(HKEY_CURRENT_USER, Path, name.c_str(), RRF_RT_REG_BINARY, nullptr, nullptr, &size);
        return res == ERROR_SUCCESS && size > 0;
    }

    bool save(const QString& secret) const {
        if (!valid() || secret.isEmpty() || secret.size() > maxChars_ || hasForbiddenSecretChars(secret)) return false;
        const auto name = valueName();
        std::wstring raw(reinterpret_cast<const wchar_t*>(secret.utf16()), size_t(secret.size()));
        DATA_BLOB data{DWORD(raw.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(raw.data())};
        DATA_BLOB binding{DWORD(name.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(const_cast<wchar_t*>(name.data()))};
        DATA_BLOB cipher{};
        const bool protectedOk = CryptProtectData(&data, L"SerialCtl Qt AI", &binding, nullptr, nullptr,
                                                  CRYPTPROTECT_UI_FORBIDDEN, &cipher) != FALSE;
        if (!raw.empty()) SecureZeroMemory(raw.data(), raw.size() * sizeof(wchar_t));
        if (!protectedOk) return false;
        HKEY key{};
        bool ok = RegCreateKeyExW(HKEY_CURRENT_USER, Path, 0, nullptr, 0, KEY_SET_VALUE,
                                  nullptr, &key, nullptr) == ERROR_SUCCESS;
        if (ok) {
            ok = RegSetValueExW(key, name.c_str(), 0, REG_BINARY, cipher.pbData, cipher.cbData) == ERROR_SUCCESS;
            RegCloseKey(key);
        }
        LocalFree(cipher.pbData);
        return ok;
    }

    bool load(QString& secret) const {
        secret.clear();
        if (!valid()) return false;
        const auto name = valueName();
        DWORD size = 0;
        if (RegGetValueW(HKEY_CURRENT_USER, Path, name.c_str(), RRF_RT_REG_BINARY, nullptr, nullptr, &size) != ERROR_SUCCESS ||
            size == 0 || size > 65536)
            return false;
        std::vector<BYTE> buffer(size);
        if (RegGetValueW(HKEY_CURRENT_USER, Path, name.c_str(), RRF_RT_REG_BINARY, nullptr,
                         buffer.data(), &size) != ERROR_SUCCESS)
            return false;
        DATA_BLOB cipher{size, buffer.data()};
        DATA_BLOB binding{DWORD(name.size() * sizeof(wchar_t)), reinterpret_cast<BYTE*>(const_cast<wchar_t*>(name.data()))};
        DATA_BLOB clear{};
        if (!CryptUnprotectData(&cipher, nullptr, &binding, nullptr, nullptr,
                                CRYPTPROTECT_UI_FORBIDDEN, &clear))
            return false;
        const bool ok = clear.cbData > 0 && clear.cbData <= DWORD(maxChars_) * sizeof(wchar_t) &&
                        (clear.cbData % sizeof(wchar_t) == 0);
        if (ok) {
            secret = QString::fromUtf16(reinterpret_cast<const ushort*>(clear.pbData),
                                        int(clear.cbData / sizeof(wchar_t)));
            if (hasForbiddenSecretChars(secret)) {
                secret.clear();
            }
        }
        if (clear.pbData && clear.cbData) SecureZeroMemory(clear.pbData, clear.cbData);
        LocalFree(clear.pbData);
        return ok && !secret.isEmpty();
    }

    bool forget() const {
        if (!valid()) return false;
        const auto name = valueName();
        const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, Path, name.c_str());
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    static QVariantList entries(const QString& targetKind) {
        QVariantList rows;
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, Path, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return rows;
        for (DWORD i = 0;; ++i) {
            wchar_t name[8192];
            DWORD count = DWORD(std::size(name)), type = 0;
            const auto result = RegEnumValueW(key, i, name, &count, nullptr, &type, nullptr, nullptr);
            if (result == ERROR_MORE_DATA) continue;
            if (result != ERROR_SUCCESS) break;
            if (type != REG_BINARY || count == 0 || (count % 2) != 0) continue;
            const QByteArray raw = QByteArray::fromHex(QString::fromWCharArray(name, int(count)).toLatin1());
            const auto doc = QJsonDocument::fromJson(raw);
            if (!doc.isObject()) continue;
            const auto obj = doc.object();
            if (obj.value(QStringLiteral("kind")).toString() != targetKind) continue;
            if (targetKind == QStringLiteral("gw")) {
                const QString url = obj.value(QStringLiteral("url")).toString();
                if (!url.isEmpty()) rows.append(QVariantMap{{QStringLiteral("url"), url}});
            } else if (targetKind == QStringLiteral("ssh")) {
                const QString host = obj.value(QStringLiteral("host")).toString();
                const int port = obj.value(QStringLiteral("port")).toInt();
                const QString user = obj.value(QStringLiteral("user")).toString();
                if (!host.isEmpty() && port > 0 && port <= 65535 && !user.isEmpty()) {
                    rows.append(QVariantMap{{QStringLiteral("host"), host},
                                            {QStringLiteral("port"), port},
                                            {QStringLiteral("user"), user}});
                }
            }
        }
        RegCloseKey(key);
        return rows;
    }
#else
public:
    bool exists() const { return false; }
    bool save(const QString&) const { return false; }
    bool load(QString& secret) const { secret.clear(); return false; }
    bool forget() const { return false; }
    static QVariantList entries(const QString&) { return {}; }
#endif
};
} // namespace serialctl::qt

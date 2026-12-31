#include "LocalInterfaces.h"
#include <QHostAddress>
#include <QNetworkInterface>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <map>
#include <string>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <wincrypt.h>
#endif

namespace serialctl::qt {
namespace {

#ifdef Q_OS_WIN
std::wstring toLowerCopy(const wchar_t* text) {
    if (!text) return {};
    std::wstring out(text);
    for (wchar_t& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

bool containsVirtualAdapterToken(const std::wstring& lowerText) {
    if (lowerText.empty()) return false;
    static constexpr const wchar_t* kVirtualTokens[] = {
        L"virtual", L"hyper-v", L"vethernet", L"vmware", L"virtualbox",
        L"wsl", L"docker", L"tunnel", L"tailscale", L"wireguard",
        L"zerotier", L"wintun", L"tap-", L"tap ", L"clash",
        L"mihomo", L"sing-box", L"npcap", L"bluetooth", L"loopback",
        L"teredo", L"isatap", L"vpn"
    };
    for (const wchar_t* token : kVirtualTokens) {
        if (lowerText.find(token) != std::wstring::npos) return true;
    }
    return false;
}

quint32 probeDefaultRouteIpv4() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 0;
    quint32 localHostOrder = 0;
    static constexpr const char* kTargets[] = {"223.5.5.5", "8.8.8.8"};
    for (const char* target : kTargets) {
        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET) continue;
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(53);
        if (inet_pton(AF_INET, target, &dst.sin_addr) == 1 &&
            connect(sock, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst)) == 0) {
            sockaddr_in local{};
            int len = sizeof(local);
            if (getsockname(sock, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
                const quint32 ip = qFromBigEndian<quint32>(local.sin_addr.s_addr);
                if (ip != 0 && (ip & 0xFF000000u) != 0x7F000000u) {
                    localHostOrder = ip;
                    closesocket(sock);
                    break;
                }
            }
        }
        closesocket(sock);
    }
    WSACleanup();
    return localHostOrder;
}

int scoreIpv4Address(quint32 hostOrderIp, bool isVirtual, bool isPhysicalEthernet,
                     bool isPhysicalWifi, bool hasGateway, quint32 routeHintIp) {
    const bool isApipa = (hostOrderIp & 0xFFFF0000u) == 0xA9FE0000u;
    const bool isBenchmarkProxy = (hostOrderIp & 0xFFFE0000u) == 0xC6120000u;
    const bool isCgnat = (hostOrderIp & 0xFFC00000u) == 0x64400000u;
    const bool isRfc1918 = (hostOrderIp & 0xFF000000u) == 0x0A000000u ||
                           (hostOrderIp & 0xFFF00000u) == 0xAC100000u ||
                           (hostOrderIp & 0xFFFF0000u) == 0xC0A80000u;

    int score = 0;
    if (isPhysicalEthernet) score += 420;
    else if (isPhysicalWifi) score += 410;
    if (hasGateway && !isVirtual && !isBenchmarkProxy) score += 150;
    if (isRfc1918) score += 80;
    if (routeHintIp != 0 && hostOrderIp == routeHintIp && !isVirtual && !isBenchmarkProxy && !isApipa)
        score += 60;
    if (isVirtual) score -= 300;
    if (isBenchmarkProxy) score -= 400;
    if (isCgnat) score -= 200;
    if (isApipa) score -= 500;
    return score;
}
#endif

} // namespace

QStringList prioritizedIpv4Interfaces() {
    struct Candidate {
        QString ip;
        int score = 0;
    };
    std::vector<Candidate> candidates;
    std::map<QString, size_t> indexByIp;
    auto addCandidate = [&](const QString& ip, int score) {
        if (ip.isEmpty() || ip == QStringLiteral("127.0.0.1")) return;
        const auto it = indexByIp.find(ip);
        if (it == indexByIp.end()) {
            indexByIp[ip] = candidates.size();
            candidates.push_back({ip, score});
        } else if (score > candidates[it->second].score) {
            candidates[it->second].score = score;
        }
    };

#ifdef Q_OS_WIN
    const quint32 routeHint = probeDefaultRouteIpv4();
    if (HMODULE iphlp = LoadLibraryW(L"iphlpapi.dll")) {
        using PFN_GetAdaptersAddresses = ULONG(WINAPI*)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES, PULONG);
        const auto pGetAdaptersAddresses =
            reinterpret_cast<PFN_GetAdaptersAddresses>(GetProcAddress(iphlp, "GetAdaptersAddresses"));
        if (pGetAdaptersAddresses) {
            constexpr ULONG kFlags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
                                     GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
            ULONG bufLen = 16384;
            std::vector<quint8> buffer(bufLen);
            ULONG ret = ERROR_BUFFER_OVERFLOW;
            for (int attempt = 0; attempt < 3; ++attempt) {
                buffer.resize(bufLen);
                auto* adapters = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
                ret = pGetAdaptersAddresses(AF_INET, kFlags, nullptr, adapters, &bufLen);
                if (ret != ERROR_BUFFER_OVERFLOW) break;
            }
            if (ret == ERROR_SUCCESS) {
                for (PIP_ADAPTER_ADDRESSES adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
                     adapter != nullptr;
                     adapter = adapter->Next) {
                    if (adapter->OperStatus != IfOperStatusUp) continue;
                    if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

                    const std::wstring lowerDesc = toLowerCopy(adapter->Description);
                    const std::wstring lowerFriendly = toLowerCopy(adapter->FriendlyName);
                    const bool isVirtual = (adapter->IfType == IF_TYPE_TUNNEL || adapter->IfType == 53) ||
                                           containsVirtualAdapterToken(lowerDesc) ||
                                           containsVirtualAdapterToken(lowerFriendly);

                    bool hasGateway = false;
                    for (PIP_ADAPTER_GATEWAY_ADDRESS gw = adapter->FirstGatewayAddress; gw != nullptr; gw = gw->Next) {
                        if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET) {
                            const auto* gsin = reinterpret_cast<const sockaddr_in*>(gw->Address.lpSockaddr);
                            if (gsin->sin_addr.s_addr != 0) {
                                hasGateway = true;
                                break;
                            }
                        }
                    }

                    const bool isPhysicalEthernet = (adapter->IfType == IF_TYPE_ETHERNET_CSMACD) && !isVirtual;
                    const bool isPhysicalWifi = (adapter->IfType == IF_TYPE_IEEE80211) && !isVirtual;

                    for (PIP_ADAPTER_UNICAST_ADDRESS ua = adapter->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
                        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
                        const auto* sin = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
                        const quint32 hostOrderIp = qFromBigEndian<quint32>(sin->sin_addr.s_addr);
                        if (hostOrderIp == 0 || (hostOrderIp & 0xFF000000u) == 0x7F000000u) continue;
                        const QHostAddress addr(hostOrderIp);
                        if (addr.isMulticast() || addr == QHostAddress::Broadcast) continue;
                        const int score = scoreIpv4Address(hostOrderIp, isVirtual, isPhysicalEthernet,
                                                           isPhysicalWifi, hasGateway, routeHint);
                        addCandidate(addr.toString(), score);
                    }
                }
            }
        }
        FreeLibrary(iphlp);
    }
#endif

    // Ensure every active Qt IPv4 interface is also available (fallback or supplemental).
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp)) continue;
        for (const auto& entry : iface.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || !ip.toIPv4Address() ||
                ip.isLoopback() || ip.isMulticast() || ip == QHostAddress::Broadcast)
                continue;
            const auto text = ip.toString();
            if (indexByIp.find(text) == indexByIp.end()) addCandidate(text, -50);
        }
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& a, const Candidate& b) { return a.score > b.score; });

    QStringList result;
    result.reserve(int(candidates.size()) + 1);
    for (const auto& c : candidates) result.append(c.ip);
    result.append(QStringLiteral("127.0.0.1"));
    return result;
}

QString defaultOutboundIpv4() {
    const auto list = prioritizedIpv4Interfaces();
    return list.isEmpty() ? QStringLiteral("127.0.0.1") : list.first();
}

QByteArray protectLocalSecret(const QByteArray& plain, const char* purpose) {
    if (plain.isEmpty()) return {};
#ifdef Q_OS_WIN
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB entropy{};
    if (purpose && *purpose) {
        entropy.cbData = static_cast<DWORD>(std::strlen(purpose));
        entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(purpose));
    }
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"SerialCtl", entropy.cbData ? &entropy : nullptr,
                          nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    QByteArray result(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return result;
#else
    Q_UNUSED(purpose);
    return {};
#endif
}

QByteArray unprotectLocalSecret(const QByteArray& blob, const char* purpose) {
    if (blob.isEmpty()) return {};
#ifdef Q_OS_WIN
    DATA_BLOB in{static_cast<DWORD>(blob.size()), reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()))};
    DATA_BLOB entropy{};
    if (purpose && *purpose) {
        entropy.cbData = static_cast<DWORD>(std::strlen(purpose));
        entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(purpose));
    }
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, entropy.cbData ? &entropy : nullptr,
                            nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    QByteArray result(reinterpret_cast<const char*>(out.pbData), int(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return result;
#else
    Q_UNUSED(purpose);
    return {};
#endif
}

} // namespace serialctl::qt

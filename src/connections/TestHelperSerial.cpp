#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "TestHelperSerial.h"
#include "Win32Helpers.h"
#include <algorithm>
#include <cstring>

namespace serialctl {
namespace {

struct WsaScope {
    bool ok = false;
    WsaScope() {
        WSADATA data{};
        ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    ~WsaScope() {
        if (ok) WSACleanup();
    }
};

std::uint16_t ReadU16LE(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t ReadU32LE(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void WriteU16LE(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFF);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
}

void WriteU32LE(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFF);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
}

bool ResolveIpv4Udp(const std::wstring& host, std::uint16_t port, sockaddr_in& out, std::wstring& error) {
    std::string hostUtf8 = WideToMultiByte(host, CP_UTF8);
    if (hostUtf8.empty()) {
        error = L"远端主机地址为空";
        return false;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* list = nullptr;
    const std::string portText = std::to_string(port);
    if (getaddrinfo(hostUtf8.c_str(), portText.c_str(), &hints, &list) != 0 || !list) {
        error = L"无法解析 TestHelper 主机地址：" + host;
        return false;
    }
    std::memcpy(&out, list->ai_addr, sizeof(sockaddr_in));
    freeaddrinfo(list);
    return true;
}

bool SendFrames(SOCKET sock, const sockaddr_in& target, std::uint16_t cmd,
                const std::uint8_t* data, std::size_t length) {
    const auto frames = testhelper_proto::EncodeFrames(cmd, data, length);
    for (const auto& frame : frames) {
        const int sent = sendto(sock, reinterpret_cast<const char*>(frame.data()),
                                static_cast<int>(frame.size()), 0,
                                reinterpret_cast<const sockaddr*>(&target), sizeof(target));
        if (sent != static_cast<int>(frame.size())) return false;
    }
    return true;
}

struct FrameAssembler {
    bool active = false;
    std::uint16_t cmd = 0;
    Bytes buffer;

    bool Push(const std::uint8_t* packet, std::size_t size, std::uint16_t& outCmd, Bytes& outPayload) {
        if (size < testhelper_proto::HeaderBytes) return false;
        if (ReadU32LE(packet) != testhelper_proto::Magic) return false;
        const std::uint8_t frag = packet[4];
        const std::uint16_t pktCmd = ReadU16LE(packet + 6);
        const std::uint32_t payloadLen = ReadU32LE(packet + 8);
        if (payloadLen > testhelper_proto::MaxChunkPayload ||
            testhelper_proto::HeaderBytes + payloadLen > size) {
            return false;
        }
        const std::uint8_t* body = packet + testhelper_proto::HeaderBytes;
        if (frag == testhelper_proto::FragSingle) {
            active = false;
            buffer.clear();
            outCmd = pktCmd;
            outPayload.assign(body, body + payloadLen);
            return true;
        }
        if (frag == testhelper_proto::FragFirst) {
            active = true;
            cmd = pktCmd;
            buffer.assign(body, body + payloadLen);
            return false;
        }
        if (!active || pktCmd != cmd) {
            active = false;
            buffer.clear();
            return false;
        }
        if (buffer.size() + payloadLen > 262144u) {
            active = false;
            buffer.clear();
            return false;
        }
        buffer.insert(buffer.end(), body, body + payloadLen);
        if (frag == testhelper_proto::FragLast) {
            active = false;
            outCmd = cmd;
            outPayload = std::move(buffer);
            buffer.clear();
            return true;
        }
        return false;
    }
};

bool WaitPacket(SOCKET sock, const sockaddr_in& expectedPeer, std::uint16_t expectedCmd,
                Bytes& outPayload, ULONGLONG deadline, const std::atomic_bool* cancel,
                FrameAssembler& assembler) {
    std::uint8_t buf[2048]{};
    for (;;) {
        if (cancel && *cancel) return false;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const ULONGLONG remaining = deadline - now;
        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(sock, &fds);
        timeval tv{};
        const ULONGLONG slice = std::min<ULONGLONG>(remaining, 100);
        tv.tv_sec = static_cast<long>(slice / 1000);
        tv.tv_usec = static_cast<long>((slice % 1000) * 1000);
        const int ready = select(0, &fds, nullptr, nullptr, &tv);
        if (ready < 0) return false;
        if (ready == 0) continue;
        sockaddr_in from{};
        int fromLen = sizeof(from);
        const int n = recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                               reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;
        if (from.sin_addr.s_addr != expectedPeer.sin_addr.s_addr || from.sin_port != expectedPeer.sin_port) {
            continue;
        }
        std::uint16_t cmd = 0;
        Bytes payload;
        if (assembler.Push(buf, static_cast<std::size_t>(n), cmd, payload) && cmd == expectedCmd) {
            outPayload = std::move(payload);
            return true;
        }
    }
}

bool EqualAsciiCaseInsensitive(const std::wstring& a, const std::wstring& b) {
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

} // namespace

std::wstring TestHelperPortInfo::ComName() const {
    return L"COM" + std::to_wstring(comNumber);
}

std::wstring TestHelperPortInfo::Description() const {
    std::wstring desc = ComName();
    if (baudRate > 0) {
        desc += L" · " + std::to_wstring(baudRate) + L" (TestHelper)";
    } else {
        desc += L" · TestHelper";
    }
    return desc;
}

namespace testhelper_proto {

std::vector<Bytes> EncodeFrames(std::uint16_t cmd, const std::uint8_t* data, std::size_t length) {
    std::vector<Bytes> frames;
    const std::size_t chunkCount = length == 0 ? 1 : (length + MaxChunkPayload - 1) / MaxChunkPayload;
    frames.reserve(chunkCount);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < chunkCount; ++i) {
        const std::size_t chunkLen = length == 0 ? 0 : std::min(MaxChunkPayload, length - offset);
        Bytes frame(HeaderBytes + chunkLen, 0);
        WriteU32LE(frame.data(), Magic);
        if (chunkCount == 1) {
            frame[4] = FragSingle;
        } else if (i == 0) {
            frame[4] = FragFirst;
        } else if (i + 1 == chunkCount) {
            frame[4] = FragLast;
        } else {
            frame[4] = FragMiddle;
        }
        frame[5] = 0;
        WriteU16LE(frame.data() + 6, cmd);
        WriteU32LE(frame.data() + 8, static_cast<std::uint32_t>(chunkLen));
        if (chunkLen > 0 && data) {
            std::memcpy(frame.data() + HeaderBytes, data + offset, chunkLen);
        }
        offset += chunkLen;
        frames.push_back(std::move(frame));
    }
    return frames;
}

bool DecodePortList(const Bytes& payload, std::vector<TestHelperPortInfo>& out) {
    out.clear();
    if (payload.size() < 4) return false;
    const std::uint32_t totalBytes = ReadU32LE(payload.data());
    if (totalBytes % 48 != 0 || 4u + totalBytes > payload.size()) return false;
    const std::size_t count = totalBytes / 48;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* rec = payload.data() + 4 + i * 48;
        TestHelperPortInfo info;
        info.comNumber = rec[0];
        info.baudRate = ReadU32LE(rec + 4);
        info.dataBits = rec[8];
        info.parity = static_cast<char>(rec[9]);
        info.stopBits = rec[10];
        const std::uint32_t port = ReadU32LE(rec + 44);
        if (info.comNumber == 0 || port == 0 || port > 65535u) continue;
        info.servicePort = static_cast<std::uint16_t>(port);
        out.push_back(info);
    }
    return true;
}

} // namespace testhelper_proto

bool DiscoverTestHelperPorts(const std::wstring& host, std::uint16_t controlPort,
                             std::vector<TestHelperPortInfo>& outPorts, std::wstring& error,
                             const std::atomic_bool* cancel, unsigned long timeoutMs) {
    outPorts.clear();
    WsaScope wsa;
    if (!wsa.ok) {
        error = L"WSAStartup 失败";
        return false;
    }
    sockaddr_in target{};
    if (!ResolveIpv4Udp(host, controlPort ? controlPort : testhelper_proto::ControlPort, target, error)) {
        return false;
    }
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        error = L"无法创建 UDP 查询套接字";
        return false;
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = INADDR_ANY;
    local.sin_port = 0;
    if (bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        closesocket(sock);
        error = L"无法绑定本地 UDP 端口";
        return false;
    }
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    FrameAssembler assembler;
    Bytes ackPayload;
    if (!SendFrames(sock, target, testhelper_proto::CmdHandshake, nullptr, 0) ||
        !WaitPacket(sock, target, testhelper_proto::CmdHandshakeAck, ackPayload, deadline, cancel, assembler)) {
        closesocket(sock);
        error = (cancel && *cancel) ? L"查询已取消" : L"TestHelper 服务未响应";
        return false;
    }
    Bytes listPayload;
    if (!SendFrames(sock, target, testhelper_proto::CmdQueryPorts, nullptr, 0) ||
        !WaitPacket(sock, target, testhelper_proto::CmdQueryPorts, listPayload, deadline, cancel, assembler)) {
        closesocket(sock);
        error = (cancel && *cancel) ? L"查询已取消" : L"TestHelper 串口列表查询超时";
        return false;
    }
    closesocket(sock);
    if (!testhelper_proto::DecodePortList(listPayload, outPorts)) {
        error = L"TestHelper 返回了无效的串口列表";
        return false;
    }
    error.clear();
    return true;
}

bool TestHelperSerialSession::Start(const std::wstring& host, std::uint16_t controlPort,
                                    const std::wstring& serialName, DataCallback data,
                                    StatusCallback status, std::wstring& error) {
    Stop();
    if (cancel_.exchange(false)) {
        error = L"连接已取消。";
        return false;
    }
    stopping_ = false;
    data_ = std::move(data);
    status_ = std::move(status);

    std::vector<TestHelperPortInfo> ports;
    if (!DiscoverTestHelperPorts(host, controlPort, ports, error, &cancel_, 1500)) {
        return false;
    }
    auto it = std::find_if(ports.begin(), ports.end(), [&](const TestHelperPortInfo& item) {
        return EqualAsciiCaseInsensitive(item.ComName(), serialName);
    });
    if (it == ports.end()) {
        error = L"TestHelper 未打开目标串口：" + serialName;
        return false;
    }
    servicePort_ = it->servicePort;

    WsaScope wsa;
    if (!wsa.ok) {
        error = L"WSAStartup 失败";
        return false;
    }
    sockaddr_in target{};
    if (!ResolveIpv4Udp(host, servicePort_, target, error)) {
        return false;
    }
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        error = L"无法创建 TestHelper 数据套接字";
        return false;
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = INADDR_ANY;
    local.sin_port = 0;
    if (bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        closesocket(sock);
        error = L"无法绑定本地 UDP 数据端口";
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + 1500;
    FrameAssembler assembler;
    Bytes ackPayload;
    if (!SendFrames(sock, target, testhelper_proto::CmdHandshake, nullptr, 0) ||
        !WaitPacket(sock, target, testhelper_proto::CmdHandshakeAck, ackPayload, deadline, &cancel_, assembler)) {
        closesocket(sock);
        error = cancel_ ? L"连接已取消。" : L"TestHelper 串口数据通道握手超时";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(socketMutex_);
        socket_ = static_cast<std::uintptr_t>(sock);
        peerAddr_.resize(sizeof(target));
        std::memcpy(peerAddr_.data(), &target, sizeof(target));
    }
    connected_ = true;
    reader_ = std::thread(&TestHelperSerialSession::ReadLoop, this);
    return true;
}

void TestHelperSerialSession::CloseSocket() {
    std::lock_guard<std::mutex> lock(socketMutex_);
    if (socket_ != ~std::uintptr_t(0)) {
        closesocket(static_cast<SOCKET>(socket_));
        socket_ = ~std::uintptr_t(0);
    }
}

void TestHelperSerialSession::Cancel() {
    cancel_ = true;
    CloseSocket();
}

void TestHelperSerialSession::Stop() {
    stopping_ = true;
    connected_ = false;
    CloseSocket();
    if (reader_.joinable()) {
        reader_.join();
    }
    data_ = {};
    status_ = {};
}

bool TestHelperSerialSession::Send(const Bytes& data, std::wstring& error) {
    if (!connected_) {
        error = L"远程会话已断开";
        return false;
    }
    if (data.empty() || data.size() > 65536) {
        error = L"单次输入必须为 1–65536 字节";
        return false;
    }
    std::lock_guard<std::mutex> lock(socketMutex_);
    if (socket_ == ~std::uintptr_t(0) || peerAddr_.size() != sizeof(sockaddr_in)) {
        error = L"远程会话已断开";
        return false;
    }
    sockaddr_in target{};
    std::memcpy(&target, peerAddr_.data(), sizeof(target));
    if (!SendFrames(static_cast<SOCKET>(socket_), target, testhelper_proto::CmdSerialTx,
                    data.data(), data.size())) {
        error = L"发送数据到 TestHelper 失败";
        return false;
    }
    return true;
}

void TestHelperSerialSession::ReadLoop() {
    WsaScope wsa;
    sockaddr_in peer{};
    {
        std::lock_guard<std::mutex> lock(socketMutex_);
        if (peerAddr_.size() == sizeof(peer)) {
            std::memcpy(&peer, peerAddr_.data(), sizeof(peer));
        }
    }
    FrameAssembler assembler;
    std::uint8_t buf[2048]{};
    ULONGLONG lastKeepalive = GetTickCount64();

    while (!stopping_ && connected_) {
        SOCKET sock = INVALID_SOCKET;
        {
            std::lock_guard<std::mutex> lock(socketMutex_);
            sock = socket_ == ~std::uintptr_t(0) ? INVALID_SOCKET : static_cast<SOCKET>(socket_);
        }
        if (sock == INVALID_SOCKET) break;

        fd_set fds{};
        FD_ZERO(&fds);
        FD_SET(sock, &fds);
        timeval tv{0, 200000};
        const int ready = select(0, &fds, nullptr, nullptr, &tv);
        if (ready < 0) break;

        const ULONGLONG now = GetTickCount64();
        if (now - lastKeepalive >= 1000) {
            std::lock_guard<std::mutex> lock(socketMutex_);
            if (socket_ != ~std::uintptr_t(0)) {
                SendFrames(static_cast<SOCKET>(socket_), peer, testhelper_proto::CmdHandshake, nullptr, 0);
            }
            lastKeepalive = now;
        }

        if (ready == 0) continue;

        sockaddr_in from{};
        int fromLen = sizeof(from);
        const int n = recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                               reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) {
            if (stopping_) break;
            continue;
        }
        if (from.sin_addr.s_addr != peer.sin_addr.s_addr || from.sin_port != peer.sin_port) {
            continue;
        }
        std::uint16_t cmd = 0;
        Bytes payload;
        if (assembler.Push(buf, static_cast<std::size_t>(n), cmd, payload)) {
            if (cmd == testhelper_proto::CmdSerialRx && !payload.empty() && data_) {
                data_(payload);
            }
        }
    }
    connected_ = false;
    if (!stopping_ && status_) {
        status_(L"TestHelper 远程串口连接已断开", true);
    }
}

} // namespace serialctl

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "SharedSerialConnection.h"
#include "TestHelperSerial.h"
#include <atomic>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using serialctl::Bytes;
using serialctl::TestHelperPortInfo;
namespace proto = serialctl::testhelper_proto;

void Require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

std::uint16_t ReadU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t ReadU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void WriteU32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFF);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
}

Bytes BuildPortListPayload(const std::vector<TestHelperPortInfo>& ports) {
    const std::uint32_t total = static_cast<std::uint32_t>(ports.size() * 48);
    Bytes payload(4 + total, 0);
    WriteU32(payload.data(), total);
    for (std::size_t i = 0; i < ports.size(); ++i) {
        std::uint8_t* rec = payload.data() + 4 + i * 48;
        rec[0] = ports[i].comNumber;
        WriteU32(rec + 4, ports[i].baudRate);
        rec[8] = ports[i].dataBits;
        rec[9] = static_cast<std::uint8_t>(ports[i].parity);
        rec[10] = ports[i].stopBits;
        WriteU32(rec + 44, ports[i].servicePort);
    }
    return payload;
}

SOCKET BindLoopbackUdp(std::uint16_t& port) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Require(s != INVALID_SOCKET, "create UDP socket");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    addr.sin_port = 0;
    Require(bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "bind loopback UDP");
    int len = sizeof(addr);
    Require(getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0, "getsockname");
    port = ntohs(addr.sin_port);
    return s;
}

void TestCodec() {
    Bytes big(2500);
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<std::uint8_t>((i * 29 + 7) & 0xFF);
    }
    const auto frames = proto::EncodeFrames(proto::CmdSerialTx, big.data(), big.size());
    Require(frames.size() == 3, "2500 bytes should split into 3 TestHelper frames");
    Require(frames[0][4] == proto::FragFirst && frames[1][4] == proto::FragMiddle && frames[2][4] == proto::FragLast,
            "fragment flags must be 1, 0, 2");
    Require(ReadU32(frames[0].data() + 8) == proto::MaxChunkPayload, "first chunk must be 1012 bytes");
    Require(ReadU32(frames[2].data() + 8) == 2500 - 2 * proto::MaxChunkPayload, "last chunk remainder");

    const std::vector<TestHelperPortInfo> expected{
        {7, 115200, 8, 'N', 1, 8001},
        {12, 9600, 8, 'E', 1, 8002},
    };
    std::vector<TestHelperPortInfo> decoded;
    Require(proto::DecodePortList(BuildPortListPayload(expected), decoded) && decoded.size() == 2,
            "DecodePortList must decode 2 records");
    Require(decoded[0].ComName() == L"COM7" && decoded[0].baudRate == 115200 && decoded[0].servicePort == 8001,
            "first decoded record mismatch");
    Require(decoded[1].ComName() == L"COM12" && decoded[1].baudRate == 9600 && decoded[1].servicePort == 8002,
            "second decoded record mismatch");
    std::vector<TestHelperPortInfo> bad;
    Require(!proto::DecodePortList({1, 0, 0}, bad), "truncated header must fail");
    Require(!proto::DecodePortList({10, 0, 0, 0, 0}, bad), "unaligned totalBytes must fail");
    std::cout << "[PASS] TestHelper frame & port-list codec\n";
}

void TestDiscoveryAndRawStream() {
    std::uint16_t ctrlPort = 0;
    std::uint16_t dataPort = 0;
    SOCKET ctrlSock = BindLoopbackUdp(ctrlPort);
    SOCKET dataSock = BindLoopbackUdp(dataPort);

    std::atomic_bool stopServer{false};
    std::atomic_bool ctrlRegistered{false};
    std::atomic_bool dataRegistered{false};
    Bytes serverReceivedTx;
    std::mutex txMutex;

    const std::vector<TestHelperPortInfo> ports{
        {7, 115200, 8, 'N', 1, dataPort},
    };
    const Bytes portListPayload = BuildPortListPayload(ports);

    // Multi-fragment raw payload mixing UTF-8 and GBK (>1012 bytes) to verify raw transparency.
    Bytes rxPayload;
    const std::string gbkAndUtf8 = "\xD6\xD0\xCE\xC4GBK|\xE4\xB8\xAD\xE6\x96\x87UTF8|";
    while (rxPayload.size() < 1600) {
        rxPayload.insert(rxPayload.end(), gbkAndUtf8.begin(), gbkAndUtf8.end());
    }

    std::thread ctrlThread([&] {
        std::uint8_t buf[2048]{};
        while (!stopServer) {
            fd_set fds{};
            FD_ZERO(&fds);
            FD_SET(ctrlSock, &fds);
            timeval tv{0, 50000};
            if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            sockaddr_in from{};
            int fromLen = sizeof(from);
            const int n = recvfrom(ctrlSock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n < static_cast<int>(proto::HeaderBytes)) continue;
            if (ReadU32(buf) != proto::Magic) continue;
            const std::uint16_t cmd = ReadU16(buf + 6);
            if (cmd == proto::CmdHandshake) {
                ctrlRegistered = true;
                for (const auto& f : proto::EncodeFrames(proto::CmdHandshakeAck, nullptr, 0)) {
                    sendto(ctrlSock, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), fromLen);
                }
            } else if (cmd == proto::CmdQueryPorts && ctrlRegistered) {
                for (const auto& f : proto::EncodeFrames(proto::CmdQueryPorts, portListPayload.data(), portListPayload.size())) {
                    sendto(ctrlSock, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), fromLen);
                }
            }
        }
    });

    std::thread dataThread([&] {
        std::uint8_t buf[2048]{};
        Bytes rxAsm;
        while (!stopServer) {
            fd_set fds{};
            FD_ZERO(&fds);
            FD_SET(dataSock, &fds);
            timeval tv{0, 50000};
            if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            sockaddr_in from{};
            int fromLen = sizeof(from);
            const int n = recvfrom(dataSock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n < static_cast<int>(proto::HeaderBytes)) continue;
            if (ReadU32(buf) != proto::Magic) continue;
            const std::uint8_t frag = buf[4];
            const std::uint16_t cmd = ReadU16(buf + 6);
            const std::uint32_t plen = ReadU32(buf + 8);
            if (proto::HeaderBytes + plen > static_cast<std::size_t>(n)) continue;
            if (cmd == proto::CmdHandshake) {
                const bool first = !dataRegistered.exchange(true);
                for (const auto& f : proto::EncodeFrames(proto::CmdHandshakeAck, nullptr, 0)) {
                    sendto(dataSock, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0,
                           reinterpret_cast<sockaddr*>(&from), fromLen);
                }
                if (first) {
                    for (const auto& f : proto::EncodeFrames(proto::CmdSerialRx, rxPayload.data(), rxPayload.size())) {
                        sendto(dataSock, reinterpret_cast<const char*>(f.data()), static_cast<int>(f.size()), 0,
                               reinterpret_cast<sockaddr*>(&from), fromLen);
                    }
                }
            } else if (cmd == proto::CmdSerialTx && dataRegistered) {
                const std::uint8_t* body = buf + proto::HeaderBytes;
                if (frag == proto::FragSingle) {
                    std::lock_guard<std::mutex> lock(txMutex);
                    serverReceivedTx.insert(serverReceivedTx.end(), body, body + plen);
                } else {
                    rxAsm.insert(rxAsm.end(), body, body + plen);
                    if (frag == proto::FragLast) {
                        std::lock_guard<std::mutex> lock(txMutex);
                        serverReceivedTx.insert(serverReceivedTx.end(), rxAsm.begin(), rxAsm.end());
                        rxAsm.clear();
                    }
                }
            }
        }
    });

    std::vector<TestHelperPortInfo> discovered;
    std::wstring error;
    Require(serialctl::DiscoverTestHelperPorts(L"127.0.0.1", ctrlPort, discovered, error),
            "DiscoverTestHelperPorts must succeed against loopback TestHelper fixture");
    Require(discovered.size() == 1 && discovered[0].ComName() == L"COM7" && discovered[0].servicePort == dataPort,
            "discovered port info mismatch");

    // Verify SharedSerialConnection delegates transparently when instance == "testhelper"
    serialctl::SharedSerialConnection conn(L"127.0.0.1", ctrlPort, L"COM7",
                                           serialctl::SharedSerialConnection::TestHelperInstanceId);
    Bytes clientReceivedRx;
    std::mutex rxMutex;
    HANDLE rxReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Require(conn.Start(
        [&](const Bytes& chunk) {
            std::lock_guard<std::mutex> lock(rxMutex);
            clientReceivedRx.insert(clientReceivedRx.end(), chunk.begin(), chunk.end());
            if (clientReceivedRx.size() >= rxPayload.size()) SetEvent(rxReady);
        },
        [](const std::wstring&, bool) {}, error),
        "SharedSerialConnection::Start for TestHelper must succeed");
    Require(!conn.SupportsTransfer(), "TestHelper connection must not claim Xfer support");
    Require(WaitForSingleObject(rxReady, 3000) == WAIT_OBJECT_0, "did not receive multi-fragment serial RX");
    {
        std::lock_guard<std::mutex> lock(rxMutex);
        Require(clientReceivedRx == rxPayload, "received raw RX bytes must match byte-for-byte");
    }

    Bytes txPayload(1500, 0x5A);
    txPayload[0] = 'A';
    txPayload[1499] = 'Z';
    Require(conn.Send(txPayload, error), "Send over TestHelper connection must succeed");
    const auto txDeadline = GetTickCount64() + 2000;
    bool txMatched = false;
    while (GetTickCount64() < txDeadline) {
        {
            std::lock_guard<std::mutex> lock(txMutex);
            if (serverReceivedTx == txPayload) {
                txMatched = true;
                break;
            }
        }
        Sleep(10);
    }
    Require(txMatched, "server did not receive exact multi-fragment TX bytes");

    conn.Stop();
    Require(!conn.IsConnected(), "IsConnected must be false after Stop()");
    CloseHandle(rxReady);

    stopServer = true;
    closesocket(ctrlSock);
    closesocket(dataSock);
    ctrlThread.join();
    dataThread.join();
    std::cout << "[PASS] TestHelper loopback discovery + SharedSerialConnection raw RX/TX stream\n";
}

} // namespace

int main() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup failed\n";
        return 1;
    }
    try {
        TestCodec();
        TestDiscoveryAndRawStream();
        WSACleanup();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        WSACleanup();
        return 1;
    }
}

#pragma once

#include "Connection.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace serialctl {

struct TestHelperPortInfo {
    std::uint8_t comNumber = 0;
    std::uint32_t baudRate = 0;
    std::uint8_t dataBits = 8;
    char parity = 'N';
    std::uint8_t stopBits = 1;
    std::uint16_t servicePort = 0;

    std::wstring ComName() const;
    std::wstring Description() const;
};

namespace testhelper_proto {
inline constexpr std::uint32_t Magic = 0xFEFEFEFEu;
inline constexpr std::size_t HeaderBytes = 12;
inline constexpr std::size_t MaxChunkPayload = 1012;
inline constexpr std::uint16_t ControlPort = 10000;

inline constexpr std::uint16_t CmdQueryPorts = 1;
inline constexpr std::uint16_t CmdHandshake = 1000;
inline constexpr std::uint16_t CmdSerialRx = 1001;
inline constexpr std::uint16_t CmdSerialTx = 1002;
inline constexpr std::uint16_t CmdHandshakeAck = 2000;

inline constexpr std::uint8_t FragMiddle = 0;
inline constexpr std::uint8_t FragFirst = 1;
inline constexpr std::uint8_t FragLast = 2;
inline constexpr std::uint8_t FragSingle = 3;

std::vector<Bytes> EncodeFrames(std::uint16_t cmd, const std::uint8_t* data, std::size_t length);
bool DecodePortList(const Bytes& payload, std::vector<TestHelperPortInfo>& out);
} // namespace testhelper_proto

bool DiscoverTestHelperPorts(const std::wstring& host, std::uint16_t controlPort,
                             std::vector<TestHelperPortInfo>& outPorts, std::wstring& error,
                             const std::atomic_bool* cancel = nullptr, unsigned long timeoutMs = 600);

class TestHelperSerialSession {
public:
    TestHelperSerialSession() = default;
    ~TestHelperSerialSession() { Stop(); }

    TestHelperSerialSession(const TestHelperSerialSession&) = delete;
    TestHelperSerialSession& operator=(const TestHelperSerialSession&) = delete;

    bool Start(const std::wstring& host, std::uint16_t controlPort, const std::wstring& serialName,
               DataCallback data, StatusCallback status, std::wstring& error);
    void Cancel();
    void Stop();
    bool Send(const Bytes& data, std::wstring& error);
    bool IsConnected() const { return connected_; }

private:
    void ReadLoop();
    void CloseSocket();

    std::atomic_bool cancel_{false};
    std::atomic_bool stopping_{false};
    std::atomic_bool connected_{false};
    std::mutex socketMutex_;
    std::uintptr_t socket_ = ~std::uintptr_t(0);
    std::uint16_t servicePort_ = 0;
    std::vector<std::uint8_t> peerAddr_;
    std::thread reader_;
    DataCallback data_;
    StatusCallback status_;
};

} // namespace serialctl

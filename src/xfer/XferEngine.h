#pragma once
#include "TransferProtocol.h"
#include <windows.h>
#include <cstdint>
#include <string>

namespace serialctl::xfer {

inline constexpr wchar_t XferEngineArgument[] = L"--xfer-engine";
inline constexpr wchar_t ExternalXferEngineName[] = L"serialctl-xfer-engine.exe";
inline constexpr std::uint32_t EngineFrameMagic = 0x52465853u; // 'SXFR'
inline constexpr std::uint32_t EngineMaxFramePayload = 4u * 1024u * 1024u;

enum class EngineMsgType : std::uint8_t {
    // Parent -> Engine
    Start = 1,
    BeginWire = 2,
    WireRx = 3,
    TxAck = 4,
    FinishRaw = 5,
    Cancel = 6,

    // Engine -> Parent
    Ready = 101,
    WireTx = 102,
    AbortWire = 103,
    Metadata = 104,
    Progress = 105,
    Note = 106,
    UnreadTail = 107,
    Done = 108,
};

struct EngineStartPayload {
    Protocol protocol = Protocol::Ymodem;
    Direction direction = Direction::Send;
    std::uint32_t timeoutMs = 10000;
    std::uint32_t retries = 10;
    std::uint64_t receiveLimit = 4ull * 1024 * 1024 * 1024;
    std::uint64_t expectedReceiveBytes = 0;
    std::string pathUtf8;
    std::string filenameUtf8;
};

struct EngineReadyPayload {
    std::uint64_t totalBytes = 0;
    std::string partialPathUtf8;
};

struct EngineTxAckPayload {
    bool ok = false;
    std::string errorUtf8;
};

struct EngineMetadataPayload {
    bool known = false;
    std::uint64_t size = 0;
    std::string peerNameUtf8;
};

struct EngineProgressPayload {
    std::uint64_t bytes = 0;
    std::uint64_t total = 0;
};

struct EngineDonePayload {
    bool success = false;
    bool cancelled = false;
    bool peerAcknowledged = false;
    bool includesPadding = false;
    bool protocolDone = false;
    std::uint64_t bytes = 0;
    std::uint64_t total = 0;
    std::string partialPathUtf8;
    std::string noteUtf8;
};

bool WriteEngineFrame(HANDLE pipe, EngineMsgType type, const void* data, std::uint32_t size);
bool WriteEngineFrame(HANDLE pipe, EngineMsgType type, const Bytes& payload = {});
bool ReadEngineFrame(HANDLE pipe, EngineMsgType& type, Bytes& payload);

Bytes EncodeStartPayload(const EngineStartPayload& start);
bool DecodeStartPayload(const Bytes& payload, EngineStartPayload& out);

Bytes EncodeReadyPayload(const EngineReadyPayload& ready);
bool DecodeReadyPayload(const Bytes& payload, EngineReadyPayload& out);

Bytes EncodeTxAckPayload(const EngineTxAckPayload& ack);
bool DecodeTxAckPayload(const Bytes& payload, EngineTxAckPayload& out);

Bytes EncodeMetadataPayload(const EngineMetadataPayload& meta);
bool DecodeMetadataPayload(const Bytes& payload, EngineMetadataPayload& out);

Bytes EncodeProgressPayload(const EngineProgressPayload& progress);
bool DecodeProgressPayload(const Bytes& payload, EngineProgressPayload& out);

Bytes EncodeFinishRawPayload(std::uint64_t cutoffBytes);
bool DecodeFinishRawPayload(const Bytes& payload, std::uint64_t& cutoffBytes);

Bytes EncodeDonePayload(const EngineDonePayload& done);
bool DecodeDonePayload(const Bytes& payload, EngineDonePayload& out);

Bytes EncodeStringPayload(const std::string& text);
bool DecodeStringPayload(const Bytes& payload, std::string& text);

// Runs one framed protocol engine session on the provided pipe handles.
int RunXferEngineSession(HANDLE inputPipe, HANDLE outputPipe);

// Entrypoint for `serialctl.exe --xfer-engine`.
int RunXferEngineWorker();

} // namespace serialctl::xfer

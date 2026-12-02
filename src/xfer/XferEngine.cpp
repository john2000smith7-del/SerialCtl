#include "XferEngine.h"
#include "FilePaths.h"
#include "Win32Helpers.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace serialctl::xfer {
namespace {

#pragma pack(push, 1)
struct RawFrameHeader {
    std::uint32_t magic = EngineFrameMagic;
    std::uint8_t type = 0;
    std::uint8_t flags = 0;
    std::uint16_t reserved = 0;
    std::uint32_t payloadSize = 0;
};
#pragma pack(pop)
static_assert(sizeof(RawFrameHeader) == 12, "Unexpected RawFrameHeader size");

bool WriteAllBytes(HANDLE handle, const void* data, std::size_t size) {
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(handle, ptr, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        ptr += written;
        size -= written;
    }
    return true;
}

bool ReadExactBytes(HANDLE handle, void* data, std::size_t size) {
    auto* ptr = static_cast<std::uint8_t*>(data);
    while (size > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(handle, ptr, chunk, &got, nullptr) || got == 0) {
            return false;
        }
        ptr += got;
        size -= got;
    }
    return true;
}

void AppendU8(Bytes& out, std::uint8_t v) { out.push_back(v); }
void AppendU32(Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu));
}
void AppendU64(Bytes& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu));
}
void AppendStr(Bytes& out, const std::string& s) {
    AppendU32(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

struct Reader {
    const Bytes& data;
    std::size_t pos = 0;

    bool U8(std::uint8_t& v) {
        if (pos + 1 > data.size()) return false;
        v = data[pos++];
        return true;
    }
    bool U32(std::uint32_t& v) {
        if (pos + 4 > data.size()) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(data[pos++]) << (i * 8);
        return true;
    }
    bool U64(std::uint64_t& v) {
        if (pos + 8 > data.size()) return false;
        v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(data[pos++]) << (i * 8);
        return true;
    }
    bool Str(std::string& s) {
        std::uint32_t len = 0;
        if (!U32(len) || len > EngineMaxFramePayload || pos + len > data.size()) return false;
        s.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
    bool AtEnd() const { return pos == data.size(); }
};

struct EngineFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~EngineFile() { Close(); }
    void Close() {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }
};

std::string LastWin32Utf8(const char* action) {
    return std::string(action) + ": " + WideToMultiByte(Win32ErrorMessage(), CP_UTF8);
}

void CleanupEmptyPartial(std::wstring& temporary) {
    if (temporary.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA partial{};
    const auto ext = ExtendedFilePath(temporary);
    if (GetFileAttributesExW(ext.c_str(), GetFileExInfoStandard, &partial) &&
        !partial.nFileSizeHigh && !partial.nFileSizeLow &&
        DeleteFileW(ext.c_str())) {
        temporary.clear();
    }
}

} // namespace

bool WriteEngineFrame(HANDLE pipe, EngineMsgType type, const void* data, std::uint32_t size) {
    if (!pipe || pipe == INVALID_HANDLE_VALUE || size > EngineMaxFramePayload) return false;
    RawFrameHeader header{};
    header.magic = EngineFrameMagic;
    header.type = static_cast<std::uint8_t>(type);
    header.payloadSize = size;
    if (size <= 65536) {
        Bytes combined(sizeof(header) + size);
        std::memcpy(combined.data(), &header, sizeof(header));
        if (size > 0 && data) {
            std::memcpy(combined.data() + sizeof(header), data, size);
        }
        return WriteAllBytes(pipe, combined.data(), combined.size());
    }
    return WriteAllBytes(pipe, &header, sizeof(header)) &&
           (size == 0 || (data && WriteAllBytes(pipe, data, size)));
}

bool WriteEngineFrame(HANDLE pipe, EngineMsgType type, const Bytes& payload) {
    if (payload.size() > EngineMaxFramePayload) return false;
    return WriteEngineFrame(pipe, type, payload.empty() ? nullptr : payload.data(),
                            static_cast<std::uint32_t>(payload.size()));
}

bool ReadEngineFrame(HANDLE pipe, EngineMsgType& type, Bytes& payload) {
    payload.clear();
    if (!pipe || pipe == INVALID_HANDLE_VALUE) return false;
    RawFrameHeader header{};
    if (!ReadExactBytes(pipe, &header, sizeof(header))) return false;
    if (header.magic != EngineFrameMagic || header.payloadSize > EngineMaxFramePayload) return false;
    type = static_cast<EngineMsgType>(header.type);
    payload.resize(header.payloadSize);
    if (header.payloadSize > 0 && !ReadExactBytes(pipe, payload.data(), header.payloadSize)) {
        payload.clear();
        return false;
    }
    return true;
}

Bytes EncodeStartPayload(const EngineStartPayload& start) {
    Bytes out;
    AppendU8(out, static_cast<std::uint8_t>(start.protocol));
    AppendU8(out, static_cast<std::uint8_t>(start.direction));
    AppendU32(out, start.timeoutMs);
    AppendU32(out, start.retries);
    AppendU64(out, start.receiveLimit);
    AppendU64(out, start.expectedReceiveBytes);
    AppendStr(out, start.pathUtf8);
    AppendStr(out, start.filenameUtf8);
    return out;
}

bool DecodeStartPayload(const Bytes& payload, EngineStartPayload& out) {
    Reader r{payload};
    std::uint8_t proto = 0, dir = 0;
    if (!r.U8(proto) || !r.U8(dir) || proto > 3 || dir > 1) return false;
    out.protocol = static_cast<Protocol>(proto);
    out.direction = static_cast<Direction>(dir);
    return r.U32(out.timeoutMs) && r.U32(out.retries) && r.U64(out.receiveLimit) &&
           r.U64(out.expectedReceiveBytes) && r.Str(out.pathUtf8) && r.Str(out.filenameUtf8) && r.AtEnd();
}

Bytes EncodeReadyPayload(const EngineReadyPayload& ready) {
    Bytes out;
    AppendU64(out, ready.totalBytes);
    AppendStr(out, ready.partialPathUtf8);
    return out;
}

bool DecodeReadyPayload(const Bytes& payload, EngineReadyPayload& out) {
    Reader r{payload};
    return r.U64(out.totalBytes) && r.Str(out.partialPathUtf8) && r.AtEnd();
}

Bytes EncodeTxAckPayload(const EngineTxAckPayload& ack) {
    Bytes out;
    AppendU8(out, ack.ok ? 1 : 0);
    AppendStr(out, ack.errorUtf8);
    return out;
}

bool DecodeTxAckPayload(const Bytes& payload, EngineTxAckPayload& out) {
    Reader r{payload};
    std::uint8_t ok = 0;
    if (!r.U8(ok) || !r.Str(out.errorUtf8) || !r.AtEnd()) return false;
    out.ok = ok != 0;
    return true;
}

Bytes EncodeMetadataPayload(const EngineMetadataPayload& meta) {
    Bytes out;
    AppendU8(out, meta.known ? 1 : 0);
    AppendU64(out, meta.size);
    AppendStr(out, meta.peerNameUtf8);
    return out;
}

bool DecodeMetadataPayload(const Bytes& payload, EngineMetadataPayload& out) {
    Reader r{payload};
    std::uint8_t known = 0;
    if (!r.U8(known) || !r.U64(out.size) || !r.Str(out.peerNameUtf8) || !r.AtEnd()) return false;
    out.known = known != 0;
    return true;
}

Bytes EncodeProgressPayload(const EngineProgressPayload& progress) {
    Bytes out;
    AppendU64(out, progress.bytes);
    AppendU64(out, progress.total);
    return out;
}

bool DecodeProgressPayload(const Bytes& payload, EngineProgressPayload& out) {
    Reader r{payload};
    return r.U64(out.bytes) && r.U64(out.total) && r.AtEnd();
}

Bytes EncodeFinishRawPayload(std::uint64_t cutoffBytes) {
    Bytes out;
    AppendU64(out, cutoffBytes);
    return out;
}

bool DecodeFinishRawPayload(const Bytes& payload, std::uint64_t& cutoffBytes) {
    Reader r{payload};
    return r.U64(cutoffBytes) && r.AtEnd();
}

Bytes EncodeDonePayload(const EngineDonePayload& done) {
    Bytes out;
    AppendU8(out, done.success ? 1 : 0);
    AppendU8(out, done.cancelled ? 1 : 0);
    AppendU8(out, done.peerAcknowledged ? 1 : 0);
    AppendU8(out, done.includesPadding ? 1 : 0);
    AppendU8(out, done.protocolDone ? 1 : 0);
    AppendU64(out, done.bytes);
    AppendU64(out, done.total);
    AppendStr(out, done.partialPathUtf8);
    AppendStr(out, done.noteUtf8);
    return out;
}

bool DecodeDonePayload(const Bytes& payload, EngineDonePayload& out) {
    Reader r{payload};
    std::uint8_t s = 0, c = 0, pa = 0, ip = 0, pd = 0;
    if (!r.U8(s) || !r.U8(c) || !r.U8(pa) || !r.U8(ip) || !r.U8(pd)) return false;
    out.success = s != 0;
    out.cancelled = c != 0;
    out.peerAcknowledged = pa != 0;
    out.includesPadding = ip != 0;
    out.protocolDone = pd != 0;
    return r.U64(out.bytes) && r.U64(out.total) && r.Str(out.partialPathUtf8) && r.Str(out.noteUtf8) && r.AtEnd();
}

Bytes EncodeStringPayload(const std::string& text) {
    Bytes out;
    AppendStr(out, text);
    return out;
}

bool DecodeStringPayload(const Bytes& payload, std::string& text) {
    Reader r{payload};
    return r.Str(text) && r.AtEnd();
}

int RunXferEngineSession(HANDLE inputPipe, HANDLE outputPipe) {
    if (!inputPipe || inputPipe == INVALID_HANDLE_VALUE || !outputPipe || outputPipe == INVALID_HANDLE_VALUE) {
        return 2;
    }

    std::mutex outMutex;
    const auto sendFrame = [&](EngineMsgType type, const Bytes& payload = {}) {
        std::lock_guard<std::mutex> lock(outMutex);
        return WriteEngineFrame(outputPipe, type, payload);
    };

    EngineMsgType initType{};
    Bytes initPayload;
    if (!ReadEngineFrame(inputPipe, initType, initPayload) || initType != EngineMsgType::Start) {
        EngineDonePayload done;
        done.noteUtf8 = "Missing or invalid engine start configuration";
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 1;
    }

    EngineStartPayload start;
    if (!DecodeStartPayload(initPayload, start) || start.pathUtf8.empty()) {
        EngineDonePayload done;
        done.noteUtf8 = "Invalid transfer target or file path";
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 1;
    }

    const std::wstring targetPath = MultiByteToWide(
        reinterpret_cast<const std::uint8_t*>(start.pathUtf8.data()), start.pathUtf8.size(), CP_UTF8);
    if (targetPath.empty()) {
        EngineDonePayload done;
        done.noteUtf8 = "Invalid UTF-8 file path";
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 1;
    }

    const std::wstring extTargetPath = ExtendedFilePath(targetPath);
    if (extTargetPath.empty()) {
        EngineDonePayload done;
        done.noteUtf8 = "File path exceeds Windows path limit";
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 1;
    }

    Options options;
    options.protocol = start.protocol;
    options.direction = start.direction;
    options.timeoutMs = start.timeoutMs;
    options.retries = start.retries;
    options.receiveLimit = start.receiveLimit;
    options.expectedReceiveBytes = start.expectedReceiveBytes;
    options.filename = start.filenameUtf8;

    EngineFile file;
    std::wstring temporary;
    bool receiveFile = false;
    EngineReadyPayload ready;

    if (options.direction == Direction::Send) {
        file.handle = CreateFileW(extTargetPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file.handle == INVALID_HANDLE_VALUE) {
            EngineDonePayload done;
            done.noteUtf8 = LastWin32Utf8("Cannot open source file");
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.handle, &size) || size.QuadPart < 0) {
            EngineDonePayload done;
            done.noteUtf8 = LastWin32Utf8("Cannot snapshot source size");
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        options.size = static_cast<std::uint64_t>(size.QuadPart);
        ready.totalBytes = options.size;
        if (options.filename.empty()) {
            const auto slash = targetPath.find_last_of(L"/\\");
            const auto base = slash == std::wstring::npos ? targetPath : targetPath.substr(slash + 1);
            options.filename = WideToMultiByte(base, CP_UTF8);
        }
    } else {
        receiveFile = true;
        const auto attributes = GetFileAttributesW(extTargetPath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            EngineDonePayload done;
            done.noteUtf8 = "Destination exists; choose a new file name (existing files are never overwritten)";
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        const auto err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
            EngineDonePayload done;
            done.noteUtf8 = LastWin32Utf8("Cannot inspect receive destination");
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        temporary = targetPath + L".serialctl-part-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64());
        const auto extTemp = ExtendedFilePath(temporary);
        if (extTemp.empty()) {
            EngineDonePayload done;
            done.noteUtf8 = "Partial file path exceeds Windows path limit";
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        file.handle = CreateFileW(extTemp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file.handle == INVALID_HANDLE_VALUE) {
            EngineDonePayload done;
            done.noteUtf8 = LastWin32Utf8("Cannot create partial receive file");
            sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
            return 0;
        }
        ready.partialPathUtf8 = WideToMultiByte(temporary, CP_UTF8);
        ready.totalBytes = options.expectedReceiveBytes;
    }

    if (!sendFrame(EngineMsgType::Ready, EncodeReadyPayload(ready))) {
        file.Close();
        CleanupEmptyPartial(temporary);
        return 1;
    }

    EngineMsgType beginType{};
    Bytes beginPayload;
    if (!ReadEngineFrame(inputPipe, beginType, beginPayload)) {
        file.Close();
        CleanupEmptyPartial(temporary);
        return 1;
    }
    if (beginType == EngineMsgType::Cancel) {
        file.Close();
        CleanupEmptyPartial(temporary);
        EngineDonePayload done;
        done.cancelled = true;
        done.partialPathUtf8 = WideToMultiByte(temporary, CP_UTF8);
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 0;
    }
    if (beginType != EngineMsgType::BeginWire) {
        file.Close();
        CleanupEmptyPartial(temporary);
        EngineDonePayload done;
        done.noteUtf8 = "Unexpected engine handshake frame";
        done.partialPathUtf8 = WideToMultiByte(temporary, CP_UTF8);
        sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
        return 1;
    }

    struct SharedState {
        std::mutex mutex;
        std::condition_variable wake;
        std::deque<std::uint8_t> rx;
        std::uint64_t totalRxConsumed = 0;
        bool overflow = false;
        bool cancel = false;
        bool finishRaw = false;
        std::uint64_t finishCutoff = 0;
        bool txAckPending = false;
        bool txAckOk = false;
        std::string txAckError;
        bool readerStopping = false;
    } state;

    std::thread readerThread([&] {
        EngineMsgType type{};
        Bytes payload;
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (state.readerStopping) break;
            }
            if (!ReadEngineFrame(inputPipe, type, payload)) {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (!state.readerStopping) state.cancel = true;
                state.wake.notify_all();
                break;
            }
            if (type == EngineMsgType::WireRx) {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (payload.size() > 4u * 1024u * 1024u - state.rx.size()) {
                    state.overflow = true;
                } else {
                    state.rx.insert(state.rx.end(), payload.begin(), payload.end());
                }
                state.wake.notify_all();
            } else if (type == EngineMsgType::TxAck) {
                EngineTxAckPayload ack;
                if (DecodeTxAckPayload(payload, ack)) {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    state.txAckOk = ack.ok;
                    state.txAckError = std::move(ack.errorUtf8);
                    state.txAckPending = false;
                    state.wake.notify_all();
                }
            } else if (type == EngineMsgType::FinishRaw) {
                std::uint64_t cutoff = 0;
                if (DecodeFinishRawPayload(payload, cutoff)) {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    state.finishCutoff = cutoff;
                    state.finishRaw = true;
                    state.wake.notify_all();
                }
            } else if (type == EngineMsgType::Cancel) {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.cancel = true;
                state.wake.notify_all();
                break;
            }
        }
    });

    const auto stopReader = [&] {
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.readerStopping = true;
        }
        const HANDLE h = reinterpret_cast<HANDLE>(readerThread.native_handle());
        while (WaitForSingleObject(h, 10) == WAIT_TIMEOUT) {
            CancelSynchronousIo(h);
        }
        readerThread.join();
    };

    EngineDonePayload done;
    std::uint64_t latestTotal = ready.totalBytes;

    try {
        Io io;
        io.cancelled = [&] {
            std::lock_guard<std::mutex> lock(state.mutex);
            return state.cancel;
        };
        io.finishRaw = [&] {
            std::lock_guard<std::mutex> lock(state.mutex);
            return state.finishRaw && (state.rx.empty() || state.totalRxConsumed >= state.finishCutoff);
        };
        io.readByte = [&](unsigned ms) -> int {
            std::unique_lock<std::mutex> lock(state.mutex);
            state.wake.wait_for(lock, std::chrono::milliseconds(ms), [&] {
                return !state.rx.empty() || state.cancel || state.overflow || state.finishRaw;
            });
            if (state.overflow) {
                throw std::runtime_error("Receive buffer exceeded 4 MiB; transfer aborted without claiming success");
            }
            if (state.cancel) throw Cancelled();
            if (state.finishRaw && (state.rx.empty() || state.totalRxConsumed >= state.finishCutoff)) return -1;
            if (state.rx.empty()) return -1;
            const int byte = state.rx.front();
            state.rx.pop_front();
            ++state.totalRxConsumed;
            return byte;
        };
        io.write = [&](const Bytes& bytes) {
            if (bytes.empty()) return;
            for (std::size_t offset = 0; offset < bytes.size(); offset += 4096) {
                const std::size_t chunkLen = std::min<std::size_t>(4096, bytes.size() - offset);
                Bytes chunk(bytes.begin() + offset, bytes.begin() + offset + chunkLen);
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    if (state.cancel) throw Cancelled();
                    state.txAckPending = true;
                    state.txAckOk = false;
                    state.txAckError.clear();
                }
                if (!sendFrame(EngineMsgType::WireTx, chunk)) {
                    throw std::runtime_error("Transfer engine output pipe closed");
                }
                std::unique_lock<std::mutex> lock(state.mutex);
                state.wake.wait(lock, [&] { return !state.txAckPending || state.cancel; });
                if (state.cancel) throw Cancelled();
                if (!state.txAckOk) {
                    throw std::runtime_error(state.txAckError.empty() ? "Serial transfer write failed" : state.txAckError);
                }
            }
        };
        io.abortWire = [&] { sendFrame(EngineMsgType::AbortWire); };
        io.readFile = [&](std::uint64_t offset, std::uint8_t* bytes, std::size_t size) -> std::size_t {
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>(offset);
            if (!SetFilePointerEx(file.handle, position, nullptr, FILE_BEGIN)) {
                throw std::runtime_error(LastWin32Utf8("Cannot seek source file"));
            }
            DWORD got = 0;
            if (!ReadFile(file.handle, bytes, static_cast<DWORD>(size), &got, nullptr)) {
                throw std::runtime_error(LastWin32Utf8("Cannot read source file"));
            }
            return static_cast<std::size_t>(got);
        };
        io.writeFile = [&](const std::uint8_t* bytes, std::size_t size) {
            for (std::size_t offset = 0; offset < size;) {
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    if (state.cancel) throw Cancelled();
                }
                DWORD written = 0;
                if (!WriteFile(file.handle, bytes + offset, static_cast<DWORD>(size - offset), &written, nullptr) ||
                    !written) {
                    throw std::runtime_error(LastWin32Utf8("Cannot save received bytes"));
                }
                offset += written;
            }
        };
        io.metadata = [&](const std::string& name, std::uint64_t size, bool known) {
            latestTotal = known ? size : 0;
            sendFrame(EngineMsgType::Metadata, EncodeMetadataPayload({known, size, name}));
        };
        io.progress = [&](std::uint64_t bytes, std::uint64_t total) {
            done.bytes = bytes;
            latestTotal = total;
            sendFrame(EngineMsgType::Progress, EncodeProgressPayload({bytes, total}));
        };

        const Result result = Run(options, io);
        done.bytes = result.bytes;
        done.total = latestTotal;
        done.peerAcknowledged = result.peerAcknowledged;
        done.includesPadding = result.includesPadding;
        done.protocolDone = true;

        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.cancel) throw Cancelled();
        }

        if (receiveFile) {
            sendFrame(EngineMsgType::Note, EncodeStringPayload("数据已接收，正在刷新并保存文件…"));
            if (!FlushFileBuffers(file.handle)) {
                throw std::runtime_error(LastWin32Utf8("Cannot flush received file"));
            }
            file.Close();
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (state.cancel) throw Cancelled();
            }
            if (!MoveFileExW(ExtendedFilePath(temporary).c_str(), extTargetPath.c_str(), MOVEFILE_WRITE_THROUGH)) {
                throw std::runtime_error(LastWin32Utf8("Verified receive data retained in partial file; cannot commit destination"));
            }
            temporary.clear();
        }
        file.Close();

        Bytes unreadTail;
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (!state.rx.empty()) {
                unreadTail.assign(state.rx.begin(), state.rx.end());
                state.rx.clear();
            }
        }
        if (!unreadTail.empty()) {
            sendFrame(EngineMsgType::UnreadTail, unreadTail);
        }
        done.success = true;
    } catch (const Cancelled&) {
        done.cancelled = true;
        done.total = latestTotal;
    } catch (const std::exception& e) {
        std::lock_guard<std::mutex> lock(state.mutex);
        if (state.cancel) {
            done.cancelled = true;
        } else {
            done.noteUtf8 = e.what();
        }
        done.total = latestTotal;
    } catch (...) {
        done.noteUtf8 = "Unexpected internal transfer engine error";
        done.total = latestTotal;
    }

    file.Close();
    CleanupEmptyPartial(temporary);
    done.partialPathUtf8 = WideToMultiByte(temporary, CP_UTF8);
    sendFrame(EngineMsgType::Done, EncodeDonePayload(done));
    stopReader();
    return 0;
}

int RunXferEngineWorker() {
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!input || input == INVALID_HANDLE_VALUE || !output || output == INVALID_HANDLE_VALUE) {
        return 2;
    }
    if (GetFileType(input) != FILE_TYPE_PIPE || GetFileType(output) != FILE_TYPE_PIPE) {
        return 2;
    }
    return RunXferEngineSession(input, output);
}

} // namespace serialctl::xfer

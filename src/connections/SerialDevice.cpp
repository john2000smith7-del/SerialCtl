#include "SerialDevice.h"
#include "Win32Helpers.h"

#include <algorithm>
#include <array>

namespace serialctl {

SerialDevice::~SerialDevice() {
    Close();
    if (stopEvent_) CloseHandle(stopEvent_);
}

bool SerialDevice::Open(const SerialSettings &settings, DataCallback onData, StatusCallback onStatus,
                        std::wstring &error) {
    if (IsOpen()) {
        error = L"串口已经打开";
        return false;
    }
    if (!stopEvent_) { error = L"创建串口取消事件失败"; return false; }
    auto canceled = [&](HANDLE handle = INVALID_HANDLE_VALUE) {
        if (!stopping_) return false;
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        error = L"串口连接已取消";
        return true;
    };
    // One SerialDevice per connection generation. Do not reset a stop
    // requested before startup or while a synchronous driver call was running.
    if (canceled()) return false;

    std::wstring path = settings.portName;
    if (path.rfind(L"\\\\.\\", 0) != 0) {
        path = L"\\\\.\\" + path;
    }

    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
#ifdef SERIALCTL_AI_TESTING
    if (handle != INVALID_HANDLE_VALUE && afterOpenForTest_) afterOpenForTest_(handle);
#endif
    if (canceled(handle)) return false;
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        const auto detail = Win32ErrorMessage(code);
        error = (code == ERROR_FILE_NOT_FOUND  ? L"DEVICE_NOT_FOUND："
                 : code == ERROR_ACCESS_DENIED ? L"DEVICE_BUSY_OR_ACCESS_DENIED（本程序/其他程序占用或权限受限）："
                                               : L"DEVICE_OPEN_FAILED：") +
                settings.portName + L" · " + detail;
        return false;
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle, &dcb)) {
        error = L"读取串口参数失败：" + Win32ErrorMessage();
        CloseHandle(handle);
        return false;
    }
    if (canceled(handle)) return false;

    dcb.BaudRate = settings.baudRate;
    dcb.ByteSize = settings.dataBits;
    dcb.Parity = settings.parity;
    dcb.StopBits = settings.stopBits;
    dcb.fBinary = TRUE;
    dcb.fNull = FALSE;
    dcb.fErrorChar = FALSE;
    dcb.fAbortOnError = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fParity = settings.parity != NOPARITY;
    dcb.fOutxCtsFlow = settings.flowControl == 1;
    dcb.fRtsControl = settings.flowControl == 1 ? RTS_CONTROL_HANDSHAKE : RTS_CONTROL_DISABLE;
    dcb.fOutX = settings.flowControl == 2;
    dcb.fInX = settings.flowControl == 2;

    if (!SetCommState(handle, &dcb)) {
        error = L"设置串口参数失败：" + Win32ErrorMessage();
        CloseHandle(handle);
        return false;
    }
    if (canceled(handle)) return false;

    COMMTIMEOUTS timeouts{};
    // Win7's documented first-byte mode: available bytes return immediately;
    // an empty queue waits for one byte. The one-second value is an idle read
    // timeout, not a packet batching delay or a measured forwarding latency.
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 1000;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.WriteTotalTimeoutConstant = 1000;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    if (!SetCommTimeouts(handle, &timeouts)) {
        error = L"设置串口超时失败：" + Win32ErrorMessage();
        CloseHandle(handle);
        return false;
    }
    if (canceled(handle)) return false;

    SetupComm(handle, 64 * 1024, 64 * 1024);
    // Do not discard bytes received during device setup/startup.

    if (canceled(handle)) return false;
    handle_ = handle;
    onData_ = std::move(onData);
    onStatus_ = std::move(onStatus);
    connected_ = true;
    readThread_ = std::thread(&SerialDevice::ReadLoop, this);
    return true;
}

void SerialDevice::RequestStop() {
    stopping_ = true;
    connected_ = false;
    if (stopEvent_) SetEvent(stopEvent_);
}

void SerialDevice::Close() {
    RequestStop();
    if (readThread_.joinable()) {
        readThread_.join();
    }
    std::lock_guard<std::mutex> writer(writeMutex_);
    HANDLE handle = handle_.exchange(INVALID_HANDLE_VALUE);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }
    onData_ = {};
    onStatus_ = {};
}

bool SerialDevice::Write(const Bytes &data, std::wstring &error,HANDLE operationCancel) {
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (!IsOpen()) {
        error = L"串口尚未打开";
        return false;
    }
    if (data.empty()) {
        return true;
    }
    size_t offset = 0;
    const auto deadline=operationCancel?GetTickCount64()+10000:0;
    while (offset < data.size()) {
        const auto now=GetTickCount64();
        if(deadline&&now>=deadline) {error=L"串口文件写入超时，已写出的字节不可撤回";return false;}
        DWORD written = 0;
        if (!writeIo_.Transfer(handle_, const_cast<std::uint8_t*>(data.data() + offset),
                static_cast<DWORD>(data.size() - offset), true, stopEvent_, written,operationCancel,
                deadline?static_cast<DWORD>(deadline-now):INFINITE)) {
            error = L"串口写入失败，执行状态未知：" + Win32ErrorMessage();
            return false;
        }
        if (!written) {
            error = L"串口发送超时，执行状态未知；已发送 " + std::to_wstring(offset) + L"/" +
                    std::to_wstring(data.size()) + L" 字节";
            return false;
        }
        // A successful partial write advances this same batch. Other writers
        // cannot interleave because the FIFO worker/write mutex owns it.
        offset += written;
    }
    return true;
}

bool SerialDevice::IsOpen() const {
    return !stopping_ && connected_ && handle_ != INVALID_HANDLE_VALUE;
}

void SerialDevice::ReadLoop() {
    std::array<std::uint8_t, 16 * 1024> buffer{};
    ULONGLONG lastWarning = 0, warningCount = 0;
    DWORD pendingErrors = 0;
    while (!stopping_) {
        DWORD read = 0;
        if (!readIo_.Transfer(handle_, buffer.data(), static_cast<DWORD>(buffer.size()), false, stopEvent_, read)) {
            connected_ = false;
            if (!stopping_ && onStatus_) {
                onStatus_(L"读取串口失败：" + Win32ErrorMessage(), true);
            }
            break;
        }
        DWORD total = read;
        while (!stopping_ && total < buffer.size()) {
            DWORD errors = 0;
            COMSTAT status{};
            if (!ClearCommError(handle_, &errors, &status)) {
                connected_ = false;
                if (!stopping_ && onStatus_)
                    onStatus_(L"读取串口队列失败：" + Win32ErrorMessage(), true);
                return;
            }
            if (errors) {
                pendingErrors |= errors;
                if (warningCount != ~ULONGLONG(0)) ++warningCount;
            }
            const auto now=GetTickCount64();
            if (pendingErrors && onStatus_ && (!lastWarning || now-lastWarning>=2000)) {
                std::wstring message=L"串口通信告警：";
                if(pendingErrors&CE_FRAME) message+=L" 帧错误";
                if(pendingErrors&CE_RXPARITY) message+=L" 校验错误";
                if(pendingErrors&CE_OVERRUN) message+=L" 接收溢出";
                if(pendingErrors&CE_RXOVER) message+=L" 接收缓冲区溢出";
                if(pendingErrors&CE_BREAK) message+=L" BREAK 信号";
                wchar_t flags[32]{}; swprintf_s(flags,L"0x%04lX",pendingErrors);
                message+=L" · flags="+std::wstring(flags)+L" · 累计 "+std::to_wstring(warningCount)+L" 次";
                message+=L"；连接可继续，但个别字节可能损坏或丢失，请检查波特率、帧格式及线路";
                onStatus_(message,true); lastWarning=now; pendingErrors=0;
            }
            if (status.cbInQue == 0)
                break;
            DWORD extra = 0;
            const DWORD capacity = static_cast<DWORD>(buffer.size()) - total;
            const DWORD requested = std::min(status.cbInQue, capacity);
            if (!readIo_.Transfer(handle_, buffer.data() + total, requested, false, stopEvent_, extra)) {
                connected_ = false;
                if (!stopping_ && onStatus_)
                    onStatus_(L"读取串口失败：" + Win32ErrorMessage(), true);
                return;
            }
            if (extra == 0)
                break;
            total += extra;
        }
        if (!stopping_ && total > 0 && onData_) {
            onData_(Bytes(buffer.begin(), buffer.begin() + total));
        }
    }
}

} // namespace serialctl

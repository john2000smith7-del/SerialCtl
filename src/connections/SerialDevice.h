#pragma once

#include "Connection.h"
#include "CancellableIo.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace serialctl {

class SerialDevice {
public:
    SerialDevice() = default;
    ~SerialDevice();

    static void ConfigureDcb(DCB& dcb, const SerialSettings& settings) {
        dcb.DCBlength = sizeof(dcb);
        dcb.BaudRate = settings.baudRate;
        dcb.ByteSize = settings.dataBits;
        dcb.Parity = settings.parity;
        dcb.StopBits = settings.stopBits;
        dcb.fBinary = TRUE;
        dcb.fParity = settings.parity != NOPARITY;
        dcb.fOutxCtsFlow = settings.flowControl == 1;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fDsrSensitivity = FALSE;
        dcb.fTXContinueOnXoff = TRUE;
        dcb.fOutX = settings.flowControl == 2;
        dcb.fInX = settings.flowControl == 2;
        dcb.fErrorChar = FALSE;
        dcb.fNull = FALSE;
        dcb.fRtsControl = settings.flowControl == 1 ? RTS_CONTROL_HANDSHAKE : RTS_CONTROL_ENABLE;
        dcb.fAbortOnError = FALSE;
        dcb.XonChar = 0x11;
        dcb.XoffChar = 0x13;
    }

    bool Open(const SerialSettings& settings, DataCallback onData, StatusCallback onStatus, std::wstring& error);
    void RequestStop();
    void Close();
    bool Write(const Bytes& data, std::wstring& error,HANDLE operationCancel=nullptr);
    bool IsOpen() const;

private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
    std::function<void(HANDLE)> afterOpenForTest_;
#endif
    void ReadLoop();

    std::atomic_bool connected_{false};
    std::atomic<HANDLE> handle_{INVALID_HANDLE_VALUE};
    std::atomic<bool> stopping_{false};
    std::thread readThread_;
    std::mutex writeMutex_;
    HANDLE stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CancellableIo readIo_, writeIo_;
    DataCallback onData_;
    StatusCallback onStatus_;
};

} // namespace serialctl

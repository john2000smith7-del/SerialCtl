#pragma once

#include "Connection.h"
#include "PuttyHostKey.h"
#include "PasswordPipe.h"
#include "CancellableIo.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace serialctl {

class PlinkConnection final : public IConnection {
public:
    enum class Protocol {
        Ssh,
        Telnet
    };

    PlinkConnection(std::wstring host, std::uint16_t port, std::wstring username,
        std::wstring password, int terminalColumns, int terminalRows, HostKeyConfirmation confirm = {},
        bool reverifyHostKey = false);
    PlinkConnection(std::wstring host, std::uint16_t port, int terminalColumns, int terminalRows,
        Protocol protocol);
    ~PlinkConnection() override;

    bool Start(DataCallback onData, StatusCallback onStatus, std::wstring& error) override;
    void CancelStart() override { cancelStarting_ = true; }
    void Stop() override;
    bool Send(const Bytes& data, std::wstring& error) override;
    Bytes PrepareInput(const Bytes& data) override;
    bool IsConnected() const override;
    bool IsAuthenticated() const override { return connected_ && authenticated_; }
    bool IsUsernamePrompt() const override { return connected_ && !authenticated_ && usernamePrompt_; }
    void ResizeTerminal(int columns, int rows) override;

private:
    void ReadLoop();
    void DiagnosticLoop();
    static std::wstring FindPlink();
    bool CreatePuttySession();
    void DeletePuttySession();
    bool CreateResizeChannel(std::wstring& error);
    void CloseResizeChannel();

    std::wstring host_;
    std::uint16_t port_;
    std::wstring username_;
    std::wstring password_;
    PasswordPipe passwordPipe_;
    std::wstring hostKey_;
    HostKeyConfirmation confirmHostKey_;
    bool reverifyHostKey_ = false;
    Protocol protocol_ = Protocol::Ssh;
    int terminalColumns_ = 80;
    int terminalRows_ = 24;
    std::wstring puttySessionName_;
    HANDLE process_ = nullptr;
    HANDLE processThread_ = nullptr;
    HANDLE inputWrite_ = nullptr;
    HANDLE outputRead_ = nullptr;
    HANDLE diagnosticRead_ = nullptr;
    std::thread diagnosticThread_;
    HANDLE resizeEvent_ = nullptr;
    HANDLE resizeMapping_ = nullptr;
    volatile LONG* resizeState_ = nullptr;
    // Queued dimensions can be delivered while background cleanup stops SSH.
    // Keep the mapped view/event alive for the complete resize notification.
    std::mutex resizeMutex_;
    std::atomic_bool cancelStarting_{false};
    std::atomic<bool> stopping_{false};
    std::thread readThread_;
    mutable std::mutex writeMutex_;
    HANDLE stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    CancellableIo readIo_, writeIo_;
    std::atomic_bool connected_{false};
    std::atomic_bool authenticated_{false};
    std::atomic_bool usernamePrompt_{false};
    Bytes authenticationInput_;
    bool authenticationLastWasCr_ = false; // Protected by writeMutex_.
    DataCallback onData_;
    StatusCallback onStatus_;
};

} // namespace serialctl

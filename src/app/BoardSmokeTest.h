#pragma once
#include "QueuedConnection.h"
#include "PowerService.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace serialctl {

class BoardSmokeTest {
public:
    using Output = std::function<void(const std::string&)>;
    using Remote = std::function<bool(const std::wstring&, DWORD, std::string&, std::wstring&,
                                      const std::atomic_bool&, const Output&)>;
    struct Input {
        std::string repo, ref, tftpAddress, powerId, serialOwner;
        std::wstring serialLabel, sshHost, sshUser, sshPassword;
        std::uint16_t sshPort = 22;
        std::uint64_t serialId = 0;
        int channel = 0;
        std::shared_ptr<QueuedConnection> serial;
        Remote remote;
    };
    struct Result {
        std::wstring name, expected, actual, status = L"未执行";
    };
    struct View {
        std::wstring stage, log;
        std::vector<Result> results;
        std::uint64_t revision = 0;
        bool finished = false;
    };

    ~BoardSmokeTest();
    bool Start(Input, PowerService&);
    void Cancel();
    void Join();
    bool Running() const { return running_.load(); }
    void Observe(std::uint64_t id, const Bytes&);
    View Snapshot() const;
    static bool ValidSource(const std::string& repo, const std::string& ref);

private:
    void Run(Input, PowerService&);
    void Log(const std::wstring&);
    void Stage(const std::wstring&);
    void ResultAt(size_t, const std::wstring&, bool);
    bool WaitForOutput(bool enabled, PowerService&, const Input&, std::wstring& message);
    void CheckActive(const Input&);
    std::string WaitText(const Input&, const std::string& expect, const std::vector<std::string>& fatal,
                         DWORD timeout, bool exactLine = false);
    std::string RunSerial(const Input&, const std::string& command, const std::string& expect,
                          const std::vector<std::string>& fatal, DWORD timeout, bool exactLine);
    void ResetCapture();

    std::atomic_bool running_{false}, canceled_{false};
    std::atomic<std::uint64_t> serialId_{0};
    std::thread worker_;
    mutable std::mutex viewMutex_;
    View view_;
    std::mutex rxMutex_;
    std::condition_variable rxReady_;
    std::string rx_;
    bool rxOverflow_ = false;
    std::uint64_t deadline_ = 0;
};

} // namespace serialctl

#pragma once
#include "QueuedConnection.h"
#include "PowerService.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace serialctl {

class BoardSmokeTest {
public:
    enum class Phase { Environment, Fetch, Prepare, Deploy, Ready, Check, Shutdown, Count };
    enum class State { Waiting, Running, Passed, Failed, Stopped, Skipped };
    struct Progress {
        State state = State::Waiting;
        std::wstring detail;
        std::uint64_t startedAt = 0, elapsedMs = 0;
    };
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
        std::function<void(const Bytes&)> receive;
        std::function<void(const Bytes&)> showSerialCommand;
        std::wstring analysisPrompt;
        Phase singlePhase = Phase::Count;
    };
    struct Result {
        std::wstring name, command, expected, actual;
        State state = State::Waiting;
        std::wstring source;
        std::vector<Result> instructions;
    };
    struct View {
        std::wstring stage, log, terminal;
        std::array<Progress, static_cast<size_t>(Phase::Count)> phases;
        Progress compile, plan;
        std::vector<Result> results;
        std::uint64_t revision = 0, startedAt = 0, elapsedMs = 0, resultsRevision = 0;
        bool finished = false;
    };

    ~BoardSmokeTest();
    bool Start(Input, PowerService&);
    void Cancel();
    void RequestCancel();
    enum class Control { Running, PauseRequested, Paused, CancelRequested, Finishing };
    void TogglePause();
    Control RunControl() const { return control_.load(); }
    void Join();
    bool Running() const { return running_.load(); }
    bool UsesBoardHardware() const { return Running() && reservedSerialId_ != 0; }
    bool UsesSerial(std::uint64_t id) const { return UsesBoardHardware() && reservedSerialId_ == id; }
    void Observe(std::uint64_t id, const Bytes&);
    bool Snapshot(View&) const;
    static const wchar_t* StateText(State);
    static bool ValidSource(const std::string& repo, const std::string& ref);
    static bool CanRunSingle(Phase phase) { return phase == Phase::Environment || phase == Phase::Fetch || phase == Phase::Prepare; }
    static const wchar_t* DefaultAnalysisPrompt();

private:
#ifdef SERIALCTL_AI_TESTING
    friend struct AiDeviceTestAccess;
#endif
    void Run(Input, PowerService&);
    void Log(const std::wstring&, bool terminal = false);
    void Stage(const std::wstring&);
    void ChangePhase(Phase, State, const std::wstring& detail);
    void PrepareWork(bool compiling, State, const std::wstring& detail);
    void SetPlan(std::vector<Result>);
    void ResultAt(size_t, State, const std::wstring& actual = {});
    void InstructionAt(size_t, size_t, State, const std::wstring& actual = {});
    bool WaitForOutput(bool enabled, PowerService&, const Input&, std::wstring& message);
    void CheckActive(const Input&);
    void PauseAtBoundary(const Input&);
    std::string WaitText(const Input&, const std::string& expect, const std::vector<std::string>& fatal,
                         DWORD timeout, bool exactLine = false);
    std::string RunSerial(const Input&, const std::string& command, const std::string& expect,
                          const std::vector<std::string>& fatal, DWORD timeout, bool exactLine);
    void ResetCapture();

    std::atomic_bool running_{false}, canceled_{false};
    std::atomic<Control> control_{Control::Running};
    bool writingFirmware_ = false; // Guarded by rxMutex_.
    std::atomic<std::uint64_t> serialId_{0};
    std::uint64_t reservedSerialId_ = 0; // UI thread; includes preparation and cleanup.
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

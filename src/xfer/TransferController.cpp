#include "TransferController.h"
#include "ChildProcess.h"
#include "FilePaths.h"
#include "Win32Helpers.h"
#include "XferEngine.h"
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>

namespace serialctl::xfer {
namespace {

struct HandleOwner {
    HANDLE handle = nullptr;
    ~HandleOwner() { Close(); }
    void Close() {
        if (handle && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
        handle = nullptr;
    }
};

std::wstring BaseName(const std::wstring& path) {
    const auto slash = path.find_last_of(L"/\\");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring DirectoryName(const std::wstring& path) {
    const auto slash = path.find_last_of(L"/\\");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

bool FileExists(const std::wstring& path) {
    if (path.empty()) return false;
    const auto ext = ExtendedFilePath(path);
    if (ext.empty()) return false;
    const DWORD attrs = GetFileAttributesW(ext.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring EnvVarString(const wchar_t* name) {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetEnvironmentVariableW(name, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) return {};
    buf.resize(len);
    return buf;
}

struct EngineTarget {
    std::wstring exePath;
    std::wstring commandLine;
    std::wstring label;
    bool isExternal = false;
};

EngineTarget ResolveEngineTarget(const std::wstring& requestPath, const std::wstring& requestArgs,
                                 const std::wstring& configuredPath) {
    EngineTarget target;
    std::wstring externalPath = !requestPath.empty() ? requestPath : configuredPath;
    if (externalPath.empty()) {
        externalPath = EnvVarString(L"SERIALCTL_XFER_ENGINE");
    }
    const std::wstring modulePath = ModuleFilePath();
    const std::wstring moduleDir = DirectoryName(modulePath);
    if (externalPath.empty() && !moduleDir.empty()) {
        const std::wstring adjacent = moduleDir + ExternalXferEngineName;
        if (FileExists(adjacent)) {
            externalPath = adjacent;
        }
    }

    if (!externalPath.empty()) {
        target.isExternal = true;
        target.exePath = externalPath;
        const std::wstring args = requestArgs.empty() ? std::wstring(XferEngineArgument) : requestArgs;
        target.commandLine = QuoteCommandLineArgument(target.exePath) + L" " + args;
        target.label = L"外部 CLI 引擎 (" + BaseName(target.exePath) + L")";
        return target;
    }

    const std::wstring selfName = BaseName(modulePath);
    if (_wcsicmp(selfName.c_str(), L"serialctl.exe") == 0) {
        target.exePath = modulePath;
    } else {
        target.exePath = moduleDir + L"serialctl.exe";
    }
    target.commandLine = QuoteCommandLineArgument(target.exePath) + L" " + XferEngineArgument;
    target.label = L"内置原生引擎";
    return target;
}

void CleanupEmptyPartialFile(const std::wstring& partialPath) {
    if (partialPath.empty()) return;
    const auto ext = ExtendedFilePath(partialPath);
    if (ext.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(ext.c_str(), GetFileExInfoStandard, &data) &&
        !data.nFileSizeHigh && !data.nFileSizeLow) {
        DeleteFileW(ext.c_str());
    }
}

std::wstring Utf8ToWideStr(const std::string& text) {
    if (text.empty()) return {};
    return MultiByteToWide(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), CP_UTF8);
}

} // namespace

struct TransferController::Task {
    Request request;
    EngineTarget engineTarget;
    std::string owner;
    std::atomic_bool cancel{false}, finish{false}, done{false}, success{false}, cancelled{false}, overflow{false};
    std::atomic_bool peerAcknowledged{false}, includesPadding{false};
    std::atomic_bool ready{false}, engineDone{false}, gotDoneFrame{false}, wireWriteFailed{false};
    std::atomic_uint64_t bytes{0}, total{0};
    std::atomic_uint64_t acceptedReceive{0}, rawCutoff{0};
    std::size_t finishRemaining = 0;

    std::mutex textMutex, rxMutex, ioMutex, procMutex;
    std::condition_variable wake, ioWake;
    std::deque<std::uint8_t> rx;
    std::deque<std::pair<EngineMsgType, Bytes>> controlOut;
    std::deque<Bytes> wireOut;
    Bytes unreadTail;
    bool finishSent = false;
    bool cancelSent = false;
    bool stopWriters = false;
    bool restoreTail = false;

    std::wstring note = L"正在启动传输引擎…", partial, peerName;
    std::string stderrText;
    EngineDonePayload donePayload;
    DWORD exitCode = 0;
    bool hasExitCode = false;

    HANDLE processHandle = nullptr;
    HANDLE jobHandle = nullptr;

    ~Task() { CloseProcessHandles(); }

    void CloseProcessHandles() {
        std::lock_guard<std::mutex> lock(procMutex);
        if (processHandle) {
            CloseHandle(processHandle);
            processHandle = nullptr;
        }
        if (jobHandle) {
            CloseHandle(jobHandle);
            jobHandle = nullptr;
        }
    }

    void TerminateProcessLocked(UINT code) {
        if (processHandle && WaitForSingleObject(processHandle, 0) == WAIT_TIMEOUT) {
            TerminateProcess(processHandle, code);
        }
    }

    void TerminateEngine() {
        std::lock_guard<std::mutex> lock(procMutex);
        TerminateProcessLocked(1);
    }

    void Note(std::wstring text) {
        std::lock_guard<std::mutex> lock(textMutex);
        note = std::move(text);
    }

    void QueueControl(EngineMsgType type, Bytes payload = {}) {
        {
            std::lock_guard<std::mutex> lock(rxMutex);
            controlOut.emplace_back(type, std::move(payload));
        }
        ioWake.notify_all();
    }

    void Offer(const serialctl::Bytes& incoming) noexcept {
        try {
            std::lock_guard<std::mutex> lock(rxMutex);
            if (incoming.size() > 4u * 1024u * 1024u - rx.size()) {
                overflow = true;
            } else {
                rx.insert(rx.end(), incoming.begin(), incoming.end());
                acceptedReceive += incoming.size();
            }
            wake.notify_all();
            ioWake.notify_all();
        } catch (...) {
            overflow = true;
            wake.notify_all();
            ioWake.notify_all();
        }
    }

    serialctl::Bytes Drain() {
        std::lock_guard<std::mutex> lock(rxMutex);
        serialctl::Bytes tail;
        if (restoreTail) {
            if (!unreadTail.empty()) {
                tail.insert(tail.end(), unreadTail.begin(), unreadTail.end());
                unreadTail.clear();
            }
            tail.insert(tail.end(), rx.begin(), rx.end());
        }
        rx.clear();
        return tail;
    }
};

TransferController::~TransferController() { Shutdown(); }

void TransferController::SetEnginePath(std::wstring path) {
    std::lock_guard<std::mutex> lock(mutex_);
    enginePath_ = std::move(path);
}

std::wstring TransferController::EnginePath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return enginePath_;
}

std::wstring TransferController::EngineLabel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ResolveEngineTarget({}, {}, enginePath_).label;
}

bool TransferController::Start(Request request, std::wstring& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (task_ && !task_->done) {
        error = L"已有文件传输任务，请先完成或取消";
        return false;
    }
    if (worker_.joinable()) {
        // Publishing done is earlier than OS thread exit. Never join a merely
        // notified worker from a window callback, even if it was descheduled
        // between publishing its result and returning from its entry point.
        if (WaitForSingleObject(reinterpret_cast<HANDLE>(worker_.native_handle()), 0) != WAIT_OBJECT_0) {
            error = L"上次传输正在收尾，请稍后重试";
            return false;
        }
        worker_.join();
    }
    if (!request.connection || !request.connection->IsConnected() || !request.connection->SupportsTransfer()) {
        error = L"当前连接未就绪或远端版本不支持 Xfer";
        return false;
    }
    if (!request.session || request.path.empty()) {
        error = L"无效的传输目标或文件路径";
        return false;
    }

    EngineTarget engine = ResolveEngineTarget(request.enginePath, request.engineArguments, enginePath_);
    if (!FileExists(engine.exePath)) {
        error = L"未找到传输引擎程序：" + engine.exePath;
        return false;
    }

    try {
        auto task = std::make_shared<Task>();
        task->request = std::move(request);
        task->engineTarget = std::move(engine);
        task->owner = "xfer-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(next_++);
        task_ = task;
        worker_ = std::thread(Work, task);
        return true;
    } catch (const std::exception&) {
        error = L"无法启动文件传输任务";
        if (task_) task_->done = true;
        return false;
    }
}

TransferController::Snapshot TransferController::State() const {
    std::shared_ptr<Task> task;
    std::wstring defaultLabel;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        task = task_;
        if (!task) defaultLabel = ResolveEngineTarget({}, {}, enginePath_).label;
    }
    Snapshot state;
    if (!task) {
        state.engineLabel = defaultLabel;
        return state;
    }
    state.session = task->request.session;
    state.source = task->request.source;
    state.path = task->request.path;
    state.protocol = task->request.options.protocol;
    state.direction = task->request.options.direction;
    state.busy = !task->done;
    state.success = task->success;
    state.cancelled = task->cancelled;
    state.bytes = task->bytes;
    state.total = task->total;
    state.peerAcknowledged = task->peerAcknowledged;
    state.includesPadding = task->includesPadding;
    state.expectedReceiveBytes = task->request.options.expectedReceiveBytes;
    state.stopping = task->cancel;
    state.finishing = task->finish;
    state.rawReceiveCutoff = task->rawCutoff;
    state.engineLabel = task->engineTarget.label;
    {
        std::lock_guard<std::mutex> lock(task->textMutex);
        state.note = task->note;
        state.partial = task->partial;
        state.peerName = task->peerName;
    }
    return state;
}

bool TransferController::Busy() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return task_ && !task_->done;
}

void TransferController::Cancel() {
    std::shared_ptr<Task> task;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        task = task_;
    }
    if (!task || task->done) return;
    task->cancel = true;
    task->QueueControl(EngineMsgType::Cancel);
    task->wake.notify_all();
    task->ioWake.notify_all();
    if (task->request.connection) {
        task->request.connection->CancelTransfer(task->owner);
    }
}

void TransferController::CancelSession(std::uint64_t id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!task_ || task_->request.session != id) return;
    }
    Cancel();
}

void TransferController::FinishRawReceive() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (task_ && task_->request.options.protocol == Protocol::Raw &&
        task_->request.options.direction == Direction::Receive &&
        !task_->request.options.expectedReceiveBytes && !task_->finish) {
        {
            std::lock_guard<std::mutex> receive(task_->rxMutex);
            task_->finishRemaining = task_->rx.size();
            task_->rawCutoff = task_->acceptedReceive.load();
            task_->finish = true;
        }
        task_->wake.notify_all();
        task_->ioWake.notify_all();
    }
}

void TransferController::Shutdown() {
    Cancel();
    // Shutdown is called once by the owner after GUI tasks have stopped.
    if (worker_.joinable()) worker_.join();
}

void TransferController::Work(const std::shared_ptr<Task>& task) {
    bool leased = false;
    const auto release = [&] {
        if (!leased) return true;
        std::wstring error;
        const bool result = task->request.connection->EndTransfer(task->owner, error);
        leased = false;
        if (!result) task->Note(L"传输数据阶段结束，但释放串口失败：" + error);
        return result;
    };

    HandleOwner stdinRead, stdinWrite, stdoutRead, stdoutWrite, stderrRead, stderrWrite;
    std::thread stdoutReader, stderrReader, stdinWriter, wireWriter;
    bool childSpawned = false;

    const auto shutdownChildAndThreads = [&](bool forceImmediate) {
        if (childSpawned) {
            if (forceImmediate) {
                task->TerminateEngine();
            } else if (!task->engineDone) {
                task->QueueControl(EngineMsgType::Cancel);
                const ULONGLONG graceDeadline = GetTickCount64() + 100ULL;
                while (!task->engineDone && GetTickCount64() < graceDeadline) {
                    std::unique_lock<std::mutex> lock(task->rxMutex);
                    task->wake.wait_for(lock, std::chrono::milliseconds(15), [&] { return task->engineDone.load(); });
                }
                if (!task->engineDone) {
                    task->TerminateEngine();
                }
            }
            HANDLE proc = nullptr;
            {
                std::lock_guard<std::mutex> lock(task->procMutex);
                proc = task->processHandle;
            }
            if (proc) {
                if (WaitForSingleObject(proc, forceImmediate ? 1000 : 2000) == WAIT_TIMEOUT) {
                    TerminateProcess(proc, 1);
                    WaitForSingleObject(proc, 1000);
                }
                DWORD code = 0;
                if (GetExitCodeProcess(proc, &code)) {
                    task->exitCode = code;
                    task->hasExitCode = true;
                }
            }
            task->CloseProcessHandles();
        }

        // Stop writers and wake any blocked connection write before joining.
        {
            std::lock_guard<std::mutex> lock(task->rxMutex);
            task->stopWriters = true;
        }
        task->wake.notify_all();
        task->ioWake.notify_all();
        if (leased && (task->cancel || task->wireWriteFailed || !task->request.connection->IsConnected())) {
            task->request.connection->CancelTransfer(task->owner);
        }

        if (stdinWriter.joinable()) stdinWriter.join();
        if (wireWriter.joinable()) wireWriter.join();
        stdinWrite.Close();

        if (stdoutReader.joinable()) stdoutReader.join();
        if (stderrReader.joinable()) stderrReader.join();
        stdoutRead.Close();
        stderrRead.Close();
    };

    try {
        if (task->cancel) throw Cancelled();
        if (!task->request.session || !task->request.connection || task->request.path.empty()) {
            throw std::runtime_error("Invalid transfer target or file path");
        }

        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        if (!CreatePipe(&stdinRead.handle, &stdinWrite.handle, &sa, 65536) ||
            !CreatePipe(&stdoutRead.handle, &stdoutWrite.handle, &sa, 65536) ||
            !CreatePipe(&stderrRead.handle, &stderrWrite.handle, &sa, 16384)) {
            throw std::runtime_error("Cannot create transfer engine pipes: " + WideToMultiByte(Win32ErrorMessage(), CP_UTF8));
        }

        std::wstring handleError;
        if (!SetHandleInheritable(stdinWrite.handle, false, L"Xfer stdin", handleError) ||
            !SetHandleInheritable(stdoutRead.handle, false, L"Xfer stdout", handleError) ||
            !SetHandleInheritable(stderrRead.handle, false, L"Xfer stderr", handleError)) {
            throw std::runtime_error(WideToMultiByte(handleError, CP_UTF8));
        }

        RestrictedProcessStartup startup;
        if (!startup.Initialize(stdinRead.handle, stdoutWrite.handle, stderrWrite.handle, {}, handleError)) {
            throw std::runtime_error(WideToMultiByte(handleError, CP_UTF8));
        }
        startup.StartupInfo()->dwFlags |= STARTF_USESHOWWINDOW;
        startup.StartupInfo()->wShowWindow = SW_HIDE;

        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (!job) {
            throw std::runtime_error("Cannot create transfer engine job object: " + WideToMultiByte(Win32ErrorMessage(), CP_UTF8));
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit))) {
            const DWORD code = GetLastError();
            CloseHandle(job);
            throw std::runtime_error("Cannot configure transfer engine job object: " + WideToMultiByte(Win32ErrorMessage(code), CP_UTF8));
        }

        std::wstring cmdLine = task->engineTarget.commandLine;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(task->engineTarget.exePath.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED, nullptr, nullptr,
                            startup.StartupInfo(), &pi)) {
            const DWORD code = GetLastError();
            CloseHandle(job);
            throw std::runtime_error("Cannot launch transfer engine subprocess: " + WideToMultiByte(Win32ErrorMessage(code), CP_UTF8));
        }
        if (!AssignProcessToJobObject(job, pi.hProcess)) {
            // Non-fatal if parent is inside a nested job on older Win7 without breakaway;
            // explicit TerminateProcess in cleanup still guarantees zero orphan processes.
        }
        {
            std::lock_guard<std::mutex> lock(task->procMutex);
            task->jobHandle = job;
            task->processHandle = pi.hProcess;
        }
        childSpawned = true;
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);

        // Close child ends in parent so EOF is observed immediately if child exits.
        stdinRead.Close();
        stdoutWrite.Close();
        stderrWrite.Close();

        stdoutReader = std::thread([task, pipe = stdoutRead.handle] {
            EngineMsgType type{};
            Bytes payload;
            while (ReadEngineFrame(pipe, type, payload)) {
                if (type == EngineMsgType::Ready) {
                    EngineReadyPayload ready;
                    if (DecodeReadyPayload(payload, ready)) {
                        task->total = ready.totalBytes;
                        if (!ready.partialPathUtf8.empty()) {
                            std::lock_guard<std::mutex> lock(task->textMutex);
                            task->partial = Utf8ToWideStr(ready.partialPathUtf8);
                        }
                        task->ready = true;
                        task->wake.notify_all();
                    }
                } else if (type == EngineMsgType::WireTx) {
                    {
                        std::lock_guard<std::mutex> lock(task->rxMutex);
                        task->wireOut.push_back(std::move(payload));
                    }
                    task->ioWake.notify_all();
                } else if (type == EngineMsgType::AbortWire) {
                    if (task->request.connection) {
                        task->request.connection->AbortTransfer(task->owner);
                    }
                } else if (type == EngineMsgType::Metadata) {
                    EngineMetadataPayload meta;
                    if (DecodeMetadataPayload(payload, meta)) {
                        task->total = meta.known ? meta.size : 0;
                        if (!meta.peerNameUtf8.empty()) {
                            std::lock_guard<std::mutex> lock(task->textMutex);
                            task->peerName = Utf8ToWideStr(meta.peerNameUtf8);
                        }
                    }
                } else if (type == EngineMsgType::Progress) {
                    EngineProgressPayload progress;
                    if (DecodeProgressPayload(payload, progress)) {
                        task->bytes = progress.bytes;
                        task->total = progress.total;
                    }
                } else if (type == EngineMsgType::Note) {
                    std::string text;
                    if (DecodeStringPayload(payload, text) && !text.empty()) {
                        task->Note(Utf8ToWideStr(text));
                    }
                } else if (type == EngineMsgType::UnreadTail) {
                    std::lock_guard<std::mutex> lock(task->rxMutex);
                    task->unreadTail.insert(task->unreadTail.end(), payload.begin(), payload.end());
                } else if (type == EngineMsgType::Done) {
                    EngineDonePayload done;
                    if (DecodeDonePayload(payload, done)) {
                        task->donePayload = std::move(done);
                        task->gotDoneFrame = true;
                        break;
                    }
                }
            }
            task->engineDone = true;
            task->wake.notify_all();
            task->ioWake.notify_all();
        });

        stderrReader = std::thread([task, pipe = stderrRead.handle] {
            char buf[512]{};
            DWORD got = 0;
            std::string captured;
            while (ReadFile(pipe, buf, sizeof(buf), &got, nullptr) && got > 0) {
                if (captured.size() < 4096) {
                    const std::size_t take = std::min<std::size_t>(got, 4096 - captured.size());
                    captured.append(buf, take);
                }
            }
            if (!captured.empty()) {
                std::lock_guard<std::mutex> lock(task->textMutex);
                task->stderrText = std::move(captured);
            }
        });

        // Send Start configuration before acquiring the serial port so invalid paths
        // or existing receive destinations fail without claiming serial ownership.
        EngineStartPayload startPayload;
        startPayload.protocol = task->request.options.protocol;
        startPayload.direction = task->request.options.direction;
        startPayload.timeoutMs = task->request.options.timeoutMs;
        startPayload.retries = task->request.options.retries;
        startPayload.receiveLimit = task->request.options.receiveLimit;
        startPayload.expectedReceiveBytes = task->request.options.expectedReceiveBytes;
        startPayload.pathUtf8 = WideToMultiByte(task->request.path, CP_UTF8);
        const auto base = BaseName(task->request.path);
        startPayload.filenameUtf8 = task->request.options.filename.empty()
                                        ? WideToMultiByte(base, CP_UTF8)
                                        : task->request.options.filename;
        if (!WriteEngineFrame(stdinWrite.handle, EngineMsgType::Start, EncodeStartPayload(startPayload))) {
            throw std::runtime_error("Cannot send start configuration to transfer engine");
        }

        // Wait for engine to validate/prepare the file (Ready) or reject (Done/EOF) within startup timeout.
        const auto readyTimeout =
            std::chrono::milliseconds(task->request.startupTimeoutMs ? task->request.startupTimeoutMs : 5000u);
        bool signaled = false;
        {
            std::unique_lock<std::mutex> lock(task->rxMutex);
            signaled = task->wake.wait_for(lock, readyTimeout, [&] {
                return task->ready.load() || task->engineDone.load() || task->cancel.load();
            });
        }
        if (task->cancel) {
            shutdownChildAndThreads(true);
            throw Cancelled();
        }

        if (!task->ready) {
            const bool timedOut = !signaled && !task->engineDone.load();
            shutdownChildAndThreads(timedOut || !task->engineDone.load());
            if (!task->donePayload.partialPathUtf8.empty()) {
                const std::wstring partialW = Utf8ToWideStr(task->donePayload.partialPathUtf8);
                CleanupEmptyPartialFile(partialW);
                std::lock_guard<std::mutex> lock(task->textMutex);
                task->partial.clear();
            }
            if (task->request.options.direction == Direction::Receive) {
                CleanupEmptyPartialFile(task->request.path);
            }
            if (timedOut) {
                throw std::runtime_error("Transfer engine timed out waiting for Ready");
            }
            if (task->gotDoneFrame) {
                if (task->donePayload.cancelled) throw Cancelled();
                throw std::runtime_error(task->donePayload.noteUtf8.empty() ? "Transfer engine initialization failed"
                                                                            : task->donePayload.noteUtf8);
            }
            std::string detail = "Transfer engine exited before becoming ready";
            if (task->hasExitCode) detail += " (exit code " + std::to_string(task->exitCode) + ")";
            throw std::runtime_error(detail);
        }

        // Now acquire exclusive serial transfer ownership.
        const std::weak_ptr<Task> weak = task;
        std::wstring leaseError;
        if (!task->request.connection->BeginTransfer(
                task->owner,
                [weak](const serialctl::Bytes& bytes) {
                    if (auto t = weak.lock()) t->Offer(bytes);
                },
                leaseError,
                [weak] {
                    if (auto t = weak.lock()) return t->Drain();
                    return serialctl::Bytes{};
                })) {
            throw std::runtime_error(WideToMultiByte(leaseError, CP_UTF8));
        }
        leased = true;
        task->Note(task->request.options.direction == Direction::Send
                       ? L"正在发送；等待对端协议反馈…"
                       : L"正在接收；请在设备端启动对应发送命令");

        // Queue BeginWire BEFORE starting stdinWriter so BeginWire is guaranteed
        // to be the very first frame after Ready, ahead of any buffered WireRx bytes.
        task->QueueControl(EngineMsgType::BeginWire);

        stdinWriter = std::thread([task, pipe = stdinWrite.handle] {
            bool beginWireSent = false;
            for (;;) {
                std::deque<std::pair<EngineMsgType, Bytes>> controls;
                Bytes rxBatch;
                bool sendFinish = false;
                std::uint64_t cutoff = 0;
                {
                    std::unique_lock<std::mutex> lock(task->rxMutex);
                    task->ioWake.wait(lock, [&] {
                        const bool hasAllowedRx = beginWireSent && !task->rx.empty() &&
                                                  (!task->finish || task->finishRemaining > 0);
                        const bool needFinish = beginWireSent && task->finish &&
                                                task->finishRemaining == 0 && !task->finishSent;
                        return task->stopWriters || !task->controlOut.empty() || hasAllowedRx || needFinish;
                    });
                    if (task->stopWriters) break;
                    controls.swap(task->controlOut);
                    if (beginWireSent) {
                        const std::size_t allowed = task->finish ? task->finishRemaining : task->rx.size();
                        const std::size_t take = std::min(allowed, static_cast<std::size_t>(65536));
                        if (take > 0) {
                            rxBatch.assign(task->rx.begin(), task->rx.begin() + take);
                            task->rx.erase(task->rx.begin(), task->rx.begin() + take);
                            if (task->finish) task->finishRemaining -= take;
                        }
                        if (task->finish && task->finishRemaining == 0 && !task->finishSent) {
                            sendFinish = true;
                            cutoff = task->rawCutoff.load();
                            task->finishSent = true;
                        }
                    }
                }

                for (const auto& item : controls) {
                    if (item.first == EngineMsgType::Cancel) {
                        if (task->cancelSent) continue;
                        task->cancelSent = true;
                    }
                    if (!WriteEngineFrame(pipe, item.first, item.second)) return;
                    if (item.first == EngineMsgType::BeginWire) beginWireSent = true;
                }
                if (!rxBatch.empty()) {
                    if (!WriteEngineFrame(pipe, EngineMsgType::WireRx, rxBatch)) return;
                }
                if (sendFinish) {
                    if (!WriteEngineFrame(pipe, EngineMsgType::FinishRaw, EncodeFinishRawPayload(cutoff))) return;
                }
            }
        });

        wireWriter = std::thread([task] {
            for (;;) {
                Bytes chunk;
                {
                    std::unique_lock<std::mutex> lock(task->rxMutex);
                    task->ioWake.wait(lock, [&] {
                        return task->stopWriters || task->cancel.load() || !task->wireOut.empty();
                    });
                    if (task->stopWriters || task->cancel) break;
                    chunk = std::move(task->wireOut.front());
                    task->wireOut.pop_front();
                }

                bool ok = true;
                std::string errorUtf8;
                // Short bounded writes keep cancellation responsive even at low baud
                // and respect the 256-byte remote transfer.write RPC limit.
                for (std::size_t offset = 0; offset < chunk.size(); offset += 256) {
                    if (task->cancel || task->stopWriters) {
                        ok = false;
                        errorUtf8 = "Transfer cancelled; already sent bytes cannot be recalled";
                        break;
                    }
                    serialctl::Bytes slice(chunk.begin() + offset, chunk.begin() + std::min(chunk.size(), offset + 256));
                    std::wstring err;
                    if (!task->request.connection->SendTransfer(task->owner, slice, err)) {
                        ok = false;
                        errorUtf8 = WideToMultiByte(err, CP_UTF8);
                        break;
                    }
                }
                task->QueueControl(EngineMsgType::TxAck, EncodeTxAckPayload({ok, errorUtf8}));
                if (!ok && !task->cancel) {
                    task->wireWriteFailed = true;
                    task->wake.notify_all();
                }
            }
        });

        for (;;) {
            if (task->engineDone || task->cancel || task->wireWriteFailed) break;
            if (task->overflow) break;
            if (!task->request.connection->IsConnected()) break;
            std::unique_lock<std::mutex> lock(task->rxMutex);
            task->wake.wait_for(lock, std::chrono::milliseconds(50), [&] {
                return task->engineDone.load() || task->cancel.load() || task->wireWriteFailed.load() ||
                       task->overflow.load();
            });
        }

        const bool connectionLost = !task->request.connection->IsConnected();
        const bool forceImmediateKill = task->cancel.load() || connectionLost || task->overflow.load();
        shutdownChildAndThreads(forceImmediateKill && !task->engineDone);

        if (task->cancel) throw Cancelled();
        if (task->overflow) {
            throw std::runtime_error("Receive buffer exceeded 4 MiB; transfer aborted without claiming success");
        }
        if (connectionLost && !task->gotDoneFrame) {
            throw std::runtime_error("Serial connection was lost");
        }
        if (!task->gotDoneFrame) {
            std::string detail = "Transfer engine exited unexpectedly";
            if (task->hasExitCode) detail += " (exit code " + std::to_string(task->exitCode) + ")";
            std::string stderrCopy;
            {
                std::lock_guard<std::mutex> lock(task->textMutex);
                stderrCopy = task->stderrText;
            }
            if (!stderrCopy.empty()) detail += ": " + stderrCopy;
            throw std::runtime_error(detail);
        }

        const auto& done = task->donePayload;
        task->bytes = done.bytes;
        task->total = done.total;
        task->peerAcknowledged = done.peerAcknowledged;
        task->includesPadding = done.includesPadding;
        {
            std::lock_guard<std::mutex> lock(task->textMutex);
            task->partial = Utf8ToWideStr(done.partialPathUtf8);
        }

        if (!done.success) {
            if (done.cancelled) {
                task->cancelled = true;
                task->Note(done.protocolDone ? L"数据协议阶段已结束；本地保存/收尾已取消"
                                             : L"已取消；已经写出的字节无法撤回");
            } else {
                const auto text = Utf8ToWideStr(done.noteUtf8);
                task->Note((done.protocolDone ? L"数据协议阶段已结束，但本地保存/收尾失败：" : L"传输失败：") + text);
            }
        } else {
            task->restoreTail = true;
            const bool released = release();
            if (released) {
                task->success = true;
                const bool receiveFile = task->request.options.direction == Direction::Receive;
                if (task->request.options.protocol == Protocol::Raw) {
                    task->Note(receiveFile ? L"原始数据已保存；此模式没有对端校验"
                                           : L"原始字节已写入传输层；此模式没有对端校验");
                } else {
                    task->Note(done.includesPadding
                                   ? L"协议已完成；XMODEM 没有文件长度，接收端可能保留补齐字节"
                                   : L"传输协议已完成，对端握手已确认");
                }
            }
        }
    } catch (const Cancelled&) {
        shutdownChildAndThreads(true);
        task->cancelled = true;
        const bool protocolDone = task->gotDoneFrame && task->donePayload.protocolDone;
        task->Note(protocolDone ? L"数据协议阶段已结束；本地保存/收尾已取消" : L"已取消；已经写出的字节无法撤回");
    } catch (const std::exception& e) {
        shutdownChildAndThreads(true);
        const auto text = MultiByteToWide(reinterpret_cast<const std::uint8_t*>(e.what()), std::strlen(e.what()), CP_UTF8);
        const bool protocolDone = task->gotDoneFrame && task->donePayload.protocolDone;
        if (task->cancel) {
            task->cancelled = true;
            task->Note(protocolDone ? L"数据协议阶段已结束；本地保存/收尾已取消" : L"已取消；已经写出的字节无法撤回");
        } else {
            task->Note((protocolDone ? L"数据协议阶段已结束，但本地保存/收尾失败：" : L"传输失败：") + text);
        }
    } catch (...) {
        shutdownChildAndThreads(true);
        task->Note(L"传输失败：未预期的内部错误");
    }

    try {
        release();
    } catch (...) {
        task->Note(L"传输结束，但串口释放失败");
    }

    {
        std::wstring partialCopy;
        {
            std::lock_guard<std::mutex> lock(task->textMutex);
            partialCopy = task->partial;
        }
        if (!partialCopy.empty()) {
            CleanupEmptyPartialFile(partialCopy);
            if (!FileExists(partialCopy)) {
                std::lock_guard<std::mutex> lock(task->textMutex);
                task->partial.clear();
            }
        }
    }

    task->done = true;
    task->wake.notify_all();
}

} // namespace serialctl::xfer

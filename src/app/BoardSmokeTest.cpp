#include "BoardSmokeTest.h"
#include "BoardSmokeBuild.h"
#include "SftpClient.h"
#include "TftpServer.h"
#include "UpdateManifest.h"
#include "Win32Helpers.h"
#include <algorithm>
#include <chrono>
#include <objbase.h>
#include <stdexcept>

namespace serialctl {
namespace {
constexpr size_t MaxLogChars = 128 * 1024;
constexpr size_t MaxCaptureBytes = 128 * 1024;
constexpr DWORD RunLimit = 30 * 60 * 1000;
constexpr std::string_view PlanPrefix = "SERIALCTL_SMOKE_PLAN ";
constexpr std::string_view ImagePrefix = "SERIALCTL_SMOKE_RESULT ";

std::wstring Wide(std::string_view text) {
    return MultiByteToWide(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), CP_UTF8);
}

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void Require(bool condition, const std::wstring& message) {
    if (!condition) throw std::runtime_error(WideToMultiByte(message, CP_UTF8));
}

std::wstring Quote(std::wstring_view value) {
    std::wstring quoted = L"'";
    for (wchar_t ch : value) {
        if (ch == L'\'') quoted += L"'\\''";
        else quoted += ch;
    }
    return quoted + L"'";
}

bool SingleLine(const std::string& value, size_t maxLength) {
    return !value.empty() && value.size() <= maxLength &&
        std::none_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
}

bool LowerHex(const std::string& value, size_t size) {
    return value.size() == size && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}

std::wstring JobName() {
    GUID guid{};
    wchar_t text[40]{};
    Require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, text, 40) != 0, "Unable to allocate a test ID");
    return L"serialctl-smoke-" + std::wstring(text + 1, 36);
}

struct Step {
    std::string name, command, expect, source;
    DWORD timeout = 15000;
    bool exactLine = false;
};

Step ReadStep(const Json& value, const char* defaultName, const char* defaultMatch = "line") {
    Step step;
    step.name = value.value("name", std::string(defaultName));
    step.command = value.at("command").get<std::string>();
    step.expect = value.at("expect").get<std::string>();
    step.source = value.value("source", std::string());
    Require(step.source.empty() || SingleLine(step.source, 2048), "Invalid source reference");
    const int timeout = value.value("timeoutMs", 15000);
    const auto match = value.value("match", std::string(defaultMatch));
    Require(match == "line" || match == "contains", "Unknown serial expectation match mode");
    step.exactLine = match == "line";
    Require(SingleLine(step.name, 80) && SingleLine(step.command, 1024) && SingleLine(step.expect, 1024) &&
            step.command.find(step.expect) == std::string::npos &&
            timeout >= 100 && timeout <= 180000, "Invalid or ambiguous board smoke command, expectation or timeout");
    step.timeout = static_cast<DWORD>(timeout);
    return step;
}

struct TestCase {
    std::string name;
    std::vector<Step> steps;
};

std::vector<TestCase> ReadPlan(const Json& record) {
    auto version = ReadStep(record.at("version"), u8"固件版本");
    auto time = ReadStep(record.at("buildTime"), u8"固件编译时间");
    Require(version.expect.find("{commit}") != std::string::npos &&
            time.expect.find("{build_time}") != std::string::npos, u8"版本和编译时间判据必须关联本轮构建");
    const auto& functions = record.at("checks");
    Require(functions.is_array() && !functions.empty() && functions.size() <= 18, u8"关键功能用例数量无效");
    std::vector<TestCase> checks{{version.name, {version}}, {time.name, {time}}};
    for (const auto& value : functions) {
        if (!value.contains("instructions")) {
            auto step = ReadStep(value, u8"功能检查");
            checks.push_back({step.name, {std::move(step)}});
            continue;
        }
        const auto name = value.at("name").get<std::string>();
        const auto& instructions = value.at("instructions");
        Require(SingleLine(name, 80) && instructions.is_array() && !instructions.empty() && instructions.size() <= 8,
                u8"测试卡片名称或指令数量无效");
        TestCase item{name, {}};
        for (const auto& instruction : instructions) item.steps.push_back(ReadStep(instruction, name.c_str()));
        checks.push_back(std::move(item));
    }
    return checks;
}

std::vector<BoardSmokeTest::Result> Cases(const std::vector<TestCase>& cases) {
    std::vector<BoardSmokeTest::Result> rows;
    rows.reserve(cases.size());
    for (const auto& item : cases) {
        BoardSmokeTest::Result row;
        row.name = Wide(item.name);
        for (const auto& step : item.steps)
            row.instructions.push_back({Wide(step.name), Wide(step.command), Wide(step.expect), {},
                                        BoardSmokeTest::State::Waiting, Wide(step.source)});
        if (row.instructions.size() == 1) row.source = row.instructions.front().source;
        rows.push_back(std::move(row));
    }
    return rows;
}

void Replace(std::string& value, std::string_view token, const std::string& replacement) {
    size_t offset = 0;
    while ((offset = value.find(token, offset)) != std::string::npos) {
        value.replace(offset, token.size(), replacement);
        offset += replacement.size();
    }
}

void Expand(Step& step, const Json& artifact, const std::string& address, const std::string& name) {
    for (auto* text : {&step.command, &step.expect}) {
        Replace(*text, "{tftp_ip}", address);
        Replace(*text, "{tftp_file}", name);
        Replace(*text, "{sha256}", artifact.at("sha256").get<std::string>());
        Replace(*text, "{commit}", artifact.at("commit").get<std::string>());
        Replace(*text, "{build_time}", artifact.at("started").get<std::string>());
    }
}

struct LocalArtifact {
    std::wstring directory, file;
    ~LocalArtifact() {
        if (!file.empty()) DeleteFileW(file.c_str());
        if (!directory.empty()) RemoveDirectoryW(directory.c_str());
    }
    void Create(const std::wstring& jobName) {
        wchar_t temp[MAX_PATH]{};
        const auto chars = GetTempPathW(MAX_PATH, temp);
        Require(chars > 0 && chars < MAX_PATH, "Unable to locate Windows temporary directory");
        auto path = std::wstring(temp) + jobName;
        Require(CreateDirectoryW(path.c_str(), nullptr) != FALSE, "Unable to create test staging directory");
        directory = std::move(path);
        file = directory + L"\\firmware.bin";
    }
};
} // namespace

BoardSmokeTest::~BoardSmokeTest() {
    Cancel();
    Join();
}

bool BoardSmokeTest::ValidSource(const std::string& repo, const std::string& ref) {
    if (!SingleLine(repo, 2048) || repo.rfind("https://", 0) != 0 || !SingleLine(ref, 256) || ref.front() == '-')
        return false;
    const auto path = repo.find('/', 8);
    if (path == std::string::npos || path == 8 || path + 1 == repo.size() ||
        repo.find_first_of(" @?#\\") != std::string::npos)
        return false;
    return std::all_of(ref.begin(), ref.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '_' || ch == '-' || ch == '.' || ch == '/';
    });
}

bool BoardSmokeTest::Start(Input input, PowerService& power) {
    if (running_) return false;
    Join();
    if ((input.singlePhase != Phase::Count && !CanRunSingle(input.singlePhase)) ||
        (input.singlePhase == Phase::Prepare && input.analysisPrompt.empty()) ||
        (input.singlePhase != Phase::Environment && !ValidSource(input.repo, input.ref)) || !input.remote ||
        (input.singlePhase == Phase::Count && (!input.serial || !input.serialId ||
            input.channel < 1 || input.channel > 3 || input.powerId.empty())))
        return false;
    {
        std::lock_guard<std::mutex> lock(viewMutex_);
        View next;
        next.stage = L"准备测试";
        next.revision = view_.revision + 1;
        next.resultsRevision = view_.resultsRevision + 1;
        next.startedAt = GetTickCount64();
        view_ = std::move(next);
    }
    canceled_ = false;
    control_ = Control::Running;
    deadline_ = GetTickCount64() + RunLimit;
    reservedSerialId_ = input.singlePhase == Phase::Count ? input.serialId : 0;
    running_ = true;
    try {
        worker_ = std::thread([this, input = std::move(input), &power]() mutable { Run(std::move(input), power); });
    } catch (...) {
        Stage(L"无法启动测试线程");
        running_ = false;
        return false;
    }
    return true;
}

void BoardSmokeTest::Cancel() {
    RequestCancel();
    canceled_ = true;
    rxReady_.notify_all();
}

void BoardSmokeTest::RequestCancel() {
    if (!Running()) return;
    std::lock_guard<std::mutex> lock(rxMutex_);
    auto state = control_.load();
    while (state != Control::Finishing && state != Control::CancelRequested &&
           !control_.compare_exchange_weak(state, Control::CancelRequested)) {}
    if (state != Control::Finishing && !writingFirmware_) canceled_ = true;
    rxReady_.notify_all();
}

void BoardSmokeTest::TogglePause() {
    if (!Running()) return;
    auto state = control_.load();
    if (state == Control::Running)
        control_.compare_exchange_strong(state, Control::PauseRequested);
    else if (state == Control::Paused || state == Control::PauseRequested)
        control_.compare_exchange_strong(state, Control::Running);
    rxReady_.notify_all();
}

void BoardSmokeTest::PauseAtBoundary(const Input& input) {
    CheckActive(input);
    auto requested = Control::PauseRequested;
    if (control_.compare_exchange_strong(requested, Control::Paused)) {
        Log(L"已在工序边界暂停\r\n");
        std::unique_lock<std::mutex> lock(rxMutex_);
        while (control_ == Control::Paused && !canceled_) {
            CheckActive(input);
            rxReady_.wait_for(lock, std::chrono::milliseconds(100));
        }
        lock.unlock();
        CheckActive(input);
        Log(L"继续测试\r\n");
    }
}

void BoardSmokeTest::Join() {
    if (worker_.joinable()) worker_.join();
}

void BoardSmokeTest::Observe(std::uint64_t id, const Bytes& data) {
    if (!id || serialId_.load() != id || data.empty()) return;
    {
        std::lock_guard<std::mutex> lock(rxMutex_);
        if (serialId_.load() != id) return;
        if (data.size() <= MaxCaptureBytes - rx_.size()) {
            rx_.append(reinterpret_cast<const char*>(data.data()), data.size());
        } else {
            rxOverflow_ = true;
        }
    }
    rxReady_.notify_one();
}

void BoardSmokeTest::ResetCapture() {
    std::lock_guard<std::mutex> lock(rxMutex_);
    rx_.clear();
    rxOverflow_ = false;
}

bool BoardSmokeTest::Snapshot(View& destination) const {
    std::lock_guard<std::mutex> lock(viewMutex_);
    if (destination.revision == view_.revision) return false;
    destination = view_;
    return true;
}

const wchar_t* BoardSmokeTest::StateText(State state) {
    switch (state) {
    case State::Running: return L"进行中";
    case State::Passed: return L"通过";
    case State::Failed: return L"失败";
    case State::Stopped: return L"已停止";
    case State::Skipped: return L"未执行";
    default: return L"待执行";
    }
}

void BoardSmokeTest::Log(const std::wstring& text, bool terminal) {
    if (text.empty()) return;
    std::lock_guard<std::mutex> lock(viewMutex_);
    auto& destination = terminal ? view_.terminal : view_.log;
    if (text.size() > MaxLogChars) destination.assign(text.end() - MaxLogChars, text.end());
    else destination += text;
    if (destination.size() > MaxLogChars) destination.erase(0, destination.size() - MaxLogChars);
    ++view_.revision;
}

void BoardSmokeTest::Stage(const std::wstring& text) {
    {
        std::lock_guard<std::mutex> lock(viewMutex_);
        view_.stage = text;
        ++view_.revision;
    }
    Log(L"\r\n[" + text + L"]\r\n");
}

void BoardSmokeTest::ChangePhase(Phase phase, State state, const std::wstring& detail) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    auto& progress = view_.phases.at(static_cast<size_t>(phase));
    const auto now = GetTickCount64();
    if (state == State::Running && !progress.startedAt) progress.startedAt = now;
    if (progress.state == State::Running && state != State::Running && progress.startedAt)
        progress.elapsedMs = now - progress.startedAt;
    progress.state = state;
    progress.detail = detail;
    ++view_.revision;
}

void BoardSmokeTest::PrepareWork(bool compiling, State state, const std::wstring& detail) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    (compiling ? view_.compile : view_.plan) = {state, detail};
    ++view_.revision;
}

void BoardSmokeTest::SetPlan(std::vector<Result> cases) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    view_.results = std::move(cases);
    ++view_.resultsRevision;
    ++view_.revision;
}

void BoardSmokeTest::ResultAt(size_t row, State state, const std::wstring& actual) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    auto& result = view_.results.at(row);
    result.actual = actual;
    result.state = state;
    ++view_.resultsRevision;
    ++view_.revision;
}

void BoardSmokeTest::InstructionAt(size_t row, size_t step, State state, const std::wstring& actual) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    auto& instruction = view_.results.at(row).instructions.at(step);
    instruction.state = state;
    instruction.actual = actual;
    ++view_.resultsRevision;
    ++view_.revision;
}

const wchar_t* BoardSmokeTest::DefaultAnalysisPrompt() {
    return L"从所选提交的 main 函数出发，沿调用关系检查命令分发。为每个已配置的串口测试指令查找代码依据。"
           L"优先定位实际的命令匹配和回显生成位置。无法证实时留空代码依据。将相关指令归入同一张测试卡片。";
}

void BoardSmokeTest::CheckActive(const Input& input) {
    Require(!canceled_, u8"测试已取消");
    Require(GetTickCount64() < deadline_, u8"单轮冒烟超过 30 分钟");
    if (input.singlePhase == Phase::Count) Require(input.serial && input.serial->IsConnected(), u8"所选串口已经断开");
}

bool BoardSmokeTest::WaitForOutput(bool enabled, PowerService& power, const Input& input, std::wstring& message) {
    if (enabled) CheckActive(input);
    auto reply = power.Submit({{"type", "output"}, {"enabled", enabled}, {"source", "gui"},
                               {"channels", Json::array({input.channel})}}, input.powerId, "independent", {}, input.serialOwner);
    if (reply.contains("error")) {
        message = Wide(reply.at("error").get<std::string>());
        return false;
    }
    const auto id = reply.at("id").get<std::string>();
    const auto deadline = GetTickCount64() + 15000;
    while (GetTickCount64() < deadline) {
        if (enabled) CheckActive(input);
        reply = power.Action(id);
        const auto state = reply.value("state", std::string());
        if (state != "queued" && state != "running") {
            for (const auto& channel : reply.value("channels", Json::array())) {
                if (channel.value("channel", 0) == input.channel && channel.value("state", "") == std::string("confirmed") &&
                    channel.at("output").get<bool>() == enabled) {
                    message = L"CH" + std::to_wstring(input.channel) + (enabled ? L" 回读 ON" : L" 回读 OFF");
                    return true;
                }
            }
            message = Wide(reply.value("error", std::string(u8"电源输出未获得有效回读")));
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(75));
    }
    message = L"等待电源输出回读超时";
    return false;
}

std::string BoardSmokeTest::WaitText(const Input& input, const std::string& expect,
                                     const std::vector<std::string>& fatal, DWORD timeout, bool exactLine) {
    const auto deadline = (std::min)(deadline_, GetTickCount64() + timeout);
    size_t printed = 0;
    while (GetTickCount64() < deadline) {
        CheckActive(input);
        std::unique_lock<std::mutex> lock(rxMutex_);
        Require(!rxOverflow_, u8"串口接收超过测试缓冲区，无法判定");
        const auto next = rx_.find_last_of("\n");
        size_t match = rx_.find(expect);
        if (exactLine) {
            while (match != std::string::npos) {
                const auto after = match + expect.size();
                if ((match == 0 || rx_[match - 1] == '\r' || rx_[match - 1] == '\n') &&
                    after < rx_.size() && (rx_[after] == '\r' || rx_[after] == '\n')) break;
                match = rx_.find(expect, match + 1);
            }
        }
        const auto bad = std::find_if(fatal.begin(), fatal.end(), [this](const auto& pattern) {
            return rx_.find(pattern) != std::string::npos;
        });
        const bool matched = match != std::string::npos;
        const size_t end = matched || bad != fatal.end() ? rx_.size() : (next == std::string::npos ? 0 : next + 1);
        std::string evidence;
        if (matched) {
            const auto before = match ? rx_.find_last_of("\r\n", match - 1) : std::string::npos;
            const auto first = before == std::string::npos ? 0 : before + 1;
            const auto lineEnd = rx_.find_first_of("\r\n", match + expect.size());
            evidence = rx_.substr(first, (std::min)(lineEnd == std::string::npos ? rx_.size() - first : lineEnd - first, size_t(1024)));
        }
        if (end > printed) {
            const auto copy = rx_.substr(printed, end - printed);
            printed = end;
            lock.unlock();
            Log(Wide(copy) + (matched && copy.back() != '\n' ? L"\r\n" : L""), true);
            lock.lock();
        }
        if (bad != fatal.end()) throw std::runtime_error(u8"串口出现致命标志 " + *bad);
        if (matched) return evidence;
        rxReady_.wait_for(lock, std::chrono::milliseconds(100));
    }
    std::lock_guard<std::mutex> lock(rxMutex_);
    auto actual = rx_.substr(rx_.size() > 240 ? rx_.size() - 240 : 0);
    for (auto& ch : actual) if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
    throw std::runtime_error(u8"等待串口输出超时，实际：" + (actual.empty() ? std::string(u8"无回显") : actual));
}

std::string BoardSmokeTest::RunSerial(const Input& input, const std::string& command, const std::string& expect,
                                      const std::vector<std::string>& fatal, DWORD timeout, bool exactLine) {
    CheckActive(input);
    Require(command.find(expect) == std::string::npos, u8"串口命令回显与验收标志冲突");
    ResetCapture();
    const auto wire = command + '\r';
    std::wstring error;
    Log(L"> " + Wide(command) + L"\r\n", true);
    Require(input.serial->SendTransfer(input.serialOwner, Bytes(wire.begin(), wire.end()), error), error);
    if (input.showSerialCommand) {
        const auto display = "\r\n> " + command + "\r\n";
        input.showSerialCommand(Bytes(display.begin(), display.end()));
    }
    return WaitText(input, expect, fatal, timeout, exactLine);
}

void BoardSmokeTest::Run(Input input, PowerService& power) {
    Phase current = Phase::Environment;
    size_t runningRow = SIZE_MAX;
    size_t runningStep = SIZE_MAX;
    auto enter = [&](Phase phase, const std::wstring& label) {
        current = phase;
        ChangePhase(phase, State::Running, label);
        Stage(label);
    };
    bool passed = false, powerMayBeOn = false, remoteStarted = false, serialReserved = false, powerReserved = false;
    std::wstring job, root, error;
    std::string output, pending;
    LocalArtifact local;
    std::unique_ptr<TftpServer> tftp;
    auto execute = [&] {
        enter(Phase::Environment, L"检查测试环境");
        CheckActive(input);
        if (input.singlePhase == Phase::Count) {
            Require(!input.serial->TransferActive(), u8"串口正在传输，无法启动测试");
            const auto supply = power.State();
            Require(PowerService::ConnectionAvailable() && supply.value("connected", false) &&
                    supply.value("connectionId", std::string()) == input.powerId &&
                    supply.value("mode", std::string()) == "independent" && !supply.value("readbackStale", false),
                    u8"电源未连接、未解锁或回读已失效");
            const auto& channel = supply.at("channels").at(input.channel - 1);
            Require(channel.value("paramsConfirmed", false) && channel.at("output") == false,
                    u8"电源参数未保存或通道关闭状态未确认");
            const auto addresses = TftpServer::EnumerateLocalIps();
            Require(std::find(addresses.begin(), addresses.end(), input.tftpAddress) != addresses.end(), u8"所选传输网卡不可用");
        }
        const auto preflight = std::wstring(L"for tool in git python3 timeout; do command -v \"$tool\" >/dev/null || { printf 'Missing tool: %s\\n' \"$tool\"; exit 1; }; done") +
            (input.singlePhase == Phase::Count || input.singlePhase == Phase::Environment ? L" && timeout 8s docker info >/dev/null" : L"") +
            (input.analysisPrompt.empty() || input.singlePhase == Phase::Fetch ? L"" : L" && { command -v codex >/dev/null || { printf 'Missing tool: codex\\n'; exit 1; }; }");
        if (!input.remote(preflight, 12000, output, error, canceled_, {})) {
            const auto detail = output.empty() ? error : Wide(output.substr(0, 2048));
            Require(false, L"构建环境检查失败：" + (detail.empty() ? L"远端命令未返回诊断" : detail));
        }
        ChangePhase(Phase::Environment, State::Passed, input.singlePhase != Phase::Count ? L"构建服务器已检查" :
                    L"构建服务器、串口、电源回读和网卡已检查");
        if (input.singlePhase == Phase::Environment) return;
        output.clear();
        PauseAtBoundary(input);
        job = JobName();
        root = L"/tmp/" + job;
        enter(Phase::Fetch, L"检出 " + Wide(input.ref));
        if (input.singlePhase == Phase::Count)
            Log(L"串口：" + input.serialLabel + L" · 电源：CH" + std::to_wstring(input.channel) + L"\r\n");
        if (!input.analysisPrompt.empty() && input.singlePhase != Phase::Fetch)
            Log(L"[本轮源码分析提示词]\r\n" + input.analysisPrompt + L"\r\n");
        const auto mode = input.singlePhase == Phase::Fetch ? L"fetch" : input.singlePhase == Phase::Prepare ? L"analyze" : L"build";
        const auto buildCommand = L"timeout --kill-after=20s 27m python3 -I -u -c " +
            Quote(Wide(board_smoke::BuildProgram)) + L" " + Quote(root) + L" " + Quote(Wide(input.repo)) + L" " +
            Quote(Wide(input.ref)) + L" " + Quote(mode) + L" " +
            Quote(input.analysisPrompt);
        const auto command = L"bash -lc " + Quote(buildCommand);
        std::string fetchedCommit;
        bool planReady = false;
        const Output onOutput = [&](const std::string& chunk) {
            pending += chunk;
            size_t first = 0;
            for (;;) {
                const auto newline = pending.find('\n', first);
                if (newline == std::string::npos) break;
                std::string line = pending.substr(first, newline - first);
                first = newline + 1;
                if (line.rfind("Git: checked out ", 0) == 0 && LowerHex(line.substr(17), 40)) {
                    fetchedCommit = line.substr(17);
                    ChangePhase(Phase::Fetch, State::Passed, Wide(input.ref + " · " + line.substr(17)));
                    if (input.singlePhase != Phase::Fetch) {
                        enter(Phase::Prepare, L"准备容器和测试项");
                        PrepareWork(false, State::Running, L"读取用例");
                    }
                } else if (line.rfind(PlanPrefix, 0) == 0) {
                    try {
                        const auto plan = ReadPlan(Json::parse(line.substr(PlanPrefix.size())));
                        SetPlan(Cases(plan));
                        planReady = true;
                        PrepareWork(false, State::Passed, std::to_wstring(plan.size()) + L" 项已就绪");
                    } catch (const std::exception& failure) {
                        PrepareWork(false, State::Failed, L"用例配置无效");
                        Log(L"用例配置无效：" + Wide(failure.what()) + L"\r\n");
                    }
                    continue;
                } else if (line == "AI: analyzing command dispatch from main") {
                    planReady = false;
                    PrepareWork(false, State::Running, L"解析 main 函数并整理测试卡片");
                } else if (line.rfind("AI: matching ", 0) == 0) {
                    PrepareWork(true, State::Running, L"匹配工具链");
                    Stage(L"AI 匹配构建容器");
                } else if (line.rfind("Docker: selected ", 0) == 0) {
                    PrepareWork(true, State::Running, L"编译中");
                    Stage(L"容器编译");
                } else if (line.rfind("Docker: build passed ", 0) == 0) {
                    PrepareWork(true, State::Passed, L"编译完成");
                    Stage(L"生成并核验产物");
                }
                if (line.rfind(ImagePrefix, 0) != 0) Log(Wide(line) + L"\r\n");
            }
            pending.erase(0, first);
        };
        remoteStarted = true;
        Require(input.remote(command, 28 * 60 * 1000, output, error, canceled_, onOutput), error);
        CheckActive(input);
        Require(!fetchedCommit.empty(), u8"未收到有效的检出结果");
        if (input.singlePhase == Phase::Fetch) {
            return;
        }
        if (input.singlePhase == Phase::Prepare) {
            Require(planReady, u8"未收到有效的 AI 测试卡片");
            ChangePhase(Phase::Prepare, State::Passed, L"测试卡片分析完成");
            return;
        }
        const std::string marker = "\n" + std::string(ImagePrefix);
        const auto at = output.rfind(marker);
        Require(at != std::string::npos, u8"构建服务器没有返回有效的产物记录");
        const auto artifact = Json::parse(output.substr(at + marker.size()));
        const auto hash = artifact.at("sha256").get<std::string>();
        const auto commit = artifact.at("commit").get<std::string>();
        const auto built = artifact.at("started").get<std::string>();
        const auto size = artifact.at("bytes").get<std::uint64_t>();
        Require(LowerHex(hash, 64) && commit == fetchedCommit && SingleLine(built, 64) &&
                size > 0 && size <= 134217728, u8"构建产物的提交、时间、大小或校验值无效");

        auto checks = ReadPlan(artifact);
        for (auto& item : checks)
            for (auto& step : item.steps) Expand(step, artifact, input.tftpAddress, "firmware.bin");
        SetPlan(Cases(checks));
        PrepareWork(false, State::Passed, std::to_wstring(checks.size()) + L" 项已就绪");
        ChangePhase(Phase::Prepare, State::Passed, L"编译和测试项准备完成");
        const auto& flash = artifact.at("flash");
        const auto bootloader = flash.at("ready").get<std::string>();
        const auto interrupt = flash.value("interrupt", std::string());
        const auto interruptWhen = flash.value("interruptWhen", std::string());
        const auto& boot = artifact.at("boot");
        const auto ready = boot.at("ready").get<std::string>();
        const auto fatal = boot.value("fatal", std::vector<std::string>{"panic", "Kernel panic"});
        Require(SingleLine(bootloader, 256) && SingleLine(ready, 256) && fatal.size() <= 20 &&
                std::all_of(fatal.begin(), fatal.end(), [](const auto& str) { return SingleLine(str, 256); }),
                u8"板卡启动判定配置无效");
        Require((interrupt.empty() && interruptWhen.empty()) ||
                (SingleLine(interrupt, 32) && SingleLine(interruptWhen, 256)), u8"启动中断配置无效");
        const auto& flashCommands = flash.at("steps");
        Require(flashCommands.is_array() && !flashCommands.empty() && flashCommands.size() <= 16, u8"烧录步骤数量无效");
        std::vector<Step> steps;
        bool hasTftp = false, hasTftpIp = false;
        for (const auto& value : flashCommands) {
            auto step = ReadStep(value, "Flash", "contains");
            hasTftp = hasTftp || step.command.find("{tftp_file}") != std::string::npos;
            hasTftpIp = hasTftpIp || step.command.find("{tftp_ip}") != std::string::npos;
            Expand(step, artifact, input.tftpAddress, "firmware.bin");
            steps.push_back(std::move(step));
        }
        Require(hasTftp && hasTftpIp, u8"烧录步骤应引用本轮 TFTP 地址和镜像");
        PauseAtBoundary(input);
        enter(Phase::Deploy, L"下载并核验编译产物");
        local.Create(job);
        const SftpClient sftp(input.sshHost, input.sshPort, input.sshUser, input.sshPassword);
        const bool downloaded = sftp.Download(root + L"/firmware.bin", local.file, size, false, error, {}, &canceled_, deadline_);
        CheckActive(input);
        Require(downloaded, error);
        Require(update::Sha256File(local.file, &canceled_) == hash, u8"下载的镜像 SHA-256 不匹配");
        CheckActive(input);
        Log(L"镜像 SHA-256 已匹配 · " + std::to_wstring(size) + L" 字节 · " + Wide(hash) + L"\r\n");
        ChangePhase(Phase::Deploy, State::Running, L"准备 TFTP 服务");
        Stage(L"准备 TFTP 服务");
        tftp = std::make_unique<TftpServer>(true);
        Require(tftp->SetLocalRoot(local.directory, error), error);
        Require(tftp->Start(input.tftpAddress, 69, error), error);

        Stage(L"确认电源并上电");
        const auto state = power.State();
        Require(state.value("connected", false) && state.value("connectionId", std::string()) == input.powerId &&
                state.value("mode", "") == std::string("independent"), u8"所选电源连接或工作模式已变化");
        const auto& initial = state.at("channels").at(input.channel - 1).at("output");
        Require(initial.is_boolean() && !initial.get<bool>(), u8"开始测试前，所选通道必须确认处于关闭状态");
        PauseAtBoundary(input);
        ResetCapture();
        serialId_ = input.serialId;
        input.serialOwner = WideToMultiByte(job, CP_UTF8);
        Require(input.serial->BeginTransfer(input.serialOwner, [this, id = input.serialId, receive = input.receive](const Bytes& bytes) {
            Observe(id, bytes);
            if (receive) receive(bytes);
        }, error), error);
        serialReserved = true;
        Require(power.ReserveBoardSmoke(input.serialOwner, input.powerId, input.channel, canceled_),
                u8"电源连接、通道状态或当前操作无法满足启动条件");
        powerReserved = true;
        powerMayBeOn = true; // A timeout can occur after the write, before readback.
        Require(WaitForOutput(true, power, input, error), error);
        Log(error + L"\r\n");

        Stage(L"上传与烧录");
        ChangePhase(Phase::Deploy, State::Running, L"TFTP 上传与烧录");
        if (!interrupt.empty()) {
            WaitText(input, interruptWhen, fatal, 30000);
            CheckActive(input);
            Require(input.serial->SendTransfer(input.serialOwner, Bytes(interrupt.begin(), interrupt.end()), error), error);
        }
        WaitText(input, bootloader, {}, 30000);
        std::string flashResult;
        {
            std::lock_guard<std::mutex> lock(rxMutex_);
            Require(!canceled_ && control_ != Control::CancelRequested, u8"测试已取消");
            writingFirmware_ = true;
        }
        for (const auto& step : steps)
            flashResult = RunSerial(input, step.command, step.expect, fatal, step.timeout, step.exactLine);
        {
            std::lock_guard<std::mutex> lock(rxMutex_);
            if (control_ == Control::CancelRequested) canceled_ = true;
            writingFirmware_ = false;
        }
        ChangePhase(Phase::Deploy, State::Passed, Wide(flashResult));

        enter(Phase::Ready, L"断电重启并等待串口就绪回显");
        CheckActive(input);
        Require(WaitForOutput(false, power, input, error), error);
        const auto bootAt = GetTickCount64() + 2000;
        while (GetTickCount64() < bootAt) {
            CheckActive(input);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        PauseAtBoundary(input);
        ResetCapture();
        Require(WaitForOutput(true, power, input, error), error);
        ChangePhase(Phase::Ready, State::Running, L"等待新固件启动标志：" + Wide(ready));
        ChangePhase(Phase::Ready, State::Passed, Wide(WaitText(input, ready, fatal, 120000)));

        enter(Phase::Check, L"执行板卡测试项");
        for (size_t index = 0; index < checks.size(); ++index) {
            const auto& item = checks[index];
            CheckActive(input);
            runningRow = index;
            ResultAt(index, State::Running);
            Stage(Wide(item.name));
            for (size_t indexStep = 0; indexStep < item.steps.size(); ++indexStep) {
                const auto& step = item.steps[indexStep];
                runningStep = indexStep;
                InstructionAt(index, indexStep, State::Running);
                ChangePhase(Phase::Check, State::Running, Wide(item.name) + L" · 指令 " + std::to_wstring(indexStep + 1));
                const auto evidence = RunSerial(input, step.command, step.expect, fatal, step.timeout, step.exactLine);
                InstructionAt(index, indexStep, State::Passed, Wide(evidence));
                runningStep = SIZE_MAX;
            }
            ResultAt(index, State::Passed);
            runningRow = SIZE_MAX;
        }
        CheckActive(input);
        ChangePhase(Phase::Check, State::Passed, std::to_wstring(checks.size()) + L" 项通过");
    };
    try {
        execute();
        passed = true;
    } catch (const std::exception& failure) {
        {
            std::lock_guard<std::mutex> lock(rxMutex_);
            writingFirmware_ = false;
        }
        const auto reason = Wide(failure.what());
        const auto state = canceled_ ? State::Stopped : State::Failed;
        Log(reason + L"\r\n");
        ChangePhase(current, state, reason);
        if (runningRow != SIZE_MAX) {
            if (runningStep != SIZE_MAX) InstructionAt(runningRow, runningStep, state, reason);
            ResultAt(runningRow, state, reason);
        }
        if (current == Phase::Prepare) {
            std::lock_guard<std::mutex> lock(viewMutex_);
            for (auto* item : {&view_.compile, &view_.plan}) {
                if (item->state == State::Running || item->state == State::Waiting)
                    *item = {item->state == State::Running ? state : State::Skipped, {}};
            }
            ++view_.revision;
        }
    }

    control_ = Control::Finishing;
    serialId_ = 0;
    bool down = !powerMayBeOn;
    if (powerMayBeOn) {
        enter(Phase::Shutdown, L"关闭选定通道并读取输出状态");
        try {
            down = WaitForOutput(false, power, input, error);
        } catch (const std::exception& failure) {
            error = Wide(failure.what());
        }
        ChangePhase(Phase::Shutdown, down ? State::Passed : State::Failed, error);
        Log(error + L"\r\n");
        if (!down) Log(L"下电未确认。请核查所选电源通道。\r\n");
    } else ChangePhase(Phase::Shutdown, State::Skipped, L"本轮未上电");
    if (powerReserved) power.ReleaseBoardSmoke(input.serialOwner);
    if (serialReserved && !input.serial->EndTransfer(input.serialOwner, error))
        Log(L"串口独占释放未确认：" + error + L"\r\n");
    if (tftp) tftp->Stop();
    if (remoteStarted) {
        const std::atomic_bool keepCleaning{false};
        const auto cleanup = L"timeout 8s docker rm -f " + Quote(job) + L" >/dev/null 2>&1; rm -rf -- " + Quote(root);
        if (!input.remote(cleanup, 12000, output, error, keepCleaning, {}))
            Log(L"服务器临时目录清理未确认：" + root + L"\r\n");
    }
    {
        std::lock_guard<std::mutex> lock(viewMutex_);
        view_.stage = canceled_ ? L"已取消" : input.singlePhase != Phase::Count ?
            (passed ? L"单步通过" : L"单步未通过") : (passed && down ? L"测试通过" : L"测试未通过");
        if (powerMayBeOn) view_.stage += down ? L" · 已下电" : L" · 下电未确认";
        for (auto& phase : view_.phases) if (phase.state == State::Waiting) phase.state = State::Skipped;
        if (input.singlePhase == Phase::Count || !passed) {
            for (auto& result : view_.results) {
                if (result.state == State::Waiting) result.state = State::Skipped;
                for (auto& instruction : result.instructions)
                    if (instruction.state == State::Waiting) instruction.state = State::Skipped;
            }
        }
        view_.elapsedMs = GetTickCount64() - view_.startedAt;
        view_.finished = true;
        ++view_.resultsRevision;
        ++view_.revision;
    }
    running_ = false;
}
} // namespace serialctl

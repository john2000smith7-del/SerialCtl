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
constexpr size_t Pull = 0, Build = 1, Image = 2, Power = 3, Flash = 4, Boot = 5, Off = 6;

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
    std::string name, command, expect;
    DWORD timeout = 15000;
    bool exactLine = false;
};

Step ReadStep(const Json& value, const char* defaultName, const char* defaultMatch = "line") {
    Step step;
    step.name = value.value("name", std::string(defaultName));
    step.command = value.at("command").get<std::string>();
    step.expect = value.at("expect").get<std::string>();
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
    if (!ValidSource(input.repo, input.ref) || !input.serial || !input.remote || !input.serialId ||
        input.channel < 1 || input.channel > 3 || input.powerId.empty())
        return false;
    {
        std::lock_guard<std::mutex> lock(viewMutex_);
        view_ = {L"准备测试", {}, {
            {L"拉取源码", L"检出指定的 GitLab 提交"}, {L"容器编译", L"构建命令成功"},
            {L"构建产物", L"本地 SHA-256 与服务器一致"}, {L"上电", L"所选通道确认 ON"},
            {L"上传与部署", L"烧录和校验返回约定输出"}, {L"冷启动", L"到达就绪状态且无致命错误"},
            {L"下电", L"所选通道确认 OFF"}
        }, view_.revision + 1, false};
    }
    canceled_ = false;
    deadline_ = GetTickCount64() + RunLimit;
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
    canceled_ = true;
    rxReady_.notify_all();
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

BoardSmokeTest::View BoardSmokeTest::Snapshot() const {
    std::lock_guard<std::mutex> lock(viewMutex_);
    return view_;
}

void BoardSmokeTest::Log(const std::wstring& text) {
    if (text.empty()) return;
    std::lock_guard<std::mutex> lock(viewMutex_);
    if (text.size() > MaxLogChars) view_.log.assign(text.end() - MaxLogChars, text.end());
    else view_.log += text;
    if (view_.log.size() > MaxLogChars) view_.log.erase(0, view_.log.size() - MaxLogChars);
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

void BoardSmokeTest::ResultAt(size_t row, const std::wstring& actual, bool pass) {
    std::lock_guard<std::mutex> lock(viewMutex_);
    auto& result = view_.results.at(row);
    result.actual = actual;
    result.status = pass ? L"通过" : L"失败";
    ++view_.revision;
}

void BoardSmokeTest::CheckActive(const Input& input) {
    Require(!canceled_, u8"测试已停止");
    Require(GetTickCount64() < deadline_, u8"单轮冒烟超过 30 分钟");
    Require(input.serial->IsConnected(), u8"所选串口已经断开");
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
            Log(Wide(copy) + (matched && copy.back() != '\n' ? L"\r\n" : L""));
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
    Log(L"> " + Wide(command) + L"\r\n");
    Require(input.serial->SendTransfer(input.serialOwner, Bytes(wire.begin(), wire.end()), error), error);
    return WaitText(input, expect, fatal, timeout, exactLine);
}

void BoardSmokeTest::Run(Input input, PowerService& power) {
    size_t runningRow = Pull;
    bool passed = false, powerMayBeOn = false, remoteStarted = false, serialReserved = false, powerReserved = false;
    std::wstring job, root, error;
    std::string output, pending;
    LocalArtifact local;
    std::unique_ptr<TftpServer> tftp;
    try {
        CheckActive(input);
        job = JobName();
        root = L"/tmp/" + job;
        Stage(L"拉取源码与容器编译");
        Log(L"串口：" + input.serialLabel + L" · 电源：CH" + std::to_wstring(input.channel) + L"\r\n");
        const auto buildCommand = L"timeout --kill-after=20s 27m python3 -I -u -c " +
            Quote(Wide(board_smoke::BuildProgram)) + L" " + Quote(root) + L" " + Quote(Wide(input.repo)) + L" " + Quote(Wide(input.ref));
        const auto command = L"bash -lc " + Quote(buildCommand);
        const Output onOutput = [&](const std::string& chunk) {
            pending += chunk;
            size_t first = 0;
            for (;;) {
                const auto newline = pending.find('\n', first);
                if (newline == std::string::npos) break;
                std::string line = pending.substr(first, newline - first);
                first = newline + 1;
                if (line.rfind("Git: checked out ", 0) == 0) {
                    ResultAt(Pull, Wide(line.substr(17)), true);
                    runningRow = Build;
                    Stage(L"容器编译");
                } else if (line.rfind("AI: matching ", 0) == 0) {
                    Stage(L"AI 匹配构建容器");
                } else if (line.rfind("Docker: selected ", 0) == 0) {
                    Stage(L"容器编译");
                } else if (line.rfind("Docker: build passed ", 0) == 0) {
                    ResultAt(Build, Wide(line), true);
                    runningRow = Image;
                    Stage(L"生成编译产物");
                }
                if (line.rfind("SERIALCTL_SMOKE_RESULT ", 0) != 0) Log(Wide(line) + L"\r\n");
            }
            pending.erase(0, first);
        };
        remoteStarted = true;
        Require(input.remote(command, 28 * 60 * 1000, output, error, canceled_, onOutput), error);
        CheckActive(input);
        const std::string marker = "\nSERIALCTL_SMOKE_RESULT ";
        const auto at = output.rfind(marker);
        Require(at != std::string::npos, u8"构建服务器没有返回有效的产物记录");
        const auto artifact = Json::parse(output.substr(at + marker.size()));
        const auto hash = artifact.at("sha256").get<std::string>();
        const auto commit = artifact.at("commit").get<std::string>();
        const auto built = artifact.at("started").get<std::string>();
        const auto size = artifact.at("bytes").get<std::uint64_t>();
        Require(LowerHex(hash, 64) && LowerHex(commit, 40) && SingleLine(built, 64) &&
                size > 0 && size <= 134217728, u8"构建产物的提交、时间、大小或校验值无效");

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
        const auto& functionCommands = artifact.at("checks");
        Require(flashCommands.is_array() && !flashCommands.empty() && flashCommands.size() <= 16 &&
                functionCommands.is_array() && !functionCommands.empty() && functionCommands.size() <= 18,
                u8"烧录步骤或关键功能用例数量无效");
        std::vector<Step> steps, checks;
        bool hasTftp = false, hasTftpIp = false;
        for (const auto& value : flashCommands) {
            auto step = ReadStep(value, "Flash", "contains");
            hasTftp = hasTftp || step.command.find("{tftp_file}") != std::string::npos;
            hasTftpIp = hasTftpIp || step.command.find("{tftp_ip}") != std::string::npos;
            Expand(step, artifact, input.tftpAddress, "firmware.bin");
            steps.push_back(std::move(step));
        }
        Require(hasTftp && hasTftpIp, u8"烧录步骤应引用本轮 TFTP 地址和镜像");
        auto version = ReadStep(artifact.at("version"), u8"固件版本");
        auto time = ReadStep(artifact.at("buildTime"), u8"固件编译时间");
        Require(version.expect.find("{commit}") != std::string::npos &&
                time.expect.find("{build_time}") != std::string::npos, u8"版本和编译时间判据必须关联本轮构建");
        checks.push_back(std::move(version));
        checks.push_back(std::move(time));
        for (const auto& value : functionCommands) checks.push_back(ReadStep(value, u8"功能检查"));
        for (auto& step : checks) Expand(step, artifact, input.tftpAddress, "firmware.bin");
        {
            std::lock_guard<std::mutex> lock(viewMutex_);
            for (const auto& step : checks) view_.results.push_back({Wide(step.name), Wide(step.expect), {}});
            ++view_.revision;
        }

        Stage(L"下载并核验编译产物");
        local.Create(job);
        const SftpClient sftp(input.sshHost, input.sshPort, input.sshUser, input.sshPassword);
        const bool downloaded = sftp.Download(root + L"/firmware.bin", local.file, size, false, error, {}, &canceled_, deadline_);
        CheckActive(input);
        Require(downloaded, error);
        Require(update::Sha256File(local.file, &canceled_) == hash, u8"下载的镜像 SHA-256 不匹配");
        CheckActive(input);
        ResultAt(Image, std::to_wstring(size) + L" 字节 · " + Wide(hash), true);
        Stage(L"准备 TFTP 服务");
        tftp = std::make_unique<TftpServer>(true);
        Require(tftp->SetLocalRoot(local.directory, error), error);
        Require(tftp->Start(input.tftpAddress, 69, error), error);

        runningRow = Power;
        Stage(L"确认电源并上电");
        const auto state = power.State();
        Require(state.value("connected", false) && state.value("connectionId", std::string()) == input.powerId &&
                state.value("mode", "") == std::string("independent"), u8"所选电源连接或工作模式已变化");
        const auto& initial = state.at("channels").at(input.channel - 1).at("output");
        Require(initial.is_boolean() && !initial.get<bool>(), u8"开始测试前，所选通道必须确认处于关闭状态");
        CheckActive(input);
        ResetCapture();
        serialId_ = input.serialId;
        input.serialOwner = WideToMultiByte(job, CP_UTF8);
        Require(input.serial->BeginTransfer(input.serialOwner, [this, id = input.serialId](const Bytes& bytes) {
            Observe(id, bytes);
        }, error), error);
        serialReserved = true;
        Require(power.ReserveBoardSmoke(input.serialOwner, input.powerId, input.channel, canceled_),
                u8"电源连接、通道状态或当前操作无法满足启动条件");
        powerReserved = true;
        powerMayBeOn = true; // A timeout can occur after the write, before readback.
        Require(WaitForOutput(true, power, input, error), error);
        ResultAt(Power, error, true);

        runningRow = Flash;
        Stage(L"上传与烧录");
        if (!interrupt.empty()) {
            WaitText(input, interruptWhen, fatal, 30000);
            CheckActive(input);
            Require(input.serial->SendTransfer(input.serialOwner, Bytes(interrupt.begin(), interrupt.end()), error), error);
        }
        WaitText(input, bootloader, {}, 30000);
        std::string flashResult;
        for (const auto& step : steps)
            flashResult = RunSerial(input, step.command, step.expect, fatal, step.timeout, step.exactLine);
        ResultAt(Flash, Wide(flashResult), true);

        runningRow = Boot;
        Stage(L"断电重启与启动检查");
        Require(WaitForOutput(false, power, input, error), error);
        const auto bootAt = GetTickCount64() + 2000;
        while (GetTickCount64() < bootAt) {
            CheckActive(input);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        ResetCapture();
        Require(WaitForOutput(true, power, input, error), error);
        ResultAt(Boot, Wide(WaitText(input, ready, fatal, 120000)), true);

        for (size_t index = 0; index < checks.size(); ++index) {
            const auto& step = checks[index];
            runningRow = Off + 1 + index;
            Stage(Wide(step.name));
            const auto evidence = RunSerial(input, step.command, step.expect, fatal, step.timeout, step.exactLine);
            ResultAt(runningRow, Wide(evidence), true);
        }
        CheckActive(input);
        passed = true;
    } catch (const std::exception& failure) {
        const auto reason = Wide(failure.what());
        Log(reason + L"\r\n");
        ResultAt(runningRow, reason, false);
    }

    serialId_ = 0;
    bool down = !powerMayBeOn;
    if (powerMayBeOn) {
        Stage(L"下电收尾");
        try {
            down = WaitForOutput(false, power, input, error);
        } catch (const std::exception& failure) {
            error = Wide(failure.what());
        }
        ResultAt(Off, error, down);
        if (!down) Log(L"下电未确认。请核查所选电源通道。\r\n");
    }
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
        view_.stage = canceled_ ? L"已停止" : (passed && down ? L"测试通过" : L"测试未通过");
        if (powerMayBeOn) view_.stage += down ? L" · 已下电" : L" · 下电未确认";
        view_.finished = true;
        ++view_.revision;
    }
    running_ = false;
}
} // namespace serialctl

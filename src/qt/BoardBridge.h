#pragma once
#include "BoardSmokeTest.h"
#include "BoardWire.h"
#include "TftpServer.h"
#include "Win32Helpers.h"
#include "PuttyHostKey.h"
#include "ChildProcess.h"
#include "PasswordPipe.h"
#include <filesystem>
#include <utility>

namespace serialctl::qt::board {
// Match the Win32 frontend's verified Plink invocation and bounded output
// capture (MainWindow.cpp). The shared backend remains unmodified.
struct SshRemoteSnapshotConfig {
    std::wstring host;
    uint16_t port = 22;
    std::wstring username;
    std::wstring password;
    std::wstring remotePath;
    std::wstring hostKey;
};

struct SnapshotHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~SnapshotHandle() {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    SnapshotHandle() = default;
    SnapshotHandle(const SnapshotHandle&) = delete;
    SnapshotHandle& operator=(const SnapshotHandle&) = delete;
};

inline bool CaptureRemoteSshCommand(SshRemoteSnapshotConfig config, const std::wstring& command, size_t maxOutputBytes,
                             DWORD timeoutMs, std::string& output, std::wstring& error,
                             const std::atomic<bool>* cancelled, const BoardSmokeTest::Output& onOutput = {}) {
    output.clear();
    if (config.remotePath.empty() || config.remotePath[0] != L'/' ||
        std::any_of(config.remotePath.begin(), config.remotePath.end(), [](wchar_t ch) { return ch < 32; })) {
        error = L"远程路径必须是以 '/' 开头的绝对 POSIX 路径，且不能包含控制字符";
        return false;
    }
    if (config.host.empty() || config.host.front() == L'-' || config.username.empty()) {
        error = L"SSH 主机或用户名无效";
        return false;
    }
    std::vector<wchar_t> module(32768);
    const auto count = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (!count || count >= module.size()) {
        error = L"无法定位配套 plink.exe";
        return false;
    }
    const auto plink = std::filesystem::path(std::wstring(module.data(), count)).parent_path() / L"plink.exe";
    if (config.hostKey.empty()) config.hostKey = TrustedPuttyHostKey(config.host, config.port);
    if (config.hostKey.empty()) {
        const std::uint64_t hostKeyDeadline = timeoutMs ? (GetTickCount64() + timeoutMs) : 0;
        if (!ResolvePuttyHostKey(plink.native(), config.host, config.port, config.username, config.password,
                                 config.hostKey, error, cancelled, {}, false, hostKeyDeadline)) {
            return false;
        }
    }

    PasswordPipe password;
    if (!config.password.empty() && !password.Open(config.password, error)) return false;

    std::wstring cmdLine = QuoteCommandLineArgument(plink.native()) +
        L" -batch -ssh -T -no-antispoof -no-sanitise-stdout -P " + std::to_wstring(config.port) +
        L" -l " + QuoteCommandLineArgument(config.username);
    if (!password.Name().empty()) cmdLine += L" -pwfile " + QuoteCommandLineArgument(password.Name());
    if (!config.hostKey.empty()) cmdLine += L" -hostkey " + QuoteCommandLineArgument(config.hostKey);
    cmdLine += L" " + QuoteCommandLineArgument(config.host) + L" " + QuoteCommandLineArgument(command);

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    SnapshotHandle nullDevice;
    nullDevice.value = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE reader = nullptr, writer = nullptr;
    if (nullDevice.value == INVALID_HANDLE_VALUE || !CreatePipe(&reader, &writer, &inherit, 65536)) {
        error = L"无法创建 plink 输入输出通道";
        return false;
    }
    SnapshotHandle readEnd, writeEnd;
    readEnd.value = reader;
    writeEnd.value = writer;
    RestrictedProcessStartup startup;
    if (!SetHandleInheritable(reader, false, L"plink 输出", error) ||
        !startup.Initialize(nullDevice.value, writer, onOutput ? writer : nullDevice.value, {}, error)) {
        return false;
    }
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(plink.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, startup.StartupInfo(), &child)) {
        error = L"无法启动配套 plink.exe";
        return false;
    }
    CloseHandle(child.hThread);
    SnapshotHandle childProcess;
    childProcess.value = child.hProcess;
    CloseHandle(std::exchange(writeEnd.value, INVALID_HANDLE_VALUE));

    std::array<char, 4096> buffer{};
    const auto deadline = GetTickCount64() + timeoutMs;
    bool exited = false;
    bool overflow = false;
    DWORD exitCode = 1;
    while (GetTickCount64() < deadline && !(cancelled && *cancelled)) {
        if (!config.password.empty()) {
            password.Poll();
            if (password.Failed()) break;
        }
        DWORD available = 0, read = 0;
        if (PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr) && available) {
            const DWORD want = std::min<DWORD>(available, static_cast<DWORD>(buffer.size()));
            if (!ReadFile(readEnd.value, buffer.data(), want, &read, nullptr) || !read) break;
            if (output.size() + read > maxOutputBytes) {
                overflow = true;
                break;
            }
            output.append(buffer.data(), read);
            if (onOutput) onOutput(std::string(buffer.data(), read));
            continue;
        }
        if (WaitForSingleObject(childProcess.value, 0) == WAIT_OBJECT_0) {
            if (PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr) && available) continue;
            exited = true;
            break;
        }
        Sleep(10);
    }
    if (!exited) {
        TerminateProcess(childProcess.value, 1);
        WaitForSingleObject(childProcess.value, 1000);
        error = overflow ? L"SSH 返回数据超出限制" :
                cancelled && *cancelled ? L"远程 SSH 命令已停止" : L"SSH 检查超时";
        return false;
    }
    if (!GetExitCodeProcess(childProcess.value, &exitCode)) {
        error = L"无法获取 SSH 检查结果";
        return false;
    }
    if (exitCode == 0) return true;
    error = L"远程 SSH 命令未完成，退出码 " + std::to_wstring(exitCode);
    return false;
}

class Bridge {
    using Test = BoardSmokeTest;
    SshRemoteSnapshotConfig endpoint_;
    std::shared_ptr<QueuedConnection> serial_;
    Test run_;
    Test::View view_;
    std::string notice_;
    static std::string utf8(const std::wstring& text) { return WideToMultiByte(text,CP_UTF8); }
    static std::wstring wide(const std::string& text) {
        return MultiByteToWide(reinterpret_cast<const uint8_t*>(text.data()),text.size(),CP_UTF8);
    }
    static Json progress(const Test::Progress& p) {
        return {{"state",utf8(Test::StateText(p.state))},{"code",int(p.state)},
                {"detail",utf8(p.detail)},{"elapsed",p.elapsedMs}};
    }
    static Json result(const Test::Result& r) {
        Json list=Json::array();
        for (const auto& child:r.instructions) list.push_back(result(child));
        return {{"name",utf8(r.name)},{"command",utf8(r.command)},{"expected",utf8(r.expected)},
                {"actual",utf8(r.actual)},{"state",utf8(Test::StateText(r.state))},
                {"source",utf8(r.source)},{"instructions",list}};
    }
    void clear() {
        SecureZeroMemory(endpoint_.password.data(),endpoint_.password.size()*sizeof(wchar_t));
        endpoint_={};
    }
    void start(const Json& msg,PowerService& power,bool available) {
        if (run_.Running()) throw std::runtime_error(u8"工位任务正在运行");
        if (endpoint_.host.empty()) throw std::runtime_error(u8"先连接远程 SSH AI 服务器");
        const int phase=msg.at("phase").get<int>();
        const bool full=phase==int(Test::Phase::Count);
        if (!full && (phase<0 || phase>2)) throw std::runtime_error(u8"工序无效");
        run_.Join();
        serial_.reset();
        Test::Input input;
        input.singlePhase=Test::Phase(phase);
        input.repo=msg.value("repo","");
        input.ref=msg.value("ref","");
        if (input.ref.empty()) input.ref="HEAD";
        input.analysisPrompt=wide(msg.value("prompt",""));
        if (input.analysisPrompt.empty()) input.analysisPrompt=Test::DefaultAnalysisPrompt();
        if (phase && !Test::ValidSource(input.repo,input.ref))
            throw std::runtime_error(u8"请填写 HTTPS 仓库地址和有效分支或提交");
        if (full) {
            if (!available || !msg.value("confirmed",false) || !PowerService::ConnectionAvailable())
                throw std::runtime_error(u8"请确认工位目标，解锁本机电源并停止共享和其他任务");
            const auto run=msg.value("run","");
            const auto state=power.State();
            input.channel=msg.value("channel",0);
            input.powerId=msg.value("powerId","");
            input.tftpAddress=msg.value("address","");
            const auto ips=TftpServer::EnumerateLocalIps();
            if (input.tftpAddress.rfind("127.",0)==0 || std::find(ips.begin(),ips.end(),input.tftpAddress)==ips.end())
                throw std::runtime_error(u8"请选择板卡可访问的本机网卡");
            if (run.empty() || input.powerId.empty() || !state.value("connected",false) ||
                state.value("connectionId","")!=input.powerId || state.value("mode","")!="independent" ||
                state.value("readbackStale",false) || input.channel<1 || input.channel>3)
                throw std::runtime_error(u8"工位或电源连接已变化，请重新核对");
            const auto& ch=state.at("channels").at(input.channel-1);
            if (!ch.value("paramsConfirmed",false) || ch.at("output")!=false ||
                ch.at("setVoltage")!=msg.at("voltage") || ch.at("setCurrent")!=msg.at("current"))
                throw std::runtime_error(u8"通道参数已变化、未确认或输出未关闭");
            input.sshHost=endpoint_.host;
            input.sshPort=endpoint_.port;
            input.sshUser=endpoint_.username;
            input.sshPassword=endpoint_.password;
            input.serialLabel=wide(msg.at("serial"));
            input.serialId=1; // One isolated serial adapter per run, keyed by run UUID.
            serial_=std::make_shared<QueuedConnection>(std::make_unique<Wire>(run));
            std::wstring error;
            if (!serial_->Start([](const Bytes&){},[](const std::wstring&,bool){},error))
                throw std::runtime_error(u8"无法启动工位串口");
            input.serial=serial_;
        }
        input.remote=[ssh=endpoint_](const std::wstring& command,DWORD timeout,std::string& output,
                std::wstring& error,const std::atomic_bool& cancel,const Test::Output& progress) {
            return CaptureRemoteSshCommand(ssh,command,8*1024*1024,timeout,output,error,&cancel,progress);
        };
        if (!run_.Start(std::move(input),power)) throw std::runtime_error(u8"未能启动板卡测试");
        notice_.clear();
    }
public:
    ~Bridge() {
        if (serial_) serial_->Transport()->Stop();
        run_.RequestCancel();
        run_.Join();
        clear();
    }
    bool hardware() const { return run_.UsesBoardHardware(); }
    void cancel() { run_.RequestCancel(); }
    void wire(const Json& msg) {
        if (!serial_ || !hardware()) return;
        auto* transport=static_cast<Wire*>(serial_->Transport());
        try { transport->accept(msg); } catch (...) { transport->Stop(); }
        if (!transport->IsConnected()) cancel();
    }
    Json handle(Json& msg,PowerService& power,bool available) {
        const auto op=msg.value("op","");
        try {
            if (op=="bind") {
                clear();
                endpoint_={wide(msg.at("host")),msg.at("port").get<uint16_t>(),wide(msg.at("user")),
                           wide(msg.at("secret")),L"/tmp",{}};
                auto& password=msg["secret"].get_ref<std::string&>();
                SecureZeroMemory(password.data(),password.size());
                notice_.clear();
            } else if (op=="clear") clear();
            else if (op=="start") start(msg,power,available);
            else if (op=="pause") run_.TogglePause();
            else if (op=="cancel") run_.RequestCancel();
        } catch (const std::exception& e) { notice_=e.what(); }
        Json response={{"running",run_.Running()},{"control",int(run_.RunControl())},
            {"bound",!endpoint_.host.empty()},{"notice",notice_}};
        if (op=="bind" || op=="init") {
            response["defaultPrompt"]=utf8(Test::DefaultAnalysisPrompt());
            auto ips=Json::array();
            for (const auto& ip:TftpServer::EnumerateLocalIps()) if (ip.rfind("127.",0)!=0) ips.push_back(ip);
            response["addresses"]=ips;
        }
        if (run_.Snapshot(view_) || op!="poll") {
            Json phases=Json::array(),results=Json::array();
            for (const auto& p:view_.phases) phases.push_back(progress(p));
            for (const auto& r:view_.results) results.push_back(result(r));
            response["view"]={{"stage",utf8(view_.stage)},{"log",utf8(view_.log)},{"terminal",utf8(view_.terminal)},
                {"phases",phases},{"results",results},{"finished",view_.finished},{"elapsed",view_.elapsedMs},
                {"compile",progress(view_.compile)},{"plan",progress(view_.plan)}};
        }
        return {{"board",response}};
    }
};
}

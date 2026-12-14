// One power service per GUI lifetime. Only the existing service decides authorization.
#include "PowerService.h"
#include "PowerCycleBridge.h"
#include "RemotePowerClient.h"
#include "RemotePowerProtocol.h"
#include "NetworkConnect.h"
#include <shellapi.h>
#include "Win32Helpers.h"
#include <iostream>
#include <set>

namespace serialctl::qt {
namespace {
std::wstring wide(const std::string& value) {
    return MultiByteToWide(reinterpret_cast<const uint8_t*>(value.data()), value.size(), CP_UTF8);
}

class PowerHost {
    std::weak_ptr<PowerCycleBridge> cycle_;
    PowerService local_;
    RemotePowerClient remote_;
    std::set<std::string> pending_;
    std::string notice_;
    bool paired_ = false;

    std::string sharedId_;
    std::set<std::string> clients_;

    void unshare() {
        for (const auto& source : clients_) local_.CancelRemotePending(source);
        clients_.clear();
        sharedId_.clear();
    }
    Json serve(const Json& request) {
        const auto& params = request.at("params");
        const auto op = request.at("op").get<std::string>();
        const auto source = params.at("source").get<std::string>();
        if (op == RemotePowerReleaseOp) {
            local_.CancelRemotePending(source);
            clients_.erase(source);
            return {{"released",true}};
        }
        auto data = local_.State();
        if (!PowerService::ConnectionAvailable() || paired_ || sharedId_.empty() ||
            !data.value("connected",false) || sharedId_ != data.value("connectionId",""))
            return {{"error",u8"本机未授权电源共享"}};
        if (op == RemotePowerStateOp) {
            for (const auto* field : {"logPath","csvPath","pairingCode","lastConnectDiagnostic","lastDisconnectActionId"})
                data.erase(field);
#ifdef SERIALCTL_POWER_TESTING
            data["backend"] = "serial";
#endif
            return {{"powerState",data}};
        }
        const auto code = data.value("pairingCode","");
        const bool match = !code.empty() && params.value("pairingCode","") == code;
        if (op == RemotePowerPairOp)
            return {{"paired",match && params.at("connectionId") == sharedId_}};
        if (!match) return {{"error",u8"配对码无效或已过期"}};
        if (op == RemotePowerActionOp) {
            const auto action = local_.Action(params.at("id"));
            if (action.value("command",Json::object()).value("source","") != source)
                return {{"error","Remote power action not found"}};
            return {{"action",action}};
        }
        if (op != RemotePowerSubmitOp || !RemotePowerCommandAllowed(params.at("command")) ||
            params.at("connectionId") != sharedId_) return {{"error",u8"远程请求无效"}};
        Json command = params.at("command");
        for (const auto* field : {"requestId","_connectionId","_connectionMode"}) command.erase(field);
        command["source"] = source;
        clients_.insert(source);
        return {{"action",local_.Submit(command, sharedId_, params.at("mode"))}};
    }

    Json state() {
        auto snapshot = paired_ ? remote_.State() : local_.State();
        if (!snapshot.is_object()) snapshot = Json::object();
        if (!sharedId_.empty() && (paired_ || !local_.ConnectionAvailable() ||
            !snapshot.value("connected",false) || snapshot.value("connectionId","") != sharedId_)) unshare();
        if (sharedId_.empty()) snapshot.erase("pairingCode");
        snapshot.erase("lastConnectDiagnostic");
        return snapshot;
    }

    void detach() {
        remote_.Detach();
        remote_.Join();
        paired_ = false;
        pending_.clear();
    }

    void execute(Json& request) {
        const auto op = request.at("type").get<std::string>();
        if (op == "poll") return;
        if (op == "unshare") { unshare(); return; }
        if (op == "lock") {
            unshare();
            local_.DisableTest();
            detach();
            notice_ = u8"Test 已关闭，通信将断开，请核对设备输出";
            return;
        }
        if (op == "unlock") {
            auto password = wide(request.at("password"));
            const bool ok = local_.AuthorizeTest(password);
            SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
            notice_ = ok ? u8"已授权本次运行" : u8"验证失败，电源功能未开启";
            return;
        }
        if (!PowerService::ConnectionAvailable()) throw std::runtime_error(PowerService::ConnectionUnavailableMessage());
        const auto snapshot = state();
        const bool connected = snapshot.value("connected", false);
        if (op == "share") {
            if (!connected || paired_ || snapshot.at("connectionId") != request.at("target"))
                throw std::runtime_error(u8"请先连接本机电源");
            sharedId_ = snapshot.at("connectionId");
            return;
        }
        if (op == "disconnect") unshare();
        const bool urgent = op == "disconnect" || op == "stop" ||
                            (op == "output" && !request.at("enabled").get<bool>());
        if (!urgent && !pending_.empty()) throw std::runtime_error(u8"正在等待设备反馈");
        if (op == "connect" || op == "pair") {
            if (connected || paired_) throw std::runtime_error(u8"请先断开当前连接");
            if (op == "pair") {
                std::atomic_bool cancel{false};
                auto target = RemotePowerClient::Discover(wide(request.at("host")), cancel);
                target.pairingCode = request.at("code").get<std::string>();
                RemotePowerClient::VerifyPairing(target, target.pairingCode, cancel);
                remote_.Attach(std::move(target));
                paired_ = true;
                notice_ = u8"配对通过，正在读取远程电源状态";
                return;
            }
            request["backend"] = "serial";
#ifdef SERIALCTL_POWER_TESTING
            request["backend"] = "simulation";
#endif
        } else if (op == "disconnect" && paired_) {
            detach();
            notice_ = u8"远程连接已断开，请核对设备输出";
            return;
        } else if (op == "export" && !paired_) {
            std::wstring error;
            if (!local_.ExportLog(request.at("csv"), wide(request.at("path")), error))
                throw std::runtime_error(WideToMultiByte(error, CP_UTF8));
            notice_ = u8"日志已导出";
            return;
        } else {
            static const std::set<std::string> allowed{"disconnect","output","stop","batch","mode","clear","task","interval"};
            if (!allowed.count(op) || !connected) throw std::runtime_error(u8"电源未连接或不支持该操作");
            if (request.at("target") != snapshot.at("connectionId") ||
                (!urgent && request.at("expectedMode") != snapshot.at("mode")))
                throw std::runtime_error(u8"连接或工作模式已变化，请重新操作");
            request.erase("target");
            request.erase("expectedMode");
            if (op == "disconnect") request["preserveOutputs"] = false;
            if (op == "batch") {
                if (request.at("mode") != snapshot.at("mode")) throw std::runtime_error(u8"工作模式已变化");
                for (const auto& channel : snapshot.at("channels"))
                    if (!channel.at("output").is_boolean() || channel.at("output").get<bool>())
                        throw std::runtime_error(u8"请先关闭所有通道输出");
            }
        }
        request["source"] = "local";
        std::shared_ptr<PowerCycleBridge> observer;
        if (op == "task" && request.contains("run")) {
            if (paired_) throw std::runtime_error(u8"远程电源不支持本地关键词联动");
            observer = std::make_shared<PowerCycleBridge>(request.at("run").get<unsigned>());
            request.erase("run");
        }
        auto result = paired_ ? remote_.Submit(request, snapshot.at("mode")) :
                                local_.Submit(request, {}, {}, observer);
        if (observer && !result.contains("error")) cycle_ = observer;
        if (result.contains("error")) throw std::runtime_error(result["error"].get<std::string>());
        pending_.insert(result.at("id").get<std::string>());
        notice_ = u8"已提交，等待设备反馈";
    }

public:
    Json handle(Json request) {
        if (request.value("type","") == "cycleReply") {
            if (const auto active = cycle_.lock()) {
                if (request.contains("audit")) local_.LogKeywordEvent(wide(request.at("audit")));
                else active->receive(request);
            }
            return nullptr;
        }
        if (request.value("type","") == "gateway") {
            Json result;
            try { result = serve(request); }
            catch (...) { result = {{"error",u8"无效电源请求"}}; }
            return {{"reply",request.at("seq")},{"generation",request.at("generation")},{"result",result}};
        }
        try {
            execute(request);
            for (auto it = pending_.begin(); it != pending_.end();) {
                auto action = paired_ ? remote_.Action(*it) : local_.Action(*it);
                const auto status = action.value("state", "");
                if (status == "queued" || status == "running") { ++it; continue; }
                notice_ = action.value("error", status == "completed" ? u8"操作已完成" : u8"操作已取消或未确认");
                it = pending_.erase(it);
            }
        } catch (const std::exception& e) { notice_ = e.what(); }
        const auto active = cycle_.lock();
        return {{"run",active && active->Healthy() ? active->run : 0u},{"state",state()}, {"authorized",PowerService::ConnectionAvailable()},
                {"pending",!pending_.empty()}, {"remote",paired_}, {"notice",notice_}};
    }
};
}
}

int main() {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc == 3 && std::wstring(argv[1]) == serialctl::NetworkResolverArgument)
        return serialctl::RunNetworkResolver(argv[2]);
    LocalFree(argv);
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2,2), &wsa)) return 1;
    {
        serialctl::qt::PowerHost host;
        std::string line;
        while (std::getline(std::cin, line)) {
            auto request = serialctl::Json::parse(line, nullptr, false);
            SecureZeroMemory(line.data(), line.size());
            if (!request.is_object()) break;
            serialctl::qt::writePowerReply(host.handle(std::move(request)));
        }
    }
    WSACleanup();
}

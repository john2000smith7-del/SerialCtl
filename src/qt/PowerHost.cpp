// One power service per GUI lifetime. Only the existing service decides authorization.
#include "PowerService.h"
#include "PowerHostEntry.h"
#include "BoardBridge.h"
#include "PowerCycleBridge.h"
#include "PowerSelfTest.h"
#include "RemotePowerClient.h"
#include "RemotePowerProtocol.h"
#include "NetworkConnect.h"
#include <shellapi.h>
#include "Win32Helpers.h"
#include <iostream>
#include <set>
#include <string_view>

namespace serialctl::qt {
namespace {
std::wstring wide(const std::string& value) {
    return MultiByteToWide(reinterpret_cast<const uint8_t*>(value.data()), value.size(), CP_UTF8);
}

class PowerHost {
    std::weak_ptr<PowerCycleBridge> cycle_;
    PowerService local_;
    board::Bridge board_;
    PowerSelfTest check_{local_};
    RemotePowerClient remote_;
    std::set<std::string> pending_;
    std::string notice_;
    std::string cardAction_;
    Json cardResult_;
    Json discovered_;
    bool paired_ = false;

    std::string sharedId_;
    std::set<std::string> clients_;

    void unshare() {
        for (const auto& source : clients_) local_.CancelRemotePending(source);
        clients_.clear();
        sharedId_.clear();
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
        const bool card = op == "disconnect" && request.contains("cardRequest");
        if (board_.hardware()) {
            if (op=="stop" || (op=="output" && !request.value("enabled",true))) board_.cancel();
            else throw std::runtime_error(u8"板卡测试占用电源，请先停止测试并等待下电确认");
        }
        if (op == "unshare") { unshare(); return; }
        if (check_.running()) {
            if (card) throw std::runtime_error(u8"电源自检中，请先停止自检");
            if (op == "stop" || op == "disconnect" || op == "lock" ||
                (op == "output" && !request.value("enabled",true))) check_.cancel();
            else throw std::runtime_error(u8"电源自检中，请先停止自检");
            if (op == "stop" || op == "output") return;
            // DisableTest clears the action queue. Allow the emergency OFF action
            // to finish first; this waits in the helper, never on the Qt thread.
            check_.finishStop();
        }
        if (op == "lock") {
            unshare();
            local_.DisableTest();
            detach();
            discovered_ = nullptr;
            notice_ = u8"Test 已关闭，通信将断开，请核对设备输出";
            return;
        }
        if (op == "discover") {
            if (!PowerService::ConnectionAvailable()) throw std::runtime_error(PowerService::ConnectionUnavailableMessage());
            const auto host = request.value("host", std::string());
            if (host.empty()) {
                discovered_ = {{"host", ""}, {"ok", false}, {"error", u8"请输入远端电脑 IPv4 地址"}};
                return;
            }
            std::atomic_bool cancel{false};
            try {
                auto target = RemotePowerClient::Discover(wide(host), cancel);
                discovered_ = {
                    {"host", host},
                    {"port", target.port},
                    {"connectionId", target.connectionId},
                    {"ok", true},
                    {"message", std::string(u8"已发现 IT6332A · RS232 · ") + host + ":" + std::to_string(target.port) + u8"，请输入配对码后连接"}
                };
            } catch (const std::exception& e) {
                discovered_ = {{"host", host}, {"ok", false}, {"error", e.what()}};
            }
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
        if (card && (request.at("target") != snapshot.value("connectionId", "") ||
                     request.at("remoteHost") != snapshot.value("remoteHost", "") || request.at("paired") != paired_))
            throw std::runtime_error(u8"电源连接已变化，请重新操作");
        if (op == "selfTest") {
            if (!connected || paired_ || !sharedId_.empty() || !pending_.empty() || !cycle_.expired() ||
                snapshot.at("connectionId") != request.at("target") || snapshot.at("mode") != request.at("expectedMode") ||
                !request.value("confirmed",false)) throw std::runtime_error(u8"请停止共享和其他任务，重新核对本地电源");
            check_.start(snapshot);
            notice_.clear();
            return;
        }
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
            if (card) cardResult_["state"] = "completed";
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
            if (op == "disconnect" && !card) request["preserveOutputs"] = false;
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
        if (card) cardAction_ = result.at("id").get<std::string>();
        notice_ = u8"已提交，等待设备反馈";
    }

public:
    Json handle(Json request) {
        if (request.value("type","")=="boardWire") { board_.wire(request); return nullptr; }
        if (request.value("type","")=="board")
            return board_.handle(request,local_,!paired_ && !check_.running() && sharedId_.empty() &&
                                 pending_.empty() && cycle_.expired());
        if (request.value("type","") == "cycleReply") {
            if (const auto active = cycle_.lock()) {
                if (request.contains("audit")) local_.LogKeywordEvent(wide(request.at("audit")));
                else active->receive(request);
            }
            return nullptr;
        }
        if (request.value("type","") == "aiOutput") {
            Json result;
            try {
                if (!PowerService::ConnectionAvailable()) throw std::runtime_error(PowerService::ConnectionUnavailableMessage());
                if (board_.hardware()) throw std::runtime_error(u8"板卡测试占用电源，请先停止测试并等待下电确认");
                if (check_.running()) throw std::runtime_error(u8"电源自检中，请先停止自检");
                const auto snapshot = state();
                if (!snapshot.value("connected", false)) throw std::runtime_error(u8"电源未连接");
                if (request.value("target", "") != snapshot.value("connectionId", ""))
                    throw std::runtime_error(u8"电源连接已变化，请先重新查询电源状态");
                const bool enabled = request.at("enabled").get<bool>();
                if (enabled && request.value("expectedMode", "") != snapshot.value("mode", ""))
                    throw std::runtime_error(u8"电源工作模式已变化，请先重新查询电源状态");
                if (enabled && !pending_.empty())
                    throw std::runtime_error(u8"正在等待上一条电源操作反馈");
                if (!request.contains("channels") || !request["channels"].is_array() || request["channels"].empty())
                    throw std::runtime_error(u8"电源页面当前未勾选电源通道");
                Json cmd{
                    {"type", "output"},
                    {"enabled", enabled},
                    {"channels", request["channels"]},
                    {"source", request.value("source", std::string("ai:desktop"))}
                };
                result = paired_ ? remote_.Submit(cmd, snapshot.at("mode")) : local_.Submit(cmd);
                if (!result.contains("error") && result.contains("id") && result["id"].is_string()) {
                    pending_.insert(result["id"].get<std::string>());
                    notice_ = u8"已提交，等待设备反馈";
                }
            } catch (const std::exception& e) {
                result = {{"error", e.what()}};
            }
            return {{"aiReply", request.value("seq", 0)}, {"result", result}};
        }
        if (request.value("type","") == "aiAction") {
            Json result;
            try {
                const auto id = request.at("id").get<std::string>();
                if (id.empty()) throw std::runtime_error(u8"缺少电源动作编号 id");
                result = (id.rfind("remote-power-", 0) == 0 || paired_) ? remote_.Action(id) : local_.Action(id);
            } catch (const std::exception& e) {
                result = {{"error", e.what()}};
            }
            return {{"aiReply", request.value("seq", 0)}, {"result", result}};
        }
        if (request.value("type","") == "gateway") {
            Json result;
            try {
                if (paired_ || check_.running()) throw std::runtime_error("Power unavailable");
                result = servePower(local_,sharedId_,clients_,request.at("op"),request.at("params"));
            }
            catch (...) { result = {{"error",u8"无效电源请求"}}; }
            return {{"reply",request.at("seq")},{"generation",request.at("generation")},{"result",result}};
        }
        const bool card = request.value("type", "") == "disconnect" && request.contains("cardRequest");
        if (card) {
            cardAction_.clear();
            cardResult_ = {{"request", request.at("cardRequest")}, {"state", "pending"}};
        }
        try {
            execute(request);
            for (auto it = pending_.begin(); it != pending_.end();) {
                auto action = paired_ ? remote_.Action(*it) : local_.Action(*it);
                const auto status = action.value("state", "");
                if (status == "queued" || status == "running") { ++it; continue; }
                notice_ = action.value("error", status == "completed" ? u8"操作已完成" : u8"操作已取消或未确认");
                if (*it == cardAction_) {
                    cardResult_["state"] = status == "completed" ? "completed" : "failed";
                    cardAction_.clear();
                }
                it = pending_.erase(it);
            }
        } catch (const std::exception& e) {
            notice_ = e.what();
            if (card) cardResult_["state"] = "failed";
        }
        const auto active = cycle_.lock();
        return {{"run",active && active->Healthy() ? active->run : 0u},{"state",state()}, {"selfTest",check_.status()}, {"authorized",PowerService::ConnectionAvailable()},
                {"pending",!pending_.empty()}, {"remote",paired_}, {"notice",notice_}, {"cardResult",cardResult_}, {"discovered",discovered_}};
    }
};
}
}

#include "AuditHost.h"
#include "OperationAuditLogger.h"
#include <atomic>
#include <cstdlib>
#include <exception>

namespace {
std::atomic<bool> g_powerWorkerCrashHandling{false};
LONG WINAPI PowerWorkerUnhandledExceptionFilter(EXCEPTION_POINTERS*) {
    if (!g_powerWorkerCrashHandling.exchange(true)) {
        serialctl::PowerService::MarkEmergencyRecoveryNeededAll();
        serialctl::SessionLogger::EmergencyFlushAll();
        serialctl::OperationAuditLogger::EmergencyFlushAll();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
[[noreturn]] void PowerWorkerTerminateHandler() {
    if (!g_powerWorkerCrashHandling.exchange(true)) {
        serialctl::PowerService::MarkEmergencyRecoveryNeededAll();
        serialctl::SessionLogger::EmergencyFlushAll();
        serialctl::OperationAuditLogger::EmergencyFlushAll();
    }
    std::abort();
}
} // namespace

int serialctl::qt::ResolveWorkerHost(const wchar_t* host) { return serialctl::RunNetworkResolver(host); }

int serialctl::qt::RunPowerWorker() {
    SetUnhandledExceptionFilter(&PowerWorkerUnhandledExceptionFilter);
    std::set_terminate(&PowerWorkerTerminateHandler);
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2,2), &wsa)) return 1;
    {
        serialctl::qt::AuditHost audit;
        serialctl::qt::PowerHost host;
        std::string line;
        while (std::getline(std::cin, line)) {
            auto request = serialctl::Json::parse(line, nullptr, false);
            SecureZeroMemory(line.data(), line.size());
            if (!request.is_object()) break;
            if (request.contains("clearAudit")) {
                serialctl::qt::writePowerReply({{"auditCleared",audit.clear()}});
                continue;
            }
            serialctl::qt::writePowerReply(host.handle(std::move(request)));
        }
    }
    WSACleanup();
    return 0;
}

#ifndef SERIALCTL_QT_EMBEDDED_POWER_HOST
int main() {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc == 3 && std::wstring_view(argv[1]) == serialctl::NetworkResolverArgument) {
        const int result = serialctl::qt::ResolveWorkerHost(argv[2]);
        LocalFree(argv);
        return result;
    }
    if (argv) LocalFree(argv);
    return serialctl::qt::RunPowerWorker();
}
#endif

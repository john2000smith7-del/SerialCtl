#pragma once
#include "PowerService.h"
#include "RemotePowerProtocol.h"
#include <set>

namespace serialctl::qt {
inline Json servePower(PowerService& local_, const std::string& sharedId_, std::set<std::string>& clients_,
                       const std::string& op, const Json& params) {
    const auto source = params.at("source").get<std::string>();
    if (op == RemotePowerReleaseOp) {
        local_.CancelRemotePending(source);
        clients_.erase(source);
        return {{"released",true}};
    }
    auto data = local_.State();
    if (!PowerService::ConnectionAvailable() || sharedId_.empty() ||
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

}

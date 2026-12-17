#pragma once
#include "McpHttpServer.h"
#include "McpDispatcher.h"
#include "AuditHost.h"
#include "SerialPorts.h"
#include "Win32Helpers.h"
#include <iostream>

namespace serialctl::qt {
// Limit both discovery and execution to the operations backed by the Qt snapshot.
inline bool snapshotTool(const std::string& name) {
    return name=="app.health" || name=="app.status" || name=="app.service_status" ||
           name=="session.list" || name=="session.ports";
}

inline int runMcp(unsigned short port, const std::string& address) {
    using namespace mcp;
    in_addr ip{};
    if (inet_pton(AF_INET,address.c_str(),&ip)!=1) return 2;
    const auto host=ntohl(ip.s_addr);
    const bool local=address=="127.0.0.1";
    if (!host || host==0xffffffffu || host>=0xe0000000u || (!local && (host>>24)==127)) return 2;
    std::string token;
    for (int c;(c=std::cin.get())!='\n';) {
        if (c==EOF || token.size()==128 || !((c>='a' && c<='z') || (c>='A' && c<='Z') ||
            (c>='0' && c<='9') || c=='.' || c=='_' || c=='~' || c=='-')) return 2;
        token.push_back(static_cast<char>(c));
    }
    if ((!local && token.size()<16) || (local && !token.empty())) return 2;
    AuditHost audit;
    std::mutex mutex;
    Json sessions = Json::array();
    McpDispatcher dispatcher;
    dispatcher.SetGuiStatusChecker([]{ return true; });
    dispatcher.SetGuiExecutor([&](const std::string& method,const Json&) -> Json {
        if (method=="session.list") {
            std::lock_guard<std::mutex> lock(mutex);
            return {{"ok",true},{"sessions",sessions}};
        }
        if (method=="session.ports") {
            Json ports = Json::array();
            for (const auto& p : EnumerateSerialPorts())
                ports.push_back({{"port",WideToMultiByte(p.port,CP_UTF8)},
                                 {"friendlyName",WideToMultiByte(p.friendlyName,CP_UTF8)}});
            return {{"ok",true},{"ports",ports}};
        }
        return {{"error","Unsupported Qt operation"}};
    });
    McpHttpServer server;
    server.SetAuthToken(token);
    if (!token.empty()) SecureZeroMemory(token.data(),token.size());
    dispatcher.SetServiceStatusProvider([&server] {
        return Json{{"serviceRunning",server.IsRunning()},{"autoStart",false},
                    {"bindIp",server.BindIp()},{"port",server.Port()},{"readOnly",true}};
    });
    std::wstring error;
    auto request = [&](const std::string& ip,const std::string& body) -> std::string {
        const auto req = Json::parse(body,nullptr,false);
        if (!req.is_object()) return McpProtocol::MakeErrorResponse(nullptr,ErrInvalidRequest,"Invalid request").dump();
        const auto id = req.value("id",Json(nullptr));
        const auto method = req.find("method");
        if (method!=req.end() && *method=="tools/list") {
            auto response = McpProtocol::HandleToolsList(id);
            auto& tools = response["result"]["tools"];
            for (auto it=tools.begin(); it!=tools.end(); ) {
                if (snapshotTool(it->value("name",""))) ++it;
                else it = tools.erase(it);
            }
            return response.dump();
        }
        if (method!=req.end() && *method=="tools/call") {
            const auto params = req.find("params");
            if (params==req.end() || !params->is_object() || !params->contains("name") ||
                !params->at("name").is_string() || !snapshotTool(params->at("name").get<std::string>()))
                return McpProtocol::MakeErrorResponse(id,ErrPermissionDenied,"Qt read-only listener").dump();
            if (params->contains("arguments") && (!params->at("arguments").is_object() || !params->at("arguments").empty()))
                return McpProtocol::MakeErrorResponse(id,ErrInvalidParams,"No arguments accepted").dump();
        } else if (method==req.end() || (*method!="initialize" && *method!="ping" && *method!="notifications/initialized")) {
            return McpProtocol::MakeErrorResponse(id,ErrMethodNotFound,"Unsupported Qt MCP method").dump();
        }
        return dispatcher.Dispatch(ip,body);
    };
    if (!server.Start(address,port,request,[&] {
            return dispatcher.CallTool("127.0.0.1","app.health",Json::object()).dump();
        },error,true)) return 3;
    std::cout << Json{{"port",server.Port()}}.dump() << std::endl;
    std::string line;
    while (std::getline(std::cin,line)) {
        auto data = Json::parse(line,nullptr,false);
        if (data.is_object() && data.contains("clearAudit")) {
            std::cout << Json{{"auditCleared",audit.clear()}}.dump() << std::endl;
        } else if (data.is_array()) {
            std::lock_guard<std::mutex> lock(mutex);
            sessions = std::move(data);
        } else break;
    }
    server.Stop();
    return 0;
}
}

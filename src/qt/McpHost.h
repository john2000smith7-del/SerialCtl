#pragma once
#include "McpHttpServer.h"
#include "McpDispatcher.h"
#include "McpToolPolicy.h"
#include "AuditHost.h"
#include "SerialPorts.h"
#include "Win32Helpers.h"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <mutex>

namespace serialctl::qt {

inline int runMcp(unsigned short port, const std::string& address, bool readOnly = false) {
    using namespace mcp;
    in_addr ip{};
    if (inet_pton(AF_INET, address.c_str(), &ip) != 1) return 2;
    const auto host = ntohl(ip.s_addr);
    const bool local = address == "127.0.0.1";
    if (!host || host == 0xffffffffu || host >= 0xe0000000u || (!local && (host >> 24) == 127)) return 2;
    std::string token;
    for (int c; (c = std::cin.get()) != '\n';) {
        if (c == EOF || token.size() == 128 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '~' || c == '-')) return 2;
        token.push_back(static_cast<char>(c));
    }
    if ((!local && token.size() < 16) || (local && !token.empty())) return 2;

    AuditHost audit;
    std::mutex sessionMutex;
    Json sessions = Json::array();

    std::mutex stdoutMutex;
    std::mutex rpcMutex;
    std::condition_variable rpcWake;
    std::uint64_t nextRpcId = 0;
    std::map<std::uint64_t, Json> pendingRpc;
    bool closing = false;

    auto sendStdout = [&](const Json& msg) {
        std::lock_guard<std::mutex> lock(stdoutMutex);
        std::cout << msg.dump() << std::endl;
    };

    auto callGui = [&](const std::string& method, const Json& args) -> Json {
        std::unique_lock<std::mutex> lock(rpcMutex);
        if (closing) return {{"error", "MCP server stopping"}};
        const std::uint64_t seq = ++nextRpcId;
        pendingRpc[seq] = nullptr;
        lock.unlock();

        sendStdout({{"rpc", seq}, {"method", method}, {"args", args.is_object() ? args : Json::object()}});

        lock.lock();
        const int waitSeconds = (method == "cmd.exec" || method == "ps.exec") ? 125 : 15;
        rpcWake.wait_for(lock, std::chrono::seconds(waitSeconds), [&] {
            return closing || !pendingRpc[seq].is_null();
        });
        Json result = std::move(pendingRpc[seq]);
        pendingRpc.erase(seq);
        if (result.is_null()) return {{"error", "GUI RPC timeout"}};
        return result;
    };

    McpDispatcher dispatcher;
    dispatcher.SetGuiStatusChecker([] { return true; });
    dispatcher.SetPowerContextProvider([&](bool& testUnlocked, Json& selectedChannels) {
        const auto res = callGui("internal.power_context", Json::object());
        if (res.is_object()) {
            testUnlocked = res.value("testUnlocked", false);
            if (res.contains("selectedChannels") && res["selectedChannels"].is_array())
                selectedChannels = res["selectedChannels"];
        }
    });
    dispatcher.SetGuiExecutor([&](const std::string& method, const Json& args) -> Json {
        if (method == "session.ports") {
            Json ports = Json::array();
            for (const auto& p : EnumerateSerialPorts())
                ports.push_back({{"port", WideToMultiByte(p.port, CP_UTF8)},
                                 {"friendlyName", WideToMultiByte(p.friendlyName, CP_UTF8)}});
            return {{"ok", true}, {"ports", ports}};
        }
        const auto res = callGui(method, args);
        if (method == "session.list" && res.contains("error")) {
            std::lock_guard<std::mutex> lock(sessionMutex);
            return {{"ok", true}, {"sessions", sessions}};
        }
        return res;
    });

    McpHttpServer server;
    server.SetAuthToken(token);
    if (!token.empty()) SecureZeroMemory(token.data(), token.size());
    dispatcher.SetServiceStatusProvider([&server, readOnly] {
        return Json{{"serviceRunning", server.IsRunning()}, {"autoStart", true},
                    {"bindIp", server.BindIp()}, {"port", server.Port()}, {"readOnly", readOnly}};
    });

    std::wstring error;
    auto request = [&](const std::string& clientIp, const std::string& body) -> std::string {
        const auto req = Json::parse(body, nullptr, false);
        if (!req.is_object()) return McpProtocol::MakeErrorResponse(nullptr, ErrInvalidRequest, "Invalid request").dump();
        const auto id = req.value("id", Json(nullptr));
        const auto method = req.find("method");
        if (method != req.end() && *method == "tools/list") {
            auto response = McpProtocol::HandleToolsList(id);
            auto& tools = response["result"]["tools"];
            for (auto it = tools.begin(); it != tools.end();) {
                if (mcpAllowedTool(it->value("name", ""), readOnly)) ++it;
                else it = tools.erase(it);
            }
            return response.dump();
        }
        if (method != req.end() && *method == "tools/call") {
            const auto params = req.find("params");
            if (params == req.end() || !params->is_object() || !params->contains("name") ||
                !params->at("name").is_string() || !mcpAllowedTool(params->at("name").get<std::string>(), readOnly)) {
                return McpProtocol::MakeErrorResponse(
                    id, ErrPermissionDenied,
                    readOnly ? "MCP listener is in read-only mode" : "Unsupported or restricted MCP tool").dump();
            }
            if (params->contains("arguments") && !params->at("arguments").is_object())
                return McpProtocol::MakeErrorResponse(id, ErrInvalidParams, "Arguments must be a JSON object").dump();
        } else if (method == req.end() || (*method != "initialize" && *method != "ping" && *method != "notifications/initialized")) {
            return McpProtocol::MakeErrorResponse(id, ErrMethodNotFound, "Unsupported Qt MCP method").dump();
        }
        return dispatcher.Dispatch(clientIp, body);
    };

    if (!server.Start(address, port, request, [&] {
            return dispatcher.CallTool("127.0.0.1", "app.health", Json::object()).dump();
        }, error, true)) return 3;

    sendStdout({{"port", server.Port()}});

    std::string line;
    while (std::getline(std::cin, line)) {
        auto data = Json::parse(line, nullptr, false);
        if (data.is_object() && data.contains("rpcReply")) {
            const auto seq = data.value("rpcReply", std::uint64_t(0));
            std::lock_guard<std::mutex> lock(rpcMutex);
            auto it = pendingRpc.find(seq);
            if (it != pendingRpc.end()) {
                it->second = data.value("result", Json::object());
                rpcWake.notify_all();
            }
        } else if (data.is_object() && data.contains("clearAudit")) {
            sendStdout({{"auditCleared", audit.clear()}});
        } else if (data.is_array()) {
            std::lock_guard<std::mutex> lock(sessionMutex);
            sessions = std::move(data);
        } else break;
    }

    {
        std::lock_guard<std::mutex> lock(rpcMutex);
        closing = true;
    }
    rpcWake.notify_all();
    server.Stop();
    return 0;
}

} // namespace serialctl::qt

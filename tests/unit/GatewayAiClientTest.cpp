#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "CodexClient.h"
#include "CodexSession.h"
#include "GatewayAiClient.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using serialctl::ai::AiConnectionMode;
using serialctl::ai::CodexSession;
using serialctl::ai::ForgetSavedGatewayApiKey;
using serialctl::ai::Json;
using serialctl::ai::LoadServerSettings;
using serialctl::ai::Operation;
using serialctl::ai::SaveServerSettings;
using serialctl::ai::ServerSettings;

void Require(bool cond, const char *msg) {
    if (!cond)
        throw std::runtime_error(msg);
}

struct MockHttpRequest {
    std::string method;
    std::string path;
    std::string authorization;
    std::string body;
};

struct MockHttpResponse {
    int statusCode = 200;
    std::string statusText = "OK";
    std::string contentType = "application/json";
    std::vector<std::string> chunks;
    HANDLE holdAfterFirstChunkEvent = nullptr;
};

class LoopbackHttpServer {
public:
    using Handler = std::function<MockHttpResponse(const MockHttpRequest &)>;

    explicit LoopbackHttpServer(Handler handler) : handler_(std::move(handler)) {
        WSADATA wsa{};
        Require(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "WSAStartup failed");
        wsaStarted_ = true;

        listenSock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        Require(listenSock_ != INVALID_SOCKET, "Failed to create listen socket");

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        Require(bind(listenSock_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0, "bind failed");
        int len = sizeof(addr);
        Require(getsockname(listenSock_, reinterpret_cast<sockaddr *>(&addr), &len) == 0, "getsockname failed");
        port_ = ntohs(addr.sin_port);
        Require(listen(listenSock_, SOMAXCONN) == 0, "listen failed");

        thread_ = std::thread([this] { ServeLoop(); });
    }

    ~LoopbackHttpServer() {
        Stop();
        if (wsaStarted_)
            WSACleanup();
    }

    uint16_t Port() const { return port_; }

    std::wstring BaseUrlW() const {
        return L"http://127.0.0.1:" + std::to_wstring(port_) + L"/v1";
    }

    void Stop() {
        stopping_.store(true);
        if (listenSock_ != INVALID_SOCKET) {
            closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
        {
            std::lock_guard<std::mutex> lock(clientSockMutex_);
            for (SOCKET s : activeSockets_)
                closesocket(s);
            activeSockets_.clear();
        }
        if (thread_.joinable())
            thread_.join();
    }

private:
    void ServeLoop() {
        while (!stopping_.load()) {
            sockaddr_in clientAddr{};
            int clientLen = sizeof(clientAddr);
            SOCKET client = accept(listenSock_, reinterpret_cast<sockaddr *>(&clientAddr), &clientLen);
            if (client == INVALID_SOCKET)
                break;
            {
                std::lock_guard<std::mutex> lock(clientSockMutex_);
                activeSockets_.push_back(client);
            }
            std::thread(&LoopbackHttpServer::HandleClient, this, client).detach();
        }
    }

    void HandleClient(SOCKET client) {
        auto closeClient = [&]() {
            {
                std::lock_guard<std::mutex> lock(clientSockMutex_);
                activeSockets_.erase(
                    std::remove(activeSockets_.begin(), activeSockets_.end(), client),
                    activeSockets_.end());
            }
            closesocket(client);
        };

        std::string raw;
        char buf[4096];
        size_t headerEnd = std::string::npos;
        while ((headerEnd = raw.find("\r\n\r\n")) == std::string::npos) {
            int n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0) {
                closeClient();
                return;
            }
            raw.append(buf, n);
        }

        const std::string headerPart = raw.substr(0, headerEnd);
        std::string body = raw.substr(headerEnd + 4);

        size_t contentLength = 0;
        std::string auth;
        const size_t firstLineEnd = headerPart.find("\r\n");
        const std::string requestLine = headerPart.substr(0, firstLineEnd);
        size_t sp1 = requestLine.find(' ');
        size_t sp2 = sp1 == std::string::npos ? std::string::npos : requestLine.find(' ', sp1 + 1);
        MockHttpRequest req;
        if (sp1 != std::string::npos && sp2 != std::string::npos) {
            req.method = requestLine.substr(0, sp1);
            req.path = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
        }

        size_t pos = firstLineEnd == std::string::npos ? headerPart.size() : firstLineEnd + 2;
        while (pos < headerPart.size()) {
            size_t next = headerPart.find("\r\n", pos);
            std::string line = next == std::string::npos ? headerPart.substr(pos) : headerPart.substr(pos, next - pos);
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string name = line.substr(0, colon);
                for (auto &ch : name)
                    ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
                std::string val = line.substr(colon + 1);
                while (!val.empty() && (val.front() == ' ' || val.front() == '\t'))
                    val.erase(val.begin());
                if (name == "content-length") {
                    try {
                        contentLength = std::stoull(val);
                    } catch (...) {
                    }
                } else if (name == "authorization") {
                    auth = val;
                }
            }
            if (next == std::string::npos)
                break;
            pos = next + 2;
        }
        req.authorization = std::move(auth);

        while (body.size() < contentLength) {
            int n = recv(client, buf, sizeof(buf), 0);
            if (n <= 0)
                break;
            body.append(buf, n);
        }
        if (body.size() > contentLength)
            body.resize(contentLength);
        req.body = std::move(body);

        const MockHttpResponse resp = handler_(req);

        std::string header = "HTTP/1.1 " + std::to_string(resp.statusCode) + " " + resp.statusText + "\r\n";
        header += "Content-Type: " + resp.contentType + "\r\n";
        header += "Connection: close\r\n";
        if (!resp.holdAfterFirstChunkEvent && resp.chunks.size() <= 1) {
            const size_t totalLen = resp.chunks.empty() ? 0 : resp.chunks[0].size();
            header += "Content-Length: " + std::to_string(totalLen) + "\r\n";
        }
        header += "\r\n";
        send(client, header.data(), static_cast<int>(header.size()), 0);

        for (size_t i = 0; i < resp.chunks.size(); ++i) {
            const auto &chunk = resp.chunks[i];
            if (!chunk.empty())
                send(client, chunk.data(), static_cast<int>(chunk.size()), 0);
            if (i == 0 && resp.holdAfterFirstChunkEvent) {
                while (!stopping_.load()) {
                    const DWORD waitRes = WaitForSingleObject(resp.holdAfterFirstChunkEvent, 50);
                    if (waitRes == WAIT_OBJECT_0)
                        break;
                    // Also check if client closed socket via non-blocking peek.
                    char peekBuf = 0;
                    u_long nonBlocking = 1;
                    ioctlsocket(client, FIONBIO, &nonBlocking);
                    const int p = recv(client, &peekBuf, 1, MSG_PEEK);
                    if (p == 0 || (p == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK))
                        break;
                }
                break;
            }
        }
        closeClient();
    }

    Handler handler_;
    bool wsaStarted_ = false;
    SOCKET listenSock_ = INVALID_SOCKET;
    uint16_t port_ = 0;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
    std::mutex clientSockMutex_;
    std::vector<SOCKET> activeSockets_;
};

class EventCollector {
public:
    void Push(Json e) {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.push_back(std::move(e));
        cv_.notify_all();
    }

    Json WaitFor(const std::function<bool(const Json &)> &pred, int timeoutMs = 8000) {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            for (; cursor_ < events_.size(); ++cursor_) {
                if (pred(events_[cursor_])) {
                    Json found = events_[cursor_];
                    ++cursor_;
                    return found;
                }
            }
            if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                std::string dump = "Timed out waiting for Gateway event. Seen events(" +
                    std::to_string(events_.size()) + ", cursor=" + std::to_string(cursor_) + "):";
                for (size_t i = 0; i < events_.size(); ++i)
                    dump += "\n  [" + std::to_string(i) + "] " + events_[i].dump();
                throw std::runtime_error(dump);
            }
        }
    }

    void Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        events_.clear();
        cursor_ = 0;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Json> events_;
    size_t cursor_ = 0;
};

ServerSettings MakeGatewaySettings(const LoopbackHttpServer &srv, const std::wstring &model = L"gpt-6.2-sol") {
    ServerSettings s;
    s.connectionMode = AiConnectionMode::Gateway;
    s.localMode = false;
    s.gatewayBaseUrl = srv.BaseUrlW();
    s.gatewayModel = model;
    s.gatewayApiKey = L"sk-test-gateway-key";
    s.rememberGatewayKey = false;
    return s;
}

void TestCredentialRoundTrip() {
    const ServerSettings backup = LoadServerSettings();
    ServerSettings s;
    s.connectionMode = AiConnectionMode::Gateway;
    s.gatewayBaseUrl = L"https://serialctl-unit-test-" + std::to_wstring(GetCurrentProcessId()) + L".invalid/v1/";
    s.gatewayModel = L"gpt-6.2-sol";
    s.gatewayApiKey = L"sk-secret-unit-key";
    s.rememberGatewayKey = true;

    std::wstring err;
    Require(SaveServerSettings(s, err), "SaveServerSettings failed in unit test");
    ServerSettings loaded = LoadServerSettings();
    Require(loaded.connectionMode == AiConnectionMode::Gateway &&
                loaded.gatewayBaseUrl == L"https://serialctl-unit-test-" + std::to_wstring(GetCurrentProcessId()) + L".invalid/v1" &&
                loaded.gatewayApiKey == L"sk-secret-unit-key" &&
                loaded.rememberGatewayKey,
            "Gateway Credential Manager round-trip failed");
    Require(ForgetSavedGatewayApiKey(s, err), "ForgetSavedGatewayApiKey failed");
    SaveServerSettings(backup, err);
}

void TestResponsesSseAndModels() {
    std::mutex reqMutex;
    std::vector<MockHttpRequest> requests;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        {
            std::lock_guard<std::mutex> lock(reqMutex);
            requests.push_back(req);
        }
        if (req.method == "GET" && req.path == "/v1/models") {
            Require(req.authorization == "Bearer sk-test-gateway-key", "Missing Bearer auth on /models");
            return {200, "OK", "application/json",
                    {Json{{"object", "list"},
                          {"data", Json::array({{{"id", "gpt-6.2-sol"}}, {{"id", "gpt-5.4"}}})}}.dump()}};
        }
        if (req.method == "POST" && req.path == "/v1/responses") {
            const Json body = Json::parse(req.body);
            Require(body.value("model", "") == "gpt-6.2-sol" && body.value("stream", false) &&
                        !body.value("store", true) && body.contains("tools") && !body["tools"].empty(),
                    "/responses payload missing expected fields or tools");
            const std::string sse =
                "event: response.reasoning_summary_text.delta\n"
                "data: {\"type\":\"response.reasoning_summary_text.delta\",\"delta\":\"Thinking...\"}\n\n"
                "event: response.output_text.delta\n"
                "data: {\"type\":\"response.output_text.delta\",\"delta\":\"Hello \"}\n\n"
                "event: response.output_text.delta\n"
                u8"data: {\"type\":\"response.output_text.delta\",\"delta\":\"Gateway! 中文 □ → ✓ ⚠️ A B 🚀 \\uD83D\\uDE80 �\"}\n\n"
                "event: response.completed\n"
                "data: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_1\",\"status\":\"completed\"}}\n\n";
            const auto split = sse.find(u8"🚀");
            return {200, "OK", "text/event-stream", {sse.substr(0, split + 1), sse.substr(split + 1, 1),
                                                       sse.substr(split + 2, 1), sse.substr(split + 3)}};
        }
        return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"Not found\"}}"}};
    });

    CodexSession session;
    EventCollector collector;
    Require(session.Connect(
                MakeGatewaySettings(srv),
                [&](Json e) { collector.Push(std::move(e)); },
                [](const serialctl::HostKeyChallenge &) { return false; }),
            "Gateway Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });

    Require(session.Request(Operation::Defaults, 1, Json::object()), "Defaults request failed");
    const auto cfg = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 1; });
    Require(cfg["result"]["models"].size() == 2 && cfg["result"]["models"][0]["id"] == "gpt-6.2-sol",
            "Defaults response missing /models list");

    Require(session.Request(Operation::NewConversation, 2, {{"cwd", "D:\\ws"}}), "NewConversation failed");
    const auto started = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 2; });
    const std::string cid = started["result"]["conversationId"].get<std::string>();
    serialctl::ai::GatewayAiClient another;
    Require(!cid.empty() && another.NewConversation("", "") != cid &&
            another.RestoreConversation("gw-conv-1", "") == "gw-conv-1", "New IDs must not collide; legacy IDs must restore unchanged");

    Require(session.Request(Operation::StartTask, 3, {{"conversationId", cid}, {"text", "Say hi"}}),
            "StartTask failed");
    collector.WaitFor([&](const Json &e) {
        return e.value("event", "") == "gatewayPromptAccepted" && e.value("conversationId", "") == cid;
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "thinkingDelta" && e.value("text", "") == "Thinking...";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textDelta" && e.value("text", "") == "Hello ";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("final", false) &&
               e.value("text", "") == u8"Hello Gateway! 中文 □ → ✓ ⚠️ A B 🚀 🚀 �";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed";
    });
    session.Shutdown();
}

void TestChatCompletionsFallbackAndTools() {
    int chatTurn = 0;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models") {
            return {200, "OK", "application/json",
                    {Json{{"data", Json::array({{{"id", "custom-chat-model"}}})}}.dump()}};
        }
        if (req.method == "POST" && req.path == "/v1/responses") {
            return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"responses unsupported\"}}"}};
        }
        if (req.method == "POST" && req.path == "/v1/chat/completions") {
            const Json body = Json::parse(req.body);
            ++chatTurn;
            if (chatTurn == 1) {
                Require(body.contains("tools") && !body["tools"].empty(),
                        "/chat/completions request missing tool schemas");
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"content\":\"Checking serial...\",\"tool_calls\":[{\"index\":0,\"id\":\"call_ser_1\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_read\",\"arguments\":\"{\\\"sessionId\\\":\\\"s1\\\"\"}}]}}]}\n\n"
                    "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\",\\\"lines\\\":20}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
                    "data: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (chatTurn == 2) {
                bool sawToolMsg = false;
                for (const auto &msg : body["messages"]) {
                    if (msg.value("role", "") == "tool" && msg.value("tool_call_id", "") == "call_ser_1" &&
                        msg.value("content", "").find("UART_BOOT_OK") != std::string::npos) {
                        sawToolMsg = true;
                    }
                }
                Require(sawToolMsg, "Second /chat/completions round did not include tool output");
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"content\":\"Boot succeeded.\"},\"finish_reason\":\"stop\"}]}\n\n"
                    "data: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
        }
        return {500, "Internal Error", "application/json", {"{}"}};
    });

    CodexSession session;
    EventCollector collector;
    Require(session.Connect(
                MakeGatewaySettings(srv, L"custom-chat-model"),
                [&](Json e) { collector.Push(std::move(e)); },
                [](const serialctl::HostKeyChallenge &) { return false; }),
            "Fallback Gateway Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });

    Require(session.Request(Operation::NewConversation, 10, Json::object()), "NewConversation failed");
    const auto started = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 10; });
    const std::string cid = started["result"]["conversationId"].get<std::string>();

    Require(session.Request(Operation::StartTask, 11, {{"conversationId", cid}, {"text", "Check boot log"}}),
            "StartTask failed");
    const auto midCommentary = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("text", "") == "Checking serial...";
    });
    Require(midCommentary.value("commentary", false) && !midCommentary.value("final", true),
            "Gateway text accompanying tool_calls must emit commentary=true and final=false");
    const auto toolReq = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "serialToolRequest" && e.value("tool", "") == "serialctl_read";
    });
    Require(toolReq["arguments"]["sessionId"] == "s1" && toolReq["arguments"]["lines"] == 20,
            "Tool request arguments mismatch in /chat/completions");
    Require(session.ReplyTool(toolReq["requestId"], {{"ok", true}, {"text", "UART_BOOT_OK"}}, true),
            "ReplyTool failed");

    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("final", false) &&
               !e.value("commentary", true) && e.value("text", "") == "Boot succeeded.";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed";
    });
    session.Shutdown();
}

void TestResponsesToolLoopAnd401() {
    int respRound = 0;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models") {
            if (req.authorization == "Bearer sk-bad")
                return {401, "Unauthorized", "application/json", {"{\"error\":{\"message\":\"Invalid API key provided\"}}"}};
            return {200, "OK", "application/json", {"{\"data\":[{\"id\":\"gpt-6.2-sol\"}]}"}};
        }
        if (req.method == "POST" && req.path == "/v1/responses") {
            const Json body = Json::parse(req.body);
            ++respRound;
            if (respRound == 1) {
                const std::string sse =
                    "event: response.output_item.done\n"
                    "data: {\"type\":\"response.output_item.done\",\"item\":{\"type\":\"function_call\",\"call_id\":\"fc_1\",\"name\":\"mcp_workspace_read_file\",\"arguments\":\"{\\\"path\\\":\\\"README.md\\\"}\"}}\n\n"
                    "event: response.completed\n"
                    "data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (respRound == 2) {
                bool sawFunctionCallOutput = false;
                for (const auto &item : body["input"]) {
                    if (item.value("type", "") == "function_call_output" && item.value("call_id", "") == "fc_1" &&
                        item.value("output", "").find("PERMISSION_DENIED") != std::string::npos) {
                        sawFunctionCallOutput = true;
                    }
                }
                Require(sawFunctionCallOutput, "Second /responses round missing function_call_output");
                const std::string sse =
                    "event: response.output_text.delta\n"
                    "data: {\"type\":\"response.output_text.delta\",\"delta\":\"Read blocked properly.\"}\n\n"
                    "event: response.completed\n"
                    "data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
        }
        return {404, "Not Found", "application/json", {"{}"}};
    });

    // 1. Test /responses multi-round tool execution including failed tool reply
    CodexSession session;
    EventCollector collector;
    Require(session.Connect(
                MakeGatewaySettings(srv),
                [&](Json e) { collector.Push(std::move(e)); },
                [](const serialctl::HostKeyChallenge &) { return false; }),
            "Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    session.Request(Operation::NewConversation, 20, Json::object());
    const auto started = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 20; });
    const std::string cid = started["result"]["conversationId"].get<std::string>();
    session.Request(Operation::StartTask, 21, {{"conversationId", cid}, {"text", "Read README"}});
    const auto req = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "serialToolRequest" && e.value("tool", "") == "mcp_workspace_read_file";
    });
    Require(session.ReplyTool(req["requestId"], {{"error", "PERMISSION_DENIED"}}, false), "ReplyTool(false) failed");
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("text", "") == "Read blocked properly.";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed";
    });
    session.Shutdown();

    // 2. Test 401 authentication failure message
    collector.Clear();
    ServerSettings bad = MakeGatewaySettings(srv);
    bad.gatewayApiKey = L"sk-bad";
    Require(session.Connect(
                bad,
                [&](Json e) { collector.Push(std::move(e)); },
                [](const serialctl::HostKeyChallenge &) { return false; }),
            "Connect with bad key rejected synchronously");
    const auto errEv = collector.WaitFor([](const Json &e) { return e.value("event", "") == "error"; });
    Require(errEv.value("category", "") == "authentication" &&
                errEv.value("message", "").find("Invalid API key provided") != std::string::npos,
            "401 error event missing authentication category or server detail");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "disconnected"; });
    session.Shutdown();
}

void TestMidStreamCancel() {
    HANDLE releaseEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Require(releaseEvent != nullptr, "CreateEventW failed");
    struct EventGuard {
        HANDLE h;
        ~EventGuard() {
            if (h) {
                SetEvent(h);
                CloseHandle(h);
            }
        }
    } guard{releaseEvent};

    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models") {
            return {200, "OK", "application/json", {"{\"data\":[{\"id\":\"gpt-6.2-sol\"}]}"}};
        }
        if (req.method == "POST" && req.path == "/v1/responses") {
            const std::string chunk =
                "event: response.output_text.delta\n"
                "data: {\"type\":\"response.output_text.delta\",\"delta\":\"Partial \"}\n\n";
            return {200, "OK", "text/event-stream", {chunk}, releaseEvent};
        }
        return {404, "Not Found", "application/json", {"{}"}};
    });

    CodexSession session;
    EventCollector collector;
    Require(session.Connect(
                MakeGatewaySettings(srv),
                [&](Json e) { collector.Push(std::move(e)); },
                [](const serialctl::HostKeyChallenge &) { return false; }),
            "Cancel test Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    session.Request(Operation::NewConversation, 30, Json::object());
    const auto started = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 30; });
    const std::string cid = started["result"]["conversationId"].get<std::string>();

    session.Request(Operation::StartTask, 31, {{"conversationId", cid}, {"text", "Stream long output"}});
    const auto delta = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textDelta" && e.value("text", "") == "Partial ";
    });
    const std::string tid = delta.value("taskId", "");

    const auto t0 = std::chrono::steady_clock::now();
    Require(session.Request(Operation::StopTask, 32, {{"conversationId", cid}, {"taskId", tid}}),
            "StopTask failed");
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "interrupted";
    }, 3000);
    const auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    Require(stopMs < 2500, "Mid-stream StopTask took too long to abort WinHTTP request");

    const auto t1 = std::chrono::steady_clock::now();
    session.Shutdown();
    const auto shutMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t1).count();
    Require(shutMs < 2500, "Shutdown blocked after mid-stream cancel");
}

void TestCancelRollbackAndToolLimitMsgId() {
    HANDLE releaseEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Require(releaseEvent != nullptr, "CreateEventW failed");
    struct EventGuard {
        HANDLE h;
        ~EventGuard() {
            if (h) {
                SetEvent(h);
                CloseHandle(h);
            }
        }
    } guard{releaseEvent};

    std::mutex reqMutex;
    std::vector<Json> chatBodies;
    int phase = 0;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models")
            return {200, "OK", "application/json", {"{\"data\":[{\"id\":\"chat-test\"}]}"}};
        if (req.method == "POST" && req.path == "/v1/responses")
            return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"unsupported\"}}"}};
        if (req.method == "POST" && req.path == "/v1/chat/completions") {
            const Json body = Json::parse(req.body);
            {
                std::lock_guard<std::mutex> lock(reqMutex);
                chatBodies.push_back(body);
            }
            ++phase;
            if (phase == 1) {
                // Held stream for Turn 1 (will be cancelled mid-stream).
                const std::string chunk =
                    "data: {\"choices\":[{\"delta\":{\"content\":\"CANCEL_ME_PARTIAL\"}}]}\n\n";
                return {200, "OK", "text/event-stream", {chunk}, releaseEvent};
            }
            if (phase == 2) {
                // Turn 2 after cancel: MUST NOT contain Turn 1's cancelled user prompt!
                int userCount = 0;
                for (const auto &m : body["messages"]) {
                    if (m.value("role", "") == "user") {
                        ++userCount;
                        Require(m.value("content", "").find("CANCELLED_CUBE_TASK") == std::string::npos,
                                "Cancelled user prompt leaked into next turn history");
                    }
                }
                Require(userCount == 1, "Expected exactly 1 user message after round-0 cancel rollback");
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"CLEAN_AFTER_CANCEL\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            if (phase == 3) {
                // Turn 3 emits 2 parallel tool calls; we will stop while waiting for tool #2.
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"tool_calls\":["
                    "{\"index\":0,\"id\":\"call_a\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_sessions\",\"arguments\":\"{}\"}},"
                    "{\"index\":1,\"id\":\"call_b\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_sessions\",\"arguments\":\"{}\"}}"
                    "]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (phase == 4) {
                // Turn 4 after mid-tool stop: MUST NOT contain orphan tool_calls (call_a/call_b)!
                for (const auto &m : body["messages"]) {
                    Require(!m.contains("tool_calls"), "Orphan tool_calls leaked after mid-tool StopTask");
                    Require(m.value("role", "") != "tool", "Orphan tool result leaked after mid-tool StopTask");
                }
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"CLEAN_AFTER_TOOL_STOP\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            // Phase 5..52: 48 rounds of tool calls to trigger kMaxToolRounds summary round (phase 53).
            if (phase >= 5 && phase <= 52) {
                const std::string cid = "call_lim_" + std::to_string(phase);
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"tool_calls\":["
                    "{\"index\":0,\"id\":\"" + cid + "\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_sessions\",\"arguments\":\"{}\"}}"
                    "]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (phase == 53) {
                Require(!body.contains("tools"), "Final 48-round summary request must disable tools");
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"LIMIT_SUMMARY_TEXT\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
        }
        return {500, "Error", "application/json", {"{}"}};
    });

    CodexSession session;
    EventCollector collector;
    Require(session.Connect(MakeGatewaySettings(srv, L"chat-test"),
                            [&](Json e) { collector.Push(std::move(e)); },
                            [](const serialctl::HostKeyChallenge &) { return false; }),
            "Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    session.Request(Operation::NewConversation, 40, Json::object());
    const std::string cid = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 40; })
                                ["result"]["conversationId"].get<std::string>();

    // 1. Mid-stream cancel rollback
    session.Request(Operation::StartTask, 41, {{"conversationId", cid}, {"text", "CANCELLED_CUBE_TASK"}});
    const auto d1 = collector.WaitFor([](const Json &e) { return e.value("event", "") == "textDelta"; });
    session.Request(Operation::StopTask, 42, {{"conversationId", cid}, {"taskId", d1.value("taskId", "")}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "interrupted"; });

    session.Request(Operation::StartTask, 43, {{"conversationId", cid}, {"text", "Fresh follow-up"}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "textComplete" && e.value("text", "") == "CLEAN_AFTER_CANCEL"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    // 2. Mid-tool-loop cancel rollback
    session.Request(Operation::StartTask, 44, {{"conversationId", cid}, {"text", "Run two tools"}});
    const auto tA = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
    Require(session.ReplyTool(tA["requestId"], {{"ok", true}}, true), "ReplyTool A failed");
    const auto tB = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
    session.Request(Operation::StopTask, 45, {{"conversationId", cid}, {"taskId", tB.value("taskId", "")}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "interrupted"; });

    session.Request(Operation::StartTask, 46, {{"conversationId", cid}, {"text", "After mid-tool stop"}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "textComplete" && e.value("text", "") == "CLEAN_AFTER_TOOL_STOP"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    // 3. 48-round limit: textDelta and textComplete must share exact same messageId (no duplicate bubble)
    session.Request(Operation::StartTask, 47, {{"conversationId", cid}, {"text", "Hit 48 round limit"}});
    for (int i = 0; i < 48; ++i) {
        const auto tr = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
        Require(session.ReplyTool(tr["requestId"], {{"ok", true}}, true), "ReplyTool limit loop failed");
    }
    const auto limDelta = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textDelta" && e.value("text", "") == "LIMIT_SUMMARY_TEXT";
    });
    const auto limComplete = collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("text", "") == "LIMIT_SUMMARY_TEXT";
    });
    Require(limDelta.value("messageId", "") == limComplete.value("messageId", "") &&
                limComplete.value("messageId", "").find("-msg-48") != std::string::npos,
            "48-round summary textDelta and textComplete messageId mismatch");
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("toolRoundLimit", false);
    });
    session.Shutdown();
}

void TestGatewayCompactionAndNewChatIsolation() {
    int chatCalls = 0;
    bool injectedOverflowOnce = false;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models")
            return {200, "OK", "application/json", {"{\"data\":[{\"id\":\"compact-model\"}]}"}};
        if (req.method == "POST" && req.path == "/v1/responses")
            return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"unsupported\"}}"}};
        if (req.method == "POST" && req.path == "/v1/chat/completions") {
            const Json body = Json::parse(req.body);
            ++chatCalls;
            const std::string sys = body["messages"][0].value("content", "");
            if (sys.find(u8"上下文压缩器") != std::string::npos) {
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"SUMMARY_MEMORY: SECRET_TOKEN_42\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            const std::string lastUser = body["messages"].back().value("content", "");
            if (lastUser == "TRIGGER_OVERFLOW_TURN" && !injectedOverflowOnce) {
                injectedOverflowOnce = true;
                return {400, "Bad Request", "application/json",
                        {"{\"error\":{\"message\":\"maximum context length exceeded (context_length_exceeded)\"}}"}};
            }
            if (lastUser == "VERIFY_COMPACTED_CONTEXT") {
                bool sawSummary = false;
                for (const auto &m : body["messages"]) {
                    if (m.value("content", "").find("SUMMARY_MEMORY: SECRET_TOKEN_42") != std::string::npos)
                        sawSummary = true;
                }
                Require(sawSummary, "Post-compaction turn missing compacted summary in history");
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"REMEMBERED_42\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            if (lastUser == "NEW_CHAT_ISOLATION_CHECK") {
                Require(body["messages"].size() == 2, "New chat must not carry history from prior conversation");
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"ISOLATED_OK\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            return {200, "OK", "text/event-stream",
                    {"data: {\"choices\":[{\"delta\":{\"content\":\"ACK_" + std::to_string(chatCalls) + "\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
        }
        return {500, "Error", "application/json", {"{}"}};
    });

    CodexSession session;
    EventCollector collector;
    Require(session.Connect(MakeGatewaySettings(srv, L"compact-model"),
                            [&](Json e) { collector.Push(std::move(e)); },
                            [](const serialctl::HostKeyChallenge &) { return false; }),
            "Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    session.Request(Operation::NewConversation, 60, Json::object());
    const std::string cid1 = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 60; })
                                 ["result"]["conversationId"].get<std::string>();

    // Build 3 turns
    for (int i = 1; i <= 3; ++i) {
        session.Request(Operation::StartTask, 60 + i, {{"conversationId", cid1}, {"text", "Turn " + std::to_string(i) + " SECRET_TOKEN_42"}});
        collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    }

    // 1. Manual compaction via Operation::CompactConversation
    Require(session.Request(Operation::CompactConversation, 70, {{"conversationId", cid1}, {"defaultModel", "compact-model"}}),
            "CompactConversation request failed");
    collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 70 && !e["result"]["taskId"].get<std::string>().empty(); });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacting"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacted"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    // 2. Verify post-compact turn receives the summary
    session.Request(Operation::StartTask, 71, {{"conversationId", cid1}, {"text", "VERIFY_COMPACTED_CONTEXT"}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "textComplete" && e.value("text", "") == "REMEMBERED_42"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    // 3. Overflow HTTP 400 triggers automatic compaction + retry transparently
    session.Request(Operation::StartTask, 72, {{"conversationId", cid1}, {"text", "TRIGGER_OVERFLOW_TURN"}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacting"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacted"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    // 4. New conversation is strictly isolated from cid1
    session.Request(Operation::NewConversation, 73, Json::object());
    const std::string cid2 = collector.WaitFor([](const Json &e) { return e.value("token", Json()) == 73; })
                                 ["result"]["conversationId"].get<std::string>();
    Require(cid2 != cid1, "NewConversation returned same id");
    session.Request(Operation::StartTask, 74, {{"conversationId", cid2}, {"text", "NEW_CHAT_ISOLATION_CHECK"}});
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "textComplete" && e.value("text", "") == "ISOLATED_OK"; });
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });

    session.Shutdown();
}

void TestFlakyNetworkRetryBackoffAndCancel() {
    // 1. Verify exact default production backoff schedule: 30s, 60s, 90s, 180s, 180s
    const auto &defDelays = serialctl::ai::GatewayAiClient::DefaultRetryDelaysSec();
    Require(defDelays == std::vector<int>({30, 60, 90, 180, 180}),
            "DefaultRetryDelaysSec must be {30, 60, 90, 180, 180}");

    // 2. Verify full 5-attempt recovery across 500/502/504/429/524 and instant cancel during long retry wait
    int attempt = 0;
    bool holdCancelMode = false;
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models")
            return {200, "OK", "application/json", {"{\"data\":[{\"id\":\"retry-model\"}]}"}};
        if (req.method == "POST" && req.path == "/v1/responses")
            return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"unsupported\"}}"}};
        if (req.method == "POST" && req.path == "/v1/chat/completions") {
            if (holdCancelMode) {
                return {503, "Service Unavailable", "application/json",
                        {"{\"error\":{\"message\":\"upstream temporarily unavailable\"}}"}};
            }
            ++attempt;
            if (attempt == 1) return {500, "Internal Error", "application/json", {"{\"error\":{\"message\":\"transient 500\"}}"}};
            if (attempt == 2) return {502, "Bad Gateway", "application/json", {"{\"error\":{\"message\":\"bad gateway\"}}"}};
            if (attempt == 3) return {504, "Gateway Timeout", "application/json", {"{\"error\":{\"message\":\"timeout\"}}"}};
            if (attempt == 4) return {429, "Too Many Requests", "application/json", {"{\"error\":{\"message\":\"rate limited\"}}"}};
            if (attempt == 5) return {524, "Origin Timeout", "application/json", {"{\"error\":{\"message\":\"cf 524\"}}"}};
            // Attempt 6 succeeds after all 5 retries!
            return {200, "OK", "text/event-stream",
                    {"data: {\"choices\":[{\"delta\":{\"content\":\"RECOVERED_ON_6TH_TRY\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
        }
        return {404, "Not Found", "application/json", {"{}"}};
    });

    serialctl::ai::GatewayAiClient client;
    client.SetRetryDelaysMsForTest({40, 60, 80, 100, 100});
    EventCollector collector;
    Require(client.Connect(MakeGatewaySettings(srv, L"retry-model"),
                           [&](Json e) { collector.Push(std::move(e)); }),
            "Retry client Connect failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    const std::string cid = client.NewConversation("", "retry-model");
    Require(!client.StartTask(cid, "Recover after 5 failures", "retry-model", "").empty(), "StartTask failed");
    for (int r = 1; r <= 5; ++r) {
        const auto ev = collector.WaitFor([](const Json &e) {
            return e.value("event", "") == "serviceError" && e.value("willRetry", false);
        });
        Require(ev.value("retryAttempt", 0) == r && ev.value("retryMax", 0) == 5,
                "Retry attempt metadata mismatch");
    }
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "textComplete" && e.value("text", "") == "RECOVERED_ON_6TH_TRY";
    });
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed";
    });

    // 3. Verify instant cancel (<1s) during a 180s retry sleep!
    holdCancelMode = true;
    client.SetRetryDelaysMsForTest({180000});
    Require(!client.StartTask(cid, "Cancel during 180s retry sleep", "retry-model", "").empty(), "StartTask 2 failed");
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "serviceError" && e.value("willRetry", false) && e.value("retryDelaySec", 0) == 180;
    });
    const auto t0 = std::chrono::steady_clock::now();
    client.StopTurn();
    collector.WaitFor([](const Json &e) {
        return e.value("event", "") == "taskFinished" && e.value("status", "") == "interrupted";
    }, 2000);
    const auto cancelMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    Require(cancelMs < 1200, "Cancel during 180s retry sleep did not abort immediately");
    client.Shutdown();
}

void TestDynamicContextBudgetAndAntiThrashCompaction() {
    using serialctl::ai::GatewayAiClient;

    // 1. Model metadata parsing (context_length, max_model_len, meta.n_ctx, limits.context, display_name)
    std::string err;
    const std::string modelsJson = Json{
        {"object", "list"},
        {"data", Json::array({
            {{"id", "Qwen3.8-Flash-Next"}, {"display_name", "Qwen3.8 Flash Next"},
             {"context_length", 262144}, {"max_model_len", 262144}, {"meta", {{"n_ctx", 262144}}}},
            {{"id", "vllm-128k"}, {"max_model_len", 131072}},
            {{"id", "llama-64k"}, {"meta", {{"n_ctx", 65536}}}},
            {{"id", "small-32k"}, {"limits", {{"context", 32768}}}},
            {{"id", "legacy-unknown"}}
        })}
    }.dump();
    const auto parsed = GatewayAiClient::ParseModelsPayload(modelsJson, err);
    Require(err.empty() && parsed.size() == 5, "ParseModelsPayload failed on rich model metadata");
    Require(parsed[0].label == "Qwen3.8 Flash Next" && parsed[0].contextTokens == 262144,
            "Failed to parse display_name / context_length for 256K model");
    Require(parsed[1].contextTokens == 131072 && parsed[2].contextTokens == 65536 &&
                parsed[3].contextTokens == 32768 && parsed[4].contextTokens == 0,
            "Failed to parse max_model_len / meta.n_ctx / limits.context / unknown fallback");

    // 2. Dynamic budget curve checks across context window sizes
    Require(GatewayAiClient::ComputeAutoCompactBudgetBytes(0) == 180 * 1024, "Unknown context must keep 180 KiB default");
    Require(GatewayAiClient::ComputeAutoCompactBudgetBytes(32768) == 48 * 1024, "32K context must clamp to 48 KiB min");
    Require(GatewayAiClient::ComputeAutoCompactBudgetBytes(65536) > 64 * 1024 &&
                GatewayAiClient::ComputeAutoCompactBudgetBytes(65536) < 96 * 1024, "64K budget out of expected range");
    Require(GatewayAiClient::ComputeAutoCompactBudgetBytes(262144) > 350 * 1024 &&
                GatewayAiClient::ComputeAutoCompactBudgetBytes(262144) < 420 * 1024, "256K budget should be ~371 KiB");
    Require(GatewayAiClient::ComputeAutoCompactBudgetBytes(1000000) == 512 * 1024, "1M context must clamp to 512 KiB max");

    // 3. Live loopback verification: dynamic budget resolution, anti-thrash compaction,
    // mid-turn preventive compaction, and non-silent compaction failure recovery.
    std::atomic<int> summaryCalls{0};
    std::atomic<bool> failSummary{false};
    std::atomic<int> midTurnToolRounds{0};
    LoopbackHttpServer srv([&](const MockHttpRequest &req) -> MockHttpResponse {
        if (req.method == "GET" && req.path == "/v1/models")
            return {200, "OK", "application/json", {modelsJson}};
        if (req.method == "POST" && req.path == "/v1/responses")
            return {404, "Not Found", "application/json", {"{\"error\":{\"message\":\"unsupported\"}}"}};
        if (req.method == "POST" && req.path == "/v1/chat/completions") {
            const Json body = Json::parse(req.body);
            const std::string sys = body["messages"][0].value("content", "");
            if (sys.find(u8"上下文压缩器") != std::string::npos) {
                ++summaryCalls;
                if (failSummary.load()) {
                    return {400, "Bad Request", "application/json",
                            {"{\"error\":{\"message\":\"summary endpoint rejected\"}}"}};
                }
                return {200, "OK", "text/event-stream",
                        {"data: {\"choices\":[{\"delta\":{\"content\":\"COMPACT_SUMMARY_OK\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
            }
            const auto &lastMsg = body["messages"].back();
            const std::string lastRole = lastMsg.value("role", "");
            const std::string lastContent = lastMsg.is_object() && lastMsg["content"].is_string()
                ? lastMsg["content"].get<std::string>() : std::string();
            if (lastRole == "user" && lastContent.find("BULK_TURN_") == 0) {
                const std::string callTag = lastContent.substr(0, (std::min)(lastContent.size(), size_t(12)));
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"content\":\"Reading board log.\",\"tool_calls\":["
                    "{\"index\":0,\"id\":\"call_" + callTag + "\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_read\",\"arguments\":\"{}\"}}"
                    "]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (lastRole == "user" && lastContent == "MIDTURN_BURST") {
                midTurnToolRounds.store(1);
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"tool_calls\":["
                    "{\"index\":0,\"id\":\"call_mid_1\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_read\",\"arguments\":\"{}\"}}"
                    "]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (lastRole == "tool" && midTurnToolRounds.load() > 0 && midTurnToolRounds.load() < 5) {
                const int nextR = midTurnToolRounds.fetch_add(1) + 1;
                const std::string sse =
                    "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"tool_calls\":["
                    "{\"index\":0,\"id\":\"call_mid_" + std::to_string(nextR) + "\",\"type\":\"function\",\"function\":{\"name\":\"serialctl_read\",\"arguments\":\"{}\"}}"
                    "]},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
                return {200, "OK", "text/event-stream", {sse}};
            }
            if (lastRole == "tool" && midTurnToolRounds.load() >= 5) {
                midTurnToolRounds.store(0);
                // Latest tool output must remain verbatim even after mid-turn compaction!
                Require(lastContent.find("MID_TAIL_VERBATIM_5") != std::string::npos,
                        "Mid-turn compaction must preserve latest tool output verbatim");
            }
            return {200, "OK", "text/event-stream",
                    {"data: {\"choices\":[{\"delta\":{\"content\":\"TURN_DONE\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n"}};
        }
        return {500, "Error", "application/json", {"{}"}};
    });

    GatewayAiClient client;
    client.SetRetryDelaysMsForTest({20});
    EventCollector collector;
    Require(client.Connect(MakeGatewaySettings(srv, L"Qwen3.8-Flash-Next"),
                           [&](Json e) { collector.Push(std::move(e)); }),
            "Connect failed");
    const auto readyEv = collector.WaitFor([](const Json &e) { return e.value("event", "") == "ready"; });
    Require(readyEv["models"][0].value("contextLength", 0) == 262144, "ready event missing contextLength");
    Require(client.EffectiveAutoCompactBudgetBytes("Qwen3.8-Flash-Next") ==
                GatewayAiClient::ComputeAutoCompactBudgetBytes(262144),
            "EffectiveAutoCompactBudgetBytes did not use 256K context_length");
    Require(client.EffectiveAutoCompactBudgetBytes("legacy-unknown") == 180 * 1024,
            "Unknown model must use 180 KiB default budget");

    // Now test anti-thrashing with a 70 KiB test budget and 22 KiB tool outputs per turn:
    // Turns 1..3 accumulate ~66 KiB (< 70 KiB) -> Turn 4 prompt crosses 70 KiB, compacts ONCE
    // and drops cleanly below 55% (~38.5 KiB), so Turn 5 (another 22 KiB) MUST NOT thrash-compact!
    client.SetAutoCompactBudgetBytesForTest(70 * 1024);
    const std::string cid = client.NewConversation("", "Qwen3.8-Flash-Next");
    const std::string bulk22k(22 * 1024, 'L');
    for (int t = 1; t <= 3; ++t) {
        Require(!client.StartTask(cid, "BULK_TURN_" + std::to_string(t), "Qwen3.8-Flash-Next", "").empty(), "StartTask failed");
        const auto tr = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
        Require(client.ReplyTool(tr["requestId"], {{"ok", true}, {"text", bulk22k}}, true), "ReplyTool failed");
        collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    }
    Require(summaryCalls.load() == 0, "Unexpected compaction before budget threshold on turns 1-3");

    // Turn 4: 66 KiB + 6 KiB prompt >= 70 KiB -> Round-0 compacts ONCE and drops below 38.5 KiB (55% target)!
    Require(!client.StartTask(cid, "BULK_TURN_4_" + std::string(6 * 1024, 'Q'), "Qwen3.8-Flash-Next", "").empty(), "StartTask 4 failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacting"; });
    const auto compactedEv = collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacted"; });
    Require(compactedEv.value("afterBytes", size_t(999999)) <= (70 * 1024 * 55) / 100,
            "Anti-thrash compaction failed to bring afterBytes below 55% of autoBudget");
    const auto tr4 = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
    Require(client.ReplyTool(tr4["requestId"], {{"ok", true}, {"text", bulk22k}}, true), "ReplyTool 4 failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    Require(summaryCalls.load() == 1, "Expected exactly 1 summary call on Turn 4");

    // Turn 5: after Turn 4 history is ~32 KiB (< 70 KiB) -> adds 22 KiB (~54 KiB < 70 KiB), ZERO thrashing!
    Require(!client.StartTask(cid, "BULK_TURN_5", "Qwen3.8-Flash-Next", "").empty(), "StartTask 5 failed");
    const auto tr5 = collector.WaitFor([](const Json &e) { return e.value("event", "") == "serialToolRequest"; });
    Require(client.ReplyTool(tr5["requestId"], {{"ok", true}, {"text", bulk22k}}, true), "ReplyTool 5 failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    Require(summaryCalls.load() == 1, "Compaction thrashing occurred on Turn 5 immediately after Turn 4 compaction");

    // Turn 6: Preventive compaction failure must emit contextCompactFailed and still finish cleanly!
    // History is now ~52 KiB; send a 24 KiB prompt (~76 KiB >= 70 KiB) and force summary HTTP 400.
    failSummary.store(true);
    Require(!client.StartTask(cid, std::string(24 * 1024, 'P'), "Qwen3.8-Flash-Next", "").empty(), "StartTask 6 failed");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompacting"; });
    const auto failEv = collector.WaitFor([](const Json &e) { return e.value("event", "") == "contextCompactFailed"; });
    Require(failEv.value("message", "").find("summary endpoint rejected") != std::string::npos,
            "contextCompactFailed missing failure detail");
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    failSummary.store(false);

    // Fresh conversation: single-turn multi-round tool burst (>60 KiB) triggers preventive mid-turn compaction!
    const std::string cidMid = client.NewConversation("", "Qwen3.8-Flash-Next");
    Require(!client.StartTask(cidMid, "MIDTURN_BURST", "Qwen3.8-Flash-Next", "").empty(), "Mid-turn StartTask failed");
    bool sawMidTurnCompact = false;
    for (int r = 1; r <= 5; ++r) {
        Json ev;
        for (;;) {
            ev = collector.WaitFor([](const Json &e) {
                const auto k = e.value("event", "");
                return k == "serialToolRequest" || k == "contextCompacted";
            });
            if (ev.value("event", "") == "contextCompacted") {
                sawMidTurnCompact = true;
                Require(ev.value("afterBytes", size_t(999999)) < ev.value("beforeBytes", size_t(0)),
                        "Mid-turn compaction did not reduce history size");
                continue;
            }
            break;
        }
        const std::string payload = std::string(20 * 1024, 'M') + "MID_TAIL_VERBATIM_" + std::to_string(r);
        Require(client.ReplyTool(ev["requestId"], {{"ok", true}, {"text", payload}}, true), "Mid-turn ReplyTool failed");
    }
    collector.WaitFor([](const Json &e) { return e.value("event", "") == "taskFinished" && e.value("status", "") == "completed"; });
    Require(sawMidTurnCompact, "Preventive mid-turn compaction did not fire during large multi-round tool burst");

    client.Shutdown();
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--sse-unicode") {
            TestResponsesSseAndModels();
            std::cout << "[PASS] Loopback Responses SSE: Unicode, JSON surrogate escapes, legacy IDs and acceptance event\n";
            return 0;
        }
        TestCredentialRoundTrip();
        TestResponsesSseAndModels();
        TestChatCompletionsFallbackAndTools();
        TestResponsesToolLoopAnd401();
        TestMidStreamCancel();
        TestCancelRollbackAndToolLimitMsgId();
        TestGatewayCompactionAndNewChatIsolation();
        TestFlakyNetworkRetryBackoffAndCancel();
        TestDynamicContextBudgetAndAntiThrashCompaction();
        std::cout << "GatewayAiClient: CredManager, /models, /responses SSE, /chat/completions fallback, "
                     "multi-round Function Calling, 401 auth error, cancel rollback, 48-round summary ID, "
                     "manual/overflow/anti-thrash/mid-turn compaction, dynamic context budget, commentary tagging, "
                     "new-chat isolation and 30/60/90/180/180 retry passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "GatewayAiClientTest FAILED: " << e.what() << '\n';
        return 1;
    }
}

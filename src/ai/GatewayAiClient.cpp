#include "GatewayAiClient.h"
#ifdef SERIALCTL_QT_AI_HOST
#include "../qt/McpToolPolicy.h"
#endif
#include "CodexProtocol.h"
#include "Win32Helpers.h"

#include <windows.h>
#include <objbase.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cwctype>
#include <stdexcept>

namespace serialctl::ai {
namespace {

constexpr int kHttpConnectTimeoutMs = 30000;
constexpr int kHttpSendTimeoutMs = 60000;
constexpr int kHttpReceiveTimeoutMs = 180000;
constexpr size_t kMaxModelsBodyBytes = 4 * 1024 * 1024;
constexpr size_t kMaxErrorBodyBytes = 256 * 1024;
constexpr size_t kMaxToolOutputBytes = 96 * 1024;
constexpr int kMaxToolRounds = 48;
constexpr size_t kMaxCachedConversations = 24;
constexpr size_t kCompactTranscriptCapBytes = 140 * 1024;
constexpr size_t kCompactToolItemCapBytes = 3072;
constexpr size_t kKeepRecentAutoTurns = 3;
constexpr size_t kDefaultAutoCompactBudgetBytes = 180 * 1024;
constexpr size_t kMinAutoCompactBudgetBytes = 48 * 1024;
constexpr size_t kMaxAutoCompactBudgetBytes = 512 * 1024;
constexpr size_t kCompactTargetPostRatioNum = 55;
constexpr size_t kCompactTargetPostRatioDen = 100;
constexpr size_t kCompactSummaryReserveBytes = 12 * 1024;
constexpr size_t kRetainedToolResultCapBytes = 8192;
constexpr size_t kMidTurnToolResultCapBytes = 4096;
constexpr size_t kMinMidTurnShrinkBytes = 16 * 1024;
constexpr int kMaxMidTurnAutoCompactions = 2;

bool IsRetryableWinHttpError(DWORD code) {
    return code == ERROR_WINHTTP_TIMEOUT ||
           code == ERROR_WINHTTP_CANNOT_CONNECT ||
           code == ERROR_WINHTTP_CONNECTION_ERROR ||
           code == ERROR_WINHTTP_NAME_NOT_RESOLVED ||
           code == ERROR_WINHTTP_INVALID_SERVER_RESPONSE ||
           code == ERROR_WINHTTP_RESEND_REQUEST ||
           code == ERROR_WINHTTP_SECURE_CHANNEL_ERROR;
}

bool IsRetryableHttpStatus(DWORD status) {
    return status == 408 || status == 429 || status == 500 ||
           status == 502 || status == 503 || status == 504 ||
           status == 520 || status == 522 || status == 524;
}

std::string CompactSystemInstructions() {
    return u8"你是 SerialCtl 嵌入式工程对话的上下文压缩器。请将下面较早的多轮工程对话压缩为简洁、高保真的中文工程记忆摘要，供后续对话无缝衔接。\n"
           u8"严格要求：\n"
           u8"1) 保留用户的核心目标、约束与偏好；\n"
           u8"2) 保留已确认的板卡/串口/SSH/IP/目录/工具链/架构/内核版本等环境事实；\n"
           u8"3) 保留关键代码改动路径、函数逻辑、编译产物路径、精确哈希值/版本号及真实命令执行结果；\n"
           u8"4) 保留尚未解决的阻塞点与下一步计划；\n"
           u8"5) 严禁编造对话中未出现的数据，剔除冗余日志原文与重复试错细节，总长度控制在 2500 字以内。";
}

std::string TruncateMiddleText(const std::string &input, size_t maxBytes) {
    if (input.size() <= maxBytes)
        return input;
    const size_t headTarget = (maxBytes * 2) / 3;
    const size_t tailTarget = maxBytes > headTarget + 32 ? (maxBytes - headTarget - 24) : 0;
    std::string head = input;
    TruncateUtf8Bytes(head, headTarget, "");
    std::string result = std::move(head);
    result += "\n...[truncated]...\n";
    if (tailTarget > 0 && input.size() > tailTarget) {
        size_t pos = input.size() - tailTarget;
        while (pos < input.size() && (static_cast<unsigned char>(input[pos]) & 0xC0) == 0x80)
            ++pos;
        if (pos < input.size())
            result.append(input.data() + pos, input.size() - pos);
    }
    return result;
}
std::string FormatWinHttpTransportError(DWORD value) {
    const char *reason = nullptr;
    switch (value) {
    case ERROR_WINHTTP_TIMEOUT:
        reason = u8"连接或响应超时";
        break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        reason = u8"无法解析服务器域名";
        break;
    case ERROR_WINHTTP_CANNOT_CONNECT:
        reason = u8"无法连接到服务器（端口未开放或被拒绝）";
        break;
    case ERROR_WINHTTP_CONNECTION_ERROR:
        reason = u8"与服务器的网络连接异常中断";
        break;
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE:
        reason = u8"服务器未返回有效 HTTP 响应或提前断开连接";
        break;
    case ERROR_WINHTTP_SECURE_CHANNEL_ERROR:
        reason = u8"TLS/HTTPS 握手失败";
        break;
    case ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED:
        reason = u8"服务器要求客户端证书";
        break;
    case ERROR_WINHTTP_INVALID_URL:
        reason = u8"网关地址格式无效";
        break;
    default:
        break;
    }
    if (reason)
        return std::string(u8"网关网络错误：") + reason + u8"（WinHTTP 错误码 " + std::to_string(value) + u8"）";
    return u8"网关网络错误（WinHTTP 错误码 " + std::to_string(value) + u8"）";
}

struct GatewayTransportError : std::runtime_error {
    DWORD code;
    explicit GatewayTransportError(DWORD value)
        : std::runtime_error(FormatWinHttpTransportError(value)), code(value) {}
};

struct CancelledException : public std::exception {
    const char *what() const noexcept override { return "Gateway request cancelled"; }
};

struct InternetHandle {
    HINTERNET value = nullptr;
    explicit InternetHandle(HINTERNET handle) : value(handle) {
        if (!value)
            throw std::runtime_error(u8"无法初始化 WinHTTP 网关会话或连接");
    }
    ~InternetHandle() {
        if (value)
            WinHttpCloseHandle(value);
    }
    InternetHandle(const InternetHandle &) = delete;
    InternetHandle &operator=(const InternetHandle &) = delete;
};

struct ParsedEndpointUrl {
    std::wstring host;
    std::wstring basePath;
    INTERNET_PORT port = 0;
    bool secure = false;
};

std::string ToLowerAscii(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string TrimAscii(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.pop_back();
    return s;
}

ParsedEndpointUrl ParseBaseUrl(const std::wstring &raw) {
    const auto normalized = NormalizeGatewayBaseUrl(raw);
    if (normalized.empty() || normalized.size() > 2048 ||
        std::any_of(normalized.begin(), normalized.end(), [](wchar_t c) {
            return c <= 32 || c >= 127 || c == L'\\' || c == L'@' || c == L'?' || c == L'#';
        })) {
        throw std::runtime_error(u8"网关地址格式无效");
    }
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
        parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(normalized.c_str(), static_cast<DWORD>(normalized.size()), 0, &parts) ||
        (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS) ||
        !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength || parts.dwExtraInfoLength) {
        throw std::runtime_error(u8"网关地址必须为合法的 http:// 或 https:// URL");
    }
    std::wstring path;
    if (parts.dwUrlPathLength && parts.lpszUrlPath) {
        path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
        while (!path.empty() && path.back() == L'/')
            path.pop_back();
    }
    return {std::wstring(parts.lpszHostName, parts.dwHostNameLength),
            std::move(path),
            parts.nPort,
            parts.nScheme == INTERNET_SCHEME_HTTPS};
}

HINTERNET SharedGatewaySession(bool secure) {
    struct SharedSession {
        InternetHandle handle;
        explicit SharedSession(bool tls)
            : handle(WinHttpOpen(L"SerialCtl AI Gateway/1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)) {
            if (!WinHttpSetTimeouts(handle.value, 0, kHttpConnectTimeoutMs, kHttpSendTimeoutMs, kHttpReceiveTimeoutMs))
                throw std::runtime_error(u8"无法设置 WinHTTP 超时");
            if (tls) {
                DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
                if (!WinHttpSetOption(handle.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)))
                    throw std::runtime_error(u8"当前 Windows 系统不支持 TLS 1.2");
            }
        }
    };
    if (secure) {
        static SharedSession https(true);
        return https.handle.value;
    }
    static SharedSession http(false);
    return http.handle.value;
}

class AsyncGatewayRequest {
  public:
    AsyncGatewayRequest(HINTERNET connection, const wchar_t *verb, const std::wstring &path, bool secure)
        : handle_(WinHttpOpenRequest(connection, verb, path.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                     secure ? WINHTTP_FLAG_SECURE : 0)) {
        if (!handle_)
            throw std::runtime_error(u8"无法创建 WinHTTP 请求");
        try {
            state_ = new State;
            DWORD_PTR context = reinterpret_cast<DWORD_PTR>(state_);
            if (!WinHttpSetOption(handle_, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)))
                throw std::runtime_error(u8"无法设置 WinHTTP 回调上下文");
            constexpr DWORD notifications = WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
                WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE | WINHTTP_CALLBACK_FLAG_DATA_AVAILABLE |
                WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                WINHTTP_CALLBACK_FLAG_HANDLES;
            if (WinHttpSetStatusCallback(handle_, Callback, notifications, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
                throw std::runtime_error(u8"无法初始化 WinHTTP 异步回调");
        } catch (...) {
            WinHttpCloseHandle(handle_);
            delete state_;
            throw;
        }
    }

    ~AsyncGatewayRequest() {
        WinHttpCloseHandle(handle_);
        state_->Release();
    }

    AsyncGatewayRequest(const AsyncGatewayRequest &) = delete;
    AsyncGatewayRequest &operator=(const AsyncGatewayRequest &) = delete;

    HINTERNET Get() const { return handle_; }

    void Send(const std::wstring &headers, const std::string &body, HANDLE cancelEvent,
              const std::atomic<bool> &stopA, const std::atomic<bool> *stopB,
              std::chrono::steady_clock::time_point deadline) {
        Prepare(cancelEvent, stopA, stopB, deadline);
        LPVOID bodyPtr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(body.data());
        const DWORD bodyLen = static_cast<DWORD>(body.size());
        const BOOL started = WinHttpSendRequest(
            handle_, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
            headers.empty() ? 0 : static_cast<DWORD>(headers.size()),
            bodyPtr, bodyLen, bodyLen, reinterpret_cast<DWORD_PTR>(state_));
        CheckStarted(started);
        Wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, cancelEvent, stopA, stopB, deadline);
    }

    void Receive(HANDLE cancelEvent, const std::atomic<bool> &stopA, const std::atomic<bool> *stopB,
                 std::chrono::steady_clock::time_point deadline) {
        Prepare(cancelEvent, stopA, stopB, deadline);
        CheckStarted(WinHttpReceiveResponse(handle_, nullptr));
        Wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, cancelEvent, stopA, stopB, deadline);
    }

    DWORD Read(HANDLE cancelEvent, const std::atomic<bool> &stopA, const std::atomic<bool> *stopB,
               std::chrono::steady_clock::time_point deadline) {
        Prepare(cancelEvent, stopA, stopB, deadline);
        CheckStarted(WinHttpQueryDataAvailable(handle_, nullptr));
        Wait(WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE, cancelEvent, stopA, stopB, deadline);
        const DWORD avail = state_->transferred.load();
        if (avail == 0)
            return 0;
        const DWORD toRead = (std::min)(avail, static_cast<DWORD>(state_->buffer.size()));
        Prepare(cancelEvent, stopA, stopB, deadline);
        CheckStarted(WinHttpReadData(handle_, state_->buffer.data(), toRead, nullptr));
        Wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, cancelEvent, stopA, stopB, deadline);
        return state_->transferred.load();
    }

    const char *Bytes() const { return state_->buffer.data(); }

    DWORD StatusCode() const {
        DWORD status = 0;
        DWORD size = sizeof(status);
        if (!WinHttpQueryHeaders(handle_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
            return 0;
        return status;
    }

    std::string ContentType() const {
        wchar_t buf[256]{};
        DWORD size = sizeof(buf);
        if (!WinHttpQueryHeaders(handle_, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                 buf, &size, WINHTTP_NO_HEADER_INDEX))
            return {};
        const size_t chars = size / sizeof(wchar_t);
        return ToLowerAscii(WideToMultiByte(std::wstring(buf, chars), CP_UTF8));
    }

  private:
    struct State {
        HANDLE completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<unsigned> references{2};
        std::atomic<DWORD> status{0}, error{0}, transferred{0};
        std::array<char, 32 * 1024> buffer{};
        State() {
            if (!completed)
                throw std::runtime_error(u8"无法创建 WinHTTP 完成事件");
        }
        ~State() {
            if (completed)
                CloseHandle(completed);
        }
        void Release() {
            if (references.fetch_sub(1) == 1)
                delete this;
        }
    };

    static void CALLBACK Callback(HINTERNET, DWORD_PTR context, DWORD status, void *information, DWORD length) {
        auto *state = reinterpret_cast<State *>(context);
        if (!state)
            return;
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            state->Release();
            return;
        }
        if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
            const auto *error = static_cast<const WINHTTP_ASYNC_RESULT *>(information);
            state->error = error && length >= sizeof(WINHTTP_ASYNC_RESULT) ? error->dwError : ERROR_GEN_FAILURE;
        } else if (status == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE) {
            state->transferred = (information && length >= sizeof(DWORD)) ? *static_cast<const DWORD *>(information) : 0;
        } else if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
            state->transferred = length;
        } else if (status != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE &&
                   status != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE) {
            return;
        }
        state->status = status;
        SetEvent(state->completed);
    }

    static void CheckCancelledOrTimeout(HANDLE cancelEvent, const std::atomic<bool> &stopA,
                                        const std::atomic<bool> *stopB,
                                        std::chrono::steady_clock::time_point deadline) {
        if (stopA.load() || (stopB && stopB->load()) ||
            (cancelEvent && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0)) {
            throw CancelledException();
        }
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error(u8"网关请求超时");
    }

    void Prepare(HANDLE cancelEvent, const std::atomic<bool> &stopA, const std::atomic<bool> *stopB,
                 std::chrono::steady_clock::time_point deadline) {
        CheckCancelledOrTimeout(cancelEvent, stopA, stopB, deadline);
        ResetEvent(state_->completed);
        state_->status = 0;
        state_->error = 0;
        state_->transferred = 0;
    }

    static void CheckStarted(BOOL started) {
        if (!started) {
            const auto code = GetLastError();
            if (code != ERROR_IO_PENDING) throw GatewayTransportError(code);
        }
    }

    void Wait(DWORD expected, HANDLE cancelEvent, const std::atomic<bool> &stopA,
              const std::atomic<bool> *stopB, std::chrono::steady_clock::time_point deadline) {
        HANDLE handles[2] = {state_->completed, cancelEvent};
        const DWORD handleCount = cancelEvent ? 2u : 1u;
        for (;;) {
            CheckCancelledOrTimeout(cancelEvent, stopA, stopB, deadline);
            const DWORD res = WaitForMultipleObjects(handleCount, handles, FALSE, 50);
            if (res == WAIT_TIMEOUT)
                continue;
            if (res == WAIT_OBJECT_0 + 1)
                throw CancelledException();
            if (res != WAIT_OBJECT_0)
                throw std::runtime_error(u8"等待 WinHTTP 异步响应失败");
            CheckCancelledOrTimeout(cancelEvent, stopA, stopB, deadline);
            if (state_->error.load())
                throw GatewayTransportError(state_->error.load());
            if (state_->status.load() != expected)
                throw std::runtime_error(u8"WinHTTP 返回了意外的状态");
            return;
        }
    }

    HINTERNET handle_ = nullptr;
    State *state_ = nullptr;
};

std::string ExtractGatewayErrorMessage(unsigned long statusCode, const std::string &body) {
    std::string detail;
    if (!body.empty()) {
        const auto parsed = Json::parse(body, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            if (parsed.contains("error")) {
                if (parsed["error"].is_object()) {
                    detail = parsed["error"].value("message", std::string());
                    if (detail.empty())
                        detail = parsed["error"].value("code", std::string());
                } else if (parsed["error"].is_string()) {
                    detail = parsed["error"].get<std::string>();
                }
            }
            if (detail.empty())
                detail = parsed.value("message", parsed.value("detail", std::string()));
        }
        if (detail.empty()) {
            detail = TrimAscii(body);
            if (detail.size() > 240)
                detail.resize(240);
        }
    }
    if (statusCode == 401 || statusCode == 403) {
        return std::string(u8"网关认证失败（HTTP ") + std::to_string(statusCode) + u8"）：请检查 API Key 是否正确或具备权限" +
               (detail.empty() ? std::string() : " — " + detail);
    }
    if (statusCode > 0) {
        return std::string(u8"网关返回 HTTP ") + std::to_string(statusCode) +
               (detail.empty() ? std::string() : "：" + detail);
    }
    return detail.empty() ? std::string(u8"网关请求失败") : detail;
}

bool ShouldExposeDynamicToolToGateway(const std::string &name) {
    if (name == "mcp_app_quit" || name == "mcp_app_launch" || name == "mcp_app_activate" ||
        name == "mcp_ai_send" || name == "mcp_ai_stop" || name == "mcp_ai_status" ||
        name == "mcp_ai_workspace")
        return false;
#ifdef SERIALCTL_QT_AI_HOST
    if (name.rfind("mcp_", 0) == 0 && name.rfind("mcp_workspace_", 0) != 0) {
        const std::string method = ResolveMcpMethodFromDynamicTool(name);
        if (method.empty() || !serialctl::qt::mcpAllowedTool(method, false))
            return false;
    }
#endif
    return true;
}

std::string GatewaySystemInstructions() {
    return std::string(EngineerInstructions()) + "\n" +
           std::string(u8"当前工作在 SerialCtl API 网关直连模式（AI 客户端运行在 Windows 宿主机）：\n"
                       u8"- 终端与电源操作：通过 `serialctl_*` 与 `mcp_terminal_*` / `mcp_session_*` / `mcp_power_*` 函数工具直接调用，严格遵守本地电源安全锁与只读/绑定限制。\n"
                       u8"- 本地 Windows 工作空间：当激活本地工作空间时，默认具备完整读写与命令执行权限，直接通过 `mcp_workspace_*` 工具（info/list/search_text/read_file/write_file/edit_file/move/delete/exec）列目录、检索、读写、修改文件或执行 Windows 命令（仅当用户显式设为只读时写/执行才会被拦截）。\n"
                       u8"- 远程 Linux 工作空间：当激活远程工作空间时，默认具备读写与命令执行权限，可直接通过已关联 SSH 会话的 `serialctl_command` / `serialctl_observe` / `serialctl_read`（先 `cd` 到目标目录）及 `mcp_sftp_*`（list/cd/mkdir/rename/delete/chmod/upload/download/transfers）与 `mcp_terminal_*` 工具完成远端读、写、修改、编译、传输与验证（仅当用户显式设为只读时写入才会被拦截）。\n"
                       u8"- 右侧「修改」面板已展示文件改动，回答时仅简要说明本轮结论、修改思路与实际验证结果，不编造未执行的命令或输出。");
}

struct AccumulatedToolCall {
    std::string itemId;
    std::string callId;
    std::string name;
    std::string arguments;
};

struct RoundOutcome {
    bool retryableTransport = false;
    DWORD httpStatus = 0;
    DWORD retryAfter = 0;
    bool fallbackToChat = false;
    bool failed = false;
    bool hasStreamError = false;
    std::string errorMessage;
    std::string text;
    std::string thinking;
    std::vector<AccumulatedToolCall> toolCalls;
};

class SseLineParser {
  public:
    void Feed(const char *data, size_t len, const std::function<void(const std::string &event, const std::string &data)> &onEvent) {
        buffer_.append(data, len);
        size_t pos = 0;
        for (;;) {
            const size_t nl = buffer_.find('\n', pos);
            if (nl == std::string::npos)
                break;
            std::string line = buffer_.substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            pos = nl + 1;
            ProcessLine(line, onEvent);
        }
        if (pos > 0)
            buffer_.erase(0, pos);
    }

    void Finish(const std::function<void(const std::string &event, const std::string &data)> &onEvent) {
        if (!buffer_.empty()) {
            std::string line = std::move(buffer_);
            buffer_.clear();
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            ProcessLine(line, onEvent);
        }
        FlushEvent(onEvent);
    }

    bool SawAnySse() const { return sawSse_; }

  private:
    void ProcessLine(const std::string &line,
                     const std::function<void(const std::string &event, const std::string &data)> &onEvent) {
        if (line.empty()) {
            FlushEvent(onEvent);
            return;
        }
        if (line.front() == ':') {
            sawSse_ = true;
            return;
        }
        if (line.rfind("event:", 0) == 0) {
            sawSse_ = true;
            currentEvent_ = TrimAscii(line.substr(6));
        } else if (line.rfind("data:", 0) == 0) {
            sawSse_ = true;
            std::string payload = line.substr(5);
            if (!payload.empty() && payload.front() == ' ')
                payload.erase(0, 1);
            if (!currentData_.empty())
                currentData_ += '\n';
            currentData_ += payload;
        }
    }

    void FlushEvent(const std::function<void(const std::string &event, const std::string &data)> &onEvent) {
        if (!currentData_.empty() || !currentEvent_.empty()) {
            if (!currentData_.empty())
                onEvent(currentEvent_, currentData_);
            currentEvent_.clear();
            currentData_.clear();
        }
    }

    std::string buffer_;
    std::string currentEvent_;
    std::string currentData_;
    bool sawSse_ = false;
};

} // namespace

GatewayAiClient::GatewayAiClient() {
    cancelEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

GatewayAiClient::~GatewayAiClient() {
    Shutdown();
    if (cancelEvent_) {
        CloseHandle(static_cast<HANDLE>(cancelEvent_));
        cancelEvent_ = nullptr;
    }
}

bool GatewayAiClient::Connect(ServerSettings settings, Event event) {
    if (running_)
        return false;
    if (worker_.joinable())
        worker_.join();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        event_ = std::move(event);
        models_.clear();
        defaultModel_ = WideToMultiByte(settings.gatewayModel, CP_UTF8);
        activeConversationId_.clear();
        histories_.clear();
        historyOrder_.clear();
        pendingTurns_.clear();
        toolWaiters_.clear();
        useChatCompletionsFallback_ = false;
    }

    stop_ = false;
    turnStop_ = false;
    ready_ = false;
    running_ = true;
    if (cancelEvent_)
        ResetEvent(static_cast<HANDLE>(cancelEvent_));

    worker_ = std::thread([this, settings = std::move(settings)]() mutable {
        try {
            WorkerMain(settings);
        } catch (const CancelledException &) {
            // Normal stop/disconnect
        } catch (const std::exception &ex) {
            Emit({{"event", "error"}, {"category", "connection"}, {"message", ex.what()}});
        }
        if (!settings.gatewayApiKey.empty())
            SecureZeroMemory(settings.gatewayApiKey.data(), settings.gatewayApiKey.size() * sizeof(wchar_t));
        if (!settings.password.empty())
            SecureZeroMemory(settings.password.data(), settings.password.size() * sizeof(wchar_t));
        ready_ = false;
        running_ = false;
        Emit({{"event", "disconnected"}});
    });
    return true;
}

void GatewayAiClient::StopTurn() {
    turnStop_ = true;
    if (cancelEvent_)
        SetEvent(static_cast<HANDLE>(cancelEvent_));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &[id, waiter] : toolWaiters_) {
            (void)id;
            if (!waiter.done) {
                waiter.done = true;
                waiter.success = false;
                waiter.result = {{"error", "User stopped task"}};
            }
        }
    }
    cv_.notify_all();
}

void GatewayAiClient::Disconnect() {
    stop_ = true;
    turnStop_ = true;
    ready_ = false;
    if (cancelEvent_)
        SetEvent(static_cast<HANDLE>(cancelEvent_));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pendingTurns_.clear();
        for (auto &[id, waiter] : toolWaiters_) {
            (void)id;
            if (!waiter.done) {
                waiter.done = true;
                waiter.success = false;
                waiter.result = {{"error", "Gateway disconnected"}};
            }
        }
    }
    cv_.notify_all();
}

void GatewayAiClient::Shutdown() {
    Disconnect();
    if (worker_.joinable())
        worker_.join();
}

void GatewayAiClient::Emit(Json event) {
    Event cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = event_;
    }
    if (cb)
        cb(std::move(event));
}

static std::string NewGatewayConversationId() {
    GUID guid{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, text, 40)) return {};
    return "gw-conv-" + WideToMultiByte(text, CP_UTF8);
}

void GatewayAiClient::TouchConversationLocked(const std::string &conversationId) {
    if (conversationId.empty())
        return;
    historyOrder_.erase(std::remove(historyOrder_.begin(), historyOrder_.end(), conversationId), historyOrder_.end());
    historyOrder_.push_back(conversationId);
    while (histories_.size() > kMaxCachedConversations && !historyOrder_.empty()) {
        bool evicted = false;
        for (auto it = historyOrder_.begin(); it != historyOrder_.end(); ++it) {
            const std::string &cand = *it;
            if (cand == activeConversationId_ || cand == conversationId)
                continue;
            const bool queued = std::any_of(pendingTurns_.begin(), pendingTurns_.end(),
                                            [&](const PendingTurn &t) { return t.conversationId == cand; });
            if (queued)
                continue;
            histories_.erase(cand);
            historyOrder_.erase(it);
            evicted = true;
            break;
        }
        if (!evicted)
            break;
    }
}

std::string GatewayAiClient::NewConversation(const std::string & /*cwd*/, const std::string &model) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto id = NewGatewayConversationId();
    if (id.empty()) return {};
    activeConversationId_ = id;
    histories_[id].clear();
    TouchConversationLocked(id);
    if (!model.empty())
        defaultModel_ = model;
    return id;
}

std::string GatewayAiClient::RestoreConversation(const std::string &conversationId, const std::string &model) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto id = conversationId.empty() ? NewGatewayConversationId() : conversationId;
    if (id.empty()) return {};
    activeConversationId_ = id;
    histories_[id]; // Ensure entry exists (retain if cached in-process)
    TouchConversationLocked(id);
    if (!model.empty())
        defaultModel_ = model;
    return id;
}

std::string GatewayAiClient::StartTask(const std::string &conversationId, const std::string &text,
                                       const std::string &model, const std::string &effort,
                                       const std::vector<std::string> &imageDataUrls) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || stop_)
        return {};
    turnStop_ = false;
    if (cancelEvent_)
        ResetEvent(static_cast<HANDLE>(cancelEvent_));
    PendingTurn turn;
    turn.isCompact = false;
    turn.conversationId = conversationId.empty() ? activeConversationId_ : conversationId;
    if (turn.conversationId.empty()) {
        turn.conversationId = NewGatewayConversationId();
        if (turn.conversationId.empty()) return {};
        activeConversationId_ = turn.conversationId;
    }
    TouchConversationLocked(turn.conversationId);
    turn.taskId = "gw-turn-" + std::to_string(nextTurnSeq_++);
    turn.text = text;
    turn.model = !model.empty() ? model : (!defaultModel_.empty() ? defaultModel_ : (!models_.empty() ? models_.front().id : "gpt-6.2-sol"));
    turn.effort = effort;
    turn.imageDataUrls = imageDataUrls;
    const std::string taskId = turn.taskId;
    pendingTurns_.push_back(std::move(turn));
    cv_.notify_all();
    return taskId;
}

std::string GatewayAiClient::CompactConversation(const std::string &conversationId, const std::string &model) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || stop_)
        return {};
    const std::string cid = conversationId.empty() ? activeConversationId_ : conversationId;
    if (cid.empty())
        return {};
    turnStop_ = false;
    if (cancelEvent_)
        ResetEvent(static_cast<HANDLE>(cancelEvent_));
    TouchConversationLocked(cid);
    PendingTurn turn;
    turn.isCompact = true;
    turn.conversationId = cid;
    turn.taskId = "gw-compact-" + std::to_string(nextTurnSeq_++);
    turn.model = !model.empty() ? model : (!defaultModel_.empty() ? defaultModel_ : (!models_.empty() ? models_.front().id : "gpt-6.2-sol"));
    const std::string taskId = turn.taskId;
    pendingTurns_.push_back(std::move(turn));
    cv_.notify_all();
    return taskId;
}

bool GatewayAiClient::ReplyTool(const Json &requestId, const Json &result, bool success) {
    const std::string key = requestId.dump();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || stop_)
        return false;
    auto it = toolWaiters_.find(key);
    if (it == toolWaiters_.end())
        return false;
    it->second.done = true;
    it->second.success = success;
    it->second.result = result;
    cv_.notify_all();
    return true;
}

std::vector<GatewayModelInfo> GatewayAiClient::Models() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return models_;
}

std::string GatewayAiClient::DefaultModel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!defaultModel_.empty())
        return defaultModel_;
    if (!models_.empty())
        return models_.front().id;
    return "gpt-6.2-sol";
}

Json GatewayAiClient::BuildToolsForResponses() {
    Json tools = Json::array();
    for (const auto &t : AllDynamicTools()) {
        const auto name = t.value("name", std::string());
        if (name.empty() || !ShouldExposeDynamicToolToGateway(name))
            continue;
        Json params = t.value("inputSchema", Json{{"type", "object"}, {"properties", Json::object()}});
        if (!params.contains("properties"))
            params["properties"] = Json::object();
        tools.push_back({{"type", "function"},
                         {"name", name},
                         {"description", t.value("description", std::string())},
                         {"parameters", std::move(params)}});
    }
    return tools;
}

Json GatewayAiClient::BuildToolsForChatCompletions() {
    Json tools = Json::array();
    for (const auto &t : AllDynamicTools()) {
        const auto name = t.value("name", std::string());
        if (name.empty() || !ShouldExposeDynamicToolToGateway(name))
            continue;
        Json params = t.value("inputSchema", Json{{"type", "object"}, {"properties", Json::object()}});
        if (!params.contains("properties"))
            params["properties"] = Json::object();
        tools.push_back({{"type", "function"},
                         {"function",
                          {{"name", name},
                           {"description", t.value("description", std::string())},
                           {"parameters", std::move(params)}}}});
    }
    return tools;
}

bool GatewayAiClient::ShouldFallbackToChatCompletions(unsigned long statusCode, const std::string &responseBody) {
    if (statusCode == 404 || statusCode == 405 || statusCode == 501)
        return true;
    if (statusCode == 400 || statusCode == 422) {
        const std::string lower = ToLowerAscii(responseBody);
        return lower.find("unsupported") != std::string::npos ||
               lower.find("not implemented") != std::string::npos ||
               lower.find("unknown endpoint") != std::string::npos ||
               lower.find("invalid url") != std::string::npos ||
               lower.find("unrecognized request url") != std::string::npos ||
               lower.find("no route") != std::string::npos;
    }
    return false;
}

const std::vector<int> &GatewayAiClient::DefaultRetryDelaysSec() {
    static const std::vector<int> kDelays = {30, 60, 90, 180, 180};
    return kDelays;
}

bool GatewayAiClient::IsContextOverflowError(unsigned long statusCode, const std::string &errorMessage) {
    if (statusCode != 0 && statusCode != 400 && statusCode != 413 && statusCode != 422)
        return false;
    const std::string lower = ToLowerAscii(errorMessage);
    static const char *const kMarkers[] = {
        "context_length_exceeded", "maximum context length", "context window",
        "too many tokens", "token limit", "context length", "prompt is too long",
        "input is too long", "exceeds the model", "exceeds the context",
        "payload too large", "request entity too large", "reduce the length"
    };
    for (const char *marker : kMarkers) {
        if (lower.find(marker) != std::string::npos)
            return true;
    }
    return statusCode == 413;
}

size_t GatewayAiClient::ComputeAutoCompactBudgetBytes(size_t contextTokens) {
    if (contextTokens == 0)
        return kDefaultAutoCompactBudgetBytes;
    const size_t reserveTokens = (std::min)(contextTokens / 4, static_cast<size_t>(24576));
    size_t usableTokens = contextTokens > reserveTokens ? (contextTokens - reserveTokens) : (contextTokens / 2);
    usableTokens = (std::min)(usableTokens, static_cast<size_t>(2000000));
    // Conservative ~1.6 bytes/token effective budget so mixed UTF-8 Chinese + English logs + tool schemas
    // use ~55-65% of the model context window without risking overflow or extreme prefill latency.
    const size_t computed = (usableTokens / 5) * 8;
    if (computed < kMinAutoCompactBudgetBytes)
        return kMinAutoCompactBudgetBytes;
    if (computed > kMaxAutoCompactBudgetBytes)
        return kMaxAutoCompactBudgetBytes;
    return computed;
}

size_t GatewayAiClient::EffectiveAutoCompactBudgetBytes(const std::string &modelId) const {
    if (autoCompactBudgetOverrideSet_.load())
        return autoCompactBudgetOverrideBytes_.load();
    size_t contextTokens = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::string target = !modelId.empty() ? modelId : defaultModel_;
        for (const auto &m : models_) {
            if (!target.empty() && m.id == target) {
                contextTokens = m.contextTokens;
                break;
            }
        }
        if (contextTokens == 0 && target.empty() && !models_.empty())
            contextTokens = models_.front().contextTokens;
    }
    return ComputeAutoCompactBudgetBytes(contextTokens);
}

std::vector<GatewayModelInfo> GatewayAiClient::ParseModelsPayload(const std::string &body, std::string &errorOut) {
    errorOut.clear();
    const auto parsed = Json::parse(body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        errorOut = u8"网关 /models 返回非 JSON 格式";
        return {};
    }
    if (!parsed.contains("data") || !parsed["data"].is_array()) {
        if (parsed.contains("error")) {
            errorOut = ExtractGatewayErrorMessage(0, body);
        } else {
            errorOut = u8"网关 /models 响应缺少 data 数组";
        }
        return {};
    }
    auto readContextTokens = [](const Json &obj, const char *key) -> size_t {
        if (!obj.is_object() || !obj.contains(key))
            return 0;
        const auto &v = obj[key];
        uint64_t val = 0;
        if (v.is_number_unsigned()) {
            val = v.get<uint64_t>();
        } else if (v.is_number_integer()) {
            const auto signedVal = v.get<int64_t>();
            if (signedVal > 0)
                val = static_cast<uint64_t>(signedVal);
        } else if (v.is_string()) {
            const std::string s = TrimAscii(v.get<std::string>());
            if (!s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
                try {
                    val = std::stoull(s);
                } catch (...) {
                    val = 0;
                }
            }
        }
        if (val < 1024)
            return 0;
        return static_cast<size_t>((std::min)(val, static_cast<uint64_t>(16000000)));
    };
    auto extractContextTokens = [&](const Json &item) -> size_t {
        static const char *const kDirectKeys[] = {
            "context_length", "max_model_len", "context_window",
            "max_context_length", "max_input_tokens", "input_token_limit"
        };
        for (const char *key : kDirectKeys) {
            if (const size_t n = readContextTokens(item, key); n > 0)
                return n;
        }
        if (item.contains("meta") && item["meta"].is_object()) {
            if (const size_t n = readContextTokens(item["meta"], "n_ctx"); n > 0)
                return n;
            if (const size_t n = readContextTokens(item["meta"], "context_length"); n > 0)
                return n;
        }
        if (item.contains("top_provider") && item["top_provider"].is_object()) {
            if (const size_t n = readContextTokens(item["top_provider"], "context_length"); n > 0)
                return n;
        }
        if (item.contains("limits") && item["limits"].is_object()) {
            if (const size_t n = readContextTokens(item["limits"], "context"); n > 0)
                return n;
        }
        return 0;
    };
    std::vector<GatewayModelInfo> list;
    for (const auto &item : parsed["data"]) {
        if (!item.is_object())
            continue;
        std::string id = item.value("id", item.value("model", std::string()));
        if (id.empty())
            continue;
        std::string label = item.value("displayName", item.value("display_name", item.value("name", id)));
        if (label.empty())
            label = id;
        const size_t contextTokens = extractContextTokens(item);
        list.push_back({std::move(id), std::move(label), contextTokens});
    }
    return list;
}

bool GatewayAiClient::WaitForToolReply(const std::string &reqKey, Json &resultOut, bool &successOut) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] {
        if (stop_ || turnStop_)
            return true;
        auto it = toolWaiters_.find(reqKey);
        return it != toolWaiters_.end() && it->second.done;
    });
    auto it = toolWaiters_.find(reqKey);
    if (stop_ || turnStop_ || it == toolWaiters_.end() || !it->second.done) {
        if (it != toolWaiters_.end())
            toolWaiters_.erase(it);
        return false;
    }
    resultOut = std::move(it->second.result);
    successOut = it->second.success;
    toolWaiters_.erase(it);
    return true;
}

Json GatewayAiClient::BuildResponsesPayload(const PendingTurn &turn, const std::vector<HistoryItem> &history, bool disableTools,
                                            const std::string &overrideSystem, const std::string &extraDirective) const {
    Json input = Json::array();
    for (const auto &item : history) {
        switch (item.kind) {
        case HistoryItem::Kind::UserMessage:
            if (item.imageDataUrls.empty()) {
                input.push_back({{"role", "user"}, {"content", item.text}});
            } else {
                Json parts = Json::array();
                parts.push_back({{"type", "input_text"}, {"text", item.text}});
                for (const auto &url : item.imageDataUrls)
                    parts.push_back({{"type", "input_image"}, {"image_url", url}});
                input.push_back({{"role", "user"}, {"content", std::move(parts)}});
            }
            break;
        case HistoryItem::Kind::AssistantMessage:
            input.push_back({{"role", "assistant"}, {"content", item.text}});
            break;
        case HistoryItem::Kind::ToolCall:
            input.push_back({{"type", "function_call"},
                             {"call_id", item.callId},
                             {"name", item.toolName},
                             {"arguments", item.argumentsJson}});
            break;
        case HistoryItem::Kind::ToolResult:
            input.push_back({{"type", "function_call_output"},
                             {"call_id", item.callId},
                             {"output", item.outputJson}});
            break;
        }
    }
    if (!extraDirective.empty()) {
        input.push_back({{"role", "user"}, {"content", extraDirective}});
    } else if (disableTools) {
        input.push_back({{"role", "user"},
                         {"content", u8"[系统提示] 本轮工具调用次数已达上限（已保留全部工具输出）。请不再调用工具，直接用简洁中文向用户汇报已完成操作、实际证据、卡点原因与建议下一步。"}});
    }
    Json payload = {{"model", turn.model},
                    {"instructions", overrideSystem.empty() ? GatewaySystemInstructions() : overrideSystem},
                    {"input", std::move(input)},
                    {"stream", true},
                    {"store", false}};
    if (!disableTools) {
        payload["tools"] = BuildToolsForResponses();
        payload["tool_choice"] = "auto";
    }
    if (!turn.effort.empty())
        payload["reasoning"] = {{"effort", turn.effort}};
    return payload;
}

Json GatewayAiClient::BuildChatCompletionsPayload(const PendingTurn &turn, const std::vector<HistoryItem> &history, bool disableTools,
                                                  const std::string &overrideSystem, const std::string &extraDirective) const {
    Json messages = Json::array();
    messages.push_back({{"role", "system"}, {"content", overrideSystem.empty() ? GatewaySystemInstructions() : overrideSystem}});
    for (size_t i = 0; i < history.size(); ++i) {
        const auto &item = history[i];
        if (item.kind == HistoryItem::Kind::UserMessage) {
            if (item.imageDataUrls.empty()) {
                messages.push_back({{"role", "user"}, {"content", item.text}});
            } else {
                Json parts = Json::array();
                parts.push_back({{"type", "text"}, {"text", item.text}});
                for (const auto &url : item.imageDataUrls)
                    parts.push_back({{"type", "image_url"}, {"image_url", {{"url", url}}}});
                messages.push_back({{"role", "user"}, {"content", std::move(parts)}});
            }
        } else if (item.kind == HistoryItem::Kind::AssistantMessage) {
            Json toolCalls = Json::array();
            while (i + 1 < history.size() && history[i + 1].kind == HistoryItem::Kind::ToolCall) {
                ++i;
                toolCalls.push_back({{"id", history[i].callId},
                                     {"type", "function"},
                                     {"function", {{"name", history[i].toolName}, {"arguments", history[i].argumentsJson}}}});
            }
            Json msg = {{"role", "assistant"}};
            msg["content"] = item.text.empty() && !toolCalls.empty() ? Json(nullptr) : Json(item.text);
            if (!toolCalls.empty())
                msg["tool_calls"] = std::move(toolCalls);
            messages.push_back(std::move(msg));
        } else if (item.kind == HistoryItem::Kind::ToolCall) {
            Json toolCalls = Json::array();
            toolCalls.push_back({{"id", item.callId},
                                 {"type", "function"},
                                 {"function", {{"name", item.toolName}, {"arguments", item.argumentsJson}}}});
            while (i + 1 < history.size() && history[i + 1].kind == HistoryItem::Kind::ToolCall) {
                ++i;
                toolCalls.push_back({{"id", history[i].callId},
                                     {"type", "function"},
                                     {"function", {{"name", history[i].toolName}, {"arguments", history[i].argumentsJson}}}});
            }
            messages.push_back({{"role", "assistant"}, {"content", nullptr}, {"tool_calls", std::move(toolCalls)}});
        } else if (item.kind == HistoryItem::Kind::ToolResult) {
            messages.push_back({{"role", "tool"}, {"tool_call_id", item.callId}, {"content", item.outputJson}});
        }
    }
    if (!extraDirective.empty()) {
        messages.push_back({{"role", "user"}, {"content", extraDirective}});
    } else if (disableTools) {
        messages.push_back({{"role", "user"},
                            {"content", u8"[系统提示] 本轮工具调用次数已达上限（已保留全部工具输出）。请不再调用工具，直接用简洁中文向用户汇报已完成操作、实际证据、卡点原因与建议下一步。"}});
    }
    Json payload = {{"model", turn.model},
                    {"messages", std::move(messages)},
                    {"stream", true}};
    if (!disableTools) {
        payload["tools"] = BuildToolsForChatCompletions();
        payload["tool_choice"] = "auto";
    }
    if (!turn.effort.empty())
        payload["reasoning_effort"] = turn.effort;
    return payload;
}

void GatewayAiClient::WorkerMain(ServerSettings settings) {
    std::wstring error;
    if (!ValidateServer(settings, error)) {
        Emit({{"event", "error"}, {"category", "connection"}, {"message", WideToMultiByte(error, CP_UTF8)}});
        return;
    }

    const ParsedEndpointUrl endpoint = ParseBaseUrl(settings.gatewayBaseUrl);
    const std::string apiKeyUtf8 = WideToMultiByte(settings.gatewayApiKey, CP_UTF8);
    const std::wstring authHeader = L"Authorization: Bearer " +
        MultiByteToWide(reinterpret_cast<const uint8_t *>(apiKeyUtf8.data()), apiKeyUtf8.size(), CP_UTF8) +
        L"\r\nAccept: application/json\r\nCache-Control: no-cache\r\n";

    Emit({{"event", "status"}, {"message", u8"正在连接 API 网关并查询可用模型…"}});
    {
        constexpr int kConnectRetryDelaysSec[] = {3, 6};
        DWORD status = 0;
        std::string body;
        std::string transportErr;
        for (size_t attempt = 0;; ++attempt) {
            status = 0;
            body.clear();
            transportErr.clear();
            bool retryable = false;
            try {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                InternetHandle connection(WinHttpConnect(SharedGatewaySession(endpoint.secure), endpoint.host.c_str(), endpoint.port, 0));
                AsyncGatewayRequest req(connection.value, L"GET", endpoint.basePath + L"/models", endpoint.secure);
                DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_KEEP_ALIVE;
                WinHttpSetOption(req.Get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled));

                const HANDLE hCancel = static_cast<HANDLE>(cancelEvent_);
                req.Send(authHeader, {}, hCancel, stop_, nullptr, deadline);
                req.Receive(hCancel, stop_, nullptr, deadline);
                status = req.StatusCode();
                for (;;) {
                    const DWORD count = req.Read(hCancel, stop_, nullptr, deadline);
                    if (!count)
                        break;
                    if (body.size() + count > (status >= 400 ? kMaxErrorBodyBytes : kMaxModelsBodyBytes)) {
                        if (status >= 400)
                            break;
                        throw std::runtime_error(u8"网关 /models 响应体超出大小限制");
                    }
                    body.append(req.Bytes(), count);
                }
                retryable = IsRetryableHttpStatus(status);
            } catch (const GatewayTransportError &err) {
                transportErr = err.what();
                retryable = IsRetryableWinHttpError(err.code);
            }
            if (status == 200 || !retryable || attempt >= sizeof(kConnectRetryDelaysSec) / sizeof(kConnectRetryDelaysSec[0]))
                break;
            const int waitSec = kConnectRetryDelaysSec[attempt];
            Emit({{"event", "status"},
                  {"message", u8"网关连接波动，第 " + std::to_string(attempt + 1) + "/2 次重试（等待 " + std::to_string(waitSec) + u8" 秒）…"}});
            std::unique_lock<std::mutex> lock(mutex_);
            if (cv_.wait_for(lock, std::chrono::seconds(waitSec), [this] { return stop_.load(); }))
                throw CancelledException();
        }
        if (!transportErr.empty()) {
            Emit({{"event", "error"}, {"category", "connection"}, {"message", transportErr}});
            return;
        }
        if (status != 200) {
            const std::string msg = ExtractGatewayErrorMessage(status, body);
            Emit({{"event", "error"},
                  {"category", (status == 401 || status == 403) ? "authentication" : "connection"},
                  {"message", msg}});
            return;
        }
        std::string parseErr;
        auto parsedModels = ParseModelsPayload(body, parseErr);
        if (!parseErr.empty()) {
            Emit({{"event", "error"}, {"category", "connection"}, {"message", parseErr}});
            return;
        }
        std::string selectedModel = WideToMultiByte(settings.gatewayModel, CP_UTF8);
        if (selectedModel.empty() && !parsedModels.empty())
            selectedModel = parsedModels.front().id;

        Json modelsJson = Json::array();
        for (const auto &m : parsedModels) {
            Json entry = {{"id", m.id}, {"label", m.label}, {"reasoning", true}};
            if (m.contextTokens > 0)
                entry["contextLength"] = m.contextTokens;
            modelsJson.push_back(std::move(entry));
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            models_ = std::move(parsedModels);
            defaultModel_ = selectedModel;
        }
        ready_ = true;
        Emit({{"event", "ready"},
              {"models", std::move(modelsJson)},
              {"defaultModel", selectedModel}});
    }

    for (;;) {
        PendingTurn nextTurn;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return stop_.load() || !pendingTurns_.empty(); });
            if (stop_)
                break;
            nextTurn = std::move(pendingTurns_.front());
            pendingTurns_.pop_front();
        }
        if (nextTurn.isCompact)
            RunCompactTurn(settings, nextTurn);
        else
            RunTurn(settings, nextTurn);
    }
}

void GatewayAiClient::RunCompactTurn(const ServerSettings &settings, const PendingTurn &turn) {
    RunTurn(settings, turn);
}

void GatewayAiClient::RunTurn(const ServerSettings &settings, const PendingTurn &turn) {
    const ParsedEndpointUrl endpoint = ParseBaseUrl(settings.gatewayBaseUrl);
    const std::string apiKeyUtf8 = WideToMultiByte(settings.gatewayApiKey, CP_UTF8);
    const std::wstring headers =
        L"Authorization: Bearer " +
        MultiByteToWide(reinterpret_cast<const uint8_t *>(apiKeyUtf8.data()), apiKeyUtf8.size(), CP_UTF8) +
        L"\r\nContent-Type: application/json; charset=utf-8\r\nAccept: text/event-stream, application/json\r\nCache-Control: no-cache\r\n";

    auto estimateHistoryBytesRange = [](const std::vector<HistoryItem> &items, size_t beginIndex, size_t endIndex) -> size_t {
        size_t total = 0;
        const size_t cappedEnd = (std::min)(endIndex, items.size());
        for (size_t i = beginIndex; i < cappedEnd; ++i) {
            const auto &it = items[i];
            total += 64 + it.text.size() + it.toolName.size() + it.argumentsJson.size() + it.outputJson.size();
            total += it.imageDataUrls.size() * 4096;
        }
        return total;
    };

    auto estimateHistoryBytes = [&](const std::vector<HistoryItem> &items) -> size_t {
        return estimateHistoryBytesRange(items, 0, items.size());
    };

    auto findUserTurns = [](const std::vector<HistoryItem> &items) -> std::vector<size_t> {
        std::vector<size_t> idx;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind == HistoryItem::Kind::UserMessage)
                idx.push_back(i);
        }
        return idx;
    };

    auto buildCompactTranscript = [](const std::vector<HistoryItem> &items, size_t endIndex) -> std::string {
        std::vector<std::string> blocks;
        blocks.reserve(endIndex);
        for (size_t i = 0; i < endIndex && i < items.size(); ++i) {
            const auto &it = items[i];
            std::string entry;
            switch (it.kind) {
            case HistoryItem::Kind::UserMessage:
                entry = std::string(u8"[用户]\n") + TruncateMiddleText(it.text, 4096);
                break;
            case HistoryItem::Kind::AssistantMessage:
                entry = std::string(u8"[助手]\n") + TruncateMiddleText(it.text, 4096);
                break;
            case HistoryItem::Kind::ToolCall:
                entry = std::string(u8"[工具调用 ") + it.toolName + "]\n" +
                        TruncateMiddleText(it.argumentsJson, 1024);
                break;
            case HistoryItem::Kind::ToolResult:
                entry = std::string(u8"[工具结果]\n") + TruncateMiddleText(it.outputJson, kCompactToolItemCapBytes);
                break;
            }
            blocks.push_back(std::move(entry));
        }
        // Keep the newest entries if total exceeds transcript cap.
        size_t startBlock = blocks.size();
        size_t acc = 0;
        while (startBlock > 0) {
            const size_t nextSize = blocks[startBlock - 1].size() + 2;
            if (acc + nextSize > kCompactTranscriptCapBytes && startBlock < blocks.size())
                break;
            acc += nextSize;
            --startBlock;
        }
        std::string out;
        out.reserve(acc + 128);
        if (startBlock > 0)
            out += u8"（更早的历史记录已按预算省略，请重点整合以下历史内容）\n\n";
        for (size_t i = startBlock; i < blocks.size(); ++i) {
            out += blocks[i];
            out += "\n\n";
        }
        return out;
    };

    std::vector<HistoryItem> history;
    size_t turnStartSize = 0;
    size_t lastCleanEnd = 0;
    if (!turn.isCompact) {
        std::lock_guard<std::mutex> lock(mutex_);
        TouchConversationLocked(turn.conversationId);
        auto &convHistory = histories_[turn.conversationId];
        turnStartSize = convHistory.size();
        lastCleanEnd = turnStartSize;
        HistoryItem userItem;
        userItem.kind = HistoryItem::Kind::UserMessage;
        userItem.text = turn.text;
        userItem.imageDataUrls = turn.imageDataUrls;
        convHistory.push_back(std::move(userItem));
        history = convHistory;
    } else {
        std::lock_guard<std::mutex> lock(mutex_);
        TouchConversationLocked(turn.conversationId);
        history = histories_[turn.conversationId];
    }

    auto rollbackIncompleteTurn = [&](bool interrupted) {
        if (turn.isCompact)
            return;
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = histories_.find(turn.conversationId);
        if (it == histories_.end())
            return;
        auto &convHistory = it->second;
        if (lastCleanEnd <= turnStartSize) {
            if (convHistory.size() > turnStartSize)
                convHistory.resize(turnStartSize);
        } else {
            if (convHistory.size() > lastCleanEnd)
                convHistory.resize(lastCleanEnd);
            HistoryItem closing;
            closing.kind = HistoryItem::Kind::AssistantMessage;
            closing.text = interrupted
                ? u8"[本轮已由用户中途停止；以上工具操作已执行，请等待用户的新指令，不要继续未完成的旧任务。]"
                : u8"[本轮请求异常中断；以上工具操作已执行。]";
            convHistory.push_back(std::move(closing));
        }
        history = convHistory;
    };

    Emit({{"event", "taskStarted"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});

    const HANDLE hCancel = static_cast<HANDLE>(cancelEvent_);
    using Clock = std::chrono::steady_clock;
    bool promptAccepted = false;
    auto executeRound = [&](bool useChatCompletions, int roundIndex, Clock::time_point retryDeadline,
                            bool disableTools = false, bool emitStreaming = true,
                            const std::vector<HistoryItem> *customHistory = nullptr,
                            const std::string &overrideSystem = {},
                            const std::string &extraDirective = {}) -> RoundOutcome {
        RoundOutcome outcome;
        const auto &activeHistory = customHistory ? *customHistory : history;
        const std::wstring path = endpoint.basePath + (useChatCompletions ? L"/chat/completions" : L"/responses");
        const std::string bodyStr = (useChatCompletions
            ? BuildChatCompletionsPayload(turn, activeHistory, disableTools, overrideSystem, extraDirective)
            : BuildResponsesPayload(turn, activeHistory, disableTools, overrideSystem, extraDirective)).dump();
        const auto deadline = (std::min)(Clock::now() + std::chrono::minutes(10), retryDeadline);

        InternetHandle connection(WinHttpConnect(SharedGatewaySession(endpoint.secure), endpoint.host.c_str(), endpoint.port, 0));
        AsyncGatewayRequest req(connection.value, L"POST", path, endpoint.secure);
        DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_KEEP_ALIVE;
        WinHttpSetOption(req.Get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled));

        try {
            req.Send(headers, bodyStr, hCancel, stop_, &turnStop_, deadline);
            req.Receive(hCancel, stop_, &turnStop_, deadline);
        } catch (const GatewayTransportError& error) {
            outcome.failed = true;
            outcome.errorMessage = error.what();
            outcome.retryableTransport = IsRetryableWinHttpError(error.code);
            return outcome;
        }
        const DWORD status = req.StatusCode();
        const std::string contentType = req.ContentType();

        if (status >= 400) {
            outcome.httpStatus = status;
            wchar_t retryHeader[96]{};
            DWORD headerBytes = sizeof(retryHeader);
            if (WinHttpQueryHeaders(req.Get(), WINHTTP_QUERY_CUSTOM, L"Retry-After", retryHeader, &headerBytes,
                                    WINHTTP_NO_HEADER_INDEX)) {
                wchar_t* end = nullptr;
                const auto seconds = wcstoul(retryHeader, &end, 10);
                if (end != retryHeader && !*end) outcome.retryAfter = (std::min)(seconds, 301UL);
                else {
                    SYSTEMTIME when{}, now{};
                    FILETIME whenFile{}, nowFile{};
                    GetSystemTime(&now);
                    if (WinHttpTimeToSystemTime(retryHeader, &when) && SystemTimeToFileTime(&when, &whenFile) &&
                        SystemTimeToFileTime(&now, &nowFile)) {
                        const ULARGE_INTEGER target{{whenFile.dwLowDateTime, whenFile.dwHighDateTime}};
                        const ULARGE_INTEGER current{{nowFile.dwLowDateTime, nowFile.dwHighDateTime}};
                        if (target.QuadPart > current.QuadPart)
                            outcome.retryAfter = static_cast<DWORD>((std::min)(301ULL,
                                (target.QuadPart - current.QuadPart + 9999999) / 10000000));
                    }
                }
            }
            std::string errBody;
            for (;;) {
                const DWORD count = req.Read(hCancel, stop_, &turnStop_, deadline);
                if (!count)
                    break;
                errBody.append(req.Bytes(), count);
                if (errBody.size() >= kMaxErrorBodyBytes)
                    break;
            }
            if (!useChatCompletions && ShouldFallbackToChatCompletions(status, errBody)) {
                outcome.fallbackToChat = true;
                return outcome;
            }
            outcome.failed = true;
            outcome.errorMessage = ExtractGatewayErrorMessage(status, errBody);
            return outcome;
        }

        if (emitStreaming && !promptAccepted && status >= 200 && status < 300) {
            promptAccepted = true;
            Emit({{"event", "gatewayPromptAccepted"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});
        }
        const std::string msgId = turn.taskId + "-msg-" + std::to_string(roundIndex);
        const std::string thinkId = "thinking:" + turn.taskId + "-" + std::to_string(roundIndex);
        bool textStarted = false;
        bool streamDone = false;
        std::string rawBuffer;
        std::map<int, AccumulatedToolCall> chatCalls;
        std::vector<AccumulatedToolCall> responseCalls;

        auto findOrAddResponseCall = [&](const std::string &itemId, const std::string &callId) -> AccumulatedToolCall & {
            for (auto &tc : responseCalls) {
                if ((!itemId.empty() && tc.itemId == itemId) || (!callId.empty() && tc.callId == callId))
                    return tc;
            }
            responseCalls.push_back({itemId, callId, {}, {}});
            return responseCalls.back();
        };

        auto emitText = [&](const std::string &delta) {
            if (delta.empty())
                return;
            outcome.text += delta;
            if (!emitStreaming)
                return;
            if (!textStarted) {
                textStarted = true;
                Emit({{"event", "textStarted"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"messageId", msgId},
                      {"final", false}});
            }
            Emit({{"event", "textDelta"},
                  {"conversationId", turn.conversationId},
                  {"taskId", turn.taskId},
                  {"messageId", msgId},
                  {"text", delta}});
        };

        auto emitThink = [&](const std::string &delta) {
            if (delta.empty())
                return;
            outcome.thinking += delta;
            if (!emitStreaming)
                return;
            Emit({{"event", "thinkingDelta"},
                  {"conversationId", turn.conversationId},
                  {"taskId", turn.taskId},
                  {"messageId", thinkId},
                  {"text", delta}});
        };

        auto handleSseEvent = [&](const std::string &eventName, const std::string &dataStr) {
            if (dataStr == "[DONE]") {
                streamDone = true;
                return;
            }
            const auto j = Json::parse(dataStr, nullptr, false);
            if (j.is_discarded() || !j.is_object())
                return;
            if (j.contains("error") && !j["error"].is_null()) {
                outcome.hasStreamError = true;
                outcome.failed = true;
                outcome.errorMessage = ExtractGatewayErrorMessage(0, dataStr);
                return;
            }
            if (!useChatCompletions) {
                const std::string type = j.value("type", eventName);
                if (type == "response.output_text.delta") {
                    emitText(j.value("delta", std::string()));
                } else if (type == "response.reasoning_summary_text.delta" ||
                           type == "response.reasoning_text.delta" ||
                           type == "response.reasoning.delta") {
                    emitThink(j.value("delta", std::string()));
                } else if (type == "response.output_item.added" || type == "response.output_item.done") {
                    if (j.contains("item") && j["item"].is_object()) {
                        const auto &item = j["item"];
                        if (item.value("type", std::string()) == "function_call") {
                            const auto itemId = item.value("id", std::string());
                            const auto callId = item.value("call_id", std::string());
                            auto &tc = findOrAddResponseCall(itemId, callId);
                            if (!itemId.empty()) tc.itemId = itemId;
                            if (!callId.empty()) tc.callId = callId;
                            const auto name = item.value("name", std::string());
                            if (!name.empty()) tc.name = name;
                            const auto args = item.value("arguments", std::string());
                            if (!args.empty() && (type == "response.output_item.done" || tc.arguments.empty()))
                                tc.arguments = args;
                        }
                    }
                } else if (type == "response.function_call_arguments.delta") {
                    auto &tc = findOrAddResponseCall(j.value("item_id", std::string()), j.value("call_id", std::string()));
                    tc.arguments += j.value("delta", std::string());
                } else if (type == "response.function_call_arguments.done") {
                    auto &tc = findOrAddResponseCall(j.value("item_id", std::string()), j.value("call_id", std::string()));
                    const auto name = j.value("name", std::string());
                    if (!name.empty()) tc.name = name;
                    const auto args = j.value("arguments", std::string());
                    if (!args.empty()) tc.arguments = args;
                } else if (type == "response.failed") {
                    outcome.hasStreamError = true;
                    outcome.failed = true;
                    if (j.contains("response") && j["response"].is_object() && j["response"].contains("error"))
                        outcome.errorMessage = ExtractGatewayErrorMessage(0, Json{{"error", j["response"]["error"]}}.dump());
                    else
                        outcome.errorMessage = ExtractGatewayErrorMessage(0, dataStr);
                } else if (type == "response.completed" || type == "response.done") {
                    streamDone = true;
                    if (j.contains("response") && j["response"].is_object()) {
                        const auto &resp = j["response"];
                        if (resp.contains("output") && resp["output"].is_array()) {
                            for (const auto &outItem : resp["output"]) {
                                if (!outItem.is_object())
                                    continue;
                                const auto otype = outItem.value("type", std::string());
                                if (otype == "function_call") {
                                    const auto itemId = outItem.value("id", std::string());
                                    const auto callId = outItem.value("call_id", std::string());
                                    auto &tc = findOrAddResponseCall(itemId, callId);
                                    if (!itemId.empty()) tc.itemId = itemId;
                                    if (!callId.empty()) tc.callId = callId;
                                    if (tc.name.empty()) tc.name = outItem.value("name", std::string());
                                    if (tc.arguments.empty()) tc.arguments = outItem.value("arguments", std::string());
                                } else if (otype == "message" && outcome.text.empty() &&
                                           outItem.contains("content") && outItem["content"].is_array()) {
                                    for (const auto &c : outItem["content"]) {
                                        if (c.is_object() && c.value("type", std::string()) == "output_text")
                                            emitText(c.value("text", std::string()));
                                    }
                                }
                            }
                        }
                    }
                }
            } else {
                if (j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()) {
                    const auto &choice = j["choices"][0];
                    if (choice.is_object() && choice.contains("delta") && choice["delta"].is_object()) {
                        const auto &delta = choice["delta"];
                        if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string())
                            emitThink(delta["reasoning_content"].get<std::string>());
                        else if (delta.contains("reasoning") && delta["reasoning"].is_string())
                            emitThink(delta["reasoning"].get<std::string>());
                        if (delta.contains("content") && delta["content"].is_string())
                            emitText(delta["content"].get<std::string>());
                        if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                            for (const auto &tc : delta["tool_calls"]) {
                                if (!tc.is_object())
                                    continue;
                                const int idx = tc.value("index", 0);
                                auto &acc = chatCalls[idx];
                                if (tc.contains("id") && tc["id"].is_string() && !tc["id"].get_ref<const std::string &>().empty())
                                    acc.callId = tc["id"].get<std::string>();
                                if (tc.contains("function") && tc["function"].is_object()) {
                                    const auto &fn = tc["function"];
                                    if (fn.contains("name") && fn["name"].is_string())
                                        acc.name += fn["name"].get<std::string>();
                                    if (fn.contains("arguments") && fn["arguments"].is_string())
                                        acc.arguments += fn["arguments"].get<std::string>();
                                }
                            }
                        }
                    }
                }
            }
        };

        SseLineParser sse;
        const bool declaredSse = contentType.find("text/event-stream") != std::string::npos;
        try {
            for (;;) {
                const DWORD count = req.Read(hCancel, stop_, &turnStop_, deadline);
                if (!count)
                    break;
                if (!declaredSse && !sse.SawAnySse() && rawBuffer.size() < 2 * 1024 * 1024)
                    rawBuffer.append(req.Bytes(), count);
                sse.Feed(req.Bytes(), count, handleSseEvent);
                if (streamDone || outcome.hasStreamError)
                    break;
            }
        } catch (const GatewayTransportError &error) {
            outcome.failed = true;
            outcome.errorMessage = error.what();
            // Safe to retry before visible final text or tool calls have started (even if transient thinking began).
            outcome.retryableTransport = !textStarted && chatCalls.empty() && responseCalls.empty() &&
                IsRetryableWinHttpError(error.code);
            return outcome;
        }
        sse.Finish(handleSseEvent);

        if (!outcome.failed && !sse.SawAnySse() && !rawBuffer.empty()) {
            // Non-streaming JSON response fallback
            const auto j = Json::parse(rawBuffer, nullptr, false);
            if (!j.is_discarded() && j.is_object()) {
                if (j.contains("error") && !j["error"].is_null()) {
                    outcome.failed = true;
                    outcome.errorMessage = ExtractGatewayErrorMessage(status, rawBuffer);
                } else if (!useChatCompletions && j.contains("output") && j["output"].is_array()) {
                    for (const auto &outItem : j["output"]) {
                        if (!outItem.is_object()) continue;
                        const auto otype = outItem.value("type", std::string());
                        if (otype == "function_call") {
                            AccumulatedToolCall tc;
                            tc.itemId = outItem.value("id", std::string());
                            tc.callId = outItem.value("call_id", tc.itemId);
                            tc.name = outItem.value("name", std::string());
                            tc.arguments = outItem.value("arguments", std::string());
                            responseCalls.push_back(std::move(tc));
                        } else if (otype == "message" && outItem.contains("content") && outItem["content"].is_array()) {
                            for (const auto &c : outItem["content"]) {
                                if (c.is_object() && c.value("type", std::string()) == "output_text")
                                    emitText(c.value("text", std::string()));
                            }
                        }
                    }
                } else if (useChatCompletions && j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()) {
                    const auto &msg = j["choices"][0].value("message", Json::object());
                    if (msg.contains("reasoning_content") && msg["reasoning_content"].is_string())
                        emitThink(msg["reasoning_content"].get<std::string>());
                    if (msg.contains("content") && msg["content"].is_string())
                        emitText(msg["content"].get<std::string>());
                    if (msg.contains("tool_calls") && msg["tool_calls"].is_array()) {
                        int idx = 0;
                        for (const auto &tc : msg["tool_calls"]) {
                            if (!tc.is_object()) continue;
                            auto &acc = chatCalls[idx++];
                            acc.callId = tc.value("id", std::string());
                            if (tc.contains("function") && tc["function"].is_object()) {
                                acc.name = tc["function"].value("name", std::string());
                                acc.arguments = tc["function"].value("arguments", std::string());
                            }
                        }
                    }
                }
            }
        }

        if (useChatCompletions) {
            for (auto &[idx, tc] : chatCalls) {
                (void)idx;
                if (!tc.name.empty()) {
                    if (tc.callId.empty())
                        tc.callId = "call_" + std::to_string(roundIndex) + "_" + std::to_string(outcome.toolCalls.size() + 1);
                    outcome.toolCalls.push_back(std::move(tc));
                }
            }
        } else {
            for (auto &tc : responseCalls) {
                if (!tc.name.empty()) {
                    if (tc.callId.empty())
                        tc.callId = !tc.itemId.empty() ? tc.itemId : ("call_" + std::to_string(roundIndex) + "_" + std::to_string(outcome.toolCalls.size() + 1));
                    outcome.toolCalls.push_back(std::move(tc));
                }
            }
        }

        return outcome;
    };

    auto resolveRetryDelaysMs = [&]() -> std::vector<int> {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!retryDelaysMsOverride_.empty())
            return retryDelaysMsOverride_;
        std::vector<int> ms;
        for (int sec : DefaultRetryDelaysSec())
            ms.push_back(sec * 1000);
        return ms;
    };

    auto executeRoundWithRetry = [&](int roundIndex, bool disableTools = false, bool emitStreaming = true,
                                     const std::vector<HistoryItem> *customHistory = nullptr,
                                     const std::string &overrideSystem = {},
                                     const std::string &extraDirective = {}) -> RoundOutcome {
        const std::vector<int> delaysMs = resolveRetryDelaysMs();
        auto retryDeadline = Clock::time_point::max();
        RoundOutcome outcome;
        for (size_t retry = 0;; ++retry) {
            outcome = executeRound(useChatCompletionsFallback_, roundIndex, retryDeadline,
                                   disableTools, emitStreaming, customHistory, overrideSystem, extraDirective);
            if (!useChatCompletionsFallback_ && outcome.fallbackToChat) {
                useChatCompletionsFallback_ = true;
                outcome = executeRound(true, roundIndex, retryDeadline,
                                       disableTools, emitStreaming, customHistory, overrideSystem, extraDirective);
            }
            const bool retryable = outcome.failed && (outcome.retryableTransport || IsRetryableHttpStatus(outcome.httpStatus));
            if (!retryable || retry >= delaysMs.size() || stop_ || turnStop_)
                break;
            if (retry == 0)
                retryDeadline = Clock::now() + std::chrono::minutes(15);
            int waitMs = (std::max)(1, delaysMs[retry]);
            if (outcome.retryAfter > 0) {
                const int afterMs = static_cast<int>((std::min)(static_cast<DWORD>(301), outcome.retryAfter)) * 1000;
                waitMs = (std::max)(waitMs, afterMs);
            }
            const auto delay = std::chrono::milliseconds(waitMs);
            if (Clock::now() + delay >= retryDeadline)
                break;
            const int waitSec = (waitMs + 999) / 1000;
            const std::string detail = outcome.errorMessage.empty() ? std::string(u8"网关网络异常") : outcome.errorMessage;
            const std::string notice = u8"第 " + std::to_string(retry + 1) + "/" + std::to_string(delaysMs.size()) +
                                       u8" 次重试，等待 " + std::to_string(waitSec) + u8" 秒（" + detail + u8"）";
            Emit({{"event", "serviceError"},
                  {"conversationId", turn.conversationId},
                  {"taskId", turn.taskId},
                  {"willRetry", true},
                  {"retryAttempt", static_cast<int>(retry + 1)},
                  {"retryMax", static_cast<int>(delaysMs.size())},
                  {"retryDelaySec", waitSec},
                  {"message", notice}});
            std::unique_lock<std::mutex> lock(mutex_);
            if (cv_.wait_for(lock, delay, [this] { return stop_.load() || turnStop_.load(); }))
                break;
        }
        return outcome;
    };

    auto shrinkBulkyToolResultsInPlace = [&](size_t protectTailCount, size_t maxBytes, size_t &beforeOut, size_t &afterOut, size_t &shrunkCountOut) -> bool {
        beforeOut = 0;
        afterOut = 0;
        shrunkCountOut = 0;
        std::lock_guard<std::mutex> lock(mutex_);
        auto &convHistory = histories_[turn.conversationId];
        beforeOut = estimateHistoryBytes(convHistory);
        const size_t limit = convHistory.size() > protectTailCount ? convHistory.size() - protectTailCount : 0;
        for (size_t i = 0; i < limit; ++i) {
            if (convHistory[i].kind == HistoryItem::Kind::ToolResult && convHistory[i].outputJson.size() > maxBytes) {
                convHistory[i].outputJson = TruncateMiddleText(convHistory[i].outputJson, maxBytes);
                ++shrunkCountOut;
            }
        }
        history = convHistory;
        afterOut = estimateHistoryBytes(history);
        return shrunkCountOut > 0 && afterOut < beforeOut;
    };

    auto runCompactionPass = [&](size_t keepRecentTurns, bool allowLocalFallback, size_t targetPostBytes, std::string &errorOut) -> bool {
        errorOut.clear();
        const auto turnStarts = findUserTurns(history);
        size_t splitIndex = 0;
        if (turn.isCompact) {
            if (turnStarts.size() >= 3)
                splitIndex = turnStarts[turnStarts.size() - 2];
            else if (turnStarts.size() == 2)
                splitIndex = turnStarts[1];
            else if (turnStarts.size() == 1 && history.size() >= 2)
                splitIndex = history.size();
            else
                return true; // Nothing meaningful to compact yet.
        } else {
            if (turnStarts.size() > keepRecentTurns)
                splitIndex = turnStarts[turnStarts.size() - keepRecentTurns];
            if (splitIndex > turnStartSize)
                splitIndex = turnStartSize;
            // Anti-thrashing: if keeping the recent tail verbatim would still leave history near the
            // auto-compaction budget, fold older turns into the summary so post-compaction size drops
            // cleanly below targetPostBytes (~55% of autoBudget).
            if (targetPostBytes > 0 && turnStarts.size() > 1) {
                const size_t summaryReserve = (std::min)(kCompactSummaryReserveBytes, targetPostBytes / 3);
                auto tailWithSummary = [&](size_t idx) -> size_t {
                    return summaryReserve + estimateHistoryBytesRange(history, idx, history.size());
                };
                while (keepRecentTurns > 1 && (splitIndex == 0 || tailWithSummary(splitIndex) > targetPostBytes)) {
                    --keepRecentTurns;
                    if (turnStarts.size() > keepRecentTurns) {
                        splitIndex = turnStarts[turnStarts.size() - keepRecentTurns];
                        if (splitIndex > turnStartSize)
                            splitIndex = turnStartSize;
                    }
                }
            }
        }

        if (splitIndex == 0) {
            if (!allowLocalFallback)
                return false;
            // Single massive turn overflow: shrink bulky historical ToolResult outputs in-place.
            size_t beforeBytes = 0, afterBytes = 0, shrunkCount = 0;
            if (!shrinkBulkyToolResultsInPlace(2, 2048, beforeBytes, afterBytes, shrunkCount))
                return false;
            Emit({{"event", "contextCompacted"},
                  {"conversationId", turn.conversationId},
                  {"taskId", turn.taskId},
                  {"beforeBytes", beforeBytes},
                  {"afterBytes", afterBytes},
                  {"compactedItems", shrunkCount}});
            return true;
        }

        const size_t beforeBytes = estimateHistoryBytes(history);
        const std::string transcript = buildCompactTranscript(history, splitIndex);
        const std::vector<HistoryItem> emptyHistory;
        const std::string directive = std::string(u8"请将以下较早的工程对话压缩为结构化摘要：\n\n") + transcript;

        RoundOutcome summaryOutcome = executeRoundWithRetry(
            0, /*disableTools=*/true, /*emitStreaming=*/false, &emptyHistory, CompactSystemInstructions(), directive);

        std::string summaryText;
        if (!summaryOutcome.failed && !TrimAscii(summaryOutcome.text).empty()) {
            summaryText = TrimAscii(summaryOutcome.text);
        } else if (allowLocalFallback) {
            // Deterministic local fallback when overflow prevents even the summary call.
            summaryText = std::string(u8"（上下文超限触发本地精简摘要）\n") + TruncateMiddleText(transcript, 8192);
        } else {
            errorOut = summaryOutcome.errorMessage.empty() ? std::string(u8"上下文压缩未返回有效摘要") : summaryOutcome.errorMessage;
            return false;
        }

        size_t afterBytes = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto &convHistory = histories_[turn.conversationId];
            if (splitIndex > convHistory.size())
                splitIndex = convHistory.size();
            std::vector<HistoryItem> compacted;
            compacted.reserve(2 + (convHistory.size() - splitIndex));
            HistoryItem sumUser;
            sumUser.kind = HistoryItem::Kind::UserMessage;
            sumUser.text = std::string(u8"[系统上下文摘要 — 以下为本会话早期多轮对话压缩后的工程记忆，请基于此继续回答，不要重复询问已确认事实]\n\n") + summaryText;
            HistoryItem sumAsst;
            sumAsst.kind = HistoryItem::Kind::AssistantMessage;
            sumAsst.text = u8"已同步早期对话上下文摘要，将继续处理当前任务。";
            compacted.push_back(std::move(sumUser));
            compacted.push_back(std::move(sumAsst));
            for (size_t i = splitIndex; i < convHistory.size(); ++i)
                compacted.push_back(std::move(convHistory[i]));
            size_t newTurnStart = turnStartSize;
            size_t newLastClean = lastCleanEnd;
            if (!turn.isCompact) {
                newTurnStart = turnStartSize >= splitIndex ? (2 + (turnStartSize - splitIndex)) : 2;
                newLastClean = lastCleanEnd >= splitIndex ? (2 + (lastCleanEnd - splitIndex)) : newTurnStart;
                // If retained prior turns still contain bulky tool logs above targetPostBytes, middle-truncate them
                // without touching the active current turn.
                if (targetPostBytes > 0 && estimateHistoryBytes(compacted) > targetPostBytes) {
                    const size_t pruneLimit = (std::min)(newTurnStart, compacted.size());
                    for (size_t i = 2; i < pruneLimit; ++i) {
                        if (compacted[i].kind == HistoryItem::Kind::ToolResult &&
                            compacted[i].outputJson.size() > kRetainedToolResultCapBytes) {
                            compacted[i].outputJson = TruncateMiddleText(compacted[i].outputJson, kRetainedToolResultCapBytes);
                        }
                    }
                }
            }
            convHistory = std::move(compacted);
            history = convHistory;
            afterBytes = estimateHistoryBytes(history);
            if (!turn.isCompact) {
                turnStartSize = newTurnStart;
                lastCleanEnd = newLastClean;
            }
        }
        Emit({{"event", "contextCompacted"},
              {"conversationId", turn.conversationId},
              {"taskId", turn.taskId},
              {"beforeBytes", beforeBytes},
              {"afterBytes", afterBytes},
              {"compactedItems", splitIndex}});
        return true;
    };

    try {
        if (turn.isCompact) {
            Emit({{"event", "contextCompacting"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});
            std::string compactErr;
            const bool ok = runCompactionPass(/*keepRecentTurns=*/2, /*allowLocalFallback=*/false, /*targetPostBytes=*/0, compactErr);
            if (stop_ || turnStop_) {
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "interrupted"},
                      {"message", std::string()}});
                return;
            }
            if (!ok) {
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "failed"},
                      {"message", compactErr}});
                return;
            }
            Emit({{"event", "taskFinished"},
                  {"conversationId", turn.conversationId},
                  {"taskId", turn.taskId},
                  {"status", "completed"},
                  {"message", std::string()}});
            return;
        }

        // Preventive automatic compaction before Round 0 when history exceeds the model's dynamic budget.
        const size_t autoBudget = EffectiveAutoCompactBudgetBytes(turn.model);
        const size_t targetPostBytes = (autoBudget * kCompactTargetPostRatioNum) / kCompactTargetPostRatioDen;
        if (autoBudget > 0 && estimateHistoryBytes(history) >= autoBudget &&
            findUserTurns(history).size() > 1) {
            Emit({{"event", "contextCompacting"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});
            std::string compactErr;
            if (!runCompactionPass(kKeepRecentAutoTurns + 1, /*allowLocalFallback=*/false, targetPostBytes, compactErr) &&
                !stop_ && !turnStop_) {
                Emit({{"event", "contextCompactFailed"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"message", compactErr}});
            }
        }

        bool didOverflowCompact = false;
        int midTurnAutoCompactions = 0;
        for (int round = 0; round < kMaxToolRounds; ++round) {
            if (stop_ || turnStop_) {
                rollbackIncompleteTurn(true);
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "interrupted"},
                      {"message", std::string()}});
                return;
            }

            // Preventive mid-turn compaction when multi-round tool outputs push history over autoBudget.
            if (round > 0 && autoBudget > 0 && midTurnAutoCompactions < kMaxMidTurnAutoCompactions &&
                estimateHistoryBytes(history) >= autoBudget) {
                const bool hasPriorTurns = turnStartSize > 0 && findUserTurns(history).size() > 1;
                size_t potentialSavings = 0;
                const size_t shrinkLimit = history.size() > 4 ? history.size() - 4 : 0;
                for (size_t i = 0; i < shrinkLimit; ++i) {
                    if (history[i].kind == HistoryItem::Kind::ToolResult &&
                        history[i].outputJson.size() > kMidTurnToolResultCapBytes) {
                        potentialSavings += history[i].outputJson.size() - kMidTurnToolResultCapBytes;
                    }
                }
                if (hasPriorTurns || potentialSavings >= kMinMidTurnShrinkBytes) {
                    ++midTurnAutoCompactions;
                    Emit({{"event", "contextCompacting"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});
                    std::string midErr;
                    bool compactedAny = false;
                    if (hasPriorTurns) {
                        compactedAny = runCompactionPass(/*keepRecentTurns=*/1, /*allowLocalFallback=*/false, targetPostBytes, midErr);
                    }
                    if (!stop_ && !turnStop_ && estimateHistoryBytes(history) >= autoBudget) {
                        size_t bBefore = 0, bAfter = 0, shrunkCnt = 0;
                        if (shrinkBulkyToolResultsInPlace(4, kMidTurnToolResultCapBytes, bBefore, bAfter, shrunkCnt) &&
                            bBefore > bAfter && (bBefore - bAfter) >= kMinMidTurnShrinkBytes) {
                            if (!compactedAny) {
                                Emit({{"event", "contextCompacted"},
                                      {"conversationId", turn.conversationId},
                                      {"taskId", turn.taskId},
                                      {"beforeBytes", bBefore},
                                      {"afterBytes", bAfter},
                                      {"compactedItems", shrunkCnt}});
                            }
                            compactedAny = true;
                        }
                    }
                    if (!compactedAny && !stop_ && !turnStop_) {
                        Emit({{"event", "contextCompactFailed"},
                              {"conversationId", turn.conversationId},
                              {"taskId", turn.taskId},
                              {"message", midErr}});
                    }
                }
            }

            RoundOutcome outcome = executeRoundWithRetry(round);

            if (stop_ || turnStop_) {
                rollbackIncompleteTurn(true);
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "interrupted"},
                      {"message", std::string()}});
                return;
            }

            if (outcome.failed && !didOverflowCompact && IsContextOverflowError(outcome.httpStatus, outcome.errorMessage)) {
                didOverflowCompact = true;
                Emit({{"event", "contextCompacting"}, {"conversationId", turn.conversationId}, {"taskId", turn.taskId}});
                std::string compactErr;
                if (runCompactionPass(/*keepRecentTurns=*/2, /*allowLocalFallback=*/true, targetPostBytes, compactErr)) {
                    --round;
                    continue;
                }
                if (!stop_ && !turnStop_) {
                    Emit({{"event", "contextCompactFailed"},
                          {"conversationId", turn.conversationId},
                          {"taskId", turn.taskId},
                          {"message", compactErr}});
                }
            }

            if (outcome.failed) {
                rollbackIncompleteTurn(false);
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "failed"},
                      {"message", outcome.errorMessage}});
                return;
            }

            const std::string msgId = turn.taskId + "-msg-" + std::to_string(round);
            const bool hasTools = !outcome.toolCalls.empty();

            if (!outcome.text.empty()) {
                Emit({{"event", "textComplete"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"messageId", msgId},
                      {"text", outcome.text},
                      {"commentary", hasTools},
                      {"final", !hasTools}});
            }

            if (!hasTools) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    HistoryItem assistantItem;
                    assistantItem.kind = HistoryItem::Kind::AssistantMessage;
                    assistantItem.text = outcome.text;
                    histories_[turn.conversationId].push_back(std::move(assistantItem));
                    history = histories_[turn.conversationId];
                }
                Emit({{"event", "taskFinished"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"status", "completed"},
                      {"message", std::string()}});
                return;
            }

            // Record assistant commentary (if any) + tool calls into history
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto &convHistory = histories_[turn.conversationId];
                if (!outcome.text.empty()) {
                    HistoryItem assistantItem;
                    assistantItem.kind = HistoryItem::Kind::AssistantMessage;
                    assistantItem.text = outcome.text;
                    convHistory.push_back(std::move(assistantItem));
                }
                for (const auto &tc : outcome.toolCalls) {
                    HistoryItem callItem;
                    callItem.kind = HistoryItem::Kind::ToolCall;
                    callItem.callId = tc.callId;
                    callItem.toolName = tc.name;
                    callItem.argumentsJson = tc.arguments.empty() ? "{}" : tc.arguments;
                    convHistory.push_back(std::move(callItem));
                }
            }

            // Execute each tool call via AiPane -> ReplyTool callback sequentially
            for (const auto &tc : outcome.toolCalls) {
                if (stop_ || turnStop_) {
                    rollbackIncompleteTurn(true);
                    Emit({{"event", "taskFinished"},
                          {"conversationId", turn.conversationId},
                          {"taskId", turn.taskId},
                          {"status", "interrupted"},
                          {"message", std::string()}});
                    return;
                }

                Json parsedArgs = Json::object();
                if (!tc.arguments.empty()) {
                    auto p = Json::parse(tc.arguments, nullptr, false);
                    parsedArgs = p.is_discarded() ? Json(tc.arguments) : std::move(p);
                }

                Json reqId;
                std::string reqKey;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    reqId = "gw-tool-" + std::to_string(nextToolReqSeq_++);
                    reqKey = reqId.dump();
                    toolWaiters_[reqKey] = ToolWaiter{};
                }

                Emit({{"event", "serialToolRequest"},
                      {"requestId", reqId},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"callId", tc.callId},
                      {"tool", tc.name},
                      {"arguments", std::move(parsedArgs)}});

                Json toolResult;
                bool toolSuccess = false;
                if (!WaitForToolReply(reqKey, toolResult, toolSuccess)) {
                    rollbackIncompleteTurn(true);
                    Emit({{"event", "taskFinished"},
                          {"conversationId", turn.conversationId},
                          {"taskId", turn.taskId},
                          {"status", "interrupted"},
                          {"message", std::string()}});
                    return;
                }

                std::string outputStr = toolResult.dump();
                if (outputStr.size() > kMaxToolOutputBytes) {
                    TruncateUtf8Bytes(outputStr, kMaxToolOutputBytes, "...[truncated]");
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    HistoryItem resultItem;
                    resultItem.kind = HistoryItem::Kind::ToolResult;
                    resultItem.callId = tc.callId;
                    resultItem.outputJson = std::move(outputStr);
                    histories_[turn.conversationId].push_back(std::move(resultItem));
                    history = histories_[turn.conversationId];
                }
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                lastCleanEnd = histories_[turn.conversationId].size();
            }
        }

        // Give the model one final tool-less summary round so the user always sees
        // a clear explanation of progress and any unresolved blocker instead of an empty reply.
        if (!stop_ && !turnStop_) {
            RoundOutcome finalSummary = executeRoundWithRetry(kMaxToolRounds, /*disableTools=*/true, /*emitStreaming=*/true);
            if (!finalSummary.failed && !finalSummary.text.empty()) {
                Emit({{"event", "textComplete"},
                      {"conversationId", turn.conversationId},
                      {"taskId", turn.taskId},
                      {"messageId", turn.taskId + "-msg-" + std::to_string(kMaxToolRounds)},
                      {"text", finalSummary.text},
                      {"final", true}});
                std::lock_guard<std::mutex> lock(mutex_);
                HistoryItem assistantItem;
                assistantItem.kind = HistoryItem::Kind::AssistantMessage;
                assistantItem.text = finalSummary.text;
                histories_[turn.conversationId].push_back(std::move(assistantItem));
            } else {
                std::lock_guard<std::mutex> lock(mutex_);
                HistoryItem closing;
                closing.kind = HistoryItem::Kind::AssistantMessage;
                closing.text = u8"[本轮工具调用次数已达上限，已保留全部工具输出]";
                histories_[turn.conversationId].push_back(std::move(closing));
            }
        }

        Emit({{"event", "taskFinished"},
              {"conversationId", turn.conversationId},
              {"taskId", turn.taskId},
              {"status", "failed"},
              {"toolRoundLimit", true},
              {"message", u8"工具调用已达 " + std::to_string(kMaxToolRounds) + u8" 轮，已保留工具结果"}});
    } catch (const CancelledException &) {
        rollbackIncompleteTurn(true);
        Emit({{"event", "taskFinished"},
              {"conversationId", turn.conversationId},
              {"taskId", turn.taskId},
              {"status", "interrupted"},
              {"message", std::string()}});
    } catch (const std::exception &ex) {
        rollbackIncompleteTurn(false);
        Emit({{"event", "taskFinished"},
              {"conversationId", turn.conversationId},
              {"taskId", turn.taskId},
              {"status", "failed"},
              {"message", ex.what()}});
    }
}

} // namespace serialctl::ai

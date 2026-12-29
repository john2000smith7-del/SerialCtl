#pragma once
#include "AiProtocol.h"
#include "CodexClient.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace serialctl::ai {

struct GatewayModelInfo {
    std::string id;
    std::string label;
    size_t contextTokens = 0;
};

// Native WinHTTP OpenAI-compatible AI gateway client (Win7 SP1 compatible, TLS 1.2).
// Prefers POST <base_url>/responses (stream=true) and automatically falls back to
// POST <base_url>/chat/completions (stream=true) when unsupported (404/405/etc.).
// Supports multi-round Function Calling loop bridged back via ReplyTool().
class GatewayAiClient {
  public:
    using Event = std::function<void(Json)>;

    GatewayAiClient();
    ~GatewayAiClient();

    GatewayAiClient(const GatewayAiClient &) = delete;
    GatewayAiClient &operator=(const GatewayAiClient &) = delete;

    bool Connect(ServerSettings settings, Event event);
    void StopTurn();
    void Disconnect();
    void Shutdown();

    bool Running() const { return running_; }
    bool Ready() const { return ready_; }
    bool Cancelled() const { return stop_; }

    std::string NewConversation(const std::string &cwd, const std::string &model);
    std::string RestoreConversation(const std::string &conversationId, const std::string &model);
    std::string StartTask(const std::string &conversationId, const std::string &text,
                          const std::string &model, const std::string &effort,
                          const std::vector<std::string> &imageDataUrls = {});
    std::string CompactConversation(const std::string &conversationId, const std::string &model = {});
    bool ReplyTool(const Json &requestId, const Json &result, bool success);

    std::vector<GatewayModelInfo> Models() const;
    std::string DefaultModel() const;

    // Helpers exposed for unit testing and inspection
    static Json BuildToolsForResponses();
    static Json BuildToolsForChatCompletions();
    static bool ShouldFallbackToChatCompletions(unsigned long statusCode, const std::string &responseBody);
    static std::vector<GatewayModelInfo> ParseModelsPayload(const std::string &body, std::string &errorOut);
    static size_t ComputeAutoCompactBudgetBytes(size_t contextTokens);
    size_t EffectiveAutoCompactBudgetBytes(const std::string &modelId = {}) const;
    static bool IsContextOverflowError(unsigned long statusCode, const std::string &errorMessage);
    static const std::vector<int> &DefaultRetryDelaysSec();
    void SetAutoCompactBudgetBytesForTest(size_t bytes) {
        autoCompactBudgetOverrideBytes_.store(bytes);
        autoCompactBudgetOverrideSet_.store(true);
    }
    void SetRetryDelaysMsForTest(std::vector<int> delaysMs) {
        std::lock_guard<std::mutex> lock(mutex_);
        retryDelaysMsOverride_ = std::move(delaysMs);
    }

  private:
    struct HistoryItem {
        enum class Kind { UserMessage, AssistantMessage, ToolCall, ToolResult };
        Kind kind = Kind::UserMessage;
        std::string text;
        std::vector<std::string> imageDataUrls;
        std::string callId;
        std::string toolName;
        std::string argumentsJson;
        std::string outputJson;
    };

    struct PendingTurn {
        bool isCompact = false;
        std::string conversationId;
        std::string taskId;
        std::string text;
        std::string model;
        std::string effort;
        std::vector<std::string> imageDataUrls;
    };

    struct ToolWaiter {
        bool done = false;
        bool success = false;
        Json result;
    };

    void WorkerMain(ServerSettings settings);
    void RunTurn(const ServerSettings &settings, const PendingTurn &turn);
    void RunCompactTurn(const ServerSettings &settings, const PendingTurn &turn);
    void TouchConversationLocked(const std::string &conversationId);
    void Emit(Json event);
    bool WaitForToolReply(const std::string &reqKey, Json &resultOut, bool &successOut);
    Json BuildResponsesPayload(const PendingTurn &turn, const std::vector<HistoryItem> &history, bool disableTools = false,
                               const std::string &overrideSystem = {}, const std::string &extraDirective = {}) const;
    Json BuildChatCompletionsPayload(const PendingTurn &turn, const std::vector<HistoryItem> &history, bool disableTools = false,
                                     const std::string &overrideSystem = {}, const std::string &extraDirective = {}) const;

    std::thread worker_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> turnStop_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> autoCompactBudgetOverrideSet_{false};
    std::atomic<size_t> autoCompactBudgetOverrideBytes_{0};
    bool useChatCompletionsFallback_ = false;

    void *cancelEvent_ = nullptr; // Win32 HANDLE (manual-reset event)

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    Event event_;
    std::vector<GatewayModelInfo> models_;
    std::string defaultModel_;
    std::string activeConversationId_;
    std::map<std::string, std::vector<HistoryItem>> histories_;
    std::deque<std::string> historyOrder_;
    std::deque<PendingTurn> pendingTurns_;
    std::map<std::string, ToolWaiter> toolWaiters_;
    std::vector<int> retryDelaysMsOverride_;
    std::uint64_t nextTurnSeq_ = 1;
    std::uint64_t nextToolReqSeq_ = 1;
};

} // namespace serialctl::ai

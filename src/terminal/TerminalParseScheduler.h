#pragma once

#include "ByteTypes.h"
#include "TerminalDecoder.h"
#include "TerminalModel.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace serialctl {

// Fixed-size fair worker pool.  A Context is scheduled at most once, so all
// decode and VT state transitions for one session remain strictly ordered even
// when different sessions are parsed concurrently.
class TerminalParseScheduler {
public:
    struct Context;
    struct Update {
        std::shared_ptr<Context> context;
        std::uint64_t sessionId = 0;
        std::uint64_t sequence = 0;
        std::uint64_t snapshotSequence = 0;
        std::unique_ptr<TerminalModel> snapshot;
        TerminalFeedResult result;
        std::wstring decoded;
        std::wstring observedDecoded;
        std::wstring timestamp;
        std::int64_t arrival = 0;
        bool wasAlternateScreen = false;
        bool alternateScreen = false;
        std::uint64_t decodeUsec = 0;
        std::uint64_t parseUsec = 0;
        size_t inputBytes = 0;
        // false = terminal text, true = status line; retained in source order.
        std::vector<std::pair<bool, std::wstring>> logEntries;
    };
    using Publish = std::function<void(std::unique_ptr<Update>)>;
    using LogSink = std::function<void(const std::vector<std::pair<bool, std::wstring>>&)>;

    explicit TerminalParseScheduler(unsigned workerCount = 2);
    ~TerminalParseScheduler();
    TerminalParseScheduler(const TerminalParseScheduler&) = delete;
    TerminalParseScheduler& operator=(const TerminalParseScheduler&) = delete;

    void SetPublish(Publish publish);
    std::shared_ptr<Context> Create(std::uint64_t sessionId, const TerminalModel& initial,
                                    LogSink log = {});
    bool Enqueue(const std::shared_ptr<Context>&, Bytes data, unsigned codePage,
                 std::wstring timestamp, std::int64_t arrival = 0, bool observe = true);
    enum class TextRole { TerminalText, LocalEcho };
    bool EnqueueText(const std::shared_ptr<Context>&, std::wstring text,
                     std::wstring timestamp, bool observe = false,
                     std::wstring statusAfter = {}, TextRole role = TextRole::TerminalText);
    std::uint64_t Resize(const std::shared_ptr<Context>&, int columns, int rows, bool wrap);
    enum class ClearMode { All, Scrollback, Screen };
    std::uint64_t Clear(const std::shared_ptr<Context>&, ClearMode mode = ClearMode::All);
    void Cancel(const std::shared_ptr<Context>&);
    void Stop();

    static void SetVisible(const std::shared_ptr<Context>&, bool visible);
    static bool IsVisible(const std::shared_ptr<Context>& context) {
        return !context || context->visible.load(std::memory_order_acquire);
    }
    static bool CopySnapshot(const std::shared_ptr<Context>&, TerminalModel& model, std::uint64_t& sequence);
    static bool StageCoalescedUpdate(const std::shared_ptr<Context>&, std::unique_ptr<Update> update);
    static std::unique_ptr<Update> TakeCoalescedUpdate(const std::shared_ptr<Context>&);

    struct Statistics {
        size_t pendingBytes = 0;
        size_t highWaterBytes = 0;
        size_t pendingSessions = 0;
        std::uint64_t decodedBytes = 0;
        std::uint64_t updates = 0;
        std::uint64_t overflowEvents = 0;
    };
    Statistics Stats() const;

    struct Context {
    private:
        friend class TerminalParseScheduler;
        struct Job {
            enum class Kind { Bytes, Text, Resize, Clear } kind = Kind::Bytes;
            ClearMode clearMode = ClearMode::All;
            Bytes data;
            std::wstring text;
            unsigned codePage = 0;
            std::wstring timestamp;
            std::int64_t arrival = 0;
            std::uint64_t sequence = 0;
            bool observe = true;
            TextRole textRole = TextRole::TerminalText;
            int columns = 0;
            int rows = 0;
            bool wrap = true;
            std::wstring statusAfter;
        };
        Context(std::uint64_t id, const TerminalModel& initial, LogSink sink)
            : sessionId(id), model(initial), log(std::move(sink)) {}
        const std::uint64_t sessionId;
        TerminalModel model;
        TerminalDecoder decoder;
        LogSink log;
        std::mutex mutex;
        std::mutex modelMutex;
        std::deque<Job> jobs;
        size_t pendingBytes = 0;
        std::uint64_t nextSequence = 0;
        std::uint64_t completedSequence = 0;
        std::atomic<bool> visible{true};
        bool scheduled = false;
        bool canceled = false;
        std::mutex uiPublishMutex;
        std::unique_ptr<Update> coalescedUpdate;
        bool uiMessagePosted = false;
    };

private:
    void Worker();
    void ScheduleLocked(const std::shared_ptr<Context>&);

    const unsigned workerCount_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Context>> ready_;
    std::vector<std::thread> workers_;
    Publish publish_;
    bool stopping_ = false;
    size_t pendingBytes_ = 0;
    size_t highWaterBytes_ = 0;
    std::uint64_t decodedBytes_ = 0;
    std::uint64_t updates_ = 0;
    std::uint64_t overflowEvents_ = 0;
};

} // namespace serialctl

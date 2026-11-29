#pragma once

#include <windows.h>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace serialctl {

// Settings are complete snapshots, so an unwritten older snapshot may be
// replaced by a newer one. The worker never holds references to UI objects.
class UiSettingsWriter {
public:
    struct Entry { std::wstring section, key, value; };
    struct Snapshot { std::wstring path; std::vector<Entry> entries; };
    using Write = std::function<void(const Snapshot &)>;

    explicit UiSettingsWriter(Write write = WriteProfile)
        : write_(std::move(write)), worker_([this] { Run(); }) {}
    ~UiSettingsWriter() { Stop(); }
    UiSettingsWriter(const UiSettingsWriter &) = delete;
    UiSettingsWriter &operator=(const UiSettingsWriter &) = delete;

    bool Submit(Snapshot snapshot) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return false;
            pending_ = std::move(snapshot);
        }
        ready_.notify_one();
        return true;
    }

    // Flushes the last accepted snapshot. Call from the owned shutdown worker,
    // not the live window message handler, because storage may be slow.
    void Stop(std::optional<Snapshot> finalUpdate = std::nullopt) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        if (worker_.joinable()) worker_.join();
        // An operation finishing during shutdown can supply a final partial
        // update without replacing or racing the last queued full snapshot.
        if (finalUpdate) TryWrite(*finalUpdate);
    }

    bool TakeFailure() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(writeFailed_,false);
    }
private:
    static void WriteProfile(const Snapshot &snapshot) {
        for (const auto &entry : snapshot.entries)
            if (!WritePrivateProfileStringW(entry.section.c_str(), entry.key.c_str(),
                                       entry.value.c_str(), snapshot.path.c_str()))
                throw std::runtime_error("Settings write failed");
    }
    void TryWrite(const Snapshot &snapshot) {
        try { write_(snapshot); } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_); writeFailed_=true;
        }
    }
    void Run() {
        for (;;) {
            Snapshot snapshot;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                if (!pending_) return;
                snapshot = std::move(*pending_);
                pending_.reset();
            }
            TryWrite(snapshot);
        }
    }

    Write write_;
    std::mutex mutex_;
    bool writeFailed_ = false;
    std::condition_variable ready_;
    std::optional<Snapshot> pending_;
    bool stopping_ = false;
    std::thread worker_;
};
} // namespace serialctl

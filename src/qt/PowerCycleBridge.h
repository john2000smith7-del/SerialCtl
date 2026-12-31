#pragma once
#include "PowerService.h"
#include <chrono>
#include <cstdio>

namespace serialctl::qt {
inline void writePowerReply(const Json& msg) {
    if (msg.is_null()) return;
    static std::mutex output;
    auto line = msg.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    std::lock_guard<std::mutex> lock(output);
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
}

// Only the service worker waits for a round boundary. Cancel is called with the
// service mutex held, so it must never wait for a terminal acknowledgement.
class PowerCycleBridge final : public PowerCycleObserver {
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic_bool healthy_{true};
    unsigned ticket_ = 0;
    Json reply_;

    Json call(const char* op) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!healthy_) return Json::object();
        reply_ = nullptr;
        writePowerReply({{"cycle",op},{"run",run},{"cardId",cardId},{"ticket",++ticket_}});
        wake_.wait_for(lock,std::chrono::milliseconds(1000),[&]{ return !healthy_ || !reply_.is_null(); });
        if (!healthy_ || !reply_.is_object() || !reply_.value("ok",false)) {
            lock.unlock();
            Cancel(L"终端未确认");
            return Json::object();
        }
        return reply_;
    }
    void close(const char* op) {
        if (healthy_.exchange(false)) {
            wake_.notify_all();
            writePowerReply({{"cycle",op},{"run",run},{"cardId",cardId}});
        }
    }
public:
    const unsigned run;
    const int cardId;
    explicit PowerCycleBridge(unsigned id, int card = 1) : run(id), cardId(card) {}
    ~PowerCycleBridge() override { close("cancel"); }
    void receive(const Json& msg) {
        if (msg.at("run") != run) return;
        if (!msg.value("ok",false)) return Cancel(L"关联终端不可用");
        std::lock_guard<std::mutex> lock(mutex_);
        if (msg.at("ticket") != ticket_) return;
        reply_ = msg;
        wake_.notify_one();
    }
    bool BeginRound() override { return call("begin").value("done",false); }
    bool EndRound() override { return call("end").value("done",false); }
    bool Healthy() override { return healthy_.load(); }
    CycleAction PollAction() override {
        auto reply = call("poll");
        return static_cast<CycleAction>(reply.value("action",int(CycleAction::StopPowerOff)));
    }
    void Finish() override { close("finish"); }
    void Cancel(const wchar_t*) override { close("cancel"); }
};
}

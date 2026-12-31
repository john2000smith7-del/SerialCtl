#pragma once
#include "AiProtocol.h"
#include "AiDeviceBridge.h"
#include "QueuedConnection.h"
#include "TextOptions.h"
#include "Win32Helpers.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <thread>

namespace serialctl::qt {
// Lives next to the original connection, so tool calls share the exact input
// queue, codec, transfer lock and device-output history of the bound terminal.
class DeviceEndpoint {
    std::mutex mutex_;
    AiDeviceBridge::State history_;
    TerminalModel screen_{80,24,0};
    // AiDeviceBridge requires a service reference. This instance remains locked
    // and disconnected. Physical power belongs exclusively to PowerHost.
    std::unique_ptr<PowerService> inactive_;
    std::mutex pulseMutex_;
    std::condition_variable pulseWake_;
    std::thread pulseThread_;
    std::shared_ptr<QueuedConnection> pulseQueue_;
    bool pulseStop_ = false;
    bool pulseActive_ = false;
    std::atomic<bool> bootAnnounced_{false};

    void announceBoot(bool active) {
        if (bootAnnounced_.exchange(active) == active) return;
        std::fprintf(stderr, "BOOT %d\n", active ? 1 : 0);
        std::fflush(stderr);
    }

    void startPulse(const std::shared_ptr<QueuedConnection>& queue) {
        {
            std::lock_guard<std::mutex> lock(pulseMutex_);
            pulseQueue_ = queue;
            pulseActive_ = true;
            if (!pulseThread_.joinable()) {
                pulseStop_ = false;
                pulseThread_ = std::thread([this] {
                    std::unique_lock<std::mutex> lock(pulseMutex_);
                    while (!pulseStop_) {
                        if (!pulseActive_ || !pulseQueue_) {
                            pulseWake_.wait(lock, [this] { return pulseStop_ || (pulseActive_ && pulseQueue_); });
                            continue;
                        }
                        auto q = pulseQueue_;
                        lock.unlock();
                        const bool stillActive = AiDeviceBridge::Pulse(history_, q, GetTickCount64());
                        lock.lock();
                        if (!stillActive) {
                            pulseActive_ = false;
                            announceBoot(false);
                            continue;
                        }
                        pulseWake_.wait_for(lock, std::chrono::milliseconds(25), [this] { return pulseStop_ || !pulseActive_; });
                    }
                });
            }
        }
        announceBoot(true);
        pulseWake_.notify_all();
    }

    static std::wstring stamp() {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t text[20]{};
        swprintf_s(text,L"%02u:%02u:%02u.%03u",t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
        return text;
    }
    void observeUnlocked(const std::wstring& text) {
        if (text.empty()) return;
        const auto time = stamp();
        AiDeviceBridge::Observe(history_,text,time,GetTickCount64());
        screen_.Feed(text,time);
    }
public:
    ~DeviceEndpoint() { stopPulse(); }
    void stopPulse() {
        {
            std::lock_guard<std::mutex> lock(pulseMutex_);
            pulseStop_ = true;
            pulseActive_ = false;
            pulseQueue_.reset();
        }
        pulseWake_.notify_all();
        if (pulseThread_.joinable()) pulseThread_.join();
        announceBoot(false);
    }
    void receiveRaw(const Bytes& bytes, const std::shared_ptr<QueuedConnection>& queue) {
        if (bytes.empty() || !history_.boot) return;
        const auto now = GetTickCount64();
        const auto burst = history_.boot->FeedBurst(reinterpret_cast<const char*>(bytes.data()), bytes.size(), now);
        if (!burst.bytes.empty() && queue && queue->IsConnected()) {
            std::wstring error;
            const auto boot = history_.boot;
            const bool accepted = queue->SendConditional(
                Bytes(burst.bytes.begin(), burst.bytes.end()), error,
                [boot, generation = burst.generation] { return boot->CanSend(generation); });
            history_.boot->Delivery(accepted, WideToMultiByte(error, CP_UTF8), burst.generation);
        }
        const auto st = history_.boot->Status(now);
        const bool active = st.state == "armed" || st.state == "interrupting" || st.state == "prepared";
        if (!active && bootAnnounced_.load()) {
            {
                std::lock_guard<std::mutex> lock(pulseMutex_);
                pulseActive_ = false;
            }
            announceBoot(false);
            pulseWake_.notify_all();
        }
    }
    void receive(const std::wstring& text) {
        if (text.empty()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        observeUnlocked(text);
    }
    void resize(unsigned columns,unsigned rows) {
        std::lock_guard<std::mutex> lock(mutex_);
        screen_.Resize(columns,rows);
    }
    void handle(const Json& msg, const std::shared_ptr<QueuedConnection>& queue, int mode,
                const TextOptions& options, bool macroRunning,
                std::function<void(const std::wstring&)> onCmdEcho = {}) {
        Json result;
        const bool noReply = msg.value("noReply", false);
        try {
            auto method = msg.at("method").get<std::string>();
            const auto id = msg.at("session").get<unsigned>();
            const auto key = "session-"+std::to_string(id);
            auto args = msg.at("args");
            if (method == "release") {
                if (history_.boot) history_.boot->Cancel();
                history_.bootRestartUsed = false;
                {
                    std::lock_guard<std::mutex> lock(pulseMutex_);
                    pulseActive_ = false;
                }
                announceBoot(false);
                pulseWake_.notify_all();
                result = {{"released", true}};
            } else {
                if (!id || (method != "sessions" && args.value("sessionId","") != key))
                    throw std::runtime_error(u8"目标会话与授权不符");
                const bool read = method=="read" || method=="screen" || method=="sessions" || method=="boot_status";
                const bool writeAllowed = method=="key" || method=="text" || method=="command" ||
                                          method=="boot_enter" || method=="boot_stop" || method=="boot_arm";
                if (!read && (!msg.value("write",false) || !writeAllowed))
                    throw std::runtime_error(u8"未授权的设备操作");
                if (!queue->IsConnected() || queue->TransferActive()) throw std::runtime_error(u8"会话未连接或正独占传输");
                const auto label = msg.at("name").get<std::string>();
                const auto name = MultiByteToWide(reinterpret_cast<const uint8_t*>(label.data()),label.size(),CP_UTF8);
                const std::wstring empty;
                SessionService sessions;
                if (mode == 4 && onCmdEcho) {
                    sessions.ObserveInputWithCodePage([&](const std::string&, const Bytes& bytes, const std::string&, unsigned cp) {
                        const auto decoded = MultiByteToWide(bytes.data(), bytes.size(), cp ? cp : options.effectivePage());
                        if (decoded.empty()) return;
                        observeUnlocked(decoded);
                        onCmdEcho(decoded);
                    });
                }
                sessions.Register({{"id",key},{"kind",ai::TerminalKind(mode)}},queue);
                if (!inactive_) inactive_ = std::make_unique<PowerService>();
                AiDeviceBridge bridge(*inactive_,sessions);
                AiDeviceBridge::Context context;
                context.instance = msg.at("instance").get<std::string>();
                context.macroRunning = macroRunning;
                bool pulse = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    std::vector<AiDeviceBridge::Target> targets{{history_,screen_,id,mode,name,queue,options.effectivePage(),
                                                                empty,empty,empty,0,false,false,int(options.ending)}};
                    result = bridge.Request(method,args,targets,context,GetTickCount64(),pulse);
                }
                if (pulse) {
                    startPulse(queue);
                } else if (method == "boot_stop") {
                    {
                        std::lock_guard<std::mutex> lock(pulseMutex_);
                        pulseActive_ = false;
                    }
                    announceBoot(false);
                    pulseWake_.notify_all();
                }
            }
        } catch (const std::exception& e) { result = {{"error",e.what()}}; }
        if (noReply) return;
        auto line = "DEVICE "+Json{{"seq",msg.at("seq")},{"result",result}}.dump(-1,' ',false,Json::error_handler_t::replace)+"\n";
        std::fwrite(line.data(),1,line.size(),stderr);
        std::fflush(stderr);
    }
};
}

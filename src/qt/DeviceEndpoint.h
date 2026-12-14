#pragma once
#include "AiProtocol.h"
#include "AiDeviceBridge.h"
#include "QueuedConnection.h"
#include "TextOptions.h"
#include "Win32Helpers.h"
#include <cstdio>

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
    static std::wstring stamp() {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t text[20]{};
        swprintf_s(text,L"%02u:%02u:%02u.%03u",t.wHour,t.wMinute,t.wSecond,t.wMilliseconds);
        return text;
    }
public:
    void receive(const std::wstring& text) {
        if (text.empty()) return;
        auto time = stamp();
        std::lock_guard<std::mutex> lock(mutex_);
        AiDeviceBridge::Observe(history_,text,time,GetTickCount64());
        screen_.Feed(text,time);
    }
    void resize(unsigned columns,unsigned rows) {
        std::lock_guard<std::mutex> lock(mutex_);
        screen_.Resize(columns,rows);
    }
    void handle(const Json& msg, const std::shared_ptr<QueuedConnection>& queue, int mode,
                const TextOptions& options, bool macroRunning) {
        Json result;
        try {
            auto method = msg.at("method").get<std::string>();
            const auto id = msg.at("session").get<unsigned>();
            const auto key = "session-"+std::to_string(id);
            auto args = msg.at("args");
            if (!id || (method != "sessions" && args.value("sessionId","") != key))
                throw std::runtime_error(u8"目标会话与授权不符");
            const bool read = method=="read" || method=="screen" || method=="sessions";
            if (!read && (!msg.value("write",false) || (method!="key" && method!="text" && method!="command")))
                throw std::runtime_error(u8"未授权的设备操作");
            if (!queue->IsConnected() || queue->TransferActive()) throw std::runtime_error(u8"会话未连接或正独占传输");
            const auto label = msg.at("name").get<std::string>();
            const auto name = MultiByteToWide(reinterpret_cast<const uint8_t*>(label.data()),label.size(),CP_UTF8);
            const std::wstring empty;
            SessionService sessions;
            sessions.Register({{"id",key},{"kind",ai::TerminalKind(mode)}},queue);
            if (!inactive_) inactive_ = std::make_unique<PowerService>();
            AiDeviceBridge bridge(*inactive_,sessions);
            AiDeviceBridge::Context context;
            context.instance = msg.at("instance").get<std::string>();
            context.macroRunning = macroRunning;
            std::lock_guard<std::mutex> lock(mutex_);
            std::vector<AiDeviceBridge::Target> targets{{history_,screen_,id,mode,name,queue,options.page,
                                                        empty,empty,empty,0,false,false,int(options.ending)}};
            bool pulse = false;
            result = bridge.Request(method,args,targets,context,GetTickCount64(),pulse);
        } catch (const std::exception& e) { result = {{"error",e.what()}}; }
        auto line = "DEVICE "+Json{{"seq",msg.at("seq")},{"result",result}}.dump(-1,' ',false,Json::error_handler_t::replace)+"\n";
        std::fwrite(line.data(),1,line.size(),stderr);
        std::fflush(stderr);
    }
};
}

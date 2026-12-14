#pragma once
#include "PowerCycleBridge.h"
#include "QueuedConnection.h"
#include "Win32Helpers.h"
#include <condition_variable>

namespace serialctl::qt::board {
// Only the native BoardSmokeTest worker waits for acknowledgements. Never
// acknowledge a write on submission to the GUI pipe, or retry a timed-out write.
class Wire final : public IConnection {
    const std::string run_;
    std::atomic_bool connected_{false};
    DataCallback receive_;
    std::mutex mutex_;
    std::condition_variable signal_;
    int sequence_=0;
    bool waiting_=false,ok_=false;
    std::wstring reason_;

    bool send(const char* op,const std::string& owner,const Bytes& bytes,std::wstring& error) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!connected_ || waiting_) { error=L"工位串口已失联或正在等待确认"; return false; }
        waiting_=true;
        ok_=false;
        reason_.clear();
        writePowerReply({{"boardWire",{{"run",run_},{"op",op},{"owner",owner},{"seq",++sequence_},{"bytes",bytes}}}});
        if (!signal_.wait_for(lock,std::chrono::seconds(12),[this]{return !waiting_ || !connected_;})) {
            waiting_=false;
            connected_=false;
            reason_=L"工位串口操作超时，结果未知，禁止自动重试";
        }
        if (!connected_ || !ok_) {
            error=reason_.empty() ? L"工位串口未确认操作" : reason_;
            return false;
        }
        return true;
    }
public:
    explicit Wire(std::string run):run_(std::move(run)) {}
    bool Start(DataCallback data,StatusCallback,std::wstring&) override {
        receive_=std::move(data);
        connected_=true;
        return true;
    }
    void Stop() override {
        std::lock_guard<std::mutex> lock(mutex_);
        connected_=false;
        signal_.notify_all();
    }
    bool IsConnected() const override { return connected_; }
    bool SupportsTransfer() const override { return true; }
    bool Send(const Bytes&,std::wstring& error) override { error=L"工位仅允许独占传输"; return false; }
    bool BeginTransferWire(const std::string& owner,std::wstring& error) override {
        return send("begin",owner,{},error);
    }
    bool SendTransferWire(const std::string& owner,const Bytes& data,std::wstring& error) override {
        return send("write",owner,data,error);
    }
    bool EndTransferWire(const std::string& owner,std::wstring& error) override {
        return send("end",owner,{},error);
    }
    void accept(const Json& msg) {
        if (!connected_ || msg.value("run","")!=run_) return;
        const auto op=msg.value("op","");
        if (op=="lost") return Stop();
        if (op=="rx") {
            if (msg.at("bytes").size()>4096) return Stop();
            receive_(msg.at("bytes").get<Bytes>());
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (op!="ack" || !waiting_ || msg.value("seq",0)!=sequence_) return;
        const auto reason=msg.value("error","");
        reason_=MultiByteToWide(reinterpret_cast<const uint8_t*>(reason.data()),reason.size(),CP_UTF8);
        ok_=msg.value("ok",false);
        waiting_=false;
        signal_.notify_all();
    }
};
}

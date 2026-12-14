#pragma once
#include "ApiServer.h"
#include "SessionService.h"
#include "QueuedConnection.h"
#include "Win32Helpers.h"
#include <ws2tcpip.h>
#include <chrono>
#include <sstream>

namespace serialctl::qt {
inline void shareMessage(FILE* stream, const Json& message) {
    auto line = message.dump() + "\n";
    if (stream == stderr) line.insert(0, "SHARE ");
    std::fwrite(line.data(), 1, line.size(), stream);
    std::fflush(stream);
}

inline Json shareFailure(const std::string& reason) {
    return {{"error", {{"code", "SERIAL_SHARE"}, {"message", reason}}}};
}

// Lives beside the actual serial queue. No second open of the COM device.
class SerialEndpoint {
    SessionService service_;
    std::mutex mutex_;
    std::string id_, transferSource_;
    void publish(const Bytes& bytes, const std::string& source, const char* kind) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id_.empty()) return;
        shareMessage(stderr, {{"event",kind},{"id",id_},{"source",source},{"data",ws::Base64(bytes)}});
    }
public:
    SerialEndpoint() {
        service_.ObserveInput([this](const auto&, const auto& data, const auto& source) {
            publish(data, source, "input");
        });
        service_.ObserveTransfer([this](const auto&, const auto& owner, const auto& data) {
            publish(data, owner, "xfer_output");
        });
    }
    void output(const Bytes& bytes) { publish(bytes, "device", "output"); }
    void detach() {
        if (!transferSource_.empty()) service_.ReleaseTransfers(transferSource_);
        transferSource_.clear();
        std::lock_guard<std::mutex> lock(mutex_);
        if (!id_.empty()) service_.Unregister(id_);
        id_.clear();
    }
    void handle(const Json& msg, const std::shared_ptr<QueuedConnection>& queue) {
        const auto op = msg.at("op").get<std::string>();
        const auto id = msg.at("id").get<std::string>();
        if (op == "attach") {
            detach();
            std::lock_guard<std::mutex> lock(mutex_);
            id_ = id;
            service_.Register(msg.at("resource"), queue);
            return;
        }
        if (id_ != id || id.empty()) return;
        if (op == "detach") return detach();
        const auto& params = msg.at("params");
        const auto source = params.value("source", "");
        if (op == "transfer.release_owner") {
            service_.ReleaseTransfers(source);
            if (source == transferSource_) transferSource_.clear();
            return;
        }
        Json result;
        try {
            if (op == "input") {
                result = service_.Input(id, ws::Unbase64(params.at("data")), source);
            } else if (op == "session.get") {
                result = service_.State(id);
            } else if (op == "transfer.begin" || op == "transfer.write" || op == "transfer.end") {
                result = service_.Transfer(op, id, source + "/" + params.at("token").get<std::string>(),
                    op == "transfer.write" ? ws::Unbase64(params.at("data")) : Bytes{});
                if (!result.contains("error")) {
                    if (op == "transfer.begin") transferSource_ = source;
                    if (op == "transfer.end") transferSource_.clear();
                }
            } else result = shareFailure("Unsupported operation");
        } catch (const std::exception& e) { result = shareFailure(e.what()); }
        shareMessage(stderr, {{"id",id},{"reply",msg.at("seq")},{"result",result}});
    }
};

// One listener per application. Only ApiServer worker threads wait for a port reply.
class SerialShareHost {
    std::mutex mutex_;
    std::condition_variable wake_;
    bool closing_ = false;
    std::map<std::string, Json> ports_;
    std::map<unsigned, Json> pending_;
    unsigned next_ = 0;
    ApiServer server_;

    Json request(const std::string& op, const std::string& id, const Json& params) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closing_) return shareFailure("Sharing stopped");
        if (op == "resources") {
            auto list = Json::array();
            for (const auto& entry : ports_) list.push_back(entry.second);
            return {{"resources",list}};
        }
        if (op == "transfer.release_owner") {
            shareMessage(stdout, {{"op",op},{"params",params}});
            return {{"released",true}};
        }
        const bool power = id == "power-1" && op.rfind("power.remote.", 0) == 0;
        if (!power && !ports_.count(id)) return shareFailure("Local serial session is unavailable");
        const unsigned seq = ++next_;
        pending_[seq] = nullptr;
        shareMessage(stdout, {{"seq",seq},{"op",op},{"id",id},{"params",params}});
        wake_.wait_for(lock, std::chrono::seconds(4), [&] {
            return closing_ || (!power && !ports_.count(id)) || !pending_.at(seq).is_null();
        });
        auto result = std::move(pending_.at(seq));
        pending_.erase(seq);
        if (result.is_null()) {
            if (!closing_ && op == "transfer.begin")
                shareMessage(stdout, {{"op","transfer.release_owner"},{"params",{{"source",params.at("source")}}}});
            return shareFailure("Port did not confirm operation; result unknown");
        }
        return result;
    }

    void dispatch(const Json& msg) {
        if (msg.contains("diagnosticsRequest")) {
            // Only the parent process can request this snapshot over stdin.
            shareMessage(stdout, {{"diagnosticsReply",msg.at("diagnosticsRequest")},
                {"snapshot",{{"protocol","serialctl.v1"},{"instance",server_.Instance()},
                    {"port",server_.Port()},{"readOnly",server_.ReadOnly()},
                    {"authRequired",server_.RequiresAuth()},{"activeClients",server_.ClientCount()},
                    {"records",server_.Diagnostics()}}}});
            return;
        }
        const auto id = msg.at("id").get<std::string>();
        if (msg.contains("event")) {
            auto data = ws::Unbase64(msg.at("data"));
            server_.EnqueuePublish(id, data, msg.at("source").get<std::string>().c_str(),
                                   msg.at("event").get<std::string>().c_str(), msg.value("codePage",0u));
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (msg.contains("reply")) {
            auto it = pending_.find(msg.at("reply").get<unsigned>());
            if (it != pending_.end()) it->second = msg.at("result");
        } else {
            if (msg.contains("resource")) ports_[id] = msg.at("resource");
            else ports_.erase(id);
            std::vector<std::string> ids;
            for (const auto& entry : ports_) ids.push_back(entry.first);
            server_.EnqueueSessions(std::move(ids));
        }
        wake_.notify_all();
    }

public:
    ~SerialShareHost() {
        { std::lock_guard<std::mutex> lock(mutex_); closing_ = true; }
        wake_.notify_all();
        server_.Stop();
    }
    int run(const wchar_t* ini, bool readOnly) {
        auto fail = [](const std::string& error) {
            shareMessage(stdout, {{"error",error}});
            return 1;
        };
        HANDLE config = CreateFileW(ini, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (config == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND)
                return fail("无法读取串口共享配置");
        }
        struct ConfigGuard {
            HANDLE file;
            ~ConfigGuard() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
        } guard{config};
        wchar_t bind[64]{}, allowed[4096]{}, token[512]{};
        auto read = [ini](const wchar_t* key, auto& buffer, const wchar_t* fallback = L"") {
            return GetPrivateProfileStringW(L"SerialShare",key,fallback,buffer,
                                             static_cast<DWORD>(std::size(buffer)),ini) < std::size(buffer)-1;
        };
        if (!read(L"BindIp",bind,L"127.0.0.1") || !*bind || !read(L"AllowedClients",allowed) || !read(L"AccessToken",token))
            return fail("串口共享配置无效");
        std::vector<std::string> clients;
        std::wistringstream entries(allowed);
        for (std::wstring entry; std::getline(entries, entry, L',');) {
            const auto begin = entry.find_first_not_of(L" \t");
            if (begin == std::wstring::npos) return fail("允许来源不能为空");
            const auto ip = WideToMultiByte(entry.substr(begin,entry.find_last_not_of(L" \t")-begin+1),CP_UTF8);
            IN_ADDR parsed{};
            if (InetPtonA(AF_INET,ip.c_str(),&parsed) != 1 || parsed.s_addr == INADDR_ANY)
                return fail("允许来源必须是逗号分隔的 IPv4 地址");
            clients.push_back(ip);
        }
        server_.SetReadOnly(readOnly || GetPrivateProfileIntW(L"SerialShare",L"ReadOnly",0,ini));
        if (guard.file != INVALID_HANDLE_VALUE) {
            CloseHandle(guard.file);
            guard.file = INVALID_HANDLE_VALUE;
        }
        server_.SetAccessToken(WideToMultiByte(token, CP_UTF8));
        std::wstring error;
        if (!server_.Start([this](const auto& op, const auto& id, const auto& params) {
            return request(op,id,params);
        },error,7000,7015,WideToMultiByte(bind,CP_UTF8),clients)) return fail(WideToMultiByte(error,CP_UTF8));
        shareMessage(stdout, {{"bind",server_.BindAddress()},{"port",server_.Port()},
            {"readOnly",server_.ReadOnly()},{"auth",server_.RequiresAuth()},{"restricted",!clients.empty()}});
        std::uint32_t size;
        while (std::fread(&size, sizeof size, 1, stdin) == 1) {
            if (!size || size > 4 * 1024 * 1024) return 2;
            std::string data(size, '\0');
            if (std::fread(data.data(),1,size,stdin) != size) break;
            dispatch(Json::parse(data));
        }
        return 0;
    }
};
}

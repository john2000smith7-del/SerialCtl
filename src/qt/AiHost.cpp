// One CodexSession per helper. The native session owns protocol framing and
// network workers. Connection secrets are only accepted on the private pipe.
#include "CodexSession.h"
#include "Win32Helpers.h"
#include <condition_variable>
#include <iostream>
#include <mutex>

namespace {
using namespace serialctl;
using namespace serialctl::ai;
std::wstring wide(const std::string& text) {
    return MultiByteToWide(reinterpret_cast<const uint8_t*>(text.data()),text.size(),CP_UTF8);
}

void publish(const Json& message) {
    auto line = message.dump(-1,' ',false,Json::error_handler_t::replace);
    static std::mutex writer;
    std::lock_guard<std::mutex> lock(writer);
    std::cout << line << std::endl;
}

class Host {
    std::mutex gate_;
    std::condition_variable wake_;
    bool closing_ = false, answered_ = false, accepted_ = false;
    CodexSession session_;

    bool verify(const HostKeyChallenge& challenge) {
        std::unique_lock<std::mutex> lock(gate_);
        if (closing_) return false;
        answered_ = false;
        publish({{"event","verify"},{"host",WideToMultiByte(challenge.host,CP_UTF8)},{"port",challenge.port},
                 {"old",WideToMultiByte(challenge.previousFingerprint,CP_UTF8)},
                 {"fingerprint",WideToMultiByte(challenge.fingerprint,CP_UTF8)}});
        wake_.wait_for(lock,std::chrono::minutes(2),[this] { return closing_ || answered_; });
        return !closing_ && answered_ && accepted_;
    }

    void connect(const Json& msg) {
        ServerSettings settings;
        const auto mode = msg.at("mode").get<int>();
        if (mode < 0 || mode > 2 || session_.Running()) throw std::runtime_error("Invalid AI connection");
        settings.connectionMode = AiConnectionMode(mode);
        settings.localMode = mode == 2;
        settings.provider = msg.value("provider",0) == 1 && mode != 0 ? AiProvider::Antigravity : AiProvider::Codex;
        settings.workingDirectory = wide(msg.value("cwd",""));
        if (mode == 0) {
            settings.gatewayBaseUrl = NormalizeGatewayBaseUrl(wide(msg.at("url")));
            settings.gatewayModel = wide(msg.value("model",""));
            settings.gatewayApiKey = wide(msg.at("secret"));
        } else if (mode == 1) {
            settings.host = wide(msg.at("host"));
            settings.port = msg.value("port",22u);
            settings.username = wide(msg.at("user"));
            settings.password = wide(msg.at("secret"));
        }
        std::wstring error;
        if (!ValidateServer(settings,error)) throw std::runtime_error(WideToMultiByte(error,CP_UTF8));
        if (!session_.Connect(std::move(settings),publish,[this](const auto& prompt) { return verify(prompt); }))
            throw std::runtime_error(u8"未能启动 AI 客户端");
    }
public:
    ~Host() {
        { std::lock_guard<std::mutex> lock(gate_); closing_ = true; }
        wake_.notify_all();
        session_.Shutdown();
    }
    void handle(const Json& msg) {
        const auto op = msg.at("op").get<std::string>();
        if (op == "connect") return connect(msg);
        if (op == "verify") {
            std::lock_guard<std::mutex> lock(gate_);
            accepted_ = msg.value("accept",false);
            answered_ = true;
            wake_.notify_all();
            return;
        }
        if (op == "reply") {
            if (!session_.ReplyTool(msg.at("requestId"),msg.at("result"),msg.value("ok",false)))
                throw std::runtime_error(u8"工具请求已结束");
            return;
        }
        if (op == "reject") return session_.Reject(msg.at("requestId"),msg.value("approval",false));
        static const std::map<std::string,Operation> operations{
            {"models",Operation::Models},{"defaults",Operation::Defaults},
            {"new",Operation::NewConversation},{"restore",Operation::RestoreConversation},
            {"send",Operation::StartTask},{"stop",Operation::StopTask},{"compact",Operation::CompactConversation}};
        const auto token = msg.at("token").get<unsigned>();
        if (!operations.count(op) || !session_.Request(operations.at(op),token,msg.at("params")))
            publish({{"event","response"},{"token",token},{"error",u8"AI 服务尚未就绪或请求未能提交"}});
    }
};
}

int main() {
    Host host;
    std::string line;
    while (std::getline(std::cin,line)) {
        if (line.size() > 16*1024*1024) return 2;
        auto request = Json::parse(line,nullptr,false);
        SecureZeroMemory(line.data(),line.size());
        if (!request.is_object()) return 2;
        if (request.value("op","") == "close") break;
        try { host.handle(request); }
        catch (const std::exception& e) { publish({{"event","error"},{"message",e.what()}}); }
        if (request.contains("secret") && request["secret"].is_string()) {
            auto& secret = request["secret"].get_ref<std::string&>();
            SecureZeroMemory(secret.data(),secret.size());
        }
    }
}

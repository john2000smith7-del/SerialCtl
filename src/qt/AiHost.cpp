// One CodexSession per helper. The native session owns protocol framing and
// network workers. Connection secrets are only accepted on the private pipe.
#include "CodexSession.h"
#include "LocalWorkspace.h"
#include "WorkspaceInstructions.h"
#include "RemoteAttachments.h"
#include "Win32Helpers.h"
#include "AiLegacyHistory.h"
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

// One editor per process. No model callbacks and no workspace tool access.
int practicesMain() {
    struct Snapshot { bool exists=false; std::string bytes; };
    Snapshot current,previous;
    bool loaded=false,undo=false;
    std::wstring root;
    std::string line;
    while (std::getline(std::cin,line)) {
        if (line.size()>128*1024) return 2;
        const auto request=Json::parse(line,nullptr,false);
        if (!request.is_object() || !request.contains("op") || !request.at("op").is_string()) return 2;
        const auto op=request.at("op").get<std::string>();
        std::string error;
        if (op=="load" && !loaded) {
            if (!request.contains("root") || !request.at("root").is_string()) return 2;
            const auto path=request.at("root").get<std::string>();
            if (path.empty() || path.find('\0')!=std::string::npos) return 2;
            root=wide(path);
            if (ReadLocalAgentsMd(root,current.exists,current.bytes,error)) {
                const auto& file=current.bytes;
                const auto block=ExtractManagedBlock(file);
                auto marked=[](std::string_view s) {
                    return s.find(kPracticeBlockBegin)!=s.npos || s.find(kPracticeBlockEnd)!=s.npos;
                };
                if (file.find('\0')!=file.npos || (!file.empty() &&
                    !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,file.data(),int(file.size()),nullptr,0)))
                    error=u8"AGENTS.md 不是有效的 UTF-8 文本";
                else if (marked(block.prefix) || marked(block.managedContent) || marked(block.suffix))
                    error=u8"项目经验区标记不完整或重复，请先检查文件";
                else loaded=true;
            }
        } else if (loaded && (op=="append" || (op=="undo" && undo))) {
            Snapshot next;
            if (op=="undo") next=previous;
            else {
                if (!request.contains("entry") || !request.at("entry").is_string()) return 2;
                const auto raw=request.at("entry").get<std::string>();
                const auto entry=SanitizePracticeEntry(raw);
                const auto block=ExtractManagedBlock(current.bytes);
                const auto entries=ParsePracticeEntries(block.managedContent);
                if (raw.size()>300) error=u8"每条经验最多 300 个 UTF-8 字节";
                else if (entry.empty() || entry!=SanitizePracticeEntry(entry) ||
                         entry.find("<!--")!=entry.npos || entry.rfind("### ",0)==0 ||
                         raw.find_first_of("\r\n")!=raw.npos)
                    error=u8"条目为空、格式无效或包含敏感信息";
                else if (std::any_of(entries.begin(),entries.end(),[&](const auto& item){
                    return ToLowerAscii(item)==ToLowerAscii(entry);
                })) error=u8"这条经验已存在";
                else {
                    next={true,MergeManagedBlock(current.bytes,{entry})};
                    const auto merged=ExtractManagedBlock(next.bytes).managedContent;
                    auto expected=block.managedContent;
                    for (size_t pos=0; (pos=expected.find("\r\n",pos))!=expected.npos; ++pos)
                        expected.erase(pos,1);
                    if (!expected.empty()) expected.push_back('\n');
                    expected+="- "+entry;
                    if (merged!=expected || next.bytes.size()>65536)
                        error=u8"经验区已满或存在非标准条目，请先手动整理";
                }
            }
            if (error.empty()) {
                if (ReplaceLocalAgentsMd(root,current.bytes,current.exists,next.bytes,next.exists,error)) {
                    undo=op=="append";
                    previous=undo ? std::move(current) : Snapshot{};
                    current=std::move(next);
                } else loaded=false;
            }
        } else return 2;
        publish({{"loaded",loaded},{"undo",loaded && undo},{"exists",current.exists},{"error",error},
                 {"content",loaded ? ExtractManagedBlock(current.bytes).managedContent : std::string()}});
    }
    return 0;
}

// The changes pane never shares its directory or permissions with the model.
int gitMain() {
    std::string line,error;
    if (!std::getline(std::cin,line) || line.size()>128*1024) return 2;
    const auto request=Json::parse(line,nullptr,false);
    if (!request.is_object() || !request.contains("root") || !request.at("root").is_string() ||
        !request.contains("history") || !request.at("history").is_boolean() ||
        !request.contains("preview") || !request.at("preview").is_string()) return 2;
    LocalWorkspaceService service;
    if (!service.Configure(true,wide(request.at("root").get<std::string>()),true,error)) {
        publish({{"notice",error},{"entries",Json::array()}});
        return 0;
    }
    const auto result=service.ReadGitFileChanges(service.Snapshot(),request.at("history").get<bool>(),
                                                request.at("preview").get<std::string>());
    Json entries=Json::array();
    for (const auto& r : result.records) {
        using Layer=FileChangeRecord::GitLayer;
        const auto source=r.gitLayer==Layer::Staged ? u8"已暂存" : r.gitLayer==Layer::Unstaged ? u8"未暂存" :
                          r.gitLayer==Layer::Untracked ? u8"未跟踪" : r.gitRevision.substr(0,8);
        entries.push_back({{"id",r.changeId},{"path",r.path},{"action",r.action},{"source",source},
                           {"detail",r.detail},{"diff",r.diffText},{"truncated",r.truncated},
                           {"addedLines",r.addedLines},{"removedLines",r.removedLines}});
    }
    publish({{"entries",entries},{"notice",result.notice},{"preview",result.previewId}});
    return 0;
}

// One disposable process per authorized turn. Neither the root nor the
// access mode can be selected or changed by model-supplied tool arguments.
int workspaceMain() {
    LocalWorkspaceService service;
    service.AddObserver({},[](const FileChangeRecord& record) {
        publish({{"event","fileChanged"},{"path",record.path},{"action",record.action},
                 {"detail",record.detail},{"diff",record.diffText},{"truncated",record.truncated},
                 {"addedLines",record.addedLines},{"removedLines",record.removedLines}});
    });
    std::string line,error;
    if (!std::getline(std::cin,line) || line.size()>128*1024) return 2;
    auto config=Json::parse(line,nullptr,false);
    if (!config.is_object() || !config["root"].is_string() || !config["readOnly"].is_boolean()) return 2;
    const bool active=service.Configure(true,wide(config["root"].get<std::string>()),config["readOnly"].get<bool>(),error);
    while (std::getline(std::cin,line)) {
        if (line.size()>2*1024*1024) return 2;
        auto request=Json::parse(line,nullptr,false);
        if (!request.is_object() || !request["args"].is_object() || !request["method"].is_string()) return 2;
        auto method=request["method"].get<std::string>();
        if (method.rfind("workspace.",0)!=0) return 2;
        if (method=="workspace.exec" && !config.value("allowExec",false)) {
            publish({{"ok",false},{"error","Command execution was not authorized"}});
            continue;
        }
        try {
            if (!active) publish({{"ok",false},{"error",error}});
            else publish(service.ExecuteTool(method,request["args"]));
        } catch (const std::exception& e) { publish({{"ok",false},{"error",e.what()}}); }
    }
    return 0;
}

class Host {
    std::mutex gate_;
    std::condition_variable wake_;
    bool closing_ = false, answered_ = false, accepted_ = false;
    serialctl::qt::LocalAttachments attachments_;
    serialctl::qt::RemoteAttachments upload_;
    bool local_ = false, gateway_ = false, remoteCodex_ = false;
    std::string historyProfile_;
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
        gateway_ = mode==0;
        local_ = settings.localMode = mode == 2;
        settings.provider = msg.value("provider",0) == 1 && mode != 0 ? AiProvider::Antigravity : AiProvider::Codex;
        remoteCodex_ = mode == 1 && settings.provider==AiProvider::Codex;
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
        std::wstring profile;
        if (gateway_) profile=L"gw:"+settings.gatewayBaseUrl;
        else {
            if (settings.provider==AiProvider::Antigravity) profile=L"agy:";
            profile+=local_ ? L"local" : settings.host+L":"+std::to_wstring(settings.port)+L"/"+settings.username;
        }
        historyProfile_=WideToMultiByte(profile,CP_UTF8);
        if (!session_.Connect(std::move(settings),publish,[this](const auto& prompt) { return verify(prompt); }))
            throw std::runtime_error(u8"未能启动 AI 客户端");
    }
public:
    ~Host() {
        { std::lock_guard<std::mutex> lock(gate_); closing_ = true; }
        wake_.notify_all();
        session_.Shutdown();
    }
    void handle(Json& msg) {
        const auto op = msg.at("op").get<std::string>();
        if (op == "uploadCancel") { upload_={}; return; }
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
            {"home",Operation::ServerHome},{"list",Operation::ReadDirectory},{"fallback",Operation::DirectoryFallback},
            {"models",Operation::Models},{"defaults",Operation::Defaults},
            {"new",Operation::NewConversation},{"restore",Operation::RestoreConversation},
            {"send",Operation::StartTask},{"stop",Operation::StopTask},{"compact",Operation::CompactConversation}};
        const auto token = msg.at("token").get<unsigned>();
        if (op=="legacyHistory") {
            const auto entries=serialctl::qt::legacyHistory(historyProfile_,msg.at("params").value("cwd",""),local_,gateway_);
            if (!entries.is_array()) publish({{"event","response"},{"token",token},{"error",u8"无法读取旧版历史或数据格式不正确"}});
            else publish({{"event","response"},{"token",token},{"result",{{"entries",entries}}}});
            return;
        }
        if (op=="uploadStart" || op=="uploadNext") {
            try {
                if (!remoteCodex_) throw std::runtime_error(u8"此连接不支持 SSH 附件");
                const auto& data=msg.at("params");
                const auto step=op=="uploadStart" ? upload_.start(data.at("files"))
                                                 : upload_.next(data.at("output").get<std::string>());
                if (step.contains("summary")) {
                    upload_={};
                    publish({{"event","response"},{"token",token},{"uploadReady",true},{"result",step}});
                } else {
                    if (op=="uploadNext") publish(upload_.progress(token));
                    if (!session_.Request(Operation::RunCommand,token,step))
                        throw std::runtime_error(u8"服务器未接受附件上传请求");
                }
            } catch (const std::exception& e) {
                upload_={};
                publish({{"event","response"},{"token",token},{"error",e.what()}});
            }
            return;
        }
        if (op=="send" && msg.at("params").contains("localFiles")) {
            try {
                if (!local_ && !gateway_) throw std::runtime_error(u8"当前连接不支持本机附件");
                attachments_.prepare(msg.at("params"),gateway_);
            } catch (const std::exception& e) {
                publish({{"event","response"},{"token",token},{"error",e.what()}});
                return;
            }
        }
        if (!operations.count(op) || !session_.Request(operations.at(op),token,msg.at("params")))
            publish({{"event","response"},{"token",token},{"error",u8"AI 服务尚未就绪或请求未能提交"}});
    }
};
}

int main(int argc,char** argv) {
    if (argc==2 && std::string(argv[1])=="--practices") return practicesMain();
    if (argc==2 && std::string(argv[1])=="--git-changes") return gitMain();
    if (argc==2 && std::string(argv[1])=="--workspace") return workspaceMain();
    Host host;
    std::string line;
    while (std::getline(std::cin,line)) {
        if (line.size() > 24*1024*1024) return 2;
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

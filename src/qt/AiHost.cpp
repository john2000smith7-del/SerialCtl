// One CodexSession per helper. The native session owns protocol framing and
// network workers. Connection secrets are only accepted on the private pipe.
#include "CodexSession.h"
#include "LocalWorkspace.h"
#include "WorkspaceInstructions.h"
#include "RemoteAttachments.h"
#include "Win32Helpers.h"
#include "AiLegacyHistory.h"
#include "AiHostEntry.h"
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <set>
#include <string_view>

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

struct PracticeEditor {
    struct Snapshot { bool exists=false; std::string bytes; };
    Snapshot current,previous,next;
    bool loaded=false,undo=false;

    std::string validate() {
        std::string error;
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
        loaded=error.empty();
        return error;
    }
    std::string prepare(const Json& request) {
        if (!loaded) return u8"请重新读取文件";
        if (request.value("op","")=="undo" && undo) {
            next=previous;
            return {};
        }
        if (request.value("op","")!="append" || !request.contains("entry") || !request.at("entry").is_string())
            return u8"无效操作";
        std::string error;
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
        return error;
    }
    void commit(bool append) {
        undo=append;
        previous=undo ? std::move(current) : Snapshot{};
        current=std::move(next);
    }
    Json reply(const std::string& error) const {
        return {{"loaded",loaded},{"undo",loaded && undo},{"exists",current.exists},{"error",error},
                {"content",loaded ? ExtractManagedBlock(current.bytes).managedContent : std::string()}};
    }
};

// One editor per process. No model callbacks and no workspace tool access.
int practicesMain() {
    PracticeEditor editor;
    std::wstring root;
    std::string line;
    while (std::getline(std::cin,line)) {
        if (line.size()>128*1024) return 2;
        const auto request=Json::parse(line,nullptr,false);
        if (!request.is_object() || !request.contains("op") || !request.at("op").is_string()) return 2;
        const auto op=request.at("op").get<std::string>();
        std::string error;
        auto& current=editor.current;
        if (op=="load" && !editor.loaded) {
            if (!request.contains("root") || !request.at("root").is_string()) return 2;
            const auto path=request.at("root").get<std::string>();
            if (path.empty() || path.find('\0')!=path.npos) return 2;
            root=wide(path);
            if (ReadLocalAgentsMd(root,current.exists,current.bytes,error)) error=editor.validate();
        } else {
            error=editor.prepare(request);
            if (error.empty()) {
                if (ReplaceLocalAgentsMd(root,current.bytes,current.exists,editor.next.bytes,editor.next.exists,error))
                    editor.commit(op=="append");
                else editor.loaded=false;
            }
        }
        publish(editor.reply(error));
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
    // The response callback and the private request pipe run on different threads.
    std::mutex practiceMutex_;
    PracticeEditor editor_;
    std::string project_, action_;
    unsigned practiceToken_=0;
    std::set<unsigned> discardedPractices_;
    CodexSession session_;

    void clearEditor() {
        std::lock_guard<std::mutex> lock(practiceMutex_);
        editor_={};
        project_.clear();
        if (practiceToken_) discardedPractices_.insert(practiceToken_);
        practiceToken_=0;
    }
    void practiceRequest(unsigned token,const Json& params) {
        Json data;
        {
            std::lock_guard<std::mutex> lock(practiceMutex_);
            auto path=params.value("root","");
            const auto op=params.value("op","");
            if (!remoteCodex_ || practiceToken_ || path.empty() || path.front()!='/' || path.size()>4096 ||
                std::any_of(path.begin(),path.end(),[](unsigned char c){return c<32 || c==127;}) ||
                (op!="load" && path!=project_)) {
                publish({{"event","response"},{"token",token},{"error",u8"远程项目已变化，请重新读取"}});
                return;
            }
            std::string script;
            if (op=="load") {
                editor_={};
                project_=path;
                script=WorkspaceReadCommand();
            } else {
                const auto error=editor_.prepare(params);
                if (!error.empty()) {
                    publish({{"event","response"},{"token",token},{"result",editor_.reply(error)}});
                    return;
                }
                script=WorkspaceReplaceCommand(editor_.current.bytes,editor_.current.exists,
                                               editor_.next.bytes,editor_.next.exists);
                if (script.size()>126*1024) {
                    publish({{"event","response"},{"token",token},{"result",editor_.reply(u8"文件超出远程命令长度限制")}});
                    return;
                }
            }
            action_=op;
            practiceToken_=token;
            data={{"command",Json::array({"sh","-c",script})},{"cwd",path},{"timeoutMs",5000},{"outputBytesCap",131072}};
        }
        if (!session_.Request(Operation::RunCommand,token,data)) {
            std::lock_guard<std::mutex> lock(practiceMutex_);
            practiceToken_=0;
            editor_={};
            publish({{"event","response"},{"token",token},{"error",u8"无法提交项目经验请求"}});
        }
    }
    void onEvent(const Json& event) {
        if (event.value("event","")=="response") {
            std::lock_guard<std::mutex> lock(practiceMutex_);
            const auto responseToken=event.value("token",0u);
            if (discardedPractices_.erase(responseToken)) return;
            if (practiceToken_ && responseToken==practiceToken_) {
                const unsigned token=practiceToken_;
                practiceToken_=0;
                const auto result=event.value("result",Json::object());
                std::string error;
                if (event.contains("error") || !result.is_object() || !result.contains("exitCode") ||
                    result.at("exitCode")!=0 || !result.contains("stdout") || !result.at("stdout").is_string()) {
                    error=u8"远程操作失败，请检查文件变化、权限、类型和大小";
                } else if (action_=="load") {
                    const auto output=result.at("stdout").get<std::string>();
                    if (output.rfind("PRESENT\n",0)==0 && output.size()<=65536+8)
                        editor_.current={true,output.substr(8)};
                    else if (output!="ABSENT\n") error=u8"远程文件响应无效";
                    if (error.empty()) error=editor_.validate();
                } else editor_.commit(action_=="append");
                if (!error.empty()) editor_={};
                publish({{"event","response"},{"token",token},{"result",editor_.reply(error)}});
                return;
            }
        }
        publish(event);
    }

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
        if (!session_.Connect(std::move(settings),[this](const Json& e){onEvent(e);},[this](const auto& prompt) { return verify(prompt); }))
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
        if (op=="practices") return practiceRequest(token,msg.at("params"));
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

int serialctl::qt::RunAiWorker(int modeCount,char** modes) {
    if (modeCount==1) {
        const std::string_view mode(modes[0]);
        if (mode=="--practices") return practicesMain();
        if (mode=="--git-changes") return gitMain();
        if (mode=="--workspace") return workspaceMain();
    }
    if (modeCount!=0) return 2;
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
    return 0;
}

#ifndef SERIALCTL_QT_EMBEDDED_AI_HOST
int main(int argc,char** argv) { return serialctl::qt::RunAiWorker(argc-1,argv+1); }
#endif

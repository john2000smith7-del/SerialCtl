#pragma once
#include "SftpController.h"
#include "Win32Helpers.h"
#include "json.hpp"
#include <map>
#include <set>
#include <algorithm>

namespace serialctl::qt {
// One instance per authenticated SSH helper. Only the stdin thread drives
// the controller. Workers leave results in its own synchronized mailboxes.
class SftpBridge {
    using Controller = SftpController;
    using Json = nlohmann::json;
    Controller controller_, project_;
    Controller::Session session_;
    std::wstring error_;
    bool refresh_ = false;
    bool changed_ = false;
    bool followPending_ = false;
    static std::string utf(const std::wstring& s) { return WideToMultiByte(s, CP_UTF8); }
    static std::wstring field(const Json& request, const char* key) {
        const auto value = request.value(key, std::string{});
        return MultiByteToWide(reinterpret_cast<const BYTE*>(value.data()), value.size(), CP_UTF8);
    }

    // The project chooser owns a separate listing worker. Never select its
    // directory in the transfer panel or consume the panel's result mailbox.
    Json projectRequest(const Json& request,const Controller::Endpoint& endpoint) {
        const auto token=request.value("token",0u);
        Json response={{"token",token}};
        const auto op=request.value("op","");
        if (op!="projectList" && op!="projectMkdir" && token!=project_.OperationSession()) {
            response["error"]="目录请求已结束";
            return response;
        }
        auto result=project_.TakeResult();
        if (result) project_.Finish(*result,nullptr,false);
        auto valid=[](const std::wstring& path) {
            return !path.empty() && path.front()==L'/' && utf(path).size()<=4096 &&
                std::none_of(path.begin(),path.end(),[](wchar_t c){return c<32 || c==127;});
        };
        if (!token) response["error"]="无效的目录请求";
        else if (op=="projectCancel") {
            if (project_.OperationSession()==token) project_.CancelIo();
        } else if (op=="projectList") {
            const auto path=field(request,"target");
            if (!path.empty() && !valid(path)) response["error"]="请填写 Linux 绝对路径";
            else if (project_.Busy() || !project_.List(token,endpoint,path.empty()?L".":path))
                response["error"]="上次查询尚未结束，请稍后重试";
            else response["pending"]=true;
        } else if (op=="projectMkdir") {
            const auto path=field(request,"target");
            if (!valid(path) || path==L"/") response["error"]="无效的目录路径";
            else if (project_.Busy() || !project_.Mutate(token,endpoint,Controller::Mutation::CreateDirectory,{path},{},{}))
                response["error"]="上次操作尚未结束，请稍后重试";
            else response["pending"]=true;
        } else if (project_.OperationSession()==token) response["pending"]=true;
        else if (result && result->sessionId==token && result->kind==Controller::Kind::Mutation) {
            response["created"]=result->success;
            if (!result->success)
                response["error"]=result->error.empty() ? "创建目录失败，请检查权限或目录是否已存在" : utf(result->error);
        } else if (!result || result->sessionId!=token || !result->success || !valid(result->listing.directory))
            response["error"]="无法读取所选会话的项目目录";
        else {
            const auto& dir=result->listing.directory;
            response["path"]=utf(dir);
            std::set<std::string> folders;
            for (const auto& item: result->listing.entries) {
                if (!item.directory || !item.pathSafe || item.symlink) continue;
                const auto path=JoinSftpRemotePath(dir,item.name);
                if (valid(path)) folders.insert(utf(path));
                if (folders.size()==500) break;
            }
            response["children"]=folders;
        }
        return response;
    }

    void observe(const Json& request) {
        auto path = field(request, "osc");
        std::wstring prompt;
        if (TryExtractPromptDirectory(field(request, "prompt"), prompt)) {
            if (prompt == L"~") prompt = session_.sftpHomeDirectory;
            else if (prompt.rfind(L"~/", 0) == 0)
                prompt = JoinSftpRemotePath(session_.sftpHomeDirectory, prompt.substr(2));
            if (prompt != session_.lastPromptDirectory) {
                session_.lastPromptDirectory = prompt;
                if (path.empty()) path = prompt;
            }
        }
        if (path.empty() || path.front() != L'/') return;
        while (path.size() > 1 && path.back() == L'/') path.pop_back();
        if (path != session_.terminalDirectory) {
            if (!session_.failedSftpFollowDirectory.empty()) error_.clear();
            session_.terminalDirectory = path;
            session_.failedSftpFollowDirectory.clear();
            followPending_ = true;
        }
    }

    void batch(const Json& request, const Controller::Endpoint& endpoint) {
        const auto& dir = controller_.Directory();
        const auto op = request.value("op", "");
        auto destination = dir;
        const auto folder = field(request, "folder");
        std::map<std::wstring, const SftpEntry*> entries;
        for (const auto& item : controller_.Entries())
            if (item.pathSafe && !item.symlink) entries.emplace(item.name, &item);
        if (!folder.empty()) {
            const auto found = entries.find(folder);
            if (found == entries.end() || !found->second->directory || op != "uploads") {
                error_ = L"目标文件夹已变化，请刷新";
                return;
            }
            destination = JoinSftpRemotePath(dir, folder);
        }
        const auto& items = request.at("items");
        if (!items.is_array() || items.empty()) return;
        if ((op == "uploads" || op == "downloads") && !controller_.ActiveTransfer() && !controller_.Next())
            controller_.ClearFinished();
        std::vector<std::wstring> paths;
        std::vector<bool> directories;
        size_t failed = 0;
        for (const auto& row : items) {
            const auto name = field(row, "name");
            const auto local = field(row, "local");
            const bool replace = row.value("replace", false);
            if (op == "uploads") {
                if (local.empty() || !controller_.EnqueueUpload(1, local, destination, error_, replace))
                    ++failed;
                continue;
            }
            const auto found = entries.find(name);
            if (found == entries.end()) {
                if (op == "remove" || op == "chmod") { error_ = L"选中项目已变化，未执行操作"; return; }
                ++failed;
                continue;
            }
            const auto remote = JoinSftpRemotePath(dir, name);
            if (op == "remove" || op == "chmod") {
                paths.push_back(remote);
                directories.push_back(found->second->directory);
            } else if (local.empty() || found->second->directory ||
                       !controller_.EnqueueDownload(1, remote, local, found->second->size, replace, error_)) {
                ++failed;
            }
        }
        if (op == "chmod") {
            if (!controller_.Mutate(1, endpoint, Controller::Mutation::ChangeMode, paths, field(request,"mode"), {}))
                error_ = L"无法修改选中项目的权限";
            return;
        }
        if (!paths.empty() && !controller_.Mutate(1, endpoint, Controller::Mutation::Delete, paths, {}, directories))
            error_ = L"无法删除选中项目";
        if (failed) error_ = L"未加入队列 " + std::to_wstring(failed) + L" 项 " + error_;
    }

    void update() {
        if (auto progress = controller_.TakeProgress()) controller_.ApplyProgress(*progress);
        while (auto result = controller_.TakeResult()) {
            controller_.Finish(*result, &session_, true);
            if (result->kind == Controller::Kind::List) {
                if (!result->success) session_.failedSftpFollowDirectory = session_.sftpFollowInFlight;
                session_.sftpFollowInFlight.clear();
            }
            if (!result->success && !result->canceled) error_ = result->error;
            if (!result->success) continue;
            if (result->kind == Controller::Kind::List) {
                controller_.Sort(&session_);
                changed_ = true;
            }
            if (result->kind == Controller::Kind::Mutation) refresh_ = true;
            if (result->kind == Controller::Kind::Upload &&
                controller_.TakeRefresh().second == controller_.Directory()) refresh_ = true;
        }
    }

    void respond(const Controller::Endpoint& endpoint) {
        const auto& target = session_.terminalDirectory;
        if (session_.sftpFollowTerminal && followPending_ && !controller_.Busy() && !target.empty() &&
            target != controller_.Directory() && target != session_.failedSftpFollowDirectory) {
            refresh_ = false;
            followPending_ = false;
            if (controller_.List(1, endpoint, target)) session_.sftpFollowInFlight = target;
            else session_.failedSftpFollowDirectory = target;
        } else if (!target.empty() && target == controller_.Directory()) {
            followPending_ = false;
        }
        if (refresh_ && !controller_.Busy()) {
            refresh_ = false;
            if (!controller_.List(1, endpoint, controller_.Directory())) error_ = L"无法刷新目录";
        }
        while (!controller_.ActiveTransfer()) {
            const auto* next = controller_.Next();
            if (!next || controller_.Begin(next->id, endpoint)) break;
        }
        Json out = {{"follow",session_.sftpFollowTerminal},{"path",utf(controller_.Directory())},{"busy",controller_.Busy()},
                    {"active",controller_.ActiveTransfer() != 0},{"error",utf(error_)}};
        if (changed_) {
            out["sortColumn"]=int(controller_.SortColumn());
            out["ascending"]=controller_.SortAscending();
            auto& crumbs=out["crumbs"]=Json::array();
            for (const auto& part: BuildSftpBreadcrumbs(controller_.Directory()))
                crumbs.push_back({{"label",utf(part.label)},{"path",utf(part.path)}});
            auto& files = out["files"] = Json::array();
            for (const auto& e : controller_.Entries())
                files.push_back({{"name",utf(e.name)},{"folder",e.directory},{"size",e.size},
                    {"permissions",utf(e.permissions)},{"modified",utf(e.modifiedText)},
                    {"symlink",e.symlink},{"safe",e.pathSafe && !e.symlink}});
            changed_ = false;
        }
        auto& tasks = out["tasks"] = Json::array();
        for (const auto& t : controller_.Transfers())
            tasks.push_back({{"number",t.id},{"name",utf(t.name)},{"state",int(t.state)},
                {"upload",t.direction == Controller::Direction::Upload},{"percent",t.percent},
                {"bytes",t.transferred},{"total",t.total},{"speed",t.bytesPerSecond},
                {"error",utf(t.error)},{"replace",t.replaceExisting},
                {"target",utf(t.direction == Controller::Direction::Upload ? t.remotePath : t.localPath)}});
        const auto line = "SFTP " + out.dump() + "\n";
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }

    void act(const Json& request, const Controller::Endpoint& endpoint) {
        const auto op = request.value("op", "");
        if (op == "poll") return;
        if (op == "observe") return observe(request);
        if (op == "follow") {
            session_.sftpFollowTerminal = request.value("enabled",true);
            session_.failedSftpFollowDirectory.clear();
            followPending_ = session_.sftpFollowTerminal;
            error_.clear();
            return;
        }
        error_.clear();
        const auto id = request.value("number", 0ULL);
        if (op == "cancel") return controller_.Cancel(id);
        if (op == "clear") return controller_.ClearFinished();
        if (op == "retry") {
            for (const auto& task : controller_.Transfers()) {
                if (task.id != id) continue;
                if (task.replaceExisting) {
                    const auto& target = task.direction == Controller::Direction::Upload ? task.remotePath : task.localPath;
                    if (target.empty() || field(request, "confirmedTarget") != target) {
                        error_ = L"请重新确认覆盖目标";
                        return;
                    }
                }
                controller_.Retry(id, true, task.replaceExisting);
                return;
            }
            error_ = L"任务已移除";
            return;
        }
        auto validRemote = [](const std::wstring& path, bool allowRoot) {
            if (path.empty() || path.front() != L'/') return false;
            if (!allowRoot && path == L"/") return false;
            if (utf(path).size() > 4096) return false;
            return std::none_of(path.begin(), path.end(), [](wchar_t c) { return c < 32 || c == 127; });
        };
        if (op == "mcpNavigate") {
            auto next = field(request, "target");
            if (next == L"~") next = session_.sftpHomeDirectory;
            else if (next.rfind(L"~/", 0) == 0 && !session_.sftpHomeDirectory.empty())
                next = JoinSftpRemotePath(session_.sftpHomeDirectory, next.substr(2));
            if (!validRemote(next, true)) { error_ = L"请输入有效的远端绝对路径"; return; }
            followPending_ = false;
            session_.pendingSftpDirectory.clear();
            if (!controller_.List(1, endpoint, next)) error_ = L"无法读取目录";
            return;
        }
        if (op == "mcpMkdir") {
            const auto remote = field(request, "remotePath");
            if (!validRemote(remote, false)) { error_ = L"无效的远端目录路径"; return; }
            if (!controller_.Mutate(1, endpoint, Controller::Mutation::CreateDirectory, {remote}, {}, {}))
                error_ = L"无法创建远端目录";
            return;
        }
        if (op == "mcpRename") {
            const auto src = field(request, "oldPath");
            const auto dst = field(request, "newPath");
            if (!validRemote(src, false) || !validRemote(dst, false)) { error_ = L"无效的远端源或目标路径"; return; }
            if (!controller_.Mutate(1, endpoint, Controller::Mutation::Rename, {src, dst}, {}, {}))
                error_ = L"无法重命名远端项目";
            return;
        }
        if (op == "mcpDelete") {
            auto remote = field(request, "remotePath");
            bool isDir = request.value("directory", false);
            if (remote.size() > 1 && remote.back() == L'/') {
                isDir = true;
                while (remote.size() > 1 && remote.back() == L'/') remote.pop_back();
            }
            if (!validRemote(remote, false)) { error_ = L"无效的远端删除路径"; return; }
            if (!isDir && ParentSftpRemotePath(remote) == controller_.Directory()) {
                const auto leaf = BaseNameSftpRemotePath(remote);
                for (const auto& item : controller_.Entries()) {
                    if (item.name == leaf) { isDir = item.directory; break; }
                }
            }
            if (!controller_.Mutate(1, endpoint, Controller::Mutation::Delete, {remote}, {}, {isDir}))
                error_ = L"无法删除远端项目";
            return;
        }
        if (op == "mcpChmod") {
            const auto remote = field(request, "remotePath");
            const auto mode = field(request, "mode");
            if (!validRemote(remote, false) || (mode.size() != 3 && mode.size() != 4) ||
                std::any_of(mode.begin(), mode.end(), [](wchar_t c) { return c < L'0' || c > L'7'; })) {
                error_ = L"无效的远端路径或八进制权限";
                return;
            }
            if (!controller_.Mutate(1, endpoint, Controller::Mutation::ChangeMode, {remote}, mode, {}))
                error_ = L"无法修改远端文件权限";
            return;
        }
        if (op == "mcpUpload") {
            const auto local = field(request, "local");
            const auto remoteDir = field(request, "remote");
            if (local.empty() || !validRemote(remoteDir, true)) { error_ = L"无效的上传路径"; return; }
            if (!controller_.ActiveTransfer() && !controller_.Next()) controller_.ClearFinished();
            controller_.EnqueueUpload(1, local, remoteDir, error_, request.value("replace", false));
            return;
        }
        if (op == "mcpDownload") {
            const auto remote = field(request, "remote");
            const auto local = field(request, "local");
            if (local.empty() || !validRemote(remote, false)) { error_ = L"无效的下载路径"; return; }
            if (!controller_.ActiveTransfer() && !controller_.Next()) controller_.ClearFinished();
            const bool replace = request.value("replace", false);
            controller_.EnqueueDownload(1, remote, local, 0, replace, error_, replace);
            return;
        }
        const auto& dir = controller_.Directory();
        if (controller_.Busy() || field(request,"path") != dir) {
            error_ = L"目录已变化，请重新选择";
            return;
        }
        const auto name = field(request,"name");
        if (op == "uploads" || op == "downloads" || op == "remove" || op == "chmod") return batch(request, endpoint);
        if (op == "sort") {
            if (id > 2) return;
            controller_.ToggleSort(static_cast<SftpSortColumn>(id));
            controller_.Sort(&session_);
            changed_ = true;
        } else if (op == "navigate") {
            auto next=field(request,"target");
            if (next==L"~") next=session_.sftpHomeDirectory;
            else if (next.rfind(L"~/",0)==0 && !session_.sftpHomeDirectory.empty())
                next=JoinSftpRemotePath(session_.sftpHomeDirectory,next.substr(2));
            if (next.empty() || next.front()!=L'/' || next.find_first_of(L"\r\n\x001a")!=std::wstring::npos ||
                next.find(L'\0')!=std::wstring::npos) {
                error_=L"请输入绝对路径或 ~/ 路径";
                return;
            }
            followPending_ = false;
            session_.pendingSftpDirectory.clear();
            if (!controller_.List(1,endpoint,next)) error_=L"无法读取目录";
        } else if (op == "list" || op == "up") {
            const auto next = op == "up" ? ParentSftpRemotePath(dir) : dir;
            if (next != dir) followPending_ = false;
            if (!controller_.List(1, endpoint, next))
                error_ = L"无法读取目录";
        } else if (op == "upload") {
            if (!controller_.ActiveTransfer() && !controller_.Next()) controller_.ClearFinished();
            controller_.EnqueueUpload(1, field(request,"local"), dir, error_, request.value("replace",false));
        } else {
            const auto target = field(request,"target");
            if (op == "mkdir" || op == "rename") {
                if (target.empty() || target == L"." || target == L".." ||
                    target.find_first_of(L"/\\\r\n") != std::wstring::npos || target.find(L'\0') != std::wstring::npos) {
                    error_ = L"请输入有效名称";
                    return;
                }
                for (const auto& item : controller_.Entries())
                    if (item.name == target) { error_ = L"目标名称已存在"; return; }
                if (op == "mkdir") {
                    if (!controller_.Mutate(1, endpoint, Controller::Mutation::CreateDirectory,
                                            {JoinSftpRemotePath(dir,target)}, {}, {})) error_ = L"无法创建目录";
                    return;
                }
            }
            for (const auto& item : controller_.Entries()) {
                if (item.name != name || !item.pathSafe || item.symlink) continue;
                const auto remote = JoinSftpRemotePath(dir,name);
                if (op == "open" && item.directory && controller_.List(1,endpoint,remote)) {
                    followPending_ = false;
                    return;
                }
                if (op == "download" && !item.directory) {
                    if (!controller_.ActiveTransfer() && !controller_.Next()) controller_.ClearFinished();
                    controller_.EnqueueDownload(1, remote, field(request,"local"), item.size,
                                                request.value("replace",false), error_);
                    return;
                }
                if (op == "rename" && controller_.Mutate(1, endpoint, Controller::Mutation::Rename,
                        {remote,JoinSftpRemotePath(dir,target)}, {}, {})) return;
                if (op == "delete" && controller_.Mutate(1, endpoint, Controller::Mutation::Delete,
                        {remote}, {}, {item.directory})) return;
            }
            error_ = L"无法操作此项目，请刷新目录";
        }
    }
public:
    void handle(const std::string& data, const Controller::Endpoint& endpoint) {
        try {
            const auto request=Json::parse(data);
            const auto op=request.value("op","");
            if (op=="projectList" || op=="projectMkdir" || op=="projectPoll" || op=="projectCancel") {
                const auto line="PROJECT "+projectRequest(request,endpoint).dump()+"\n";
                std::fwrite(line.data(),1,line.size(),stderr);
                std::fflush(stderr);
                return;
            }
            update();
            act(request,endpoint);
        }
        catch (const Json::exception&) { error_ = L"SFTP 请求格式错误"; }
        respond(endpoint);
    }
};
}

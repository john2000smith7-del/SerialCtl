#pragma once
#include "SftpController.h"
#include "Win32Helpers.h"
#include "json.hpp"

namespace serialctl::qt {
// One instance per authenticated SSH helper. Only the stdin thread drives
// the controller. Workers leave results in its own synchronized mailboxes.
class SftpBridge {
    using Controller = SftpController;
    using Json = nlohmann::json;
    Controller controller_;
    Controller::Session session_;
    std::wstring error_;
    bool refresh_ = false;
    bool changed_ = false;
    static std::string utf(const std::wstring& s) { return WideToMultiByte(s, CP_UTF8); }
    static std::wstring field(const Json& request, const char* key) {
        const auto value = request.value(key, std::string{});
        return MultiByteToWide(reinterpret_cast<const BYTE*>(value.data()), value.size(), CP_UTF8);
    }

    void update() {
        if (auto progress = controller_.TakeProgress()) controller_.ApplyProgress(*progress);
        while (auto result = controller_.TakeResult()) {
            controller_.Finish(*result, &session_, true);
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
        if (refresh_ && !controller_.Busy()) {
            refresh_ = false;
            if (!controller_.List(1, endpoint, controller_.Directory())) error_ = L"无法刷新目录";
        }
        while (!controller_.ActiveTransfer()) {
            const auto* next = controller_.Next();
            if (!next || controller_.Begin(next->id, endpoint)) break;
        }
        Json out = {{"path",utf(controller_.Directory())},{"busy",controller_.Busy()},
                    {"active",controller_.ActiveTransfer() != 0},{"error",utf(error_)}};
        if (changed_) {
            auto& files = out["files"] = Json::array();
            for (const auto& e : controller_.Entries())
                files.push_back({{"name",utf(e.name)},{"folder",e.directory},{"size",e.size},
                    {"modified",utf(e.modifiedText)},{"safe",e.pathSafe && !e.symlink}});
            changed_ = false;
        }
        auto& tasks = out["tasks"] = Json::array();
        for (const auto& t : controller_.Transfers())
            tasks.push_back({{"number",t.id},{"name",utf(t.name)},{"state",int(t.state)},
                {"upload",t.direction == Controller::Direction::Upload},{"percent",t.percent},
                {"bytes",t.transferred},{"total",t.total},{"speed",t.bytesPerSecond},
                {"error",utf(t.error)},{"replace",t.replaceExisting}});
        const auto line = "SFTP " + out.dump() + "\n";
        std::fwrite(line.data(), 1, line.size(), stderr);
        std::fflush(stderr);
    }

    void act(const Json& request, const Controller::Endpoint& endpoint) {
        const auto op = request.value("op", "");
        if (op == "poll") return;
        error_.clear();
        const auto id = request.value("number", 0ULL);
        if (op == "cancel") return controller_.Cancel(id);
        if (op == "clear") return controller_.ClearFinished();
        if (op == "retry") {
            for (const auto& task : controller_.Transfers())
                if (task.id == id && !task.replaceExisting) controller_.Retry(id, true);
            return;
        }
        const auto& dir = controller_.Directory();
        if (controller_.Busy() || field(request,"path") != dir) {
            error_ = L"目录已变化，请重新选择";
            return;
        }
        const auto name = field(request,"name");
        if (op == "sort") {
            if (id > 2) return;
            controller_.ToggleSort(static_cast<SftpSortColumn>(id));
            controller_.Sort(&session_);
            changed_ = true;
        } else if (op == "list" || op == "up") {
            if (!controller_.List(1, endpoint, op == "up" ? ParentSftpRemotePath(dir) : dir))
                error_ = L"无法读取目录";
        } else if (op == "upload") {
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
                if (op == "open" && item.directory && controller_.List(1,endpoint,remote)) return;
                if (op == "download" && !item.directory) {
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
        update();
        try { act(Json::parse(data), endpoint); }
        catch (const Json::exception&) { error_ = L"SFTP 请求格式错误"; }
        respond(endpoint);
    }
};
}

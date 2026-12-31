#pragma once
#include "SftpController.h"
#include "ChildProcess.h"
#include "PasswordPipe.h"
#include "PuttyHostKey.h"
#include "Win32Helpers.h"
#include "json.hpp"
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <algorithm>
#include <thread>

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
    std::thread diffThread_;
    std::mutex diffMutex_;
    std::atomic_bool diffCancel_{false};
    unsigned diffToken_ = 0;
    bool diffDone_ = false;
    Json diffReply_;
    static std::string utf(const std::wstring& s) { return WideToMultiByte(s, CP_UTF8); }

    void joinDiffWorker() {
        diffCancel_.store(true);
        if (diffThread_.joinable()) diffThread_.join();
        diffCancel_.store(false);
    }

    static std::wstring findPlinkExecutable() {
        std::wstring path(32768, L'\0');
        const DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!len || len >= path.size()) return {};
        path.resize(len);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return {};
        const std::wstring candidate = path.substr(0, slash + 1) + L"plink.exe";
        return GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES ? candidate : std::wstring{};
    }

    static bool runRemotePlinkScript(const Controller::Endpoint& endpoint, const std::string& scriptUtf8,
                                     const std::atomic_bool& cancel, DWORD timeoutMs,
                                     std::string& stdoutOut, std::string& errorOut) {
        const std::wstring plink = findPlinkExecutable();
        if (plink.empty()) { errorOut = "未找到 plink.exe"; return false; }
        const std::uint64_t deadline = GetTickCount64() + timeoutMs;
        std::wstring hostKey, werr;
        if (!ResolvePuttyHostKey(plink, endpoint.host, endpoint.port, endpoint.username, endpoint.password,
                                 hostKey, werr, &cancel, {}, false, deadline)) {
            errorOut = utf(werr);
            return false;
        }
        PasswordPipe pwPipe;
        if (!endpoint.password.empty() && !pwPipe.Open(endpoint.password, werr)) {
            errorOut = utf(werr);
            return false;
        }
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr, nulErr = nullptr;
        auto cleanupHandles = [&] {
            if (inRead) CloseHandle(inRead);
            if (inWrite) CloseHandle(inWrite);
            if (outRead) CloseHandle(outRead);
            if (outWrite) CloseHandle(outWrite);
            if (nulErr) CloseHandle(nulErr);
        };
        if (!CreatePipe(&inRead, &inWrite, &sa, 65536) || !CreatePipe(&outRead, &outWrite, &sa, 65536)) {
            cleanupHandles();
            errorOut = "创建远程快照管道失败";
            return false;
        }
        if (!SetHandleInheritable(inWrite, false, L"stdin", werr) ||
            !SetHandleInheritable(outRead, false, L"stdout", werr)) {
            cleanupHandles();
            errorOut = utf(werr);
            return false;
        }
        nulErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (nulErr == INVALID_HANDLE_VALUE) {
            nulErr = nullptr;
            cleanupHandles();
            errorOut = "打开 NUL 失败";
            return false;
        }
        RestrictedProcessStartup startup;
        if (!startup.Initialize(inRead, outWrite, nulErr, {}, werr)) {
            cleanupHandles();
            errorOut = utf(werr);
            return false;
        }
        std::wstring cmdLine = QuoteCommandLineArgument(plink) +
            L" -batch -T -P " + std::to_wstring(endpoint.port) +
            L" -l " + QuoteCommandLineArgument(endpoint.username);
        if (!endpoint.password.empty())
            cmdLine += L" -pwfile " + QuoteCommandLineArgument(pwPipe.Name());
        if (!hostKey.empty())
            cmdLine += L" -hostkey " + QuoteCommandLineArgument(hostKey);
        cmdLine += L" " + QuoteCommandLineArgument(endpoint.host) + L" \"sh -s\"";
        std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
        cmdBuf.push_back(L'\0');
        PROCESS_INFORMATION pi{};
        const BOOL started = CreateProcessW(plink.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, startup.StartupInfo(), &pi);
        CloseHandle(inRead); inRead = nullptr;
        CloseHandle(outWrite); outWrite = nullptr;
        CloseHandle(nulErr); nulErr = nullptr;
        if (!started) {
            cleanupHandles();
            errorOut = "启动远程快照进程失败";
            return false;
        }
        // Write script to child stdin then close to signal EOF.
        size_t writtenTotal = 0;
        while (writtenTotal < scriptUtf8.size() && !cancel.load()) {
            pwPipe.Poll();
            DWORD chunk = 0;
            const DWORD want = static_cast<DWORD>(std::min<size_t>(4096, scriptUtf8.size() - writtenTotal));
            if (!WriteFile(inWrite, scriptUtf8.data() + writtenTotal, want, &chunk, nullptr) || !chunk) break;
            writtenTotal += chunk;
        }
        CloseHandle(inWrite); inWrite = nullptr;

        stdoutOut.clear();
        constexpr size_t kMaxOut = 2 * 1024 * 1024;
        char buf[4096];
        bool exited = false;
        while (!cancel.load()) {
            pwPipe.Poll();
            DWORD avail = 0;
            while (PeekNamedPipe(outRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD got = 0;
                const DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                if (!ReadFile(outRead, buf, toRead, &got, nullptr) || !got) break;
                if (stdoutOut.size() < kMaxOut) {
                    const size_t take = std::min<size_t>(got, kMaxOut - stdoutOut.size());
                    stdoutOut.append(buf, take);
                }
            }
            if (WaitForSingleObject(pi.hProcess, 25) == WAIT_OBJECT_0) {
                exited = true;
                break;
            }
            if (GetTickCount64() >= deadline) break;
        }
        if (exited) {
            DWORD avail = 0;
            while (PeekNamedPipe(outRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD got = 0;
                if (!ReadFile(outRead, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got) break;
                if (stdoutOut.size() < kMaxOut) {
                    const size_t take = std::min<size_t>(got, kMaxOut - stdoutOut.size());
                    stdoutOut.append(buf, take);
                }
            }
        } else {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(outRead);
        if (cancel.load()) { errorOut = "已取消远程快照"; return false; }
        if (!exited) { errorOut = "远程快照超时"; return false; }
        return true;
    }

    static std::string buildRemoteDiffBeforeScript(const std::string& cwd) {
        std::string s = "PY=$(command -v python3 || command -v python)\n"
                        "[ -n \"$PY\" ] || { echo 'SERIALCTL_REMOTE_DIFF_JSON:{\"error\":\"no_python\"}'; exit 0; }\n"
                        "exec \"$PY\" - << 'SERIALCTL_DIFF_BEFORE_EOF'\n"
                        "import hashlib, json, os, stat, sys, tempfile\n"
                        "cwd = " + Json(cwd).dump() + "\n";
        s += R"PY(
ART_EXT = (".o", ".obj", ".ko", ".a", ".so", ".exe", ".elf", ".pdb", ".pyc", ".class", ".bin", ".img")
SKIP_DIRS = {".git", ".svn", ".ssh", ".gnupg", ".aws", "node_modules", "__pycache__", ".venv",
             "build", "out", "obj", "objs", "objects", "output", "dist", "cmakefiles"}
def is_art(name):
    n = name.lower()
    return n.endswith(ART_EXT) or (n.startswith(".") and n.endswith((".o.cmd", ".ko.cmd")))
def read_text(path):
    try:
        st = os.lstat(path)
        if not stat.S_ISREG(st.st_mode) or st.st_size < 0 or st.st_size > 262144:
            return None, None
        with open(path, "rb") as f:
            raw = f.read(st.st_size + 1)
        if len(raw) != st.st_size or raw.startswith(b"\x7fELF") or b"\0" in raw:
            return None, None
        return raw.decode("utf-8", errors="replace"), hashlib.sha256(raw).hexdigest()
    except OSError:
        return None, None
files = {}
total_bytes = 0
if os.path.isdir(cwd):
    base_depth = cwd.rstrip("/").count("/")
    for folder, dirs, names in os.walk(cwd):
        depth = folder.rstrip("/").count("/") - base_depth
        if depth >= 5:
            dirs[:] = []
        else:
            dirs[:] = sorted(d for d in dirs if not d.startswith(".") and d.lower() not in SKIP_DIRS)
        for name in sorted(names):
            if len(files) >= 400 or total_bytes >= 4 * 1024 * 1024:
                break
            if name.startswith(".") or is_art(name):
                continue
            full = os.path.join(folder, name)
            txt, dig = read_text(full)
            if txt is None:
                continue
            rel = os.path.relpath(full, cwd).replace("\\", "/")
            files[rel] = {"digest": dig, "text": txt}
            total_bytes += len(txt.encode("utf-8", errors="ignore"))
        if len(files) >= 400 or total_bytes >= 4 * 1024 * 1024:
            break
fd, mark = tempfile.mkstemp(prefix=".serialctl-diff-", suffix=".json", dir="/tmp")
try:
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump({"cwd": cwd, "files": files}, f, ensure_ascii=True, separators=(",", ":"))
    print("SERIALCTL_REMOTE_DIFF_JSON:" + json.dumps({"mark": mark}, ensure_ascii=True, separators=(",", ":")))
except Exception as e:
    try: os.unlink(mark)
    except OSError: pass
    print("SERIALCTL_REMOTE_DIFF_JSON:" + json.dumps({"error": str(e)}, ensure_ascii=True))
SERIALCTL_DIFF_BEFORE_EOF
)PY";
        return s;
    }

    static std::string buildRemoteDiffAfterScript(const std::string& cwd, const std::string& mark) {
        std::string s = "PY=$(command -v python3 || command -v python)\n"
                        "[ -n \"$PY\" ] || { echo 'SERIALCTL_REMOTE_DIFF_JSON:{\"changes\":[]}'; exit 0; }\n"
                        "exec \"$PY\" - << 'SERIALCTL_DIFF_AFTER_EOF'\n"
                        "import difflib, hashlib, json, os, stat, sys\n"
                        "cwd = " + Json(cwd).dump() + "\n"
                        "mark = " + Json(mark).dump() + "\n";
        s += R"PY(
ART_EXT = (".o", ".obj", ".ko", ".a", ".so", ".exe", ".elf", ".pdb", ".pyc", ".class", ".bin", ".img")
SKIP_DIRS = {".git", ".svn", ".ssh", ".gnupg", ".aws", "node_modules", "__pycache__", ".venv",
             "build", "out", "obj", "objs", "objects", "output", "dist", "cmakefiles"}
def is_art(name):
    n = name.lower()
    return n.endswith(ART_EXT) or (n.startswith(".") and n.endswith((".o.cmd", ".ko.cmd")))
def read_text(path):
    try:
        st = os.lstat(path)
        if not stat.S_ISREG(st.st_mode) or st.st_size < 0 or st.st_size > 262144:
            return None, None
        with open(path, "rb") as f:
            raw = f.read(st.st_size + 1)
        if len(raw) != st.st_size or raw.startswith(b"\x7fELF") or b"\0" in raw:
            return None, None
        return raw.decode("utf-8", errors="replace"), hashlib.sha256(raw).hexdigest()
    except OSError:
        return None, None
def make_diff(rel, old_t, new_t, action):
    old_lines = old_t.splitlines(True) if old_t else []
    new_lines = new_t.splitlines(True) if new_t else []
    a_name = "/dev/null" if action == "create" else ("a/" + rel)
    b_name = "/dev/null" if action == "delete" else ("b/" + rel)
    diff_lines = list(difflib.unified_diff(old_lines, new_lines, fromfile=a_name, tofile=b_name, n=3))
    diff = "".join(diff_lines)
    added = sum(1 for l in diff_lines if l.startswith("+") and not l.startswith("+++"))
    removed = sum(1 for l in diff_lines if l.startswith("-") and not l.startswith("---"))
    trunc = False
    if len(diff.encode("utf-8")) > 48 * 1024:
        diff = diff[:46000] + "\n... [Diff 已截断]\n"
        trunc = True
    return diff, added, removed, trunc
before_files = {}
try:
    if mark.startswith("/tmp/.serialctl-diff-") and os.path.isfile(mark):
        with open(mark, "r", encoding="utf-8") as f:
            snap = json.load(f)
        before_files = snap.get("files", {})
except Exception:
    before_files = {}
finally:
    try:
        if mark.startswith("/tmp/.serialctl-diff-"):
            os.unlink(mark)
    except OSError:
        pass
after_files = {}
if os.path.isdir(cwd):
    base_depth = cwd.rstrip("/").count("/")
    for folder, dirs, names in os.walk(cwd):
        depth = folder.rstrip("/").count("/") - base_depth
        if depth >= 5:
            dirs[:] = []
        else:
            dirs[:] = sorted(d for d in dirs if not d.startswith(".") and d.lower() not in SKIP_DIRS)
        for name in sorted(names):
            if len(after_files) >= 500:
                break
            if name.startswith(".") or is_art(name):
                continue
            full = os.path.join(folder, name)
            txt, dig = read_text(full)
            if txt is None:
                continue
            rel = os.path.relpath(full, cwd).replace("\\", "/")
            after_files[rel] = {"digest": dig, "text": txt}
        if len(after_files) >= 500:
            break
records = []
for rel in sorted(set(before_files.keys()) | set(after_files.keys())):
    if len(records) >= 80:
        break
    b = before_files.get(rel)
    a = after_files.get(rel)
    if b is None and a is not None:
        diff, add_n, rem_n, tr = make_diff(rel, "", a["text"], "create")
        records.append({"path": rel, "action": "create", "diff": diff, "fullText": a["text"][:131072], "addedLines": add_n, "removedLines": rem_n, "truncated": tr})
    elif b is not None and a is None:
        diff, add_n, rem_n, tr = make_diff(rel, b["text"], "", "delete")
        records.append({"path": rel, "action": "delete", "diff": diff, "fullText": "", "addedLines": add_n, "removedLines": rem_n, "truncated": tr})
    elif b["digest"] != a["digest"]:
        diff, add_n, rem_n, tr = make_diff(rel, b["text"], a["text"], "edit")
        records.append({"path": rel, "action": "edit", "diff": diff, "fullText": a["text"][:131072], "addedLines": add_n, "removedLines": rem_n, "truncated": tr})
print("SERIALCTL_REMOTE_DIFF_JSON:" + json.dumps({"changes": records}, ensure_ascii=True, separators=(",", ":")))
SERIALCTL_DIFF_AFTER_EOF
)PY";
        return s;
    }

    static Json parseSentinelJson(const std::string& raw) {
        const std::string prefix = "SERIALCTL_REMOTE_DIFF_JSON:";
        const auto pos = raw.rfind(prefix);
        if (pos == std::string::npos) return Json{{"error", "未收到远程快照响应"}};
        size_t end = raw.find_first_of("\r\n", pos + prefix.size());
        const std::string body = raw.substr(pos + prefix.size(), end == std::string::npos ? std::string::npos : end - (pos + prefix.size()));
        auto parsed = Json::parse(body, nullptr, false);
        return parsed.is_object() ? parsed : Json{{"error", "远程快照 JSON 无效"}};
    }

    Json diffRequest(const Json& request, const Controller::Endpoint& endpoint) {
        const auto token = request.value("token", 0u);
        const auto op = request.value("op", "");
        Json response{{"token", token}};
        if (!token) { response["error"] = "无效的快照请求"; return response; }
        if (op == "remoteDiffCancel") {
            if (diffToken_ == token) {
                joinDiffWorker();
                diffToken_ = 0;
                diffDone_ = false;
            }
            return response;
        }
        if (op == "remoteDiffPoll") {
            std::lock_guard<std::mutex> lock(diffMutex_);
            if (diffToken_ != token) { response["error"] = "快照请求已结束"; return response; }
            if (!diffDone_) { response["pending"] = true; return response; }
            auto done = std::move(diffReply_);
            diffToken_ = 0;
            diffDone_ = false;
            done["token"] = token;
            return done;
        }
        if (op == "remoteDiffBefore" || op == "remoteDiffAfter") {
            const auto target = request.value("target", "");
            const auto mark = request.value("mark", "");
            if (target.empty() || target.front() != '/' || target.size() > 4096) {
                response["error"] = "无效的远程目录路径";
                return response;
            }
            joinDiffWorker();
            {
                std::lock_guard<std::mutex> lock(diffMutex_);
                diffToken_ = token;
                diffDone_ = false;
                diffReply_ = Json::object();
            }
            const bool isAfter = (op == "remoteDiffAfter");
            const std::string script = isAfter ? buildRemoteDiffAfterScript(target, mark)
                                               : buildRemoteDiffBeforeScript(target);
            diffThread_ = std::thread([this, endpoint, script, isAfter]() {
                std::string out, err;
                Json res;
                if (!runRemotePlinkScript(endpoint, script, diffCancel_, isAfter ? 12000u : 9000u, out, err)) {
                    res = Json{{"error", err.empty() ? "远程快照执行失败" : err}};
                } else {
                    res = parseSentinelJson(out);
                }
                res["phase"] = isAfter ? "after" : "before";
                std::lock_guard<std::mutex> lock(diffMutex_);
                diffReply_ = std::move(res);
                diffDone_ = true;
            });
            response["pending"] = true;
            return response;
        }
        response["error"] = "未知的快照操作";
        return response;
    }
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
            std::uint64_t knownSize = 0;
            const auto& listedDir = controller_.Directory();
            if (!listedDir.empty() && ParentSftpRemotePath(remote) == listedDir) {
                const auto base = BaseNameSftpRemotePath(remote);
                for (const auto& entry : controller_.Entries()) {
                    if (!entry.directory && entry.name == base) { knownSize = entry.size; break; }
                }
            }
            controller_.EnqueueDownload(1, remote, local, knownSize, replace, error_, replace);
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
    ~SftpBridge() { joinDiffWorker(); }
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
            if (op=="remoteDiffBefore" || op=="remoteDiffAfter" || op=="remoteDiffPoll" || op=="remoteDiffCancel") {
                const auto line="DIFF "+diffRequest(request,endpoint).dump()+"\n";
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

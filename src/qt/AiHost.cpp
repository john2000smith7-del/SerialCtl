// One CodexSession per helper. The native session owns protocol framing and
// network workers. Connection secrets are only accepted on the private pipe.
#include "CodexSession.h"
#include "LocalWorkspace.h"
#include "WorkspaceInstructions.h"
#include "RemoteAttachments.h"
#include "Win32Helpers.h"
#include "PlatformConnection.h"
#include "AiLegacyHistory.h"
#include "AiHostEntry.h"
#include <condition_variable>
#include <filesystem>
#include <fstream>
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

static std::string readLocalFullText(const std::wstring& rootDir, const std::string& relPath) {
    if (rootDir.empty() || relPath.empty() || relPath.find("..") != std::string::npos) return {};
    std::error_code ec;
    const auto base = std::filesystem::weakly_canonical(std::filesystem::path(rootDir), ec);
    if (ec) return {};
    const auto full = std::filesystem::weakly_canonical(base / std::filesystem::u8path(relPath), ec);
    if (ec) return {};
    const auto baseStr = base.native();
    const auto fullStr = full.native();
    if (fullStr.size() < baseStr.size() || fullStr.compare(0, baseStr.size(), baseStr) != 0) return {};
    if (!std::filesystem::is_regular_file(full, ec) || ec) return {};
    const auto sz = std::filesystem::file_size(full, ec);
    if (ec || sz == 0 || sz > 131072) return {};
    std::ifstream in(full, std::ios::binary);
    if (!in) return {};
    std::string buf(static_cast<size_t>(sz), '\0');
    in.read(buf.data(), static_cast<std::streamsize>(sz));
    if (in.gcount() != static_cast<std::streamsize>(sz)) return {};
    if (buf.find('\0') != std::string::npos) return {};
    return buf;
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
    const auto rootW = wide(request.at("root").get<std::string>());
    if (!service.Configure(true,rootW,true,error)) {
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
        std::string fullText;
        if (!r.diffText.empty() && r.action != "delete" && r.gitLayer != Layer::Commit)
            fullText = readLocalFullText(rootW, r.path);
        entries.push_back({{"id",r.changeId},{"path",r.path},{"action",r.action},{"source",source},
                           {"detail",r.detail},{"diff",r.diffText},{"fullText",fullText},
                           {"truncated",r.truncated},
                           {"addedLines",r.addedLines},{"removedLines",r.removedLines}});
    }
    publish({{"entries",entries},{"notice",result.notice},{"preview",result.previewId}});
    return 0;
}

// One disposable process per authorized turn. Neither the root nor the
// access mode can be selected or changed by model-supplied tool arguments.
int workspaceMain() {
    LocalWorkspaceService service;
    std::wstring configuredRoot;
    service.AddObserver({},[&configuredRoot](const FileChangeRecord& record) {
        const auto fullText = record.action != "delete" ? readLocalFullText(configuredRoot, record.path) : std::string{};
        publish({{"event","fileChanged"},{"path",record.path},{"action",record.action},
                 {"detail",record.detail},{"diff",record.diffText},{"fullText",fullText},
                 {"truncated",record.truncated},
                 {"addedLines",record.addedLines},{"removedLines",record.removedLines}});
    });
    std::string line,error;
    if (!std::getline(std::cin,line) || line.size()>128*1024) return 2;
    auto config=Json::parse(line,nullptr,false);
    if (!config.is_object() || !config["root"].is_string() || !config["readOnly"].is_boolean()) return 2;
    configuredRoot = wide(config["root"].get<std::string>());
    const bool active=service.Configure(true,configuredRoot,config["readOnly"].get<bool>(),error);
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
    bool local_ = false, gateway_ = false, remoteCodex_ = false, platformMode_ = false;
    std::string historyProfile_;
    // The response callback and the private request pipe run on different threads.
    std::mutex practiceMutex_;
    PracticeEditor editor_;
    std::string project_, action_;
    unsigned practiceToken_=0;
    std::set<unsigned> discardedPractices_;
    std::mutex snapshotMutex_;
    unsigned internalToken_=0x40000000u;
    unsigned snapshotBeforeToken_=0;
    unsigned snapshotAfterToken_=0;
    unsigned pendingSendToken_=0;
    Json pendingSendParams_;
    std::string snapshotCwd_;
    std::string snapshotMarkFile_;
    bool turnSawExec_=false;
    std::string turnConvId_, turnTaskId_;
    Json pendingTaskFinished_;
    CodexSession session_;

    static Json makePythonCommand(const std::string& cwd, const std::string& script,
                                  const std::vector<std::string>& extraArgs, int timeoutMs, int outputCap) {
        Json argv = Json::array({"sh", "-c",
            "s=\"$1\"; shift; command -v python3 >/dev/null 2>&1 && exec python3 -c \"$s\" \"$@\" || exec python -c \"$s\" \"$@\"",
            "serialctl-py", script});
        for (const auto& a : extraArgs) argv.push_back(a);
        return {{"command", std::move(argv)}, {"cwd", cwd}, {"timeoutMs", timeoutMs}, {"outputBytesCap", outputCap}};
    }

    static Json makeMarkBeforeParams(const std::string& cwd) {
        static const std::string script = R"PY(
import hashlib, json, os, stat, subprocess, sys, tempfile, time
cwd = os.path.realpath(sys.argv[1])
if cwd == "/" or not os.path.isdir(cwd):
    sys.exit(2)
ART_EXT = (".o", ".obj", ".ko", ".a", ".so", ".exe", ".elf", ".pdb", ".pyc", ".class", ".bin", ".img")
def is_art(name):
    n = name.lower()
    return n.endswith(ART_EXT) or (n.startswith(".") and n.endswith((".o.cmd", ".ko.cmd")))
def read_small_text(path, budget):
    try:
        st = os.lstat(path)
        if not stat.S_ISREG(st.st_mode) or st.st_size < 0 or st.st_size > min(65536, budget):
            return None, 0
        with open(path, "rb") as f:
            raw = f.read(st.st_size + 1)
        if len(raw) != st.st_size or raw.startswith(b"\x7fELF") or b"\0" in raw:
            return None, 0
        return {"digest": hashlib.sha256(raw).hexdigest(), "text": raw.decode("utf-8", errors="replace")}, len(raw)
    except OSError:
        return None, 0

state = {"isGit": False, "cwd": cwd}
try:
    r = subprocess.run(["git", "-C", cwd, "rev-parse", "--show-toplevel"],
                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=2.5)
    if r.returncode == 0:
        root = r.stdout.decode("utf-8", errors="replace").strip()
        if root and os.path.isdir(root):
            st_r = subprocess.run(["git", "-C", root, "status", "--porcelain=v1", "-z", "--untracked-files=all"],
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=4.0)
            if st_r.returncode == 0:
                state["isGit"] = True
                state["root"] = root
                dirty = {}
                budget = 768 * 1024
                tokens = st_r.stdout.split(b"\0")
                i = 0
                while i < len(tokens) and len(dirty) < 150:
                    entry = tokens[i]
                    i += 1
                    if len(entry) < 4:
                        continue
                    code = entry[:2].decode("ascii", errors="ignore")
                    rel = entry[3:].decode("utf-8", errors="replace")
                    if code[0] in ("R", "C") or code[1] in ("R", "C"):
                        if i < len(tokens):
                            i += 1
                    if is_art(os.path.basename(rel)):
                        continue
                    full = os.path.join(root, rel)
                    info, used = read_small_text(full, budget)
                    budget -= used
                    if info is not None:
                        dirty[rel] = info
                    else:
                        try:
                            s = os.lstat(full)
                            dirty[rel] = {"stamp": [s.st_size, s.st_mtime_ns]}
                        except OSError:
                            dirty[rel] = {"missing": True}
                state["dirty"] = dirty
except Exception:
    pass

if not state["isGit"]:
    top = {}
    budget = 512 * 1024
    try:
        with os.scandir(cwd) as it:
            count = 0
            for ent in it:
                if count >= 250:
                    break
                count += 1
                if ent.name.startswith(".") or is_art(ent.name):
                    continue
                try:
                    if not ent.is_file(follow_symlinks=False):
                        continue
                    s = ent.stat(follow_symlinks=False)
                    item = {"stamp": [s.st_size, s.st_mtime_ns]}
                    info, used = read_small_text(ent.path, budget)
                    budget -= used
                    if info is not None:
                        item.update(info)
                    top[ent.name] = item
                except OSError:
                    pass
    except OSError:
        pass
    state["top"] = top

fd, mark = tempfile.mkstemp(prefix=".serialctl-mark-")
try:
    os.chmod(mark, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(state, f, ensure_ascii=True, separators=(",", ":"))
    os.utime(mark, None)
except Exception:
    try:
        os.unlink(mark)
    except OSError:
        pass
    sys.exit(2)
print(json.dumps({"mark": mark, "isGit": state["isGit"]}, ensure_ascii=True, separators=(",", ":")))
)PY";
        return makePythonCommand(cwd, script, {cwd}, 6000, 32768);
    }

    static Json makeDiffAfterParams(const std::string& cwd, const std::string& markFile) {
        static const std::string script = R"PY(
import difflib, hashlib, json, os, stat, subprocess, sys
mark = sys.argv[1]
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
def count_diff(diff):
    a = r = 0
    for l in diff.splitlines():
        if l.startswith("+") and not l.startswith("+++"): a += 1
        elif l.startswith("-") and not l.startswith("---"): r += 1
    return a, r

try:
    mark_mtime = os.stat(mark).st_mtime_ns
    with open(mark, "r", encoding="utf-8") as f:
        before = json.load(f)
except Exception:
    try: os.unlink(mark)
    except OSError: pass
    print("[]")
    sys.exit(0)
finally:
    try: os.unlink(mark)
    except OSError: pass

records = []
if before.get("isGit"):
    root = before.get("root", "")
    old_dirty = before.get("dirty", {})
    try:
        st_r = subprocess.run(["git", "-C", root, "status", "--porcelain=v1", "-z", "--untracked-files=all"],
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=4.0)
        if st_r.returncode == 0:
            tokens = st_r.stdout.split(b"\0")
            i = 0
            while i < len(tokens) and len(records) < 80:
                entry = tokens[i]
                i += 1
                if len(entry) < 4:
                    continue
                code = entry[:2].decode("ascii", errors="ignore")
                rel = entry[3:].decode("utf-8", errors="replace")
                if code[0] in ("R", "C") or code[1] in ("R", "C"):
                    if i < len(tokens): i += 1
                if is_art(os.path.basename(rel)):
                    continue
                full = os.path.join(root, rel)
                prev = old_dirty.get(rel)
                if code == "??":
                    txt, dig = read_text(full)
                    if txt is None:
                        continue
                    if prev is not None and prev.get("digest") == dig:
                        continue
                    action = "create" if prev is None else "edit"
                    old_txt = prev.get("text", "") if prev else ""
                    diff, a, r, tr = make_diff(rel, old_txt, txt, action)
                    records.append({"path": rel, "action": action, "diff": diff, "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": tr})
                elif "D" in code:
                    if prev is not None and prev.get("missing"):
                        continue
                    d_r = subprocess.run(["git", "-C", root, "diff", "HEAD", "--", rel],
                                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=3.0)
                    diff = d_r.stdout.decode("utf-8", errors="replace") if d_r.returncode == 0 else ""
                    a, r = count_diff(diff)
                    records.append({"path": rel, "action": "delete", "diff": diff[:48000], "fullText": "", "addedLines": a, "removedLines": r, "truncated": len(diff) > 48000})
                else:
                    txt, dig = read_text(full)
                    if txt is None:
                        continue
                    if prev is not None:
                        if prev.get("digest") == dig:
                            continue
                        if "text" in prev:
                            diff, a, r, tr = make_diff(rel, prev["text"], txt, "edit")
                            records.append({"path": rel, "action": "edit", "diff": diff, "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": tr})
                            continue
                    d_r = subprocess.run(["git", "-C", root, "diff", "HEAD", "--", rel],
                                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=3.0)
                    diff = d_r.stdout.decode("utf-8", errors="replace") if d_r.returncode == 0 else ""
                    if not diff:
                        diff, a, r, tr = make_diff(rel, "", txt, "create")
                        records.append({"path": rel, "action": "create", "diff": diff, "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": tr})
                    else:
                        a, r = count_diff(diff)
                        records.append({"path": rel, "action": "edit", "diff": diff[:48000], "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": len(diff) > 48000})
    except Exception:
        pass
else:
    cwd = before.get("cwd", "")
    top_before = before.get("top", {})
    # Walk only directories with shallow bound, picking ONLY files newer than mark_mtime!
    base_depth = cwd.rstrip("/").count("/")
    for folder, dirs, names in os.walk(cwd):
        depth = folder.rstrip("/").count("/") - base_depth
        if depth >= 5:
            dirs[:] = []
        else:
            dirs[:] = sorted(d for d in dirs if not d.startswith(".") and d.lower() not in SKIP_DIRS)
        for name in sorted(names):
            if len(records) >= 80:
                break
            if name.startswith(".") or is_art(name):
                continue
            full = os.path.join(folder, name)
            try:
                st = os.lstat(full)
                if not stat.S_ISREG(st.st_mode) or st.st_mtime_ns < mark_mtime - 50_000_000:
                    continue
            except OSError:
                continue
            txt, dig = read_text(full)
            if txt is None:
                continue
            rel = os.path.relpath(full, cwd).replace("\\", "/")
            prev = top_before.get(name) if folder == cwd else None
            if prev is not None:
                if prev.get("digest") == dig:
                    continue
                if "text" in prev:
                    diff, a, r, tr = make_diff(rel, prev["text"], txt, "edit")
                    records.append({"path": rel, "action": "edit", "diff": diff, "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": tr})
                    continue
            action = "create" if prev is None else "edit"
            diff, a, r, tr = make_diff(rel, "", txt, "create")
            records.append({"path": rel, "action": action, "diff": diff, "fullText": txt[:131072], "addedLines": a, "removedLines": r, "truncated": tr})
        if len(records) >= 80:
            break

print(json.dumps(records, ensure_ascii=True, separators=(",", ":")))
)PY";
        return makePythonCommand(cwd, script, {markFile}, 8000, 2097152);
    }

    static Json makeRemoteGitParams(const std::string& cwd, const std::string& previewPath) {
        static const std::string script = R"PY(
import difflib, json, os, stat, subprocess, sys
cwd = os.path.realpath(sys.argv[1])
preview = sys.argv[2] if len(sys.argv) > 2 else ""
ART_EXT = (".o", ".obj", ".ko", ".a", ".so", ".exe", ".elf", ".pdb", ".pyc", ".class", ".bin", ".img")
def is_art(name):
    n = name.lower()
    return n.endswith(ART_EXT) or (n.startswith(".") and n.endswith((".o.cmd", ".ko.cmd")))
def count_diff(diff):
    a = r = 0
    for l in diff.splitlines():
        if l.startswith("+") and not l.startswith("+++"): a += 1
        elif l.startswith("-") and not l.startswith("---"): r += 1
    return a, r
def read_text(path):
    try:
        st = os.lstat(path)
        if not stat.S_ISREG(st.st_mode) or st.st_size < 0 or st.st_size > 262144:
            return None
        with open(path, "rb") as f:
            raw = f.read(st.st_size + 1)
        if len(raw) != st.st_size or raw.startswith(b"\x7fELF") or b"\0" in raw:
            return None
        return raw.decode("utf-8", errors="replace")
    except OSError:
        return None

try:
    r = subprocess.run(["git", "-C", cwd, "rev-parse", "--show-toplevel"],
                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=3.0)
    if r.returncode != 0:
        print(json.dumps({"isRepo": False, "entries": [], "notice": "当前目录不是 Git 仓库", "preview": ""}, ensure_ascii=True))
        sys.exit(0)
    root = r.stdout.decode("utf-8", errors="replace").strip()
    st_r = subprocess.run(["git", "-C", root, "status", "--porcelain=v1", "-z", "--untracked-files=all"],
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=5.0)
    if st_r.returncode != 0:
        print(json.dumps({"isRepo": True, "entries": [], "notice": "无法读取 Git 状态", "preview": ""}, ensure_ascii=True))
        sys.exit(0)
    entries = []
    tokens = st_r.stdout.split(b"\0")
    i = 0
    while i < len(tokens) and len(entries) < 150:
        entry = tokens[i]
        i += 1
        if len(entry) < 4:
            continue
        code = entry[:2].decode("ascii", errors="ignore")
        rel = entry[3:].decode("utf-8", errors="replace")
        if code[0] in ("R", "C") or code[1] in ("R", "C"):
            if i < len(tokens): i += 1
        if is_art(os.path.basename(rel)):
            continue
        if code == "??":
            action, source = "create", "未跟踪"
        elif "D" in code:
            action, source = "delete", "已暂存" if code[0] == "D" else "未暂存"
        elif code[0] == "A":
            action, source = "create", "已暂存"
        elif code[0] in ("R", "C"):
            action, source = "move", "已暂存"
        else:
            action, source = "edit", "已暂存" if code[0] != " " and code[1] == " " else "未暂存"
        entries.append({"id": rel, "path": rel, "action": action, "source": source,
                        "detail": "", "diff": "", "addedLines": 0, "removedLines": 0, "truncated": False})
    if not entries:
        print(json.dumps({"isRepo": True, "entries": [], "notice": "Git 工作区干净", "preview": ""}, ensure_ascii=True))
        sys.exit(0)
    active_preview = preview if any(e["id"] == preview for e in entries) else entries[0]["id"]
    # Populate diffs for the active file + up to 20 entries so file stats (+N -M) and switching are instant
    for idx, e in enumerate(entries):
        need_diff = (e["id"] == active_preview) or (idx < 20)
        if not need_diff:
            continue
        rel = e["path"]
        full = os.path.join(root, rel)
        if e["source"] == "未跟踪":
            txt = read_text(full)
            if txt is None:
                e["detail"] = "二进制或超大文件，无文本预览"
                continue
            lines = txt.splitlines(True)
            diff_lines = list(difflib.unified_diff([], lines, fromfile="/dev/null", tofile="b/" + rel, n=3))
            diff = "".join(diff_lines)
            e["addedLines"] = len(lines)
            if len(diff.encode("utf-8")) > 48 * 1024:
                diff = diff[:46000] + "\n... [Diff 已截断]\n"
                e["truncated"] = True
            e["diff"] = diff
            e["fullText"] = txt[:131072]
        else:
            d_r = subprocess.run(["git", "-C", root, "diff", "HEAD", "--", rel],
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=3.0)
            diff = d_r.stdout.decode("utf-8", errors="replace") if d_r.returncode == 0 else ""
            if not diff:
                d_r = subprocess.run(["git", "-C", root, "diff", "--cached", "--", rel],
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=3.0)
                diff = d_r.stdout.decode("utf-8", errors="replace") if d_r.returncode == 0 else ""
            a, r_cnt = count_diff(diff)
            e["addedLines"], e["removedLines"] = a, r_cnt
            if len(diff.encode("utf-8")) > 48 * 1024:
                diff = diff[:46000] + "\n... [Diff 已截断]\n"
                e["truncated"] = True
            e["diff"] = diff
            if e["action"] != "delete":
                txt = read_text(full)
                if txt is not None:
                    e["fullText"] = txt[:131072]
    print(json.dumps({"isRepo": True, "entries": entries, "notice": "", "preview": active_preview}, ensure_ascii=True, separators=(",", ":")))
except Exception as ex:
    print(json.dumps({"isRepo": False, "entries": [], "notice": "远程 Git 查询失败", "preview": ""}, ensure_ascii=True))
)PY";
        return makePythonCommand(cwd, script, {cwd, previewPath}, 10000, 2097152);
    }

    static std::string parseMarkFileOutput(const Json& result) {
        if (!result.is_object() || result.value("exitCode", -1) != 0 ||
            !result.contains("stdout") || !result["stdout"].is_string()) return {};
        const auto parsed = Json::parse(result["stdout"].get<std::string>(), nullptr, false);
        if (!parsed.is_object() || !parsed.contains("mark") || !parsed["mark"].is_string()) return {};
        return parsed["mark"].get<std::string>();
    }

    static Json parseDiffAfterOutput(const Json& result) {
        if (!result.is_object() || result.value("exitCode", -1) != 0 ||
            !result.contains("stdout") || !result["stdout"].is_string()) return Json::array();
        const auto parsed = Json::parse(result["stdout"].get<std::string>(), nullptr, false);
        return parsed.is_array() ? parsed : Json::array();
    }

    void clearSnapshotState() {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        snapshotBeforeToken_ = 0;
        snapshotAfterToken_ = 0;
        pendingSendToken_ = 0;
        pendingSendParams_ = nullptr;
        snapshotCwd_.clear();
        snapshotMarkFile_.clear();
        turnSawExec_ = false;
        turnConvId_.clear();
        turnTaskId_.clear();
        pendingTaskFinished_ = nullptr;
    }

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
        const auto evKind = event.value("event", "");
        if (evKind == "response") {
            const auto responseToken = event.value("token", 0u);
            {
                std::unique_lock<std::mutex> slock(snapshotMutex_);
                if (snapshotBeforeToken_ && responseToken == snapshotBeforeToken_) {
                    const unsigned sendTok = pendingSendToken_;
                    Json sendParams = std::move(pendingSendParams_);
                    snapshotBeforeToken_ = 0;
                    pendingSendToken_ = 0;
                    pendingSendParams_ = nullptr;
                    if (!event.contains("error"))
                        snapshotMarkFile_ = parseMarkFileOutput(event.value("result", Json::object()));
                    slock.unlock();
                    if (sendTok && !session_.Request(Operation::StartTask, sendTok, sendParams)) {
                        clearSnapshotState();
                        publish({{"event", "response"}, {"token", sendTok}, {"error", u8"AI 服务尚未就绪或请求未能提交"}});
                    }
                    return;
                }
                if (snapshotAfterToken_ && responseToken == snapshotAfterToken_) {
                    snapshotAfterToken_ = 0;
                    const Json finished = std::move(pendingTaskFinished_);
                    const std::string convId = turnConvId_;
                    const std::string taskId = turnTaskId_;
                    snapshotMarkFile_.clear();
                    pendingTaskFinished_ = nullptr;
                    snapshotCwd_.clear();
                    turnSawExec_ = false;
                    slock.unlock();
                    if (!event.contains("error")) {
                        Json fc = parseDiffAfterOutput(event.value("result", Json::object()));
                        if (fc.is_array() && !fc.empty()) {
                            publish({{"event", "turnDiff"}, {"conversationId", convId}, {"taskId", taskId},
                                     {"fileChanges", std::move(fc)}});
                        }
                    }
                    if (finished.is_object()) publish(finished);
                    return;
                }
                if (responseToken >= 0x40000000u) return;
                if (event.contains("result") && event["result"].is_object() &&
                    event["result"].contains("taskId") && event["result"]["taskId"].is_string()) {
                    const auto tid = event["result"]["taskId"].get<std::string>();
                    if (!tid.empty()) turnTaskId_ = tid;
                }
            }
            std::lock_guard<std::mutex> lock(practiceMutex_);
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
        if (evKind == "taskStarted") {
            std::lock_guard<std::mutex> slock(snapshotMutex_);
            const auto tid = event.value("taskId", std::string());
            const auto cid = event.value("conversationId", std::string());
            if (!tid.empty()) turnTaskId_ = tid;
            if (!cid.empty()) turnConvId_ = cid;
        } else if (evKind == "serverTool" && event.value("execKind", "") == "codex") {
            std::lock_guard<std::mutex> slock(snapshotMutex_);
            turnSawExec_ = true;
        } else if (evKind == "taskFinished") {
            unsigned snapTok = 0;
            std::string cwd, markFile;
            {
                std::lock_guard<std::mutex> slock(snapshotMutex_);
                if (remoteCodex_ && !snapshotMarkFile_.empty() && turnSawExec_ && !snapshotCwd_.empty() &&
                    event.value("status", "") == "completed") {
                    pendingTaskFinished_ = event;
                    const auto cid = event.value("conversationId", std::string());
                    const auto tid = event.value("taskId", std::string());
                    if (!cid.empty()) turnConvId_ = cid;
                    if (!tid.empty()) turnTaskId_ = tid;
                    snapTok = ++internalToken_;
                    snapshotAfterToken_ = snapTok;
                    cwd = snapshotCwd_;
                    markFile = snapshotMarkFile_;
                } else {
                    markFile = std::move(snapshotMarkFile_);
                    snapshotMarkFile_.clear();
                    snapshotCwd_.clear();
                    turnSawExec_ = false;
                }
            }
            if (snapTok) {
                if (!session_.Request(Operation::RunCommand, snapTok, makeDiffAfterParams(cwd, markFile))) {
                    clearSnapshotState();
                    publish(event);
                }
                return;
            }
            if (!markFile.empty() && remoteCodex_) {
                session_.Request(Operation::RunCommand, ++internalToken_,
                                 {{"command", Json::array({"rm", "-f", "--", markFile})}, {"cwd", "/"}, {"timeoutMs", 2000}, {"outputBytesCap", 1024}});
            }
        } else if (evKind == "disconnected") {
            clearSnapshotState();
        }
        if (platformMode_ && evKind=="error" && event.value("category","")=="connection" &&
            event.contains("message") && event["message"].is_string()) {
            Json enriched = event;
            enriched["message"] = WideToMultiByte(PlatformConnectionFailure(wide(event["message"].get<std::string>())), CP_UTF8);
            publish(enriched);
            return;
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
            settings.platformMode = msg.value("platformMode", false);
            settings.employeeNumber = wide(msg.value("employeeNumber", ""));
            platformMode_ = settings.platformMode;
            if (settings.platformMode) {
                unsigned mapped = 0;
                if (PlatformSshPort(settings.employeeNumber, mapped)) settings.port = mapped;
            }
        } else {
            platformMode_ = false;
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
            {"models",Operation::Models},{"defaults",Operation::Defaults},{"setConfig",Operation::SetConfig},
            {"new",Operation::NewConversation},{"restore",Operation::RestoreConversation},
            {"send",Operation::StartTask},{"stop",Operation::StopTask},{"compact",Operation::CompactConversation}};
        const auto token = msg.at("token").get<unsigned>();
        if (op=="practices") return practiceRequest(token,msg.at("params"));
        if (op=="remoteGit") {
            const auto cwd = msg.at("params").value("cwd", std::string());
            const auto preview = msg.at("params").value("preview", std::string());
            if (!remoteCodex_ || cwd.empty() || cwd.front() != '/' || cwd.size() > 4096 ||
                std::any_of(cwd.begin(), cwd.end(), [](unsigned char c) { return c < 32 || c == 127; })) {
                publish({{"event", "response"}, {"token", token}, {"error", u8"无效的远程目录路径"}});
                return;
            }
            if (!session_.Request(Operation::RunCommand, token, makeRemoteGitParams(cwd, preview)))
                publish({{"event", "response"}, {"token", token}, {"error", u8"无法提交远程 Git 查询"}});
            return;
        }
        if (op=="mkdir") {
            const auto path = msg.at("params").value("path", std::string());
            if (!remoteCodex_ || path.size() <= 1 || path.front() != '/' || path.size() > 4096 ||
                std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32 || c == 127; })) {
                publish({{"event", "response"}, {"token", token}, {"error", u8"无效的远程目录路径"}});
                return;
            }
            const Json cmd = {{"command", Json::array({"mkdir", "--", path})}, {"cwd", "/"}, {"timeoutMs", 5000}, {"outputBytesCap", 16384}};
            if (!session_.Request(Operation::RunCommand, token, cmd))
                publish({{"event", "response"}, {"token", token}, {"error", u8"无法提交创建目录请求"}});
            return;
        }
        if (op=="stop") {
            Json flushFinished;
            unsigned cancelSend = 0;
            {
                std::lock_guard<std::mutex> slock(snapshotMutex_);
                if (snapshotBeforeToken_) {
                    cancelSend = pendingSendToken_;
                    snapshotBeforeToken_ = 0;
                    pendingSendToken_ = 0;
                    pendingSendParams_ = nullptr;
                    snapshotCwd_.clear();
                    snapshotMarkFile_.clear();
                }
                if (snapshotAfterToken_) {
                    snapshotAfterToken_ = 0;
                    snapshotMarkFile_.clear();
                    flushFinished = std::move(pendingTaskFinished_);
                    pendingTaskFinished_ = nullptr;
                }
            }
            if (cancelSend) {
                publish({{"event", "response"}, {"token", cancelSend}, {"error", u8"已停止"}});
                publish({{"event", "response"}, {"token", token}, {"result", Json::object()}});
                return;
            }
            if (flushFinished.is_object()) {
                publish(flushFinished);
                publish({{"event", "response"}, {"token", token}, {"result", Json::object()}});
                return;
            }
        }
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
        if (op=="send") {
            auto& params = msg.at("params");
            const bool wantSnap = params.value("trackRemoteChanges", false);
            params.erase("trackRemoteChanges");
            if (params.contains("localFiles")) {
                try {
                    if (!local_ && !gateway_) throw std::runtime_error(u8"当前连接不支持本机附件");
                    attachments_.prepare(params, gateway_);
                } catch (const std::exception& e) {
                    publish({{"event","response"},{"token",token},{"error",e.what()}});
                    return;
                }
            }
            const auto cwd = params.value("cwd", std::string());
            const bool validCwd = cwd.size() > 1 && cwd.front() == '/' && cwd.size() <= 4096 &&
                std::none_of(cwd.begin(), cwd.end(), [](unsigned char c) { return c < 32 || c == 127; });
            if (remoteCodex_ && wantSnap && validCwd) {
                unsigned snapTok = 0;
                {
                    std::lock_guard<std::mutex> slock(snapshotMutex_);
                    snapTok = ++internalToken_;
                    snapshotBeforeToken_ = snapTok;
                    snapshotAfterToken_ = 0;
                    pendingSendToken_ = token;
                    pendingSendParams_ = params;
                    snapshotCwd_ = cwd;
                    snapshotMarkFile_.clear();
                    turnSawExec_ = false;
                    turnConvId_ = params.value("conversationId", std::string());
                    turnTaskId_.clear();
                    pendingTaskFinished_ = nullptr;
                }
                if (session_.Request(Operation::RunCommand, snapTok, makeMarkBeforeParams(cwd))) return;
                clearSnapshotState();
            } else {
                clearSnapshotState();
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

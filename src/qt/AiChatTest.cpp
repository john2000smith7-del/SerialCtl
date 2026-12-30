#include "AiCards.h"
#include "CodexProtocol.h"
#include <QDebug>
#include <set>
#include <QImage>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <QTcpServer>
#include <QTcpSocket>
#include "SessionList.h"

template<class Condition> static bool waitFor(Condition done, int timeout=12000) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed()>timeout) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}
#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr << ai.status(); return 1; } } while(false)

namespace serialctl::qt {
struct AiControllerTestAccess {
    static void seedActiveTurn(AiController& c, const QString& convId, const QString& turnId) {
        c.ready_ = true;
        c.active_ = true;
        c.busy_ = true;
        c.stopping_ = false;
        c.task_ = turnId;
        c.chats_.clear();
        c.chats_.push_back({convId, QStringLiteral("compaction-test"), {}});
        c.current_ = 0;
        c.append(QStringLiteral("user"), QStringLiteral("开始长任务"));
        c.notifyDisplayUpdated(true);
    }
    static void feed(AiController& c, const QJsonObject& ev) { c.handle(ev); }
    static void appendRow(AiController& c, const QString& role, const QString& body, const QString& id = {}) {
        c.append(role, body, id, false);
    }
    static void resetTest(AiController& c) {
        c.chats_.clear();
        c.current_ = -1;
        c.reset(false);
    }
};
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir dir;
    QSettings settings(dir.filePath("chat.ini"),QSettings::IniFormat);
    serialctl::qt::PetController pet;
    serialctl::qt::AiController ai(settings,pet);
    using namespace serialctl::qt::directories;
    CHECK(valid("/home/user/项目") && !valid("relative") && !valid("/one\ntwo"));
    // Verify SSH Codex NewConversation & RestoreConversation both keep full read/write/exec defaults
    // and expose all local workspace + remote SFTP + terminal dynamic tools.
    {
        for (auto op : {serialctl::ai::Operation::NewConversation, serialctl::ai::Operation::RestoreConversation}) {
            const auto req = serialctl::ai::MakeRequest(op, 1, {{"conversationId", "t1"}, {"cwd", "/work"}});
            const auto& params = req.at("params");
            CHECK(params.value("sandbox", std::string()) == "danger-full-access");
            CHECK(params.at("sandboxPolicy").value("type", std::string()) == "dangerFullAccess");
            CHECK(params.value("approvalPolicy", std::string()) == "never");
            CHECK(params.at("config").value("model_reasoning_summary", std::string()) == "auto");
            const auto devInstr = params.value("developerInstructions", std::string());
            CHECK(devInstr.find("mcp_workspace_*") != std::string::npos);
            std::set<std::string> toolNames;
            for (const auto& t : params.at("dynamicTools"))
                toolNames.insert(t.value("name", std::string()));
            for (const char* required : {
                    "serialctl_read", "serialctl_command", "serialctl_observe",
                    "mcp_workspace_info", "mcp_workspace_list", "mcp_workspace_search_text",
                    "mcp_workspace_read_file", "mcp_workspace_write_file", "mcp_workspace_edit_file",
                    "mcp_workspace_move", "mcp_workspace_delete", "mcp_workspace_exec",
                    "mcp_sftp_list", "mcp_sftp_cd", "mcp_sftp_mkdir", "mcp_sftp_rename",
                    "mcp_sftp_delete", "mcp_sftp_chmod", "mcp_sftp_upload", "mcp_sftp_download",
                    "mcp_sftp_transfers", "mcp_sftp_cancel_transfer", "mcp_sftp_clear_transfers"}) {
                CHECK(toolNames.count(required) == 1);
            }
        }
        const auto turnReq = serialctl::ai::MakeRequest(
            serialctl::ai::Operation::StartTask, 2, {{"conversationId", "t1"}, {"text", "check"}});
        CHECK(turnReq.at("params").value("summary", std::string()) == "auto");
    }
    // Deterministic state-machine test: auto-compaction divider, post-compaction thinking/commentary
    // isolation (never backtracks across notice/compacted), thinkingComplete, and tool/reasoning status recovery.
    {
        using TA = serialctl::qt::AiControllerTestAccess;
        TA::seedActiveTurn(ai, QStringLiteral("conv-compact"), QStringLiteral("turn-1"));
        // 1) Pre-compaction thinking + separatorOnly + commentary + tool notice
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "thinking:reasoning"}, {"text", "先检查串口状态"}});
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "thinking:reasoning"}, {"text", "\n\n"}, {"separatorOnly", true}});
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "thinking:reasoning"}, {"text", "\n\n"}, {"separatorOnly", true}});
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "thinking:reasoning"}, {"text", "再读取终端输出"}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        TA::feed(ai, {{"event", "textStarted"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "c-1"}, {"commentary", true}, {"final", false}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "c-1"}, {"text", "准备调用终端工具。"}});
        TA::feed(ai, {{"event", "textComplete"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "c-1"}, {"text", "准备调用终端工具。"}, {"commentary", true}, {"final", false}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        TA::appendRow(ai, QStringLiteral("notice"), QStringLiteral("serialctl_read 读写"));
        // 2) Auto-compaction fires mid-turn -> dedicated compacted divider, not merged with notice
        TA::feed(ai, {{"event", "contextCompacting"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"}});
        CHECK(ai.status() == QStringLiteral("正在压缩上下文…"));
        TA::feed(ai, {{"event", "contextCompacted"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"}});
        CHECK(ai.status() == QStringLiteral("上下文已压缩，正在继续生成…"));
        // 3) Post-compaction reasoning started -> recovers "正在思考…" even before delta arrives
        TA::feed(ai, {{"event", "taskActivity"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"activity", "reasoning"}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        // 4) Post-compaction thinkingComplete with SAME fallback messageId must NOT merge back above compacted divider
        TA::feed(ai, {{"event", "thinkingComplete"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "thinking:reasoning"}, {"text", "压缩后的新一轮思考"}});
        // 5) Gateway streaming text (starts without commentary flag) demotes in-place to "过程说明" on textComplete(commentary=true)
        TA::feed(ai, {{"event", "textStarted"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "gw-msg-1"}, {"final", false}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "gw-msg-1"}, {"text", "网口已采集，继续读取温度。"}});
        CHECK(ai.status() == QStringLiteral("正在回复"));
        TA::feed(ai, {{"event", "textComplete"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "gw-msg-1"}, {"text", "网口已采集，继续读取温度。"}, {"commentary", true}, {"final", false}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        // 6) Preventive compaction failure clears autoCompacting_ and restores "正在思考…" with visible notice
        TA::feed(ai, {{"event", "contextCompacting"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"}});
        CHECK(ai.status() == QStringLiteral("正在压缩上下文…"));
        TA::feed(ai, {{"event", "contextCompactFailed"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"message", "摘要超时"}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        // 7) Post-compaction non-commentary reply sets "正在回复", then serverTool switches to working & back to thinking
        TA::feed(ai, {{"event", "textComplete"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"messageId", "m-mid"}, {"text", "继续推进。"}, {"commentary", false}, {"final", true}});
        CHECK(ai.status() == QStringLiteral("正在回复"));
        TA::feed(ai, {{"event", "serverTool"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"execId", "cmd-1"}, {"execKind", "codex"}, {"command", "dmesg"}, {"completed", false}});
        CHECK(ai.status() == QStringLiteral("正在执行服务器命令…"));
        TA::feed(ai, {{"event", "serverTool"}, {"conversationId", "conv-compact"}, {"taskId", "turn-1"},
                      {"execId", "cmd-1"}, {"execKind", "codex"}, {"command", "dmesg"}, {"completed", true}});
        CHECK(ai.status() == QStringLiteral("正在思考…"));
        const auto items = ai.displayItems();
        // Expected order: user -> thinking("思考") -> thinking("过程说明") -> execution(1) -> compacted
        //   -> thinking("思考") -> thinking("过程说明", converted in-place) -> execution(1, compactFailed notice) -> assistant
        CHECK(items.size() == 9);
        CHECK(items[0].toMap()["kind"].toString() == "user");
        CHECK(items[1].toMap()["kind"].toString() == "thinking" &&
              items[1].toMap()["title"].toString() == QStringLiteral("思考") &&
              items[1].toMap()["body"].toString() == QStringLiteral("先检查串口状态\n\n再读取终端输出"));
        CHECK(items[2].toMap()["kind"].toString() == "thinking" &&
              items[2].toMap()["title"].toString() == QStringLiteral("过程说明") &&
              items[2].toMap()["body"].toString() == QStringLiteral("准备调用终端工具。"));
        CHECK(items[3].toMap()["kind"].toString() == "execution" && items[3].toMap()["count"].toInt() == 1);
        CHECK(items[4].toMap()["kind"].toString() == "compacted");
        CHECK(items[5].toMap()["kind"].toString() == "thinking" &&
              items[5].toMap()["title"].toString() == QStringLiteral("思考") &&
              items[5].toMap()["body"].toString() == QStringLiteral("压缩后的新一轮思考"));
        CHECK(items[6].toMap()["kind"].toString() == "thinking" &&
              items[6].toMap()["title"].toString() == QStringLiteral("过程说明") &&
              items[6].toMap()["body"].toString() == QStringLiteral("网口已采集，继续读取温度。"));
        CHECK(items[7].toMap()["kind"].toString() == "execution" && items[7].toMap()["count"].toInt() == 1);
        CHECK(items[8].toMap()["kind"].toString() == "assistant" &&
              items[8].toMap()["body"].toString() == QStringLiteral("继续推进。"));
        TA::resetTest(ai);
    }
    // Regression: out-of-order item/completed(reasoning) arriving after agentMessage/delta must
    // update the existing concrete reasoning row in place rather than duplicating thinking and reply.
    {
        using TA = serialctl::qt::AiControllerTestAccess;
        TA::seedActiveTurn(ai, QStringLiteral("conv-ooo"), QStringLiteral("turn-ooo"));
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_1"}, {"text", "Step 1 reasoning"}});
        TA::feed(ai, {{"event", "thinkingComplete"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_1"}, {"text", "Step 1 reasoning"}});
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_2"}, {"text", "Final reasoning paragraph 1\n\n"}});
        TA::feed(ai, {{"event", "thinkingDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_2"}, {"text", "Final reasoning paragraph 2"}});
        TA::feed(ai, {{"event", "textStarted"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "msg_final"}, {"commentary", false}, {"final", false}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "msg_final"}, {"text", "已加载冒烟测试 skill，"}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "msg_final"}, {"text", "未执行任何操作。"}});
        // Out-of-order thinkingComplete for rs_2 arrives AFTER msg_final deltas, followed by textComplete
        TA::feed(ai, {{"event", "thinkingComplete"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_2"},
                      {"text", "Final reasoning paragraph 1\n\nFinal reasoning paragraph 2"}});
        TA::feed(ai, {{"event", "textStarted"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "msg_final"}, {"commentary", false}, {"final", false}});
        TA::feed(ai, {{"event", "textComplete"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "msg_final"}, {"text", "已加载冒烟测试 skill，未执行任何操作。"},
                      {"commentary", false}, {"final", true}});
        const auto items = ai.displayItems();
        CHECK(items.size() == 3);
        CHECK(items[0].toMap()["kind"].toString() == "user");
        CHECK(items[1].toMap()["kind"].toString() == "thinking" &&
              items[1].toMap()["title"].toString() == QStringLiteral("思考") &&
              items[1].toMap()["body"].toString() ==
                  QStringLiteral("Step 1 reasoning\n\nFinal reasoning paragraph 1\n\nFinal reasoning paragraph 2"));
        CHECK(items[2].toMap()["kind"].toString() == "assistant" &&
              items[2].toMap()["body"].toString() == QStringLiteral("已加载冒烟测试 skill，未执行任何操作。"));
        // Also verify empty messageId string falls back to "reply" and merges streaming deltas cleanly.
        TA::feed(ai, {{"event", "contextCompacted"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", ""}, {"text", "第一段"}});
        TA::feed(ai, {{"event", "textDelta"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", ""}, {"text", "第二段"}});
        TA::feed(ai, {{"event", "textComplete"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", ""}, {"text", "第一段第二段"}, {"commentary", false}, {"final", true}});
        const auto itemsAfter = ai.displayItems();
        CHECK(itemsAfter.size() == 5);
        CHECK(itemsAfter[3].toMap()["kind"].toString() == "compacted");
        CHECK(itemsAfter[4].toMap()["kind"].toString() == "assistant" &&
              itemsAfter[4].toMap()["body"].toString() == QStringLiteral("第一段第二段"));
        // Concrete id from before compaction must still NEVER backtrack across compacted divider.
        TA::feed(ai, {{"event", "thinkingComplete"}, {"conversationId", "conv-ooo"}, {"taskId", "turn-ooo"},
                      {"messageId", "thinking:rs_2"}, {"text", "压缩后同ID思考"}});
        const auto itemsIsolated = ai.displayItems();
        CHECK(itemsIsolated.size() == 6);
        CHECK(itemsIsolated[5].toMap()["kind"].toString() == "thinking" &&
              itemsIsolated[5].toMap()["body"].toString() == QStringLiteral("压缩后同ID思考"));
        TA::resetTest(ai);
    }
    const QJsonObject ls{{"entries",QJsonArray{
        QJsonObject{{"fileName","z"},{"isDirectory",true}},
        QJsonObject{{"fileName","file"},{"isDirectory",false}},
        QJsonObject{{"fileName",".."},{"isDirectory",true}},
        QJsonObject{{"fileName","a/b"},{"isDirectory",true}},
        QJsonObject{{"fileName","z"},{"isDirectory",true}}}}};
    CHECK(children("/work/",ls,false)==QStringList{"/work/z"});
    QJsonObject fallback{{"stdout",QStringLiteral("/work/ok\0/elsewhere/n\0/work/b/d\0/work/truncated")}};
    CHECK(children("/work",fallback,true)==QStringList{"/work/ok"});
    if (app.arguments().contains("--acp")) {
        CHECK(dir.isValid());
        const QVariantMap profile{{"mode",2},{"provider",1},{"cwd",dir.path()}};
        ai.open(profile,{});
        CHECK(waitFor([&]{return ai.connected() && ai.current()==0 && !ai.busy();}));
        CHECK(ai.modelName()=="fixture-confirmed-model");
        ai.newChat();
        CHECK(waitFor([&]{return ai.current()==1 && !ai.busy();}) && ai.modelName().isEmpty());
        ai.newChat();
        CHECK(waitFor([&]{return !ai.busy();}) && ai.current()==1 && ai.modelName().isEmpty());
        ai.select(0);
        CHECK(ai.modelName()=="fixture-confirmed-model");
        auto hasText=[&](const QString& value) {
            for (int row=0;row<ai.rowCount();++row)
                if (ai.index(row).data(Qt::UserRole+2).toString().contains(value)) return true;
            return false;
        };
        CHECK(ai.send("fixture message",{},{}));
        CHECK(waitFor([&]{return !ai.busy();}) && hasText("fixture live reply") && ai.recent().size()==1);
        ai.close();
        CHECK(waitFor([&]{return !ai.active();}) && ai.modelName().isEmpty());
        qputenv("SERIALCTL_ACP_FIXTURE_RECONNECT","1");
        ai.open(profile,{});
        CHECK(waitFor([&]{return ai.connected() && ai.current()==0 && !ai.busy();}));
        CHECK(ai.cardThread()=="acp-current");
        ai.resumeRecent(0);
        CHECK(waitFor([&]{return !ai.busy();}));
        CHECK(ai.cardThread()=="acp-first" && hasText("fixture restored reply") && ai.modelName()=="fixture-restored-model");
        ai.close();
        CHECK(waitFor([&]{return !ai.active();}));
        qInfo()<<"PASS Antigravity ACP prompt and replay, per-session model isolation and new-session failure";
        return 0;
    }
    if (qEnvironmentVariableIsSet("SERIALCTL_FIXTURE_UPLOAD")) {
        QFile pipe;
        CHECK(dir.isValid() && pipe.open(stdin,QIODevice::ReadOnly));
        ai.open({{"mode",1},{"provider",0},{"host","qt-upload-fixture.invalid"},{"port",22},
                 {"user","fixture"},{"cwd","/tmp"}},QString::fromUtf8(pipe.readLine().trimmed()));
        bool sawVerify = false;
        CHECK(waitFor([&]{
            if (!ai.verification().isEmpty()) sawVerify = true;
            return ai.connected() && ai.current()==0 && !ai.busy();
        }));
        CHECK(!sawVerify && ai.verification().isEmpty());
        ai.newChat("/other");
        CHECK(waitFor([&]{return ai.current()==1 && !ai.busy();}) && ai.directory()=="/other");
        ai.select(0);
        auto& notes=ai.practices;
        auto done=[&]{return !notes.busy();};
        ai.loadRemotePractices();
        CHECK(waitFor(done) && notes.loaded() && notes.remote() && notes.folder()=="/tmp");
        CHECK(notes.content()=="- Check logs" && !notes.canUndo());
        notes.append("password = test");
        CHECK(waitFor(done) && !notes.canUndo() && notes.notice().contains("敏感"));
        notes.append("Run tests");
        CHECK(waitFor(done) && notes.canUndo() && notes.content()=="- Check logs\n- Run tests");
        notes.undo();
        CHECK(waitFor(done) && !notes.canUndo() && notes.content()=="- Check logs");
        notes.append("Run tests");
        CHECK(waitFor(done) && !notes.loaded() && notes.content().isEmpty());
        ai.loadRemotePractices();
        CHECK(waitFor(done) && notes.loaded() && notes.content().isEmpty() && notes.notice().contains("不存在"));
        ai.loadRemotePractices();
        CHECK(notes.busy());
        ai.select(1);
        CHECK(!notes.busy() && !notes.loaded() && notes.folder().isEmpty());
        ai.select(0);
        QList<QUrl> paths;
        for (const auto& name: {"notes.txt","photo.png","empty"}) {
            QFile file(dir.filePath(name));
            CHECK(file.open(QIODevice::WriteOnly));
            if (paths.isEmpty()) CHECK(file.write(QByteArray(49153,'x'))==49153);
            if (paths.size()==1) CHECK(file.write("\x89PNG\r\n\x1a\n",8)==8);
            paths<<QUrl::fromLocalFile(file.fileName());
        }
        ai.addImages(paths);
        CHECK(waitFor([&]{ return !ai.loadingImages(); }) && ai.images().size()==3);
        for (const auto& path: paths) CHECK(QFile::remove(path.toLocalFile()));
        auto submitted=[&] {
            int count=0;
            for (int row=0;row<ai.rowCount();++row)
                if (ai.index(row).data(Qt::UserRole)=="user") ++count;
            return count;
        };
        int accepted=0;
        bool firstChunk=false,lastFile=false;
        QObject::connect(&ai,&serialctl::qt::AiController::changed,[&]{
            firstChunk |= ai.status().contains("1/3") && ai.status().contains("99%") && ai.status().contains("notes.txt");
            lastFile |= ai.status().contains("3/3") && ai.status().contains("empty");
        });
        QObject::connect(&ai,&serialctl::qt::AiController::attachmentsAccepted,[&]{ ++accepted; });
        for (const auto& expected : {"目录无效","长度核对失败","上传超时","已停止上传"}) {
            CHECK(ai.send("inspect","fixture","low"));
            if (QString::fromUtf8(expected)==QStringLiteral("已停止上传")) ai.stop();
            CHECK(waitFor([&]{return !ai.busy();},19000));
            CHECK(ai.status().contains(QString::fromUtf8(expected)) && ai.images().size()==3 && accepted==0 && submitted()==0);
        }
        CHECK(ai.send("inspect","fixture","low"));
        CHECK(waitFor([&]{return !ai.busy();}));
        CHECK(ai.connected() && ai.images().isEmpty() && accepted==1 && submitted()==1 && firstChunk && lastFile);
        CHECK(!notes.loaded() && notes.content().isEmpty() && notes.folder().isEmpty());
        qInfo()<<"PASS SSH project practices, sensitive entry, append, undo, stale file, absent file, late reply";
        ai.close();
        CHECK(waitFor([&]{return !ai.active();}));
        qInfo()<<"PASS SSH attachment directory, length, timeout, cancel, stale reply, retry, chunks, PNG and empty file";
        return 0;
    }
    const int port=qEnvironmentVariableIntValue("SERIALCTL_QT_MOCK_PORT");
    CHECK(dir.isValid() && port>0 && port<=65535);
    if (app.arguments().contains("--cards")) {
        using namespace serialctl::qt;
        AiCards cards(settings,pet);
        cards.setVisible(true);
        const QVariantMap profile{{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0}};
        QObject* authFailedCard = nullptr;
        QString authFailedMsg;
        bool activeDuringAuthFailed = true;
        QObject::connect(&cards, &AiCards::authFailed, [&](QObject* card, const QString& msg) {
            authFailedCard = card;
            authFailedMsg = msg;
            auto* ctrl = qobject_cast<AiController*>(card);
            activeDuringAuthFailed = !ctrl || ctrl->active();
        });
        CHECK(cards.create());
        auto* one=qobject_cast<AiController*>(cards.current());
        CHECK(cards.indexOf(one) == 0);
        // Bad credential must trigger authFailed AFTER worker finishes (!active) so retry works on the same card.
        one->open(profile, "wrong-secret");
        CHECK(waitFor([&]{ return authFailedCard == one; }));
        CHECK(!activeDuringAuthFailed && !authFailedMsg.isEmpty() && !one->connected() && one->canReconnect());
        CHECK(cards.cardInfo(one).value("reconnect").toBool());
        authFailedCard = nullptr;
        authFailedMsg.clear();
        one->open(profile,"loopback-only");
        CHECK(cards.create());
        auto* two=qobject_cast<AiController*>(cards.current());
        CHECK(one!=two && cards.count()==2);
        two->open(profile,"loopback-only");
        CHECK(waitFor([&]{return one->connected() && two->connected() && !one->busy() && !two->busy();}));
        auto stamp=[&](QObject* owner){return cards.cardInfo(owner).value("stamp").toString();};
        const auto stale=stamp(one);
        CHECK(one->send("card-one","fixture","low") && two->send("card-two","fixture","low"));
        CHECK(!cards.cardAction(one,stale,"close",{}).isEmpty());
        CHECK(waitFor([&]{return !one->busy() && !two->busy();}));
        CHECK(one->index(one->rowCount()-1).data(Qt::UserRole+1)=="reply-one");
        CHECK(two->index(two->rowCount()-1).data(Qt::UserRole+1)=="reply-two");
        CHECK(cards.index(0).data(AiCards::Alert).toInt()==1 && cards.index(1).data(AiCards::Alert).toInt()==0);
        one->refreshRecent();
        CHECK(one->recent().size()==2);
        CHECK(cards.cardAction(one,stamp(one),"rename","Bench AI").isEmpty());
        CHECK(cards.index(0).data(AiCards::Title)=="Bench AI" && cards.current()==two);
        cards.select(0);
        CHECK(cards.index(0).data(AiCards::Alert).toInt()==0);
        cards.setVisible(false);
        CHECK(one->send("card-one","fixture","low"));
        CHECK(waitFor([&]{return !one->busy();}) && cards.index(0).data(AiCards::Alert).toInt()==1);
        cards.select(1);
        CHECK(cards.cardAction(one,stamp(one),"close",{}).isEmpty());
        CHECK(waitFor([&]{return cards.count()==1;}) && cards.current()==two && two->connected());
        cards.groupAction(true);
        CHECK(waitFor([&]{return !two->active();}) && cards.count()==1);
        CHECK(two->canReconnect() && cards.cardInfo(two).value("reconnect").toBool());
        authFailedCard = nullptr;
        authFailedMsg.clear();
        CHECK(cards.cardAction(two, stamp(two), "reconnect", {}).isEmpty());
        CHECK(authFailedCard == two && !authFailedMsg.isEmpty() && !two->active());
        cards.groupAction(false);
        CHECK(cards.count()==0);
        qInfo()<<"PASS concurrent AI helpers, isolated rows, shared history, unread, stale action, and auth retry/reconnect";
        return 0;
    }
    ai.open({{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0}},"loopback-only");
    CHECK(waitFor([&]{ return ai.connected() && ai.current()==0 && !ai.busy(); }));
    CHECK(ai.models().value(0)=="fixture" && ai.modelName()=="fixture");
    ai.loadRemotePractices();
    CHECK(!ai.practices.busy() && !ai.practices.loaded());
    if (qEnvironmentVariableIsSet("SERIALCTL_TEST_DISPOSABLE_HISTORY")) {
        QString note;
        const auto listener=QObject::connect(&ai,&serialctl::qt::AiController::importFinished,
                                            [&](const QString& result){ note=result; });
        CHECK(ai.importHistory() && !ai.importHistory());
        ai.cancelHistoryImport();
        CHECK(ai.importHistory());
        CHECK(waitFor([&]{ return !note.isEmpty(); }));
        CHECK(note.contains("没有可新增") && !ai.busy());
        QObject::disconnect(listener);
    }
    CHECK(ai.send("first","fixture","low"));
    CHECK(!ai.send("duplicate","fixture","low"));
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(ai.rowCount()==2);
    auto reply = [&]{ return ai.index(1).data(Qt::UserRole+1).toString(); };
    CHECK(reply()==QStringLiteral("回复成功 ✓"));
    ai.newChat();
    CHECK(waitFor([&]{ return ai.current()==1 && !ai.busy(); }));
    CHECK(ai.rowCount()==0);
    CHECK(ai.send("cancel","fixture","medium"));
    CHECK(waitFor([&]{ return reply()=="partial"; }));
    ai.stop();
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(ai.status()==QStringLiteral("已停止"));
    ai.select(0);
    CHECK(reply()==QStringLiteral("回复成功 ✓"));
    serialctl::qt::SessionList sessions;
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    sessions.openTelnet("127.0.0.1",server.serverPort());
    auto* first = sessions.current();
    CHECK(waitFor([&]{ return first->connected() && server.hasPendingConnections(); }));
    auto* a=server.nextPendingConnection();
    sessions.openTelnet("127.0.0.1",server.serverPort());
    auto* second = sessions.current();
    CHECK(waitFor([&]{ return second->connected() && server.hasPendingConnections(); }));
    auto* b=server.nextPendingConnection();
    a->write("board-a\r\n");
    b->write("board-b\r\n");
    CHECK(waitFor([&]{ return first->model().PlainText(false).find(L"board-a")!=std::wstring::npos &&
                              second->model().PlainText(false).find(L"board-b")!=std::wstring::npos; }));
    for (QString phase : {"disabled","readonly","write","observe","cancelwatch","disconnect"}) {
        ai.newChat();
        CHECK(waitFor([&]{ return !ai.busy(); }));
        sessions.select(0);
        const int permission=phase=="disabled" ? 0 : (phase=="write" || phase=="disconnect") ? 2 : 1;
        CHECK(ai.send("test-tools-"+phase,"fixture","low",sessions.current(),permission));
        sessions.select(1);
        if (phase=="observe" || phase=="cancelwatch") {
            CHECK(waitFor([&]{ return ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString().contains("serialctl_observe"); }));
            if (phase=="cancelwatch") {
                ai.stop();
                CHECK(ai.terminalLabel().isEmpty());
                CHECK(waitFor([&]{ return !ai.busy(); },3000));
                continue;
            }
            QTimer::singleShot(350,a,[a]{ a->write("fresh-data\r\n"); });
            CHECK(waitFor([&]{ return !ai.busy(); },4000));
        }
        if (phase=="disconnect") a->disconnectFromHost();
        CHECK(waitFor([&]{ return !ai.busy(); }));
        CHECK(ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString()=="tool-pass");
        CHECK(ai.terminalLabel().isEmpty());
        auto bytes=a->readAll();
        CHECK(!bytes.contains("wrong-target") && bytes.count("fixture-status")==int(phase=="write"));
        const auto other=b->readAll();
        CHECK(!other.contains("wrong-target") && !other.contains("fixture-status"));
    }
    CHECK(!first->connected() && second->connected());
    ai.newChat();
    CHECK(waitFor([&]{ return !ai.busy(); }));
    const auto path=dir.filePath("fixture-local.png");
    QImage sample(4,4,QImage::Format_ARGB32);
    sample.fill(Qt::blue);
    CHECK(sample.save(path));
    const auto image=QUrl::fromLocalFile(path);
    QFile attachment(dir.filePath("notes.txt"));
    CHECK(attachment.open(QIODevice::WriteOnly) && attachment.write("snapshot")==8);
    attachment.close();
    const auto note=QUrl::fromLocalFile(attachment.fileName());
    serialctl::qt::AiImages draft;
    CHECK(!draft.load({note}).isEmpty());
    CHECK(draft.load({note,image},true).isEmpty());
    CHECK(draft.urls().size()==1 && draft.localFiles(true).size()==1);
    for (bool mixed : {false,true}) {
        ai.addImages(mixed ? QList<QUrl>{image,note} : QList<QUrl>{note});
        CHECK(waitFor([&]{ return !ai.loadingImages(); }));
        CHECK(ai.gatewayReferences() && ai.images().size()==(mixed ? 2 : 1));
        if (mixed) CHECK(attachment.remove());
        CHECK(ai.send(mixed ? "test-mixed-attachment" : "test-plain-attachment","fixture","low"));
        CHECK(waitFor([&]{ return !ai.busy(); }));
        CHECK(reply()=="attachment-pass" && ai.images().isEmpty() && !ai.gatewayReferences());
        ai.newChat();
        CHECK(waitFor([&]{ return !ai.busy(); }));
    }
    const int imageChat=ai.current();
    const auto local=draft.localFiles();
    CHECK(local.size()==2 && !local[0].toObject()["image"].toBool() && local[1].toObject()["image"].toBool());
    CHECK(QByteArray::fromBase64(local[0].toObject()["base64"].toString().toLatin1())=="snapshot");
    ai.addImages({image});
    CHECK(!ai.send("too-early","fixture","low"));
    CHECK(waitFor([&]{ return !ai.loadingImages(); }));
    CHECK(ai.images()==QStringList{"fixture-local.png"});
    ai.removeImage(0);
    CHECK(ai.images().isEmpty());
    ai.addImages({image,image,image,image,image,image,image,image,image});
    CHECK(waitFor([&]{ return !ai.loadingImages(); }));
    CHECK(ai.images().isEmpty());
    QFile tooLarge(dir.filePath("large.png"));
    CHECK(tooLarge.open(QIODevice::WriteOnly) && tooLarge.resize(8*1024*1024+1));
    tooLarge.close();
    ai.addImages({image,QUrl::fromLocalFile(tooLarge.fileName())});
    CHECK(waitFor([&]{ return !ai.loadingImages(); }));
    CHECK(ai.images().isEmpty());
    ai.addImages({image});
    ai.select(0);
    CHECK(ai.images().isEmpty());
    ai.select(imageChat);
    CHECK(waitFor([&]{ return !ai.loadingImages(); }));
    CHECK(ai.images().size()==1 && QFile::remove(path));
    CHECK(ai.send("test-image","fixture","low"));
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(reply()=="image-pass" && ai.images().isEmpty());
    CHECK(ai.recent().size()>=3);
    CHECK(!ai.editRecent(0,"  ",false));
    CHECK(ai.editRecent(0,"历史记录测试",false));
    ai.select(0);
    ai.resumeRecent(0);
    CHECK(ai.current()==imageChat && reply()=="image-pass");
    ai.close();
    CHECK(waitFor([&]{ return !ai.active(); }));
    CHECK(ai.recent().isEmpty());
    serialctl::qt::AiRecent isolated(settings);
    isolated.load({{"url","https://unrelated.invalid"},{"mode",0}});
    CHECK(isolated.visible().isEmpty());
    ai.open({{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0}},"loopback-only");
    CHECK(waitFor([&]{ return ai.connected() && ai.current()==0 && !ai.busy(); }));
    CHECK(ai.recent().value(0)=="历史记录测试");
    ai.resumeRecent(0);
    CHECK(waitFor([&]{ return ai.current()==1 && !ai.busy(); }));
    CHECK(ai.rowCount()>=2 &&
          ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString().contains("没有此前的上下文") &&
          ai.index(ai.rowCount()-2).data(Qt::UserRole+1).toString()=="image-pass");
    CHECK(ai.images().isEmpty() && ai.terminalLabel().isEmpty());
    CHECK(ai.editRecent(0,"",true) && !ai.recent().contains("历史记录测试"));
    auto root=dir.filePath("workspace");
    CHECK(QDir().mkpath(root));
    QFile outside(dir.filePath("outside.txt")), input(root+"/test.txt"), output(root+"/result.txt");
    CHECK(outside.open(QIODevice::WriteOnly) && outside.write("private-outside")==15);
    CHECK(input.open(QIODevice::WriteOnly) && input.write("local-document")==14);
    outside.close();
    input.close();
    for (int level : {1,2,3,0}) {
        ai.newChat();
        CHECK(waitFor([&]{ return !ai.busy(); }));
        CHECK(ai.send("qt-files-"+QString::number(level),"fixture","low",nullptr,0,root,level));
        CHECK(waitFor([&]{ return !ai.busy(); },18000));
        CHECK(ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString()=="files-pass");
        CHECK(output.exists()==(level>=2));
        CHECK(ai.changes().isEmpty()==(level<2));
        if (level>=2) {
            auto entry=ai.changes().last().toMap();
            CHECK(entry["path"].toString()=="result.txt" && entry["action"].toString()=="create");
            CHECK(entry["diff"].toString().contains("updated") && entry["addedLines"].toInt()>0);
            CHECK(entry["fullText"].toString()=="updated");
            auto* dm = qobject_cast<QAbstractItemModel*>(ai.displayModel());
            CHECK(dm && dm->rowCount() == ai.displayItems().size() && dm->rowCount() >= 2);
            int dmResets = 0;
            QObject::connect(dm, &QAbstractItemModel::modelReset, [&]{ ++dmResets; });
            const int saved=ai.current();
            ai.select(0);
            CHECK(ai.changes().isEmpty());
            CHECK(dmResets >= 1);
            ai.select(saved);
            CHECK(!ai.changes().isEmpty() && ai.turnChanges()==ai.changes());
            const auto previousChanges=ai.changes();
            const int resetsBeforeTurn = dmResets;
            CHECK(ai.send("next turn without workspace","fixture","low"));
            CHECK(ai.turnChanges().isEmpty() && ai.changes()==previousChanges);
            CHECK(waitFor([&]{ return !ai.busy(); },18000));
            CHECK(dmResets == resetsBeforeTurn);
            CHECK(dm->rowCount() == ai.displayItems().size());
            CHECK(ai.turnChanges().isEmpty() && ai.changes()==previousChanges);
        }
        if (level==3) {
            // Reconnect WITHOUT manually renaming first: verify searchRecent restores real conversation title
            // (not raw timestamp) from AiHistoryStore, restores file Diffs + fullText, AND manual rename overrides it!
            ai.close();
            CHECK(waitFor([&]{ return !ai.active(); }));
            ai.open({{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0}},"loopback-only");
            CHECK(waitFor([&]{ return ai.connected() && ai.current()==0 && !ai.busy(); }));
            const auto foundBeforeRename = ai.searchRecent("");
            CHECK(!foundBeforeRename.isEmpty() && foundBeforeRename.first().toMap()["title"].toString() == "qt-files-3" &&
                  foundBeforeRename.first().toMap()["changeCount"].toInt() >= 1);
            ai.resumeRecent(0);
            CHECK(waitFor([&]{ return ai.current()==1 && !ai.busy(); }));
            CHECK(ai.history().last() == "qt-files-3");
            CHECK(!ai.changes().isEmpty());
            const auto restoredEntry = ai.changes().first().toMap();
            CHECK(restoredEntry["path"].toString()=="result.txt" && restoredEntry["action"].toString()=="create" &&
                  restoredEntry["diff"].toString().contains("updated") && restoredEntry["fullText"].toString()=="updated");
            CHECK(ai.editRecent(0, "含修改历史", false));
            CHECK(ai.recent().value(0) == "含修改历史" && ai.searchRecent("").first().toMap()["title"].toString() == "含修改历史");
            CHECK(ai.editRecent(0, "", true));
        }
        if (level>=2) {
            CHECK(output.open(QIODevice::ReadOnly) && output.readAll()=="updated");
            output.close();
            CHECK(output.remove());
        }
    }
    // Verify synced active local workspace is inherited by sendWithActiveWorkspace (MCP ai.send path)
    // and defaults mcp_ps_exec working directory to the authorized local workspace directory.
    ai.newChat();
    CHECK(waitFor([&]{ return !ai.busy(); }));
    ai.setActiveWorkspace(root, 3);
    CHECK(ai.activeLocalFolder() == root && ai.activeLocalLevel() == 3);
    CHECK(ai.sendWithActiveWorkspace("qt-files-3", "fixture", "low"));
    CHECK(waitFor([&]{ return !ai.busy(); }, 18000));
    CHECK(ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString()=="files-pass");
    CHECK(output.exists() && output.remove());
    ai.newChat();
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(ai.sendWithActiveWorkspace("qt-ps-cwd", "fixture", "low"));
    CHECK(waitFor([&]{ return !ai.busy(); }, 18000));
    const QString psReply = ai.index(ai.rowCount()-1).data(Qt::UserRole+1).toString();
    const QString expectedDir = QDir::fromNativeSeparators(QFileInfo(root).absoluteFilePath());
    CHECK(QDir::fromNativeSeparators(psReply).contains(expectedDir, Qt::CaseInsensitive));
    ai.setActiveWorkspace({}, 0);
    CHECK(ai.activeLocalFolder().isEmpty() && ai.activeLocalLevel() == 0);
    ai.close();
    CHECK(waitFor([&]{ return !ai.active(); }));
    QFile file(settings.fileName());
    CHECK(file.open(QIODevice::ReadOnly));
    const auto bytes=file.readAll();
    for (auto secret: {"loopback-only","test-tools-","fixture-local","test-image","base64","board-a"})
        CHECK(!bytes.contains(secret));
    {
        QSettings store(dir.filePath("legacy.ini"),QSettings::IniFormat);
        serialctl::qt::AiRecent history(store);
        const QVariantMap profile{{"mode",2},{"cwd","C:/demo"}};
        history.load(profile);
        CHECK(history.update("original","保留名称"));
        const QJsonArray rows{
            QJsonObject{{"id","original"},{"title","should not replace"}},
            QJsonObject{{"id","second"},{"title","导入标题"},{"localWorkspace","ignored"}},
            QJsonObject{{"id","second"},{"title","duplicate"}},
            QJsonObject{{"id","bad\nid"},{"title","invalid"}}};
        CHECK(history.importLegacy(rows,"C:/demo")==1);
        CHECK(history.importLegacy(rows,"C:/demo")==0);
        history.load(profile);
        CHECK(history.visible().size()==2);
        CHECK(history.visible().first().toObject()["title"]=="保留名称");
        CHECK(history.visible().last().toObject()["title"]=="导入标题");
        CHECK(history.search(" DEMO ","").size()==1);
        CHECK(history.search("导入","").first().toMap()["sourceIndex"].toInt()==1);
        CHECK(history.search("","C:/demo").first().toMap()["title"]=="导入标题");
        CHECK(history.search("absent","").isEmpty());
        const auto before=store.value("ai/recent").toByteArray();
        CHECK(!before.contains("ignored") && !before.contains("duplicate"));
        QJsonArray full;
        for (int n=0;n<100;++n) full.append(QJsonObject{{"id",QString::number(n)},{"title","title"}});
        CHECK(history.importLegacy(full,"")==-2 && store.value("ai/recent").toByteArray()==before);
        CHECK(history.importLegacy({QJsonObject{{"id","third"}}},QString(66000,'x'))==-2);
        CHECK(store.value("ai/recent").toByteArray()==before);
        history.load({{"mode",2},{"cwd","C:/other"}});
        CHECK(history.visible().isEmpty());
        store.setValue("ai/recent",QByteArray("[]"));
        CHECK(history.importLegacy(rows,"")==-1 && store.value("ai/recent").toByteArray()=="[]");
        qInfo() << "PASS history import, duplicate, profile, capacity and concurrent edit guards";
    }
    settings.setValue("ai/recent",QByteArray("invalid"));
    isolated.load({{"mode",1}});
    CHECK(!isolated.update("thread") && settings.value("ai/recent").toByteArray()=="invalid");
    ai.open({{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0},{"model","unlisted"}},"loopback-only");
    CHECK(waitFor([&]{return ai.connected() && ai.current()==0 && !ai.busy();}));
    CHECK(ai.models().value(0)=="unlisted" && ai.modelName().isEmpty());
    ai.close();
    CHECK(waitFor([&]{return !ai.active();}));
    CHECK(ai.connectionError().isEmpty() && ai.activity()==serialctl::pet::Activity::Offline);
    {
        QTcpServer flaky;
        CHECK(flaky.listen(QHostAddress::LocalHost, 0));
        int hits = 0;
        QObject::connect(&flaky, &QTcpServer::newConnection, &flaky, [&] {
            while (auto* sock = flaky.nextPendingConnection()) {
                QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &hits] {
                    const QByteArray req = sock->readAll();
                    if (!req.contains("\r\n\r\n")) return;
                    ++hits;
                    if (hits == 1 || hits >= 3) {
                        const QByteArray body = R"({"error":{"message":"gateway test failure"}})";
                        sock->write("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                                    + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    } else {
                        const QByteArray body = R"({"data":[{"id":"retry-ok-model"}]})";
                        sock->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                                    + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    }
                    sock->flush();
                    sock->disconnectFromHost();
                });
                QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            }
        });
        QSettings cardSettings(dir.filePath("card-err.ini"), QSettings::IniFormat);
        serialctl::qt::AiCards cards(cardSettings, pet);
        QString failedSignalMsg;
        QObject::connect(&cards, &serialctl::qt::AiCards::connectionFailed, &cards,
                         [&](QObject*, const QString& msg) { failedSignalMsg = msg; });
        CHECK(cards.create());
        auto* cardChat = cards.currentController();
        CHECK(cardChat != nullptr);
        cardChat->open({{"url", QString("http://127.0.0.1:%1/v1").arg(flaky.serverPort())}, {"mode", 0}},
                       QStringLiteral("ram-retry-secret"), false);
        CHECK(waitFor([&]{ return !cardChat->active() && !failedSignalMsg.isEmpty(); }, 10000));
        CHECK(cardChat->connectionError().contains("gateway test failure"));
        CHECK(cardChat->status().contains("gateway test failure"));
        CHECK(cardChat->activity() == serialctl::pet::Activity::Failed);
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("连接失败"));
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Alert).toInt() == 2);
        cards.setVisible(true);
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Alert).toInt() == 0);
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("连接失败"));
        CHECK(cardChat->canReconnect());
        // Verify 1-click reconnect reuses the RAM-only secret even when saveSecret=false, then clears error on success.
        cardChat->reconnect();
        CHECK(waitFor([&]{ return cardChat->connected(); }, 10000));
        CHECK(cardChat->connectionError().isEmpty());
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("已连接"));
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Alert).toInt() == 0);
        cardChat->close();
        CHECK(waitFor([&]{ return !cardChat->active(); }));
        CHECK(cardChat->connectionError().isEmpty());
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("已断开"));
        // Also verify clearConnectionError resets failure state cleanly.
        cardChat->open({{"url", QString("http://127.0.0.1:%1/v1").arg(flaky.serverPort())}, {"mode", 0}},
                       QStringLiteral("ram-retry-secret"), false);
        CHECK(waitFor([&]{ return !cardChat->active() && !cardChat->connectionError().isEmpty(); }, 10000));
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("连接失败"));
        cardChat->clearConnectionError();
        CHECK(cardChat->connectionError().isEmpty());
        CHECK(cards.index(0).data(serialctl::qt::AiCards::Caption).toString() == QStringLiteral("已断开"));
        qInfo() << "PASS AI connection failure banner state, card caption, and RAM-secret reconnect";
    }
    qInfo()<<"PASS Qt AI gateway, Unicode stream, conversation isolation, stop, secret excluded, device access and revocation, gateway image and file reference isolation, history reconnect, rename and removal, workspace permissions";
}

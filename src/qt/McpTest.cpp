#include "TerminalSession.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QFile>
#include <QTemporaryDir>
#include <QDebug>

template<class Condition>
static bool waitUntil(Condition condition) {
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > 8000) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}

#include "McpController.h"
#include "LocalCmdRunner.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>

#define CHECK(condition) do { if (!(condition)) { qCritical() << __LINE__ << #condition << mcp.status(); return 1; } } while(false)
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if (app.arguments().size()==2) app.setProperty("serialctlEmbeddedTerminal",app.arguments().at(1));
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    using namespace serialctl::qt;
    AuditStore audit(tmp.path());
    SessionList sessions;
    QSettings settings(tmp.filePath("qt-ui.ini"),QSettings::IniFormat);
    settings.setValue("mcp/bindAddress","0.0.0.0");
    settings.setValue("mcp/port",-1);
    McpController mcp(sessions,&settings);
    CHECK(!mcp.active());
    CHECK(mcp.autoStart() && !mcp.readOnly());
    const auto ifaces = mcp.interfaces();
    CHECK(!ifaces.isEmpty() && ifaces.contains("127.0.0.1"));
    CHECK(mcp.preferredAddress()==mcp.defaultAddress() && mcp.preferredAddress()==ifaces.first() && mcp.preferredPort()==7080);
    CHECK(!mcp.toolCatalog().isEmpty());
    mcp.start(0,"0.0.0.0","fixture-token-only");
    CHECK(!mcp.active());
    mcp.start(0,"127.0.0.1");
    CHECK(waitUntil([&]{ return mcp.port()>0; }));
    const int port = mcp.port();
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(QUrl(mcp.endpoint()));
    request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    int httpStatus=0;
    auto post = [&](const QJsonDocument& payload) {
        httpStatus=0;
        auto* reply = manager.post(request,payload.toJson(QJsonDocument::Compact));
        if (!waitUntil([&]{ return reply->isFinished(); })) return QJsonDocument{};
        httpStatus=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        return QJsonDocument::fromJson(reply->readAll());
    };
    auto rpc = [&](QString method,QString name={}, QJsonObject args={}) {
        QJsonObject message{{"jsonrpc","2.0"},{"method",method},{"id",1}};
        if (!name.isEmpty()) message["params"]=QJsonObject{{"name",name},{"arguments",args}};
        return post(QJsonDocument(message)).object();
    };
    auto call = [&](QString name, QJsonObject args={}) {
        const auto content = rpc("tools/call",name,args)["result"].toObject()["content"].toArray();
        if (content.isEmpty()) return QJsonObject{};
        return QJsonDocument::fromJson(content.first().toObject()["text"].toString().toUtf8()).object();
    };
    CHECK(rpc("initialize").contains("result"));
    const auto tools = rpc("tools/list")["result"].toObject()["tools"].toArray();
    QStringList names;
    for (const auto& tool : tools) names.append(tool.toObject()["name"].toString());
    CHECK(names.contains("app.health") && names.contains("session.list") && names.contains("session.switch"));
    CHECK(names.contains("terminal.screen") && names.contains("terminal.send_text") && names.contains("terminal.command"));
    CHECK(names.contains("ai.status") && names.contains("ai.list_terminals") && names.contains("ai.select_terminal") && names.contains("ai.switch_tab"));
    CHECK(names.contains("power.get") && names.contains("power.output") && names.contains("power.action") && !names.contains("app.service_configure"));
    bool hasAiGroup = false;
    for (const auto& entry : mcp.toolCatalog()) {
        if (entry.toMap().value("title").toString() == QStringLiteral("AI 界面与实时终端")) hasAiGroup = true;
    }
    CHECK(hasAiGroup);
    const QJsonObject listEntry{{"jsonrpc","2.0"},{"method","tools/list"},{"id",10}};
    const QJsonObject denied{{"jsonrpc","2.0"},{"method","tools/call"},{"id",11},
                             {"params",QJsonObject{{"name","app.service_configure"}}}};
    const QJsonArray batch{listEntry,denied,QJsonObject{{"jsonrpc","2.0"},{"method","notifications/initialized"}},42};
    CHECK(post(QJsonDocument(batch)).object().contains("error") && httpStatus==400);
    CHECK(post(QJsonDocument(QJsonArray{})).object().contains("error"));
    CHECK(rpc("fixture.unsupported")["error"].toObject()["code"]==-32601);
    auto checkStatus = [&](bool expectedRo) {
        const auto status = call("app.service_status");
        return status["serviceRunning"]==true && status["readOnly"]==expectedRo &&
               status["bindIp"]=="127.0.0.1" && status["port"].toInt()==port;
    };
    CHECK(checkStatus(false));
    CHECK(rpc("tools/call","app.service_configure")["error"].toObject()["code"].toInt()==-32007);
    // Power output must strictly reject without local Test unlock.
    CHECK(rpc("tools/call","power.output",{{"enabled",true}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(mcp.sessionCount()==0);
    CHECK(call("app.status")["guiRunning"].toBool());
    CHECK(call("app.health")["ok"].toBool());
    CHECK(call("session.ports")["ports"].isArray());
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    sessions.openTelnet("127.0.0.1",server.serverPort());
    CHECK(waitUntil([&]{ return sessions.current()->connected() && server.hasPendingConnections(); }));
    auto* peer = server.nextPendingConnection();
    auto rows = [&]{ return call("session.list")["sessions"].toArray(); };
    CHECK(waitUntil([&]{ auto r=rows(); return r.size()==1 && r.first().toObject()["connected"].toBool(); }));
    CHECK(mcp.sessionCount()==1);
    const auto row = rows().first().toObject();
    const QString sid = row["id"].toString();
    CHECK(row["kind"]=="telnet" && row["port"].toInt()==server.serverPort() && !sid.isEmpty());
    // End-to-end operational MCP: send text to Telnet peer and read back terminal output.
    CHECK(call("terminal.send_text",{{"sessionId",sid},{"text","hello-mcp"}})["ok"].toBool());
    QByteArray received;
    CHECK(waitUntil([&]{ received += peer->readAll(); return received.contains("hello-mcp"); }));
    peer->write("board-reply-ok\r\n");
    peer->flush();
    CHECK(waitUntil([&]{ return call("terminal.read",{{"sessionId",sid},{"lines",20}})["text"].toString().contains("board-reply-ok"); }));
    CHECK(call("terminal.screen",{{"sessionId",sid}})["text"].toString().contains("board-reply-ok"));
    // Verify local CMD command echo and newline advancement (not glued to previous prompt).
    sessions.openCmd();
    CHECK(waitUntil([&]{ return sessions.current()->cmd() && sessions.current()->connected() &&
                                QString::fromStdWString(sessions.current()->model().PlainText(false)).contains(">"); }));
    const QString cmdSid = mcp.mcpIdForSession(sessions.current());
    CHECK(call("terminal.command",{{"sessionId",cmdSid},{"command","echo serialctl_cmd_line_ok"}})["ok"].toBool());
    CHECK(waitUntil([&]{
        const QString text = call("terminal.screen",{{"sessionId",cmdSid}})["text"].toString();
        const QStringList lines = text.split('\n');
        bool sawEcho = false, sawOutput = false;
        for (const QString& raw : lines) {
            const QString line = raw.trimmed();
            if (line.contains(">echo serialctl_cmd_line_ok")) sawEcho = true;
            if (line == QStringLiteral("serialctl_cmd_line_ok")) sawOutput = true;
        }
        return sawEcho && sawOutput;
    }));
    // Verify AI live-terminal selection hook can switch monitor target without changing left-side active session.
    const int beforeSelectedRow = sessions.selected();
    TerminalSession* aiMonitor = nullptr;
    mcp.setExtraExecutor([&](const QString& method, const QJsonObject& args) -> QJsonObject {
        if (method == QStringLiteral("ai.list_terminals"))
            return {{QStringLiteral("ok"), true}, {QStringLiteral("terminals"), mcp.connectedSessionsJson(aiMonitor)}};
        if (method == QStringLiteral("ai.select_terminal")) {
            auto* target = mcp.sessionForMcpId(args.value(QStringLiteral("sessionId")).toString());
            if (!target || !target->connected()) return {{QStringLiteral("error"), QStringLiteral("not connected")}};
            aiMonitor = target;
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), mcp.mcpIdForSession(target)}};
        }
        return {{QStringLiteral("error"), QStringLiteral("unsupported")}};
    });
    CHECK(call("ai.list_terminals")["terminals"].toArray().size() == 2);
    CHECK(call("ai.select_terminal",{{"sessionId",sid}})["ok"].toBool());
    CHECK(aiMonitor == mcp.sessionForMcpId(sid) && sessions.selected() == beforeSelectedRow);
    CHECK(call("ai.select_terminal",{{"sessionId",cmdSid}})["ok"].toBool());
    CHECK(aiMonitor == mcp.sessionForMcpId(cmdSid) && sessions.selected() == beforeSelectedRow);
    CHECK(call("session.switch",{{"sessionId",sid}})["ok"].toBool());
    CHECK(call("session.disconnect",{{"sessionId",sid}})["ok"].toBool());
    CHECK(call("session.disconnect",{{"sessionId",cmdSid}})["ok"].toBool());
    CHECK(waitUntil([&]{ return !sessions.busy(); }));
    CHECK(waitUntil([&]{ auto r=rows(); return r.size()==2 && !r.first().toObject()["connected"].toBool() && !r.last().toObject()["connected"].toBool(); }));
    sessions.closeAll();
    CHECK(waitUntil([&]{ return call("session.list")["sessions"]==QJsonArray{}; }));
    CHECK(mcp.sessionCount()==0);
    // Verify SFTP MCP tools are registered, policy-checked, and validate arguments cleanly.
    for (const char* sftpWrite : {"sftp.cd", "sftp.mkdir", "sftp.rename", "sftp.delete",
                                  "sftp.chmod", "sftp.upload", "sftp.download",
                                  "sftp.cancel_transfer", "sftp.clear_transfers",
                                  "xfer.start", "xfer.finish_raw", "cmd.exec", "ps.exec",
                                  "log.start", "log.stop",
                                  "session.connect_ssh", "session.connect_shared_serial"}) {
        CHECK(mcpAllowedTool(sftpWrite, false));
        CHECK(!mcpAllowedTool(sftpWrite, true));
    }
    // Verify async cmd.exec and ps.exec execute cleanly without any open terminal card and are blocked in read-only mode.
    mcp.setAsyncExecutor([&mcp](const QString& method, const QJsonObject& args, std::function<void(QJsonObject)> reply) -> bool {
        if (method == QStringLiteral("cmd.exec")) {
            serialctl::qt::runLocalCmdAsync(&mcp, args.value("command").toString(), args.value("cwd").toString(),
                                            args.value("timeoutMs").toInt(15000), std::move(reply));
            return true;
        }
        if (method == QStringLiteral("ps.exec")) {
            serialctl::qt::runLocalPowerShellAsync(&mcp, args.value("command").toString(), args.value("cwd").toString(),
                                                   args.value("timeoutMs").toInt(15000), std::move(reply));
            return true;
        }
        return false;
    });
    const auto cmdExecRes = call("cmd.exec", {{"command", "echo MCP_LOCAL_CMD_OK"}});
    CHECK(cmdExecRes["ok"].toBool() && cmdExecRes["exitCode"].toInt(-1) == 0 &&
          cmdExecRes["stdout"].toString().contains("MCP_LOCAL_CMD_OK"));
    const auto psExecRes = call("ps.exec", {{"command", "Write-Output ('MCP_PS_OK_' + (3 + 4))"}});
    CHECK(psExecRes["ok"].toBool() && psExecRes["exitCode"].toInt(-1) == 0 &&
          psExecRes["stdout"].toString().contains("MCP_PS_OK_7") &&
          psExecRes["shell"].toString() == "powershell");
    CHECK(mcpAllowedTool("sftp.list", true) && mcpAllowedTool("sftp.transfers", true));
    CHECK(call("sftp.transfers")["ok"].toBool() && call("sftp.transfers")["tasks"].isArray());
    CHECK(call("sftp.delete", {{"remotePath", "/tmp/x"}, {"confirm", false}})["error"].toString().contains("confirm=true"));
    CHECK(call("sftp.mkdir", {{"remotePath", "/tmp/dir"}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.rename", {{"oldPath", "/tmp/a"}, {"newPath", "/tmp/b"}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.chmod", {{"remotePath", "/tmp/a"}, {"mode", "755"}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.upload", {{"localPath", tmp.filePath("nope.txt")}, {"remotePath", "/tmp"}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.download", {{"remotePath", "/tmp/a"}, {"localPath", tmp.filePath("out.txt")}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.cancel_transfer", {{"transferId", 1}})["error"].toString().contains("SSH"));
    CHECK(call("sftp.clear_transfers")["error"].toString().contains("SSH"));
    // Verify read-only mode denies write tools strictly.
    mcp.setReadOnly(true);
    CHECK(waitUntil([&]{ return !mcp.stopping() && mcp.port()>0 && !mcp.endpoint().isEmpty(); }));
    request.setUrl(QUrl(mcp.endpoint()));
    CHECK(call("app.service_status")["readOnly"]==true);
    CHECK(rpc("tools/call","session.switch",{{"sessionId","session-1"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","ai.select_terminal",{{"sessionId","session-1"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","sftp.mkdir",{{"remotePath","/tmp/a"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","sftp.delete",{{"remotePath","/tmp/a"},{"confirm",true}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","sftp.upload",{{"localPath","C:/a"},{"remotePath","/tmp"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","sftp.download",{{"remotePath","/tmp/a"},{"localPath","C:/a"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","cmd.exec",{{"command","echo blocked"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","ps.exec",{{"command","Write-Output blocked"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","xfer.start",{{"sessionId","session-1"},{"protocol","ymodem"},{"direction","send"},{"filePath","C:/a"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(rpc("tools/call","log.start",{{"filePath","C:/a.log"}})["error"].toObject()["code"].toInt()==-32007);
    CHECK(call("sftp.transfers")["ok"].toBool());
    CHECK(call("ai.list_terminals")["ok"].toBool());
    mcp.setReadOnly(false);
    CHECK(waitUntil([&]{ return !mcp.stopping() && mcp.port()>0 && !mcp.endpoint().isEmpty(); }));
    mcp.stop();
    CHECK(mcp.endpoint().isEmpty());
    CHECK(waitUntil([&]{ return !mcp.active(); }));
    mcp.start(port,"127.0.0.1");
    CHECK(waitUntil([&]{ return mcp.port()==port; }));
    request.setUrl(QUrl(mcp.endpoint()));
    CHECK(checkStatus(false));
    {
        McpController reopened(sessions,&settings);
        CHECK(!reopened.active() && reopened.endpoint().isEmpty());
        CHECK(reopened.preferredAddress()=="127.0.0.1" && reopened.preferredPort()==port);
    }
    mcp.stop();
    CHECK(waitUntil([&]{return !mcp.active();}));
    QString address;
    for (const auto& candidate : mcp.interfaces()) {
        if (candidate != QStringLiteral("127.0.0.1")) { address = candidate; break; }
    }
    if (!address.isEmpty()) {
        mcp.start(0,address,{});
        CHECK(!mcp.active());
        const QByteArray token="fixture-token-only-32-test";
        mcp.start(0,address,QString::fromLatin1(token));
        CHECK(waitUntil([&]{return mcp.port()>0;}));
        CHECK(mcp.activeToken()==QString::fromLatin1(token));
        CHECK(mcp.clientConfigJson().contains(QString::fromLatin1(token)));
        request.setUrl(QUrl(mcp.endpoint()));
        CHECK(rpc("initialize").contains("error") && httpStatus==401);
        request.setRawHeader("Authorization","Bearer fixture-wrong-token");
        CHECK(rpc("initialize").contains("error") && httpStatus==401);
        request.setRawHeader("Authorization","Bearer "+token);
        CHECK(call("app.service_status")["bindIp"]==address && httpStatus==200);
        CHECK(settings.value("mcp/bindAddress")==address && settings.value("mcp/port").toInt()==0);
        QFile config(settings.fileName());
        CHECK(config.open(QIODevice::ReadOnly) && !config.readAll().contains(token));
        CHECK(rpc("tools/call","app.service_configure")["error"].toObject()["code"]==-32007);
        mcp.stop();
        CHECK(waitUntil([&]{return !mcp.active();}));
        mcp.startAuto();
        CHECK(waitUntil([&]{return mcp.port()>0;}));
        CHECK(mcp.active() && mcp.activeToken().size()>=16);
        request.setUrl(QUrl(mcp.endpoint()));
        request.setRawHeader("Authorization","Bearer "+mcp.activeToken().toLatin1());
        CHECK(call("app.service_status")["bindIp"]==address && httpStatus==200);
        mcp.stopAndWait(2000);
        CHECK(!mcp.active());
    } else qInfo()<<"No non-loopback IPv4 interface; LAN roundtrip not exercised";
    // Legacy qt-ui.ini with stale bindAddress=127.0.0.1 (no customBind) must auto-upgrade to real outbound IPv4.
    {
        QSettings legacy(tmp.filePath("legacy-ui.ini"), QSettings::IniFormat);
        legacy.setValue("mcp/bindAddress", "127.0.0.1");
        legacy.setValue("mcp/port", 7080);
        McpController migrated(sessions, &legacy);
        CHECK(migrated.preferredAddress() == migrated.defaultAddress());
        CHECK(migrated.preferredPort() == 7080);
    }
    qInfo() << "PASS full MCP operations, security guardrails, read-only switch, LAN auth, and legacy migration";
}

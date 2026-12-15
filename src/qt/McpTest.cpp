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
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>

#define CHECK(condition) do { if (!(condition)) { qCritical() << __LINE__ << #condition << mcp.status(); return 1; } } while(false)
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 1;
    using namespace serialctl::qt;
    AuditStore audit(tmp.path());
    SessionList sessions;
    McpController mcp(sessions);
    CHECK(!mcp.active());
    mcp.start(0);
    CHECK(waitUntil([&]{ return mcp.port()>0; }));
    const int port = mcp.port();
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(QUrl(mcp.status()));
    request.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    auto rpc = [&](QString method,QString name={}) {
        QJsonObject message{{"jsonrpc","2.0"},{"method",method},{"id",1}};
        if (!name.isEmpty()) message["params"]=QJsonObject{{"name",name}};
        auto* reply = manager.post(request,QJsonDocument(message).toJson(QJsonDocument::Compact));
        if (!waitUntil([&]{ return reply->isFinished(); })) return QJsonObject{};
        reply->deleteLater();
        return QJsonDocument::fromJson(reply->readAll()).object();
    };
    auto call = [&](QString name) {
        const auto content = rpc("tools/call",name)["result"].toObject()["content"].toArray();
        if (content.isEmpty()) return QJsonObject{};
        return QJsonDocument::fromJson(content.first().toObject()["text"].toString().toUtf8()).object();
    };
    CHECK(rpc("initialize").contains("result"));
    CHECK(rpc("tools/list")["result"].toObject()["tools"].toArray().size()==4);
    CHECK(call("app.status")["guiRunning"].toBool());
    CHECK(call("app.health")["ok"].toBool());
    CHECK(call("session.ports")["ports"].isArray());
    CHECK(rpc("tools/call","session.switch")["error"].toObject()["code"].toInt()==-32007);
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    sessions.openTelnet("127.0.0.1",server.serverPort());
    CHECK(waitUntil([&]{ return sessions.current()->connected(); }));
    auto rows = [&]{ return call("session.list")["sessions"].toArray(); };
    CHECK(waitUntil([&]{ auto r=rows(); return r.size()==1 && r.first().toObject()["connected"].toBool(); }));
    const auto row = rows().first().toObject();
    CHECK(row["kind"]=="telnet" && row["port"].toInt()==server.serverPort());
    sessions.disconnectAll();
    CHECK(waitUntil([&]{ return !sessions.busy(); }));
    CHECK(waitUntil([&]{ auto r=rows(); return r.size()==1 && !r.first().toObject()["connected"].toBool(); }));
    sessions.closeAll();
    CHECK(waitUntil([&]{ return call("session.list")["sessions"]==QJsonArray{}; }));
    mcp.stop();
    CHECK(waitUntil([&]{ return !mcp.active(); }));
    mcp.start(port);
    CHECK(waitUntil([&]{ return mcp.port()==port; }));
    qInfo() << "PASS localhost MCP discovery, status, ports, denial, live Telnet list, removal and restart";
}

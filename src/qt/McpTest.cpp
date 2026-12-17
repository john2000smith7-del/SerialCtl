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
    CHECK(mcp.preferredAddress()=="127.0.0.1" && mcp.preferredPort()==7080);
    CHECK(mcp.interfaces().contains("127.0.0.1"));
    mcp.start(0,"0.0.0.0","fixture-token-only");
    CHECK(!mcp.active());
    mcp.start(0);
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
    auto call = [&](QString name) {
        const auto content = rpc("tools/call",name)["result"].toObject()["content"].toArray();
        if (content.isEmpty()) return QJsonObject{};
        return QJsonDocument::fromJson(content.first().toObject()["text"].toString().toUtf8()).object();
    };
    CHECK(rpc("initialize").contains("result"));
    const auto tools = rpc("tools/list")["result"].toObject()["tools"].toArray();
    QStringList names;
    for (const auto& tool : tools) names.append(tool.toObject()["name"].toString());
    names.sort();
    const QStringList expected{"app.health","app.service_status","app.status","session.list","session.ports"};
    CHECK(names==expected);
    const QJsonObject listEntry{{"jsonrpc","2.0"},{"method","tools/list"},{"id",10}};
    const QJsonObject denied{{"jsonrpc","2.0"},{"method","tools/call"},{"id",11},
                             {"params",QJsonObject{{"name","session.switch"}}}};
    const QJsonArray batch{listEntry,denied,QJsonObject{{"jsonrpc","2.0"},{"method","notifications/initialized"}},42};
    CHECK(post(QJsonDocument(batch)).object().contains("error") && httpStatus==400);
    CHECK(post(QJsonDocument(QJsonArray{})).object().contains("error"));
    CHECK(rpc("fixture.unsupported")["error"].toObject()["code"]==-32601);
    auto checkStatus = [&] {
        const auto status = call("app.service_status");
        return status["serviceRunning"]==true && status["autoStart"]==false && status["readOnly"]==true &&
               status["bindIp"]=="127.0.0.1" && status["port"].toInt()==port;
    };
    CHECK(checkStatus());
    CHECK(rpc("tools/call","app.service_status",{{"port",1}}).contains("error"));
    CHECK(rpc("tools/call","app.service_configure")["error"].toObject()["code"].toInt()==-32007);
    CHECK(mcp.sessionCount()==0);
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
    CHECK(mcp.sessionCount()==1);
    const auto row = rows().first().toObject();
    CHECK(row["kind"]=="telnet" && row["port"].toInt()==server.serverPort());
    sessions.disconnectAll();
    CHECK(waitUntil([&]{ return !sessions.busy(); }));
    CHECK(waitUntil([&]{ auto r=rows(); return r.size()==1 && !r.first().toObject()["connected"].toBool(); }));
    sessions.closeAll();
    CHECK(waitUntil([&]{ return call("session.list")["sessions"]==QJsonArray{}; }));
    CHECK(mcp.sessionCount()==0);
    mcp.stop();
    CHECK(mcp.endpoint().isEmpty());
    CHECK(waitUntil([&]{ return !mcp.active(); }));
    mcp.start(port);
    CHECK(waitUntil([&]{ return mcp.port()==port; }));
    CHECK(checkStatus());
    {
        McpController reopened(sessions,&settings);
        CHECK(!reopened.active() && reopened.endpoint().isEmpty());
        CHECK(reopened.preferredAddress()=="127.0.0.1" && reopened.preferredPort()==port);
    }
    mcp.stop();
    CHECK(waitUntil([&]{return !mcp.active();}));
    const auto address=mcp.interfaces().value(1);
    if (!address.isEmpty()) {
        mcp.start(0,address,{});
        CHECK(!mcp.active());
        const QByteArray token="fixture-token-only-32-test";
        mcp.start(0,address,QString::fromLatin1(token));
        CHECK(waitUntil([&]{return mcp.port()>0;}));
        request.setUrl(QUrl(mcp.endpoint()));
        CHECK(rpc("initialize").contains("error") && httpStatus==401);
        // The shared listener also accepts loopback peers with no token. A
        // wrong explicit token must never authenticate in LAN mode.
        request.setRawHeader("Authorization","Bearer fixture-wrong-token");
        CHECK(rpc("initialize").contains("error") && httpStatus==401);
        request.setRawHeader("Authorization","Bearer "+token);
        CHECK(call("app.service_status")["bindIp"]==address && httpStatus==200);
        CHECK(settings.value("mcp/bindAddress")==address && settings.value("mcp/port").toInt()==0);
        QFile config(settings.fileName());
        CHECK(config.open(QIODevice::ReadOnly) && !config.readAll().contains(token));
        CHECK(rpc("tools/call","session.switch")["error"].toObject()["code"]==-32007);
        mcp.stop();
        CHECK(waitUntil([&]{return !mcp.active();}));
    } else qInfo()<<"No non-loopback IPv4 interface; LAN roundtrip not exercised";
    qInfo() << "PASS localhost MCP discovery, status, ports, denial, live Telnet list, removal and restart";
}

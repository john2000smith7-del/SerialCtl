#include "SessionList.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include "PowerController.h"

using serialctl::qt::SessionList;
using serialctl::qt::TerminalSession;

template<class Condition>
static bool waitFor(Condition ready, int ms = 10000) {
    QElapsedTimer clock;
    clock.start();
    while (!ready()) {
        if (clock.elapsed() >= ms) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}


#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr << power.notice() << power.keyword(); return 1; } } while (false)

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    SessionList sessions;
    serialctl::qt::PowerController power;
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    sessions.openTelnet("127.0.0.1", server.serverPort());
    auto* first = sessions.current();
    CHECK(waitFor([&]{ return first->connected() && server.hasPendingConnections(); }));
    auto* a = server.nextPendingConnection();
    sessions.openTelnet("127.0.0.1", server.serverPort());
    auto* second = sessions.current();
    CHECK(waitFor([&]{ return second->connected() && server.hasPendingConnections(); }));
    auto* b = server.nextPendingConnection();
    CHECK(first != second);
    power.submit({{"type","unlock"},{"password",qEnvironmentVariable("SERIALCTL_TEST_PASSWORD")}});
    CHECK(waitFor([&]{ return power.authorized(); }));
    power.submit({{"type","connect"},{"port","INVALID"}});
    CHECK(waitFor([&]{ return !power.pending() && power.state()["simulation"].toBool(); }));
    auto channel = [&]{ return power.state()["channels"].toList().value(0).toMap(); };
    const QVariantList channels{1};
    const auto mode = power.state()["mode"];
    const QVariantMap setting{{"channels",channels},{"voltage",3.3},{"current",0.5}};
    power.submit({{"type","batch"},{"target",power.state()["connectionId"]},{"expectedMode",mode},
                  {"mode",mode},{"settings",QVariantList{setting}}});
    CHECK(waitFor([&]{ return !power.pending() && channel()["paramsConfirmed"].toBool(); }));

    auto start = [&](QString action, int delay, bool onMiss = false) {
        sessions.select(0);
        QVariantMap command{{"text","bound-only"},{"delayMs",delay},{"intervalMs",0},{"trigger",onMiss ? "miss" : "hit"}};
        QVariantMap rule{{"keyword","HIT"},{"hitAction",onMiss ? QString("none") : action},{"missAction",onMiss ? action : QString("none")},{"commands",QVariantList{command}}};
        power.startKeywords(sessions.current(),{{"channels",channels},{"onMs",2500},{"offMs",250},{"count",1}},
                            {{"rules",QVariantList{rule}},{"ready","READY"}});
        sessions.select(1);
        return waitFor([&]{ return power.keyword()["round"].toInt() == 1 && channel()["output"].toBool(); });
    };
    auto stats = [&]{ return power.keyword()["counts"].toList().value(0).toMap(); };
    auto stopped = [&]{
        return !power.keyword()["active"].toBool() && !power.pending() &&
               !power.state()["task"].toMap()["running"].toBool() && channel()["output"] == false;
    };
    CHECK(start("commands",0));
    b->write("READY\r\nHIT\r\n");
    a->write("READY\r\nHI");
    CHECK(waitFor([&]{ return power.keyword()["ready"].toBool(); }));
    CHECK(stats()["hits"].toInt() == 0);
    a->write("T\r\n");
    CHECK(waitFor([&]{ return stats()["written"].toInt() == 1 && a->bytesAvailable(); }));
    CHECK(waitFor(stopped));
    CHECK(a->readAll().count("bound-only") == 1 && !b->readAll().contains("bound-only"));
    CHECK(start("commands",0,true));
    CHECK(waitFor(stopped));
    CHECK(stats()["misses"].toInt() == 1 && power.keyword()["timedOut"].toBool());
    CHECK(a->readAll().count("bound-only") == 1);
    CHECK(start("commands",1500));
    a->write("READY\r\nHIT\r\n");
    CHECK(waitFor([&]{ return stats()["hits"].toInt() == 1; }));
    power.submit({{"type","stop"},{"target",power.state()["connectionId"]},{"expectedMode",mode}});
    CHECK(waitFor(stopped));
    CHECK(!waitFor([&]{ return a->readAll().contains("bound-only"); },1800));
    CHECK(start("pause",0));
    a->write("READY\r\nHIT\r\n");
    CHECK(waitFor([&]{ return power.keyword()["paused"].toBool(); }));
    power.resumeKeywords();
    CHECK(waitFor(stopped));
    CHECK(start("commands",1500));
    a->write("READY\r\nHIT\r\n");
    CHECK(waitFor([&]{ return stats()["hits"].toInt() == 1; }));
    a->disconnectFromHost();
    CHECK(waitFor(stopped));
    CHECK(!first->connected() && second->connected() && stats()["written"].toInt() == 0);
    CHECK(!b->readAll().contains("bound-only"));
    qInfo() << "PASS simulated cycle, session binding, split hit, miss, delayed cancellation, pause/resume, disconnect";
}

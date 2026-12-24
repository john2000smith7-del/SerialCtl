#include "SessionList.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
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
    QTemporaryDir temp;
    QSettings settings(temp.filePath("qt-ui.ini"), QSettings::IniFormat);
    serialctl::qt::PowerController power(&settings);
    auto stamp = [&]{ return power.card()["stamp"].toString(); };
    if (app.arguments().contains("--card-offline")) {
        CHECK(temp.isValid() && !power.card()["open"].toBool() && stamp().isEmpty());
        power.openCard();
        const auto before = stamp();
        CHECK(power.card()["close"].toBool() && !power.card()["disconnect"].toBool());
        CHECK(!power.cardAction(before,"disconnect").isEmpty());
        CHECK(power.cardAction(before,"rename","  Bench PSU  ").isEmpty());
        CHECK(!power.cardAction(before,"close").isEmpty());
        CHECK(!power.cardAction(stamp(),"rename","invalid\nname").isEmpty());
        CHECK(power.card()["alias"] == "Bench PSU" && !power.authorized());
        CHECK(power.cardAction(stamp(),"close").isEmpty());
        CHECK(!power.card()["open"].toBool());
        power.openCard();
        CHECK(stamp() != before);
        serialctl::qt::PowerController restored(&settings);
        CHECK(restored.card()["alias"] == "Bench PSU");
        CHECK(power.cardAction(stamp(),"rename","").isEmpty());
        CHECK(!settings.contains("cards/power"));
        const auto defaults = power.loadTaskDefaults();
        CHECK(defaults["onSeconds"] == "5" && defaults["offSeconds"] == "5" && defaults["count"] == "10" && !defaults["keywordEnabled"].toBool());
        power.saveTaskDefaults({{"onSeconds","3.5"},{"offSeconds","2"},{"count","8"},{"channels",3},{"keywordEnabled",true}});
        serialctl::qt::PowerController restoredTask(&settings);
        const auto savedDefaults = restoredTask.loadTaskDefaults();
        CHECK(savedDefaults["onSeconds"] == "3.5" && savedDefaults["offSeconds"] == "2" && savedDefaults["count"] == "8" && savedDefaults["channels"].toInt() == 3 && savedDefaults["keywordEnabled"].toBool());
        return 0;
    }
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
    power.openCard();
    CHECK(power.card()["disconnect"].toBool());
    const auto connectedStamp = stamp();
    power.submit({{"type","output"},{"target",power.state()["connectionId"]},{"expectedMode",mode},
                  {"enabled",true},{"channels",channels}});
    CHECK(!power.cardAction(connectedStamp,"close").isEmpty());
    CHECK(waitFor([&]{ return !power.pending() && channel()["output"] == true; }));
    CHECK(power.cardAction(connectedStamp,"disconnect").isEmpty());
    CHECK(power.card()["changing"].toBool());
    CHECK(waitFor([&]{ return !power.card()["changing"].toBool() && !power.card()["live"].toBool(); }));
    CHECK(power.card()["open"].toBool() && power.card()["warning"].toBool() &&
          channel()["output"] == true && power.state()["readbackStale"].toBool());
    CHECK(!power.cardAction(connectedStamp,"close").isEmpty());
    power.submit({{"type","connect"},{"port","INVALID"}});
    CHECK(waitFor([&]{ return !power.pending() && power.card()["live"].toBool(); }));
    CHECK(power.cardAction(stamp(),"close").isEmpty());
    CHECK(power.card()["open"].toBool());
    CHECK(waitFor([&]{ return !power.card()["open"].toBool() && !power.card()["live"].toBool(); }));
    qInfo() << "PASS simulated cycle, session binding, split hit, miss, delayed cancellation, pause/resume, disconnect";
}

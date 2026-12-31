#include "SessionList.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include "PowerController.h"
#include "PowerCards.h"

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

        serialctl::qt::PowerCards cards(&settings);
        CHECK(cards.count() == 0 && cards.selected() == -1 && !cards.authorized() && !cards.live() && cards.updateIdle());
        const auto emptyAi = cards.powerSnapshotForAi();
        CHECK(emptyAi["cardCount"].toInt() == 0 && emptyAi["selectedCard"].toInt() == -1 && emptyAi["cards"].toArray().isEmpty());
        for (int i = 0; i < 8; ++i) CHECK(cards.create());
        CHECK(!cards.create());
        CHECK(cards.count() == 8 && cards.selected() == 7);
        CHECK(cards.data(cards.index(0), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("IT6332A"));
        CHECK(cards.data(cards.index(1), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("IT6332A · 2"));
        CHECK(cards.data(cards.index(7), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("IT6332A · 8"));
        auto* card0 = cards.cardAt(0);
        auto* card1 = cards.cardAt(1);
        CHECK(cards.cardAction(card0, cards.cardInfo(card0)["stamp"].toString(), "rename", "Local Bench").isEmpty());
        CHECK(cards.cardAction(card1, cards.cardInfo(card1)["stamp"].toString(), "rename", "Remote Lab").isEmpty());
        CHECK(cards.data(cards.index(0), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("Local Bench"));
        CHECK(cards.data(cards.index(1), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("Remote Lab"));
        CHECK(settings.value("cards/power").toString() == QStringLiteral("Local Bench"));
        const int oldCard1Id = card1->cardId();
        CHECK(cards.cardAction(card1, cards.cardInfo(card1)["stamp"].toString(), "close").isEmpty());
        CHECK(cards.count() == 7);
        CHECK(cards.create());
        auto* recycled = cards.cardAt(cards.count() - 1);
        CHECK(recycled->displayNumber() == 2 && recycled->cardId() > oldCard1Id);
        CHECK(cards.data(cards.index(cards.count() - 1), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("IT6332A · 2"));
        const auto multiAi = cards.powerSnapshotForAi();
        CHECK(multiAi["cardCount"].toInt() == 8 && multiAi["cards"].toArray().size() == 8);
        CHECK(cards.groupInfo()["ready"].toBool() && cards.groupInfo()["count"].toInt() == 8 && !cards.groupInfo()["live"].toBool());
        CHECK(cards.groupAction(false).isEmpty());
        CHECK(cards.count() == 0 && cards.selected() == -1 && cards.current() == nullptr);
        CHECK(cards.create());
        CHECK(cards.cardAt(0)->displayNumber() == 1);
        CHECK(cards.data(cards.index(0), serialctl::qt::PowerCards::Title).toString() == QStringLiteral("Local Bench"));
        CHECK(cards.cardAction(cards.cardAt(0), cards.cardInfo(cards.cardAt(0))["stamp"].toString(), "rename", "").isEmpty());
        CHECK(!settings.contains("cards/power"));
        return 0;
    }
    app.setProperty("serialctlAppData", temp.path());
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

    // Multi-card test: shared unlock/lock, concurrent local cards, share exclusivity,
    // and same-process local-share -> remote-pair without deadlock.
    serialctl::qt::PowerCards cards(&settings);
    QObject::connect(&sessions.sharing, &serialctl::qt::SerialSharing::powerMessage, &cards, &serialctl::qt::PowerCards::gateway);
    QObject::connect(&sessions.sharing, &serialctl::qt::SerialSharing::stopped, &cards, &serialctl::qt::PowerCards::unshare);
    QObject::connect(&cards, &serialctl::qt::PowerCards::gatewayReply, &sessions.sharing, &serialctl::qt::SerialSharing::powerReply);
    CHECK(cards.create() && cards.create());
    auto* c1 = cards.cardAt(0);
    auto* c2 = cards.cardAt(1);
    CHECK(c1 != nullptr && c2 != nullptr && c1->cardId() != c2->cardId());
    c1->submit({{"type","unlock"},{"password",qEnvironmentVariable("SERIALCTL_TEST_PASSWORD")}});
    CHECK(waitFor([&]{ return cards.authorized() && c1->authorized() && c2->authorized(); }));
    c1->submit({{"type","connect"},{"port","INVALID"}});
    c2->submit({{"type","connect"},{"port","INVALID"}});
    CHECK(waitFor([&]{ return !c1->pending() && c1->isConnected() && !c2->pending() && c2->isConnected(); }));
    const QVariantMap ch1Setting{{"channels",QVariantList{1}},{"voltage",3.3},{"current",0.5}};
    c1->submit({{"type","batch"},{"target",c1->state()["connectionId"]},{"expectedMode",c1->state()["mode"]},
                {"mode",c1->state()["mode"]},{"settings",QVariantList{ch1Setting}}});
    CHECK(waitFor([&]{ return !c1->pending() && c1->state()["channels"].toList().value(0).toMap()["paramsConfirmed"].toBool(); }));
    c1->submit({{"type","share"},{"target",c1->state()["connectionId"]},{"expectedMode",c1->state()["mode"]}});
    CHECK(waitFor([&]{ return !c1->pending() && c1->isSharing(); }));
    const QString pairingCode = c1->state()["pairingCode"].toString();
    CHECK(!pairingCode.isEmpty());
    // Second local card cannot share simultaneously while card 1 is sharing.
    c2->submit({{"type","share"},{"target",c2->state()["connectionId"]},{"expectedMode",c2->state()["mode"]}});
    CHECK(waitFor([&]{ return !c2->pending() && c2->notice().contains(QStringLiteral("其他电源卡片")); }));
    CHECK(!c2->isSharing());
    c2->submit({{"type","disconnect"},{"target",c2->state()["connectionId"]},{"expectedMode",c2->state()["mode"]}});
    CHECK(waitFor([&]{ return !c2->pending() && !c2->isLive(); }));
    sessions.sharing.start(false);
    CHECK(waitFor([&]{ return sessions.sharing.active(); }));
    c2->submit({{"type","discover"},{"host","127.0.0.1"}});
    CHECK(waitFor([&]{ return !c2->pending() && c2->discovered()["ok"].toBool(); }, 15000));
    c2->submit({{"type","pair"},{"host","127.0.0.1"},{"code",pairingCode}});
    CHECK(waitFor([&]{ return !c2->pending() && c2->remote() && c2->isConnected(); }, 15000));
    c2->submit({{"type","output"},{"target",c2->state()["connectionId"]},{"expectedMode",c2->state()["mode"]},
                {"enabled",true},{"channels",QVariantList{1}}});
    CHECK(waitFor([&]{
        return !c2->pending() &&
               c1->state()["channels"].toList().value(0).toMap()["output"] == true &&
               c2->state()["channels"].toList().value(0).toMap()["output"] == true;
    }, 10000));
    c2->submit({{"type","output"},{"target",c2->state()["connectionId"]},{"expectedMode",c2->state()["mode"]},
                {"enabled",false},{"channels",QVariantList{1}}});
    CHECK(waitFor([&]{
        return !c2->pending() &&
               c1->state()["channels"].toList().value(0).toMap()["output"] == false &&
               c2->state()["channels"].toList().value(0).toMap()["output"] == false;
    }, 10000));
    // Remote one-click self-test on card 2 through real local-share gateway.
    c2->submit({{"type","selfTest"},{"target",c2->state()["connectionId"]},{"expectedMode",c2->state()["mode"]},{"confirmed",true}});
    CHECK(waitFor([&]{ return c2->selfTest()["running"].toBool(); }, 5000));
    CHECK(waitFor([&]{ return !c2->selfTest()["running"].toBool() && c2->selfTest()["passed"].toBool(); }, 45000));
    // Forced remote disconnect (host stops sharing) must flip remote() -> false so UI shows Connect and allows direct re-pair.
    c1->submit({{"type","unshare"}});
    CHECK(waitFor([&]{ return !c1->isSharing() && !c2->isConnected() && !c2->remote() && c2->state()["remoteLost"].toBool(); }, 10000));
    c1->submit({{"type","share"},{"target",c1->state()["connectionId"]},{"expectedMode",c1->state()["mode"]}});
    CHECK(waitFor([&]{ return !c1->pending() && c1->isSharing(); }));
    c2->submit({{"type","pair"},{"host","127.0.0.1"},{"code",c1->state()["pairingCode"].toString()}});
    CHECK(waitFor([&]{ return !c2->pending() && c2->remote() && c2->isConnected() && !c2->state()["remoteLost"].toBool(); }, 15000));
    c2->submit({{"type","lock"}});
    CHECK(waitFor([&]{ return !cards.authorized() && !c1->authorized() && !c2->authorized() && !c1->isLive() && !c2->isLive(); }, 10000));
    sessions.sharing.stopAndWait(2000);
    CHECK(cards.groupAction(false).isEmpty());
    CHECK(waitFor([&]{ return cards.count() == 0 && cards.updateIdle(); }));
    qInfo() << "PASS multi-card power unlock/lock, concurrent local cards, share exclusivity, and same-process local-share -> remote-pair";
}

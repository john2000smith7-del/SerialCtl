#ifndef SERIALCTL_QT_BOARD_FIXTURE
#error This test requires the isolated board helper.
#endif
#include "BoardController.h"
#include <QElapsedTimer>
#include <QThread>
#include <QDebug>

using namespace serialctl::qt;
template<class Condition> static bool waitFor(Condition ready,int ms=15000) {
    QElapsedTimer clock;
    clock.start();
    while (!ready()) {
        if (clock.elapsed()>ms) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}
#define CHECK(expr) do { if (!(expr)) { qCritical()<<__LINE__<<#expr<<power.notice()<<board.state()["notice"]<<view()["stage"]<<view()["phases"]; return 1; } } while(false)

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    SessionList sessions;
    TftpController tftp;
    PowerController power;
    BoardController board(power,sessions,tftp);
    auto view=[&]{ return board.state()["view"].toMap(); };
    CHECK(qEnvironmentVariable("SERIALCTL_FIXTURE_BOARD")=="1");
    QFile input; CHECK(input.open(stdin,QIODevice::ReadOnly)); const auto secret=input.readLine().trimmed();
    board.server({{"host","qt-board-fixture.invalid"},{"port",22},{"user","fixture"},
                  {"secret",QString::fromUtf8(secret)}});
    CHECK(waitFor([&]{return board.state()["bound"].toBool();}));
    power.submit({{"type","unlock"},{"password",qEnvironmentVariable("SERIALCTL_TEST_PASSWORD")}});
    CHECK(waitFor([&]{ return power.authorized(); }));
    power.submit({{"type","connect"},{"port","INVALID"}});
    CHECK(waitFor([&]{ return !power.pending() && power.state()["simulation"].toBool(); }));
    auto channel=[&]{ return power.state()["channels"].toList().value(0).toMap(); };
    const auto mode=power.state()["mode"];
    const auto id=power.state()["connectionId"].toString();
    const QVariantMap setting{{"channels",QVariantList{1}},{"voltage",1.0},{"current",0.1}};
    power.submit({{"type","batch"},{"target",id},{"expectedMode",mode},{"mode",mode},{"settings",QVariantList{setting}}});
    CHECK(waitFor([&]{return !power.pending() && channel()["paramsConfirmed"].toBool();}));
    sessions.discoverShared("127.0.0.1");
    CHECK(waitFor([&]{return !sessions.discovering();}));
    CHECK(sessions.openShared("127.0.0.1",0,true,1,2,false));
    CHECK(waitFor([&]{return board.devices().size()==3;}));
    CHECK(!board.target());
    board.select(1);
    auto* selected=board.target();
    CHECK(selected && selected->address().startsWith("COM17"));
    sessions.select(1);
    CHECK(selected!=sessions.current() && board.target()==selected);
    auto start=[&](QString target) {
        board.startFull("https://fixture.invalid/fixture-full.git","HEAD",{},selected,target,1,"192.0.2.2");
    };
    start("stale");
    CHECK(!board.fullRun());
    start(id);
    CHECK(board.fullRun());
    CHECK(waitFor([&]{ return selected->transferring() || !board.fullRun(); }));
    CHECK(selected->transferring());
    tftp.start({}, "127.0.0.1", 69);
    CHECK(!tftp.busy() && tftp.status().contains("TFTP"));
    const auto before=selected->transfer();
    selected->transferAction("start",QCoreApplication::applicationFilePath());
    CHECK(selected->transfer()==before);
    selected->sendText("blocked");
    selected->runSelection("blocked",0,7,100);
    CHECK(!selected->running());
    board.select(2);
    CHECK(board.target()==selected);
    CHECK(waitFor([&]{ return !board.fullRun(); },22000));
    CHECK(view()["finished"].toBool() && view()["phases"].toList().size()==7);
    for (auto phase:view()["phases"].toList()) CHECK(phase.toMap()["code"].toInt()==2);
    CHECK(waitFor([&]{ return !selected->transferring() && channel()["output"]==false; }));
    selected->sendText("released");
    CHECK(waitFor([&]{return selected->model().PlainText(false).find(L"released")!=std::wstring::npos;}));
    start(id);
    CHECK(waitFor([&]{ return selected->transferring() && channel()["output"]==true; }));
    selected->disconnectSession();
    // Closing the helper is asynchronous. Reconnect only once it has exited.
    QTimer retry;
    QObject::connect(&retry,&QTimer::timeout,selected,&TerminalSession::reconnect);
    retry.start(150);
    CHECK(waitFor([&]{ return selected->connected(); }));
    retry.stop();
    CHECK(waitFor([&]{return !board.fullRun() && channel()["output"]==false;}));
    CHECK(!board.target() && sessions.current()->connected() && !selected->transferring());
    selected->sendText("reconnected");
    CHECK(waitFor([&]{return selected->model().PlainText(false).find(L"reconnected")!=std::wstring::npos;}));
    CHECK(view()["stage"].toString().contains("已下电"));
    CHECK(view()["phases"].toList().last().toMap()["code"].toInt()==2);
    qInfo()<<"PASS simulated seven-phase board flow, terminal isolation, release, disconnect and OFF";
}

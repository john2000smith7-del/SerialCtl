#include "AuditStore.h"
#include "SessionList.h"
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QFile>
#include <QTemporaryDir>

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

static bool contains(const TerminalSession* session, const std::wstring& token) {
    const auto& model = session->model();
    // CMD's variable-length working directory can wrap a token across rows.
    if (session->cmd()) return model.PlainText(false).find(token)!=std::wstring::npos;
    for (size_t i = 0; i < model.DisplayLineCount(); ++i)
        if (model.LineText(i).find(token) != std::wstring::npos) return true;
    return false;
}

#define CHECK(test) do { if (!(test)) { qCritical() << __LINE__ << #test << sessions.current()->status(); return 1; } } while (false)

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size()==2) app.setProperty("serialctlEmbeddedTerminal",app.arguments().at(1));
    QTemporaryDir auditDir;
    if (!auditDir.isValid()) return 1;
    serialctl::qt::AuditStore audit(auditDir.path());
    QSettings settings(auditDir.filePath("cards.ini"),QSettings::IniFormat);
    SessionList sessions(&settings);
    auto act=[&](TerminalSession* item,QString op,QString name=QString()) {
        return sessions.cardAction(item,item->cardStamp(),op,name,false);
    };
    if (app.arguments().value(1)=="--sftp-project") {
        const QString host="127.0.0.1";
        const int port=app.arguments().value(2).toInt();
        QFile input;
        CHECK(input.open(stdin,QIODevice::ReadOnly));
        const auto password=QString::fromUtf8(input.readLine().trimmed());
        CHECK(!password.isEmpty() && port>0);
        const QVariantMap profile{{"mode",1},{"user","fixture"},{"host",host},{"port",port}};
        sessions.openSsh(host,port,"fixture",password,false,nullptr);
        auto* first=sessions.current();
        CHECK(waitFor([&]{return first->connected();}));
        CHECK(first->sftpAvailable() && first->sidebarTab()==TerminalSession::Sftp);
        first->setSidebarTab(TerminalSession::Transfer);
        const auto key=first->projectKey(profile);
        CHECK(!key.isEmpty() && sessions.projectSource(profile,key)==first);
        for (auto field: {"mode","host","port","user","provider"}) {
            auto wrong=profile;
            wrong[field]=field==QString("provider") ? "1" : "other";
            CHECK(sessions.projectSource(wrong,key)==nullptr);
        }
        sessions.openSsh(host,port,"fixture",password,false,nullptr);
        auto* second=sessions.current();
        CHECK(waitFor([&]{return second->connected();}));
        CHECK(second->sidebarTab()==TerminalSession::Sftp && first->sidebarTab()==TerminalSession::Transfer);
        first->setSidebarTab(TerminalSession::Sftp);
        CHECK(sessions.projectSources(profile).size()==2 && second->projectKey(profile)!=key);
        CHECK(sessions.projectSource(profile,key)==first);
        first->fileAction({{"op","list"}});
        CHECK(waitFor([&]{return first->sftp()["loaded"].toBool();}));
        const auto panel=first->sftp();
        QString path, error;
        QStringList folders;
        int replies=0;
        QObject::connect(first,&TerminalSession::projectResult,&app,[&](QString p,QStringList children,QString e){
            path=p; folders=children; error=e; ++replies;
        });
        first->browseProject("/project");
        CHECK(waitFor([&]{return replies==1;}));
        CHECK(error.isEmpty() && path=="/project" && folders==QStringList{"/project/release"});
        CHECK(panel==first->sftp() && second->sftp().isEmpty());
        first->browseProject("/");
        first->cancelProject();
        CHECK(!waitFor([&]{return replies!=1;},500));
        const auto destination=auditDir.filePath("background.bin");
        auto local=QDir::toNativeSeparators(destination);
#ifndef Q_OS_WIN
        local="Z:"+local.replace('/','\\');
#endif
        const auto before=first->cardStamp();
        first->fileAction({{"op","download"},{"name","slow.bin"},{"local",local}});
        CHECK(first->cardTransfer());
        CHECK(!act(first,"close").isEmpty() && !act(first,"disconnect").isEmpty());
        CHECK(!sessions.cardAction(first,before,"close",{},true).isEmpty());
        CHECK(waitFor([&]{return first->sftp()["active"].toBool();}));
        const auto pending=first->cardStamp();
        CHECK(!act(first,"close").isEmpty() && first->connected() && sessions.current()==second);
        CHECK(waitFor([&]{return !first->cardTransfer();},20000));
        QFile received(destination);
        CHECK(received.open(QIODevice::ReadOnly) && received.readAll()==QByteArray(4*1024*1024,0));
        CHECK(!sessions.cardAction(first,pending,"disconnect",{},true).isEmpty());
        CHECK(first->connected() && second->connected() && sessions.current()==second);
        qInfo()<<"PASS pending and active SFTP protection, stale confirmation and 4 MiB background download";
        sessions.select(0);
        first->disconnectSession();
        CHECK(waitFor([&]{return !first->connected();}));
        CHECK(!first->sftpAvailable() && first->sidebarTab()==TerminalSession::Commands);
        CHECK(second->sftpAvailable() && second->sidebarTab()==TerminalSession::Sftp);
        CHECK(!sessions.projectSource(profile,key) && sessions.projectSources(profile).size()==1);
        sessions.disconnectAll();
        CHECK(waitFor([&]{return !sessions.busy();}));
        qInfo()<<"PASS Qt two SSH sources, identity, independent project list, cancellation and disconnect";
        return 0;
    }
    QTcpServer server;
    CHECK(server.listen(QHostAddress::LocalHost));
    CHECK(!sessions.busy() && sessions.updateIdle() && sessions.selected() == -1);
    {
        TerminalSession detached, other;
        CHECK(detached.sidebarTab()==TerminalSession::Commands && !detached.sftpAvailable());
        detached.setSidebarTab(TerminalSession::Sftp);
        CHECK(detached.sidebarTab()==TerminalSession::Commands);
        detached.setSidebarTab(TerminalSession::Transfer);
        detached.setSidebarTab(99);
        CHECK(detached.sidebarTab()==TerminalSession::Transfer && other.sidebarTab()==TerminalSession::Commands);
    }
    CHECK(!sessions.openSerial(-1, 115200, 8, 0, 0, 0));
    sessions.discoverShared("127.0");
    CHECK(!sessions.discovering() && !sessions.sharedError().isEmpty());
    if (qEnvironmentVariable("SERIALCTL_TEST_SHARED") == "1") {
        const QString host = "127.0.0.1";
        TerminalSession stale;
        stale.connectSerial({host, "7000", "COM17", "old-instance"}, "old", true);
        CHECK(waitFor([&]{ return !stale.connecting(); }));
        CHECK(!stale.connected() && stale.status().contains("INSTANCE_MISMATCH"));
        sessions.discoverShared(host);
        sessions.discoverShared("");
        CHECK(!sessions.discovering() && sessions.sharedPorts().isEmpty());
        sessions.discoverShared(host);
        CHECK(waitFor([&]{ return !sessions.discovering(); }));
        CHECK(sessions.sharedPorts().size() == 2 && sessions.sharedPorts()[0].startsWith("COM17"));
        CHECK(!sessions.openShared("127.0.0.2", 0, true, 0, 0, false));
        CHECK(!sessions.openShared(host, 2, false, 0, 0, false));
        CHECK(sessions.openShared(host, 1, false, 0, 0, false));
        CHECK(sessions.rowCount() == 1 && sessions.current()->address().startsWith("COM18"));
        CHECK(waitFor([&]{ return sessions.current()->connected(); }));
        sessions.closeAll();
        sessions.closeAll();
        CHECK(sessions.openShared(host, 0, true, 1, 2, false));
        sessions.discoverShared("");
        CHECK(!sessions.openShared(host, 0, false, 1, 2, false));
        CHECK(sessions.rowCount() == 2);
        sessions.select(0);
        auto* first = sessions.current();
        sessions.select(1);
        auto* second = sessions.current();
        CHECK(waitFor([&]{ return first->connected() && second->connected(); }));
        CHECK(first->serial() && first->encoding() == 1 && second->ending() == 2);
        CHECK(waitFor([&]{ return second->status().contains("HISTORY_GAP"); }));
        first->sendText(QByteArray(65537, 'x'));
        CHECK(waitFor([&]{ return first->status().contains("65536"); }));
        CHECK(first->connected());
        first->sendText(QStringLiteral("中文一").toUtf8());
        second->sendText(QStringLiteral("中文二").toUtf8());
        CHECK(waitFor([&]{ return contains(first, L"中文一") && contains(second, L"中文二"); }));
        CHECK(!contains(first, L"中文二") && !contains(second, L"中文一"));
        QFile snapshot(auditDir.filePath("audit.jsonl"));
        CHECK(audit.save(snapshot.fileName()) && snapshot.open(QIODevice::ReadOnly));
        const auto entries = snapshot.readAll();
        CHECK(entries.count("device.send")==2 && entries.count("bytes=")==2);
        CHECK(!entries.contains("bytes=65537") && !entries.contains(QStringLiteral("中文").toUtf8()));
        first->sendSerialShortcut();
        CHECK(waitFor([&]{ return contains(first, L"232start"); }));
        CHECK(!contains(second, L"232start"));
        if (qEnvironmentVariable("SERIALCTL_TEST_XFER") == "1") {
            QTemporaryDir folder;
            CHECK(folder.isValid());
            QByteArray bytes;
            for (int i = 0; i < 4197; ++i) bytes.append(char(i));
            QFile source(folder.filePath("发送.bin"));
            CHECK(source.open(QIODevice::WriteOnly) && source.write(bytes) == bytes.size());
            source.close();
            CHECK(waitFor([&]{ return first->transfer()["supported"].toBool() && second->transfer()["supported"].toBool(); }));
            // RAW has no handshake. Starting the controller only queues the worker;
            // wait until the receiver actually owns the wire before sending bytes.
            const auto receiverReady = [&] {
                return second->transferring() && second->transfer()["note"].toString().startsWith("正在接收");
            };
            for (int mode = 0; mode < 4; ++mode) {
                QFile target(folder.filePath(QString("收到%1.bin").arg(mode)));
                second->transferAction("start", target.fileName(), mode, true, bytes.size());
                CHECK(second->transferring());
                CHECK(!act(second,"disconnect").isEmpty() && !act(second,"close").isEmpty());
                CHECK(!sessions.groupAction(sessions.groupInfo()["stamp"].toString(),false).isEmpty());
                CHECK(first->connected() && second->connected());
                second->runSelection("blocked", 0, 7, 100);
                CHECK(!second->running());
                second->sendText("blocked");
                if (mode == 0) CHECK(waitFor(receiverReady));
                first->transferAction("start", source.fileName(), mode);
                CHECK(first->transferring());
                const bool done = waitFor([&]{ return !first->transferring() && !second->transferring(); }, 15000);
                qInfo() << mode << first->transfer()["note"] << second->transfer()["note"];
                CHECK(done && first->transfer()["success"].toBool() && second->transfer()["success"].toBool());
                CHECK(target.open(QIODevice::ReadOnly) && target.readAll() == bytes);
                CHECK(!contains(second, L"blocked"));
            }
            QFile raw(folder.filePath("raw.bin"));
            second->transferAction("start", raw.fileName(), 0, true);
            CHECK(waitFor(receiverReady));
            first->transferAction("start", source.fileName(), 0);
            CHECK(waitFor([&]{ return !first->transferring() && second->transfer()["bytes"].toInt() == bytes.size(); }));
            second->transferAction("finish");
            CHECK(waitFor([&]{ return !second->transferring(); }) && second->transfer()["success"].toBool());
            CHECK(raw.open(QIODevice::ReadOnly) && raw.readAll() == bytes);
            second->transferAction("start", source.fileName(), 0, true);
            CHECK(waitFor([&]{ return !second->transferring(); }) && !second->transfer()["success"].toBool());
            CHECK(source.open(QIODevice::ReadOnly) && source.readAll() == bytes);
            second->transferAction("start", folder.filePath("cancel.bin"), 0, true);
            CHECK(second->transferring());
            second->transferAction("cancel");
            CHECK(waitFor([&]{ return !second->transferring(); }) && second->transfer()["cancelled"].toBool());
            second->sendText("resumed");
            CHECK(waitFor([&]{ return contains(second, L"resumed"); }));
        }
        sessions.closeAll();
        sessions.closeAll();
        CHECK(!sessions.busy() && sessions.rowCount() == 0);
    }
    sessions.refreshPorts();
    CHECK(waitFor([&]{ return !sessions.scanning(); }));
    CHECK(sessions.scanError().isEmpty());
    const auto loop = qEnvironmentVariable("SERIALCTL_TEST_LOOP_PORT");
    if (!loop.isEmpty()) {
        const int index = sessions.ports().indexOf(loop);
        CHECK(index >= 0);
        CHECK(!sessions.openSerial(index, 0, 8, 0, 0, 0));
        CHECK(!sessions.openSerial(index, 115200, 8, 3, 0, 0));
        CHECK(!sessions.openSerial(index, 115200, 8, 0, 1, 0));
        CHECK(!sessions.openSerial(index, 115200, 5, 0, 2, 0));
        CHECK(sessions.openSerial(index, 115200, 8, 0, 0, 0, 1, 2, false));
        auto* port = sessions.current();
        CHECK(waitFor([&]{ return port->connected() || !port->connecting(); }));
        CHECK(port->connected() && port->serial());
        CHECK(port->encoding() == 1 && port->ending() == 2 && !port->localEcho());
        const bool block = qEnvironmentVariable("SERIALCTL_TEST_LOOP_BYTES") == "16384";
        const QByteArray token = "SERIAL_LOOP_OK\r\n";
        if (block) {
            // Two GBK characters plus the token fill the last 20 bytes of the buffer.
            port->send(QByteArray(16384 - token.size() - 4, '\0'));
            port->sendText(QStringLiteral("中文SERIAL_LOOP_OK").toUtf8());
            port->sendEnter();
        } else {
            port->send(token);
        }
        CHECK(waitFor([&]{ return contains(port, block ? L"中文SERIAL_LOOP_OK" : L"SERIAL_LOOP_OK"); }));
        sessions.closeCurrent();
        sessions.closeCurrent();
        CHECK(!sessions.busy() && sessions.rowCount() == 0);
    }
    sessions.openTelnet("127.0.0.1", server.serverPort());
    auto* first = sessions.current();
    CHECK(waitFor([&]{ return first->connected() && server.hasPendingConnections(); }));
    auto* a = server.nextPendingConnection();
    CHECK(act(first,"rename","  调试机  ").isEmpty());
    CHECK(sessions.data(sessions.index(0),SessionList::AliasRole).toString()=="调试机");
    CHECK(!act(first,"rename","a\nb").isEmpty() && !act(first,"rename",QString(65,'a')).isEmpty());
    sessions.openTelnet("127.0.0.1", server.serverPort());
    auto* second = sessions.current();
    CHECK(act(first,"rename","dup").isEmpty());
    CHECK(sessions.data(sessions.index(0),SessionList::AliasRole).toString()=="dup");
    CHECK(sessions.data(sessions.index(1),SessionList::AliasRole).toString().isEmpty());
    CHECK(act(first,"rename","").isEmpty());
    CHECK(waitFor([&]{ return second->connected() && server.hasPendingConnections(); }));
    auto* b = server.nextPendingConnection();
    CHECK(sessions.rowCount() == 2 && first != second && sessions.selected() == 1);
    a->write("one\r\n");
    b->write("two\r\n");
    CHECK(waitFor([&]{ return contains(first, L"one") && contains(second, L"two"); }));
    CHECK(!contains(first, L"two") && !contains(second, L"one"));
    QTemporaryDir logs;
    CHECK(logs.isValid());
    const auto fileA = logs.filePath("A 日志.log");
    const auto fileB = logs.filePath("B.log");
    auto readLog = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    {
        serialctl::qt::ContinuousLog writer;
        const auto boundary = logs.filePath("boundary.log");
        const QByteArray payload(513 * 1024, 'a');
        CHECK(writer.start(boundary, payload));
        CHECK(waitFor([&]{ return readLog(boundary).endsWith(payload); }));
        writer.append("FINAL-BYTES");
        // Leave scope without stopping explicitly, just like closing a session.
    }
    const auto boundary = logs.filePath("boundary.log");
    CHECK(readLog(boundary).endsWith("FINAL-BYTES"));
    serialctl::qt::ContinuousLog oversized;
    CHECK(!oversized.start(boundary, QByteArray(16 * 1024 * 1024 + 1, 'x')));
    CHECK(readLog(boundary).endsWith("FINAL-BYTES"));
    CHECK(!first->startLog(logs.path()));
    CHECK(first->startLog(fileA));
    CHECK(!second->startLog(fileA) && !second->exportLog(fileA, true));
    CHECK(second->startLog(fileB));
    CHECK(waitFor([&]{ return readLog(fileA).contains("one") && readLog(fileB).contains("two"); }));
    first->clearScreen();
    a->write(QStringLiteral("记录中\r\n").toUtf8());
    b->write("B-MARK\r\n");
    CHECK(waitFor([&]{ return readLog(fileA).contains(QStringLiteral("记录中").toUtf8()) &&
                              readLog(fileB).contains("B-MARK"); }));
    CHECK(readLog(fileA).contains("one") && !readLog(fileA).contains("B-MARK"));
    CHECK(!readLog(fileB).contains(QStringLiteral("记录中").toUtf8()));
    first->stopLog();
    CHECK(waitFor([&]{ return !first->logging(); }));
    CHECK(first->logLabel().isEmpty());
    const auto stopped = readLog(fileA);
    a->write("AFTER-STOP\r\n");
    CHECK(waitFor([&]{ return contains(first, L"AFTER-STOP"); }));
    sessions.select(0);
    const QString plan = "first-step\nnever-send";
    sessions.current()->runSelection(plan, 0, plan.size(), 500);
    QByteArray readA, readB;
    CHECK(waitFor([&]{ readA += a->readAll(); return readA.contains("first-step"); }));
    sessions.select(1);
    sessions.current()->send("only-second");
    CHECK(waitFor([&]{ readB += b->readAll(); return readB.contains("only-second") && !first->running(); }));
    CHECK(!waitFor([&]{
        readA += a->readAll();
        readB += b->readAll();
        return readA.contains("only-second") || readB.contains("first-step") ||
               readA.contains("never-send") || readB.contains("never-send");
    }, 800));

    sessions.current()->runSelection("cycle", 0, 0, 150, true);
    CHECK(waitFor([&]{ readB += b->readAll(); return readB.count("cycle") >= 2; }));
    sessions.select(0);
    CHECK(waitFor([&]{ return !second->running(); }));
    CHECK(!waitFor([&]{
        readA += a->readAll();
        readB += b->readAll();
        return readA.contains("cycle") || readB.count("cycle") > 2;
    }, 400));
    sessions.select(1);
    sessions.openCmd();
    auto* cmd = sessions.current();
    CHECK(waitFor([&]{ return cmd->connected(); }));
    CHECK(!sessions.updateIdle());
    CHECK(act(cmd,"rename","构建终端").isEmpty());
    CHECK(sessions.data(sessions.index(2),SessionList::AliasRole).toString()=="构建终端");
    CHECK(act(cmd,"rename","").isEmpty() && sessions.data(sessions.index(2),SessionList::AliasRole).toString().isEmpty());
    CHECK(cmd->encoding() == 3 && cmd->ending() == 2);
    CHECK(!cmd->setTextOptions(0, 1, false));
    CHECK(cmd->setTextOptions(1, 2, true) && !cmd->localEcho());
    CHECK(cmd->setTextOptions(3, 2, false));
    cmd->insertCmd("echo QT_SESSION_OK");
    sessions.select(0);
    CHECK(cmd->draft().Text() == L"echo QT_SESSION_OK");
    sessions.select(2);
    CHECK(sessions.current() == cmd && cmd->cmd());
    cmd->cmdKey(Qt::Key_Return, {}, {});
    if (!waitFor([&]{ return contains(cmd, L"QT_SESSION_OK") && cmd->draft().Text().empty(); })) {
        qCritical()<<"CMD bridge output"<<QString::fromStdWString(cmd->model().PlainText(false))
                   <<"draft"<<QString::fromStdWString(cmd->draft().Text())<<"status"<<cmd->status();
        return 1;
    }
    cmd->cmdKey(Qt::Key_Up, {}, {});
    CHECK(cmd->draft().Text() == L"echo QT_SESSION_OK");
    cmd->cmdKey(Qt::Key_Escape, {}, {});
    cmd->insertCmd("echo QT_PASTE_A\r\necho QT_PASTE_B\ntail");
    cmd->insertCmd("-typed");
    CHECK(waitFor([&]{ return contains(cmd, L"QT_PASTE_A") && contains(cmd, L"QT_PASTE_B")
                                && cmd->draft().Text() == L"tail-typed"; }));
    cmd->cmdKey(Qt::Key_Escape, {}, {});
    cmd->insertCmd("echo ");
    cmd->insertCmd("NEVER_RUN\n" + QString(8192, 'x'));
    CHECK(cmd->draft().Text() == L"echo ");
    cmd->cmdKey(Qt::Key_Escape, {}, {});
    const QString echo = "echo QT_NOTE_OK";
    cmd->runSelection(echo, 0, echo.size(), 500);
    CHECK(waitFor([&]{ return contains(cmd, L"QT_NOTE_OK") && !cmd->running(); }));
    CHECK(!contains(cmd, L"NEVER_RUN"));
    sessions.closeCurrent();
    CHECK(!cmd->connected() && sessions.busy());
    sessions.closeCurrent();
    CHECK(sessions.selected() == 1 && sessions.rowCount() == 2 && first->connected() && second->connected());
    const auto unread=[&](int row) {
        return sessions.data(sessions.index(row),serialctl::qt::SessionList::UnreadRole).toBool();
    };
    CHECK(!unread(1));
    sessions.select(0);
    b->write("ordinary output\r\n");
    CHECK(waitFor([&]{return contains(second,L"ordinary output");}));
    CHECK(!unread(1));
    b->disconnectFromHost();
    CHECK(waitFor([&]{ return !second->connected(); }));
    CHECK(unread(1) && !unread(0));
    sessions.select(1);
    CHECK(!unread(1));
    qInfo()<<"PASS background disconnect notice, ordinary output and acknowledgment";
    CHECK(waitFor([&]{
        if (!second->connecting() && !second->connected()) second->reconnect();
        return second->connected() && server.hasPendingConnections();
    }));
    auto* again = server.nextPendingConnection();
    again->write("again\r\n");
    CHECK(waitFor([&]{ return contains(second, L"again"); }));
    CHECK(contains(second, L"two") && first->connected());
    CHECK(second->logging());
    second->stopLog();
    CHECK(waitFor([&]{ return !second->logging(); }));
    CHECK(second->logLabel().isEmpty() && readLog(fileB).contains("again"));
    CHECK(readLog(fileA) == stopped);
    CHECK(!serialctl::qt::ContinuousLog::reserved(fileB));
    const auto stale=first->cardStamp();
    CHECK(act(first,"disconnect").isEmpty() && !first->connected() && sessions.current()==second);
    CHECK(waitFor([&]{return first->canReconnect();}));
    CHECK(act(first,"reconnect").isEmpty());
    CHECK(waitFor([&]{return first->connected() && server.hasPendingConnections();}));
    CHECK(!sessions.cardAction(first,stale,"close",{},true).isEmpty());
    CHECK(sessions.current()==second && second->connected() && first->connected());
    CHECK(act(first,"close").isEmpty() && sessions.current()==second && sessions.selected()==0);
    CHECK(!sessions.cardAction(first,stale,"disconnect",{},true).isEmpty());
    CHECK(sessions.cardInfo(second)["alias"].toString()=="调试机");
    CHECK(act(second,"rename",{}).isEmpty() && sessions.cardInfo(second)["alias"].toString().isEmpty());
    again->write("still-current\r\n");
    CHECK(waitFor([&]{return contains(second,L"still-current");}));
    qInfo()<<"PASS card alias, duplicate, background reconnect, stale action, close and foreground traffic";
    sessions.closeAll();
    CHECK(!sessions.busy() && sessions.rowCount() == 1);
    sessions.closeAll();
    CHECK(sessions.selected() == -1 && sessions.rowCount() == 0);
    return 0;
}

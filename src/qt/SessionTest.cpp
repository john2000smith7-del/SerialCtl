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

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTcpServer server;
    serialctl::qt::TerminalSession session;
    if (!session.available() || !server.listen(QHostAddress::LocalHost)) {
        qCritical() << "Missing Telnet helper or local listener";
        return 1;
    }
    session.connectTelnet("127.0.0.1", server.serverPort());
    if (!waitUntil([&] { return server.hasPendingConnections() && session.connected(); })) {
        qCritical() << "Connection failed" << session.status();
        return 2;
    }
    auto* peer = server.nextPendingConnection();
    peer->write("SerialCtl ");
    peer->write(QStringLiteral("回环").toUtf8());
    if (!waitUntil([&] { return session.model().LineText(0) == L"SerialCtl 回环"; })) {
        qCritical() << "UTF-8 receive failed" << session.status();
        return 3;
    }
    QTemporaryDir logs;
    const QString path = logs.filePath("回环.log");
    if (!logs.isValid() || !session.exportLog(path, false)) return 17;
    QFile log(path);
    if (!log.open(QIODevice::ReadOnly) || log.readAll() != QStringLiteral("SerialCtl 回环").toUtf8()) return 18;
    log.close();
    if (session.exportLog(logs.path(), true) || !session.exportLog(path, true)) return 19;
    if (!log.open(QIODevice::ReadOnly) ||
        !log.readAll().endsWith(QStringLiteral(" SerialCtl 回环").toUtf8())) return 20;
    log.close();
    session.resize(104, 30);
    session.send("keyboard");
    QByteArray received;
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("keyboard");
        })) {
        qCritical() << "Send failed" << session.status();
        return 4;
    }
    // Only complete selected commands should cross the Telnet connection.
    const QString plan = QStringLiteral("# 备注\nfirst # ignored\n\nsecond\n[[/macro]]");
    session.runSelection(plan, 0, plan.size(), 100);
    if (!waitUntil([&] {
            received += peer->readAll();
            return !session.running() && received.contains("second");
        }) || !received.contains("first") || received.contains("ignored") || received.contains("macro")) {
        qCritical() << "Selection or comment handling failed" << session.status();
        return 6;
    }
    session.runSelection(plan, 0, plan.size(), 100);
    if (!waitUntil([&] { return !session.running(); }) ||
        !session.status().contains(QStringLiteral("重复"))) {
        qCritical() << "Repeated submission was not filtered" << session.status();
        return 7;
    }
    session.runSelection(QStringLiteral("before\nafter"), 0, 12, 500);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("before");
        })) return 8;
    session.stopSelection();
    if (!waitUntil([&] { return !session.running(); })) return 9;
    QElapsedTimer quiet;
    quiet.start();
    waitUntil([&] { return quiet.elapsed() > 650; });
    received += peer->readAll();
    if (received.contains("after") || received.count("first") != 1) {
        qCritical() << "Cancelled or duplicate step reached peer";
        return 10;
    }
    QString oversized = QStringLiteral("excess\n").repeated(1001);
    session.runSelection(oversized, 0, oversized.size(), 100);
    if (!waitUntil([&] { return !session.running(); }) || !session.status().contains("1000")) return 11;
    const QString single = QStringLiteral("skip\ncurrent\nunused");
    session.runSelection(single, 7, 7, 500);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("current") && !session.running();
        }) || received.contains("excess") || received.contains("skip") || received.contains("unused")) return 12;
    const auto loop = QStringLiteral("tickA\ntickB");
    session.runSelection(loop, 0, loop.size(), 150, true);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.count("tickA") >= 2;
        }) || received.count("tickB") != 1 || !session.running()) return 13;
    session.stopSelection();
    if (!waitUntil([&] { return !session.running(); }) ||
        !session.status().contains(QStringLiteral("累计提交 3 条"))) return 14;
    quiet.restart();
    waitUntil([&] { return quiet.elapsed() > 350; });
    received += peer->readAll();
    if (received.count("tickA") != 2 || received.count("tickB") != 1) return 15;
    session.runSelection(QStringLiteral("pulse"), 0, 0, 100, true);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.count("pulse") >= 2;
        })) return 16;
    peer->disconnectFromHost();
    if (!waitUntil([&] { return !session.connected() && !session.running(); })) {
        qCritical() << "Remote disconnect not detected";
        return 5;
    }
    session.clearScreen();
    if (!session.model().LineText(session.model().CursorDisplayLine()).empty()) return 21;
    return 0;
}

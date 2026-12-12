#include "TerminalSession.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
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
    peer->disconnectFromHost();
    if (!waitUntil([&] { return !session.connected(); })) {
        qCritical() << "Remote disconnect not detected";
        return 5;
    }
    return 0;
}

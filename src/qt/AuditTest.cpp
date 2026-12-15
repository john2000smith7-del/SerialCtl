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

#include "AuditStore.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QDirIterator>
#include <QSet>

static QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir tmp;
    QTcpServer server;
    if (!tmp.isValid() || !server.listen(QHostAddress::LocalHost)) return 1;
    const auto output = tmp.filePath("copy.jsonl");
    const auto root = tmp.filePath("qt-operations");
    {
        serialctl::qt::AuditStore audit(tmp.path());
        serialctl::qt::TerminalSession a,b;
        a.connectTelnet("127.0.0.1",server.serverPort());
        b.connectTelnet("127.0.0.1",server.serverPort());
        if (!waitUntil([&]{ return a.connected() && b.connected(); })) {
            qCritical() << a.status() << b.status();
            return 2;
        }
        auto* first = server.nextPendingConnection();
        auto* second = server.nextPendingConnection();
        if (!first || !second) return 3;
        a.sendText("private-marker");
        b.sendText("private-marker");
        if (!waitUntil([&]{ return first->bytesAvailable()>=14 && second->bytesAvailable()>=14; })) return 4;
        if (!audit.save(output) || audit.save(root + "/unsafe.jsonl")) return 5;
        const auto before = read(output);
        if (before.contains("private-marker") || before.count("session.connect") != 2) return 6;
        QSet<QString> targets;
        for (const auto& line : before.trimmed().split('\n'))
            targets.insert(QJsonDocument::fromJson(line).object()["target"].toString());
        if (targets.size()!=2) return 7;
        audit.clear();
        if (!waitUntil([&]{ return !audit.busy(); }) || audit.save(output) || read(output)!=before) return 8;
        a.disconnectSession();
        b.disconnectSession();
        if (!waitUntil([&]{ return audit.save(output) && read(output).count("session.disconnect")==2; })) return 9;
        if (read(output).contains("session.connect")) return 10;
    }
    const auto saved = read(output);
    {
        serialctl::qt::AuditStore audit(tmp.path());
        if (audit.autoDelete() || !audit.save(output)) return 11;
        QDirIterator files(root,{"*.jsonl"},QDir::Files,QDirIterator::Subdirectories);
        QFile broken(files.next());
        if (!broken.open(QIODevice::Append) || broken.write("{")!=1) return 12;
        broken.close();
        if (audit.save(output) || read(output)!=saved) return 13;
        audit.setAutoDelete(true);
    }
    serialctl::qt::AuditStore reopened(tmp.path());
    if (!reopened.autoDelete() || reopened.save(output) || read(output)!=saved) return 14;
    qInfo() << "Two simultaneous sessions, live clear, disconnect, export integrity and exit cleanup passed";
}

#include "StartupUpdate.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

using serialctl::qt::StartupUpdate;

#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    // 1. Default periodic check interval must be exactly 12 hours.
    CHECK(StartupUpdate::kPeriodicCheckIntervalMs == 12 * 60 * 60 * 1000);

    QTcpServer server;
    int requestCount = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &requestCount] {
                const QByteArray req = socket->readAll();
                if (!req.contains("\r\n\r\n")) return;
                ++requestCount;
                const QByteArray body = QByteArrayLiteral("{\"schema\":2,\"payload\":\"{}\",\"signature\":\"") +
                    QByteArray(512, '0') + QByteArrayLiteral("\"}");
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body;
                socket->write(resp);
                socket->flush();
                socket->disconnectFromHost();
                socket->deleteLater();
            });
        }
    });
    CHECK(server.listen(QHostAddress::LocalHost, 0));

    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QString exePath = temp.filePath(QStringLiteral("serialctl.exe"));
    {
        QFile exe(exePath);
        CHECK(exe.open(QIODevice::WriteOnly));
        exe.write("stub");
    }
    const QString iniPath = temp.filePath(QStringLiteral("update.ini"));
    auto writeIni = [&](const QByteArray& content) {
        QFile ini(iniPath);
        if (!ini.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        return ini.write(content) == content.size();
    };
    CHECK(writeIni("[update]\r\nurl=http://127.0.0.1:" + QByteArray::number(server.serverPort()) + "/update.json\r\n"));

    int noticeCount = 0;
    {
        StartupUpdate updater;
        CHECK(updater.periodicIntervalMs() == StartupUpdate::kPeriodicCheckIntervalMs);
        updater.setPeriodicIntervalMsForTest(250, true);
        CHECK(updater.periodicIntervalMs() == 250);
        QObject::connect(&updater, &StartupUpdate::notice, &app, [&](const QString& msg) {
            if (!msg.isEmpty()) ++noticeCount;
        });

        updater.start(exePath.toStdWString(), "V3.0.0");

        // 2. Verify startup check runs immediately AND periodic check fires again automatically.
        QElapsedTimer timer;
        timer.start();
        while ((requestCount < 2 || noticeCount < 2) && timer.elapsed() < 10000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(10);
        }
        CHECK(requestCount >= 2);
        CHECK(noticeCount >= 2);
        CHECK(!updater.ready());
        CHECK(!QDir(temp.filePath(QStringLiteral(".serialctl-update"))).exists());

        // 3. Clearing update URL triggers UpdateStatus::Disabled and stops further periodic polling.
        CHECK(writeIni("[update]\r\nurl=\r\n"));
        QElapsedTimer settle;
        settle.start();
        while (settle.elapsed() < 600) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(10);
        }
        const int settledRequests = requestCount;
        QElapsedTimer quiet;
        quiet.start();
        while (quiet.elapsed() < 750) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(10);
        }
        CHECK(requestCount == settledRequests);
    }

    qInfo() << "PASS StartupUpdate periodic check (default 12h interval, repeat polling, disable stop, clean shutdown)";
    return 0;
}

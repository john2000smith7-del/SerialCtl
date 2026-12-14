#include "SerialSharing.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QDebug>

template<class Condition> static bool waitFor(Condition ready) {
    QElapsedTimer clock;
    clock.start();
    while (!ready()) {
        if (clock.elapsed()>10000) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}

#define CHECK(expr) do { if (!(expr)) { qCritical()<<__LINE__<<#expr<<sharing.status(); return 1; } } while(false)
int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    app.setApplicationName("qt-diagnostics-"+QUuid::createUuid().toString(QUuid::WithoutBraces));
    serialctl::qt::SerialSharing sharing;
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const auto config=QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    CHECK(!config.isEmpty() && !QFileInfo::exists(config) && QDir().mkpath(config));
    struct Cleanup {
        QString path;
        ~Cleanup() { QFile::remove(path+"/settings.ini"); QDir().rmdir(path); }
    } cleanup{config};
    QFile ini(config+"/settings.ini");
    CHECK(ini.open(QIODevice::WriteOnly|QIODevice::NewOnly));
    const auto token=QUuid::createUuid().toByteArray();
    const QByteArray settings="[SerialShare]\r\nBindIp=127.0.0.1\r\nAccessToken="+token+"\r\n";
    CHECK(ini.write(settings)==settings.size());
    ini.close();
    sharing.start(true);
    CHECK(waitFor([&]{ return !sharing.pending(); }) && sharing.active());
    QTcpSocket peer;
    peer.connectToHost(QHostAddress::LocalHost,sharing.port());
    CHECK(peer.waitForConnected(3000));
    peer.disconnectFromHost();
    QFile file(temp.filePath("network.json"));
    auto snapshot=[&] {
        sharing.saveDiagnostics(file.fileName());
        if (!waitFor([&]{return !sharing.exporting();}) || !file.open(QIODevice::ReadOnly)) return QJsonObject{};
        auto bytes=file.readAll();
        file.close();
        return bytes.contains(token) ? QJsonObject{} : QJsonDocument::fromJson(bytes).object();
    };
    auto data=snapshot();
    CHECK(data["protocol"]=="serialctl.v1" && data["port"].toInt()==sharing.port());
    CHECK(data["readOnly"].toBool() && data["authRequired"].toBool());
    CHECK(data.contains("instance") && data.contains("activeClients"));
    CHECK(waitFor([&]{return !snapshot()["records"].toArray().isEmpty();}));
    sharing.saveDiagnostics(temp.filePath("missing/test.json"));
    CHECK(waitFor([&]{return !sharing.exporting();}) && sharing.active());
    CHECK(file.exists() && file.size()>0);
    const auto canceled=temp.filePath("canceled.json");
    sharing.saveDiagnostics(canceled);
    sharing.stop();
    CHECK(waitFor([&]{return !sharing.pending();}));
    CHECK(!sharing.exporting() && !QFileInfo::exists(canceled));
    qInfo()<<"PASS network diagnostic snapshot, failure and stop";
}

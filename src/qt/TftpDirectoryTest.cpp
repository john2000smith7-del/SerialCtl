#include <QCoreApplication>
#include "TftpController.h"
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QDebug>

using serialctl::qt::TftpController;

static bool ready(TftpController& panel) {
    QElapsedTimer timer;
    timer.start();
    while (panel.directory()["loading"].toBool()) {
        if (timer.elapsed()>15000) return false;
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    return true;
}

#define CHECK(expr) do { if (!(expr)) { qCritical()<<__LINE__<<#expr<<panel.directory()["error"]; return 1; } } while(false)
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if (app.arguments().size()==2) app.setProperty("serialctlEmbeddedTerminal",app.arguments().at(1));
    TftpController panel;
    QTemporaryDir dir;
    CHECK(dir.isValid() && panel.interfaces().contains("127.0.0.1"));
    CHECK(QDir(dir.path()).mkdir("sub"));
    QFile file(dir.filePath("release.bin"));
    CHECK(file.open(QIODevice::WriteOnly) && file.write("bytes")==5);
    file.close();
    panel.inspect("relative");
    CHECK(!panel.directory()["error"].toString().isEmpty());
    panel.inspect(dir.filePath("missing"));
    panel.inspect(dir.path());
    CHECK(ready(panel) && panel.directory()["count"].toInt()==1);
    const auto row=panel.directory()["files"].toList().value(0).toMap();
    const auto modified = row["modified"].toString();
    CHECK(row["name"]=="release.bin" && row["size"].toInt()==5 &&
          QRegularExpression(QStringLiteral("^\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}$")).match(modified).hasMatch());
    panel.inspect(dir.filePath("sub"));
    CHECK(ready(panel) && panel.directory()["count"]==0);
    panel.inspect(dir.filePath("missing"));
    CHECK(ready(panel) && !panel.directory()["error"].toString().isEmpty());
    panel.inspect({});
    CHECK(panel.directory().isEmpty() && !panel.listening() && !panel.busy() && panel.error().isEmpty());
    panel.start("relative", "127.0.0.1", 69);
    CHECK(!panel.error().isEmpty() && !panel.listening());
    qInfo()<<"PASS TFTP browse, stale response, regular files, size, empty, error separation and missing directory";
}

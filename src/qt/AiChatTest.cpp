#include "AiController.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

template<class Condition> static bool waitFor(Condition done, int timeout=12000) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed()>timeout) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}
#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr << ai.status(); return 1; } } while(false)

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir dir;
    QSettings settings(dir.filePath("chat.ini"),QSettings::IniFormat);
    serialctl::qt::PetController pet;
    serialctl::qt::AiController ai(settings,pet);
    const int port=qEnvironmentVariableIntValue("SERIALCTL_QT_MOCK_PORT");
    CHECK(dir.isValid() && port>0 && port<=65535);
    ai.open({{"url",QString("http://127.0.0.1:%1/v1").arg(port)},{"mode",0}},"loopback-only");
    CHECK(waitFor([&]{ return ai.connected() && ai.current()==0 && !ai.busy(); }));
    CHECK(ai.models().value(0)=="fixture");
    CHECK(ai.send("first","fixture","low"));
    CHECK(!ai.send("duplicate","fixture","low"));
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(ai.rowCount()==2);
    auto reply = [&]{ return ai.index(1).data(Qt::UserRole+1).toString(); };
    CHECK(reply()==QStringLiteral("回复成功 ✓"));
    ai.newChat();
    CHECK(waitFor([&]{ return ai.current()==1 && !ai.busy(); }));
    CHECK(ai.rowCount()==0);
    CHECK(ai.send("cancel","fixture","medium"));
    CHECK(waitFor([&]{ return reply()=="partial"; }));
    ai.stop();
    CHECK(waitFor([&]{ return !ai.busy(); }));
    CHECK(ai.status()==QStringLiteral("已停止"));
    ai.select(0);
    CHECK(reply()==QStringLiteral("回复成功 ✓"));
    ai.close();
    CHECK(waitFor([&]{ return !ai.active(); }));
    QFile file(settings.fileName());
    CHECK(file.open(QIODevice::ReadOnly) && !file.readAll().contains("loopback-only"));
    qInfo()<<"PASS Qt AI gateway, Unicode stream, conversation isolation, stop, secret excluded";
}

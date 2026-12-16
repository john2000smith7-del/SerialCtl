#include "PackageCheck.h"
#include "GitChanges.h"
#include "WorkspacePractices.h"
#include "McpController.h"
#include "AuditStore.h"
#include "AiController.h"
#include "PetController.h"
#include "PowerController.h"
#include "BoardController.h"
#include "TftpController.h"
#include "SessionList.h"
#include "SftpDialogs.h"
#include "TerminalView.h"

#include <QFontDatabase>
#include <QApplication>
#include <QMessageBox>
#include <QStandardPaths>
#include <QSettings>
#include "Notebook.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickImageProvider>
#include <QPainter>

class PetFrames : public QQuickImageProvider {
    const serialctl::qt::PetController& pets_;
public:
    explicit PetFrames(const serialctl::qt::PetController& pets) : QQuickImageProvider(Image), pets_(pets) {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        auto frame = pets_.packImage(id.toInt());
        if (size) *size = frame.size();
        return frame;
    }
};

class UtilityIcons : public QQuickImageProvider {
public:
    UtilityIcons() : QQuickImageProvider(Image), atlas_(":/art/utilities.png") {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        const int index = id.section('/', 0, 0).toInt();
        QImage glyph = atlas_.copy(index * 96, 0, 96, 96).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter(&glyph);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(glyph.rect(), QColor("#" + id.section('/', 1)));
        painter.end();
        if (size) *size = glyph.size();
        return glyph;
    }
private:
    QImage atlas_;
};

int main(int argc, char** argv) {
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QQuickWindow::setSceneGraphBackend(QStringLiteral("software"));
    QApplication app(argc, argv);
    qmlRegisterUncreatableType<serialctl::qt::TerminalSession>("SerialCtl", 1, 0, "TerminalSession", "Owned by main");
    qmlRegisterType<serialctl::qt::TerminalView>("SerialCtl", 1, 0, "TerminalView");

    qmlRegisterUncreatableType<serialctl::qt::TerminalShortcuts>("SerialCtl", 1, 0, "TerminalShortcuts", "Owned by main");
    if (app.arguments().value(1) == "--verify-qt-resources")
        return serialctl::qt::checkPackage(app.arguments().value(2));

    const auto families = QFontDatabase().families();
    QString family = app.font().family();
    for (const auto& candidate : {"Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", "SimSun"}) {
        if (families.contains(QString::fromLatin1(candidate), Qt::CaseInsensitive)) {
            family = QString::fromLatin1(candidate);
            break;
        }
    }

    QCoreApplication::setApplicationName("SerialCtl");
    serialctl::qt::AuditStore audit(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    serialctl::qt::SessionList sessions;
    serialctl::qt::McpController mcp(sessions);
    QObject::connect(&sessions, &serialctl::qt::SessionList::challenge, &app,
        [](serialctl::qt::TerminalSession* session, const QString& previous, const QString& next) {
            auto* prompt = new QMessageBox(QMessageBox::Warning, QStringLiteral("核对 SSH 主机身份"),
                QStringLiteral("服务器 %1 的身份需要重新核验。请通过独立渠道核对新指纹后再继续。"
                               "\n\n原指纹\n%2\n\n新指纹\n%3\n\n是否信任新指纹？")
                    .arg(session->address(), previous, next), QMessageBox::Yes | QMessageBox::No);
            prompt->setTextFormat(Qt::PlainText);
            prompt->setDefaultButton(QMessageBox::No);
            prompt->setAttribute(Qt::WA_DeleteOnClose);
            QObject::connect(prompt, &QMessageBox::finished, session, [session](int result) {
                session->answerIdentity(result == QMessageBox::Yes);
            });
            QObject::connect(session, &QObject::destroyed, prompt, &QMessageBox::close);
            prompt->open();
        });
    serialctl::qt::Notebook notebook(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    SftpDialogs dialogs;
    QSettings settings(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/qt-ui.ini",
                       QSettings::IniFormat);
    serialctl::qt::TerminalShortcuts keys(settings);
    serialctl::qt::TftpController tftp;
    serialctl::qt::PowerController power;
    using serialctl::qt::SerialSharing;
    using serialctl::qt::PowerController;
    QObject::connect(&sessions.sharing, &SerialSharing::powerMessage, &power, &PowerController::gateway);
    QObject::connect(&sessions.sharing, &SerialSharing::stopped, &power, &PowerController::unshare);
    QObject::connect(&power, &PowerController::gatewayReply, &sessions.sharing, &SerialSharing::powerReply);
    serialctl::qt::PetController petController;
    serialctl::qt::BoardController board(power,sessions,tftp);
    serialctl::qt::AiController ai(settings,petController);
    ai.buildServer=[&board](QJsonObject msg){ board.server(msg); };
    serialctl::qt::GitChanges gitChanges;
    serialctl::qt::WorkspacePractices practices;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("gitChanges", &gitChanges);
    engine.rootContext()->setContextProperty("workspacePractices", &practices);
    engine.addImageProvider("petpack",new PetFrames(petController));
    engine.rootContext()->setContextProperty("operationAudit", &audit);
    engine.rootContext()->setContextProperty("mcpService", &mcp);
    engine.rootContext()->setContextProperty("assistantChat", &ai);
    engine.rootContext()->setContextProperty("boardTest", &board);
    engine.rootContext()->setContextProperty("companion", &petController);
    engine.rootContext()->setContextProperty("tftp", &tftp);
    engine.rootContext()->setContextProperty("powerController", &power);
    engine.rootContext()->setContextProperty(QStringLiteral("sftpDialogs"), &dialogs);
    engine.rootContext()->setContextProperty(QStringLiteral("notebook"), &notebook);
    engine.addImageProvider("utility", new UtilityIcons);
    engine.rootContext()->setContextProperty(QStringLiteral("sessions"), &sessions);
    engine.rootContext()->setContextProperty("serialSharing", &sessions.sharing);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFontFamily"), family);
    engine.rootContext()->setContextProperty("terminalKeys", &keys);
    QVariantMap initial;
    for (auto key : {"timestamps", "rightPaste", "collapsed", "leftCollapsed"})
        initial.insert(key, settings.value(key, key == QStringLiteral("timestamps") || key == QStringLiteral("rightPaste")).toBool());
    initial.insert("themeMode", qBound(0, settings.value("themeMode", 0).toInt(), 2));
    initial.insert("preferredLeft", qBound(178, settings.value("preferredLeft", 178).toInt(), 360));
    initial.insert("preferredWidth", qBound(260, settings.value("preferredWidth", 348).toInt(), 650));
    for (auto key : {"petEnabled","petFollow","petOpening","petTopmost"})
        initial.insert(key, settings.value(key,true).toBool());
    for (auto key : {"petDesktop","petRoam"}) initial.insert(key,settings.value(key,false).toBool());
    initial.insert("petCharacter",qBound(0,settings.value("petCharacter",4).toInt(),4));
    initial.insert("petSize",qBound(0,settings.value("petSize",2).toInt(),2));
    for (auto key : {"petX","petY"}) initial.insert(key,settings.value(key,-2147483647).toInt());
    engine.setInitialProperties(initial);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* root = engine.rootObjects().first();
    QObject::connect(&app, &QCoreApplication::aboutToQuit, root, [&settings,root,initial] {
        for (auto it = initial.cbegin(); it != initial.cend(); ++it)
            settings.setValue(it.key(), root->property(it.key().toLatin1().constData()));
        settings.sync();
    });
    return app.exec();
}

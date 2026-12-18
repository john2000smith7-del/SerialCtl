#include "PackageCheck.h"
#include "AppData.h"
#include "LegacyUiPreferences.h"
#include "GitChanges.h"
#include "McpController.h"
#include "AuditStore.h"
#include "AiCards.h"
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
#include <QFileInfo>
#include <QDir>
#ifdef Q_OS_WIN
#include "../app/resource.h"
#ifdef SERIALCTL_QT_EMBEDDED_POWER_HOST
#include <winsock2.h>
#endif
#include <windows.h>
#endif
#ifdef SERIALCTL_QT_EMBEDDED_AI_HOST
#include "AiHostEntry.h"
#include <string_view>
#endif
#ifdef SERIALCTL_QT_EMBEDDED_POWER_HOST
#include "PowerHostEntry.h"
#include "NetworkConnect.h"
#endif
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
#include "TerminalHostEntry.h"
#include "XferEngine.h"
#include "UpdateInstaller.h"
#include "StartupUpdate.h"
#include "Win32Helpers.h"
#endif
#ifdef SERIALCTL_QT_OFFLINE_VOICE
#include "VoiceController.h"
#include <shellapi.h>
#endif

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
    UtilityIcons() : QQuickImageProvider(Image), atlas_(":/art/utilities.png"), supplement_(":/art/utility-supplement.png") {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        const int index = id.section('/', 0, 0).toInt();
        const auto color=QColor("#"+id.section('/',1));
        const int extra=index==27 ? 0 : index==29 ? 1 : index==33 ? 2 : index==35 ? 3 : -1;
        const bool inAtlas=(index>=0 && index<atlas_.width()/96) || extra>=0;
        QImage glyph = inAtlas ? (extra>=0 ? supplement_.copy(extra*96,0,96,96) : atlas_.copy(index*96,0,96,96))
                                    .convertToFormat(QImage::Format_ARGB32_Premultiplied) :
                                QImage(96,96,QImage::Format_ARGB32_Premultiplied);
        if (!inAtlas) glyph.fill(Qt::transparent);
        QPainter painter(&glyph);
        if (inAtlas) {
            painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
            painter.fillRect(glyph.rect(),color);
        } else {
            // These glyphs are drawn by Win32's UiDrawGlyph/UiDrawChristmasStar fallback, not stored in the atlas.
            painter.setRenderHint(QPainter::Antialiasing);
            painter.scale(4,4);
            painter.setPen(QPen(color,1.6,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            if (index==28) {
                painter.setPen(QPen(color,2.4,Qt::SolidLine,Qt::RoundCap));
                painter.drawLine(6,6,18,18);
                painter.drawLine(6,18,18,6);
            } else if (index==30) {
                painter.drawLine(12,19,12,5);
                painter.drawPolyline(QPolygonF() << QPointF(6,11) << QPointF(12,5) << QPointF(18,11));
            } else if (index==31) {
                painter.drawEllipse(QRectF(9,3,6,10));
                painter.drawArc(QRectF(6,6,12,12),0,-180*16);
                painter.drawLine(12,18,12,21);
                painter.drawLine(9,21,15,21);
            } else if (index==32) {
                painter.setPen(QPen(color,3.1,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
                painter.drawArc(QRectF(4.5,4.5,15,15),-24*16,-298*16);
                painter.drawPolyline(QPolygonF() << QPointF(19.5,4.2) << QPointF(19.5,9.2) << QPointF(14.5,9.2));
            } else if (index==34) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(color);
                painter.drawPolygon(QPolygonF() << QPointF(12,0) << QPointF(14.64,9.36) << QPointF(24,12)
                    << QPointF(14.64,14.64) << QPointF(12,24) << QPointF(9.36,14.64) << QPointF(0,12) << QPointF(9.36,9.36));
            }
        }
        painter.end();
        if (size) *size = glyph.size();
        return glyph;
    }
private:
    QImage atlas_, supplement_;
};

class ToolbarImages : public QQuickImageProvider {
public:
    ToolbarImages() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        const auto& atlas=id.endsWith("/white") ? white_ : black_;
        const auto index=id.section('/',0,0).toInt();
        const auto tile=atlas.width()/10;
        if (index<0 || index>=10 || !tile) return {};
        const auto image=atlas.copy(index*tile,0,tile,atlas.height());
        if (size) *size=image.size();
        return image;
    }
private:
    const QImage black_{":/art/toolbar.png"}, white_{":/art/toolbar-dark.png"};
};

int main(int argc, char** argv) {
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    std::wstring updateParameters;
#endif
#ifdef SERIALCTL_QT_EMBEDDED_AI_HOST
    if (argc>=2 && std::string_view(argv[1])==serialctl::qt::AiWorkerArgument) {
        if (GetFileType(GetStdHandle(STD_INPUT_HANDLE))!=FILE_TYPE_PIPE ||
            GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))!=FILE_TYPE_PIPE) return 2;
        return serialctl::qt::RunAiWorker(argc-2,argv+2);
    }
#endif
#ifdef SERIALCTL_QT_OFFLINE_VOICE
    {
        int count=0;
        auto* args=CommandLineToArgvW(GetCommandLineW(),&count);
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
        if (args && count>=2) {
            const std::wstring_view mode(args[1]);
            const bool terminal=mode==serialctl::qt::TerminalWorkerArgument;
            if (terminal || mode==serialctl::qt::CmdBridgeArgument || mode==serialctl::xfer::XferEngineArgument) {
                const bool pipes=GetFileType(GetStdHandle(STD_INPUT_HANDLE))==FILE_TYPE_PIPE &&
                                 GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))==FILE_TYPE_PIPE;
                const int result=pipes && (terminal || count==2)
                    ? serialctl::qt::RunTerminalWorker(count-terminal,args+terminal) : 2;
                LocalFree(args);
                return result;
            }
        }
#endif
#ifdef SERIALCTL_QT_EMBEDDED_POWER_HOST
        if (args && count>=2 && std::wstring_view(args[1])==serialctl::qt::PowerWorkerArgument) {
            const bool pipes=GetFileType(GetStdHandle(STD_INPUT_HANDLE))==FILE_TYPE_PIPE &&
                             GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))==FILE_TYPE_PIPE;
            LocalFree(args);
            return count==2 && pipes ? serialctl::qt::RunPowerWorker() : 2;
        }
        if (args && count>=2 && std::wstring_view(args[1])==serialctl::NetworkResolverArgument) {
            const int result=count==3 && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))==FILE_TYPE_PIPE
                ? serialctl::qt::ResolveWorkerHost(args[2]) : 2;
            LocalFree(args);
            return result;
        }
#endif
        if (args && count>=2 && std::wstring_view(args[1])==serialctl::ai::VoiceWorkerArgument) {
            const int result=count==4 ? serialctl::ai::RunVoiceWorker(args[2],args[3]) : 1;
            LocalFree(args);
            return result;
        }
        if (args) {
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
            if (count>=2 && std::wstring_view(args[1]).rfind(L"--serialctl-update-",0)==0) {
                const std::wstring_view mode(args[1]);
                if (mode==L"--serialctl-update-worker" || mode==L"--serialctl-update-health" ||
                    mode==L"--serialctl-update-recovered") {
                    updateParameters=mode;
                    for (int i=2;i<count;++i) {
                        updateParameters+=L' ';
                        updateParameters+=serialctl::QuoteCommandLineArgument(args[i]);
                    }
                }
            }
#endif
            LocalFree(args);
        }
    }
#endif
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    int updateExit=0;
    if (serialctl::update::HandleUpdateCommandLine(updateParameters,updateExit)) return updateExit;
    serialctl::update::StartupGuard startup;
    std::wstring startupError;
    const auto startupAction=startup.Begin(updateParameters,startupError);
    if (startupAction==serialctl::update::StartupAction::Exit) return 0;
    if (startupAction==serialctl::update::StartupAction::Failed) {
        if (updateParameters.rfind(L"--serialctl-update-health",0)!=0)
            MessageBoxW(nullptr,startupError.c_str(),L"SerialCtl",MB_OK | MB_ICONERROR);
        return 1;
    }
#endif
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QQuickWindow::setSceneGraphBackend(QStringLiteral("software"));
    QApplication app(argc, argv);
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    app.setProperty("serialctlEmbeddedTerminal",app.applicationFilePath());
#endif
    qmlRegisterUncreatableType<serialctl::qt::TerminalSession>("SerialCtl", 1, 0, "TerminalSession", "Owned by main");
    qmlRegisterType<serialctl::qt::TerminalView>("SerialCtl", 1, 0, "TerminalView");

    qmlRegisterUncreatableType<serialctl::qt::TerminalShortcuts>("SerialCtl", 1, 0, "TerminalShortcuts", "Owned by main");
    if (app.arguments().value(1) == "--verify-qt-resources")
        return serialctl::qt::checkPackage(app.arguments().value(2));

    const auto families = QFontDatabase().families();
    QString family = app.font().family();
#ifdef Q_OS_WIN
    const auto candidates = {"Microsoft YaHei UI", "Microsoft YaHei", "SimSun", "Segoe UI"};
#else
    const auto candidates = {"Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", "SimSun"};
#endif
    for (const auto& candidate : candidates) {
        if (families.contains(QString::fromLatin1(candidate), Qt::CaseInsensitive)) {
            family = QString::fromLatin1(candidate);
            break;
        }
    }

    QFont uiFont(family);
    uiFont.setPixelSize(15);
    uiFont.setStyleStrategy(QFont::PreferAntialias);
    QApplication::setFont(uiFont);
    QCoreApplication::setApplicationName("SerialCtl");
    const auto args=app.arguments();
    const bool smoke=args.contains("--verify-qt-startup");
    const int dataOption=args.indexOf("--data-dir");
    if (smoke && dataOption<0) return 2;
    const auto dataOverride=dataOption>=0 ? args.value(dataOption+1) : qEnvironmentVariable("SERIALCTL_QT_DATA_DIR");
    if (dataOption>=0 || !dataOverride.isEmpty()) {
        const QFileInfo root(dataOverride);
        if (!root.isAbsolute() || QDir(root.filePath()).isRoot() || !QDir().mkpath(root.filePath())) return 2;
        app.setProperty("serialctlAppData",root.absoluteFilePath());
    }
    const auto data=serialctl::qt::appDataDirectory();
    serialctl::qt::AuditStore audit(data);
    QSettings settings(data + "/qt-ui.ini",
                       QSettings::IniFormat);
    serialctl::qt::SessionList sessions(&settings);
    serialctl::qt::McpController mcp(sessions,&settings);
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
    serialctl::qt::Notebook notebook(data);
    SftpDialogs dialogs;
    serialctl::qt::TerminalShortcuts keys(settings);
    serialctl::qt::TftpController tftp;
    serialctl::qt::PowerController power(&settings);
    using serialctl::qt::SerialSharing;
    using serialctl::qt::PowerController;
    QObject::connect(&sessions.sharing, &SerialSharing::powerMessage, &power, &PowerController::gateway);
    QObject::connect(&sessions.sharing, &SerialSharing::stopped, &power, &PowerController::unshare);
    QObject::connect(&power, &PowerController::gatewayReply, &sessions.sharing, &SerialSharing::powerReply);
    serialctl::qt::PetController petController;
    serialctl::qt::BoardController board(power,sessions,tftp);
    serialctl::qt::AiCards ai(settings,petController);
    ai.bindBoard=[&board](QJsonObject msg){ board.server(msg); };
    ai.boardLocked=[&board]{ return board.fullRun() || board.pending() || board.state().value("running").toBool(); };
    serialctl::qt::GitChanges gitChanges;
#ifdef SERIALCTL_QT_OFFLINE_VOICE
    serialctl::qt::VoiceController voice;
#endif
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    serialctl::qt::StartupUpdate updates;
    updates.idle=[&] {
        return !QApplication::activeModalWidget() && !QWidget::mouseGrabber() && !GetCapture() &&
            sessions.updateIdle() && !ai.count() && !gitChanges.busy() && power.updateIdle() &&
            !board.fullRun() && !board.pending() && !board.state()["running"].toBool() &&
            !mcp.active() && tftp.updateIdle() && !notebook.dirty() && !voice.busy();
    };
#endif
    QQmlApplicationEngine engine;
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    engine.rootContext()->setContextProperty("startupUpdate",&updates);
#else
    engine.rootContext()->setContextProperty("startupUpdate",QVariant::fromValue(static_cast<QObject*>(nullptr)));
#endif
#ifdef SERIALCTL_QT_OFFLINE_VOICE
    engine.rootContext()->setContextProperty("offlineVoice", &voice);
#else
    engine.rootContext()->setContextProperty("offlineVoice", QVariant::fromValue(static_cast<QObject*>(nullptr)));
#endif
    engine.rootContext()->setContextProperty("gitChanges", &gitChanges);
    engine.rootContext()->setContextProperty("appVersion", QStringLiteral(SERIALCTL_APP_VERSION));
    engine.addImageProvider("petpack",new PetFrames(petController));
    engine.rootContext()->setContextProperty("operationAudit", &audit);
    engine.rootContext()->setContextProperty("mcpService", &mcp);
    engine.rootContext()->setContextProperty("aiCards", &ai);
    engine.rootContext()->setContextProperty("boardTest", &board);
    engine.rootContext()->setContextProperty("companion", &petController);
    engine.rootContext()->setContextProperty("tftp", &tftp);
    engine.rootContext()->setContextProperty("powerController", &power);
    engine.rootContext()->setContextProperty(QStringLiteral("sftpDialogs"), &dialogs);
    engine.rootContext()->setContextProperty(QStringLiteral("notebook"), &notebook);
    engine.addImageProvider("utility", new UtilityIcons);
    engine.addImageProvider("toolbar", new ToolbarImages);
    engine.rootContext()->setContextProperty(QStringLiteral("sessions"), &sessions);
    engine.rootContext()->setContextProperty("serialSharing", &sessions.sharing);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFontFamily"), family);
    engine.rootContext()->setContextProperty("terminalKeys", &keys);
    QVariantMap initial;
    const auto legacy=serialctl::qt::legacyUiPreferences(data);
    const auto preference=[&](const QString& key,const QVariant& fallback) {
        return settings.value(key,legacy.value(key,fallback));
    };
    for (auto key : {"timestamps", "rightPaste", "collapsed", "leftCollapsed", "aiCollapsed", "powerCollapsed"})
        initial.insert(key, preference(key, key == QStringLiteral("timestamps") || key == QStringLiteral("rightPaste")).toBool());
    initial.insert("themeMode", qBound(0, preference("themeMode", 0).toInt(), 2));
    initial.insert("preferredLeft", qBound(178, preference("preferredLeft", 178).toInt(), 360));
    initial.insert("preferredWidth", qBound(260, preference("preferredWidth", 348).toInt(), 650));
    initial.insert("aiRatio", qBound(0.2, preference("aiRatio", 0.5).toDouble(), 0.8));
    initial.insert("powerRatio", qBound(0.2, preference("powerRatio", 0.5).toDouble(), 0.8));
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
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    auto* mainWindow=qobject_cast<QQuickWindow*>(root);
    if (!mainWindow || !mainWindow->isVisible()) return 3;
    bool acknowledged=false;
    QObject::connect(mainWindow,&QQuickWindow::frameSwapped,&app,[&]{
        if (acknowledged) return;
        acknowledged=true;
        if (!startup.Confirm(startupError,SERIALCTL_APP_VERSION)) { app.exit(1); return; }
        if (startup.ShouldCheckForUpdate() && !smoke && !qEnvironmentVariableIsSet("SERIALCTL_QT_DATA_DIR"))
            updates.start(QCoreApplication::applicationFilePath().toStdWString(),SERIALCTL_APP_VERSION);
    },Qt::QueuedConnection);
#endif
#ifdef Q_OS_WIN
    if (auto* window=qobject_cast<QQuickWindow*>(root); window && app.platformName()==QStringLiteral("windows")) {
        auto updateIcon=[window] {
            const auto hwnd=reinterpret_cast<HWND>(window->winId());
            const auto resource=MAKEINTRESOURCEW(window->color().lightness()<128 ? IDI_APP_ICON : IDI_APP_ICON_LIGHT);
            const auto module=GetModuleHandleW(nullptr);
            for (const bool small : {false,true}) {
                const auto icon=LoadImageW(module,resource,IMAGE_ICON,
                    GetSystemMetrics(small ? SM_CXSMICON : SM_CXICON),
                    GetSystemMetrics(small ? SM_CYSMICON : SM_CYICON),LR_SHARED);
                if (icon) SendMessageW(hwnd,WM_SETICON,small ? ICON_SMALL : ICON_BIG,reinterpret_cast<LPARAM>(icon));
            }
        };
        QObject::connect(window,&QQuickWindow::colorChanged,window,updateIcon);
        updateIcon();
    }
#endif
    if (smoke) {
        auto* window=qobject_cast<QQuickWindow*>(root);
        if (!window || !window->isVisible()) return 3;
        QObject::connect(window,&QQuickWindow::frameSwapped,&app,[&app]{ app.exit(0); },Qt::QueuedConnection);
        QTimer::singleShot(10000,&app,[&app]{ app.exit(4); });
        window->update();
        return app.exec();
    }
    QObject::connect(&app, &QCoreApplication::aboutToQuit, root, [&settings,root,initial] {
        for (auto it = initial.cbegin(); it != initial.cend(); ++it)
            settings.setValue(it.key(), root->property(it.key().toLatin1().constData()));
        settings.sync();
    });
    return app.exec();
}

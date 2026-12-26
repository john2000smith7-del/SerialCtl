#include "PackageCheck.h"
#include "AppData.h"
#include "LegacyUiPreferences.h"
#include "GitChanges.h"
#include "LocalCmdRunner.h"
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
#include "RoundedBox.h"
#include "NotebookHighlighter.h"
#include "AiMarkdown.h"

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
#include <QPainterPath>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QFileInfo>
#include <QDir>
#include <cmath>
#ifdef Q_OS_WIN
#include "../app/resource.h"
#ifdef SERIALCTL_QT_EMBEDDED_POWER_HOST
#include <winsock2.h>
#endif
#include <windows.h>
#include <shellapi.h>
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
#endif

class PetFrames : public QQuickImageProvider {
    const serialctl::qt::PetController& pets_;
public:
    explicit PetFrames(const serialctl::qt::PetController& pets) : QQuickImageProvider(Image), pets_(pets) {}
    QImage requestImage(const QString& id, QSize* size, const QSize&) override {
        auto frame = pets_.packImage(id.section('/', -1).toInt());
        if (size) *size = frame.size();
        return frame;
    }
};

static QImage tintAndScaleMonochrome(const QImage& tile, const QColor& color, const QSize& requestedSize, double alphaGamma) {
    QImage scaled = tile.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0 && scaled.size() != requestedSize) {
        scaled = scaled.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    const bool boostAlpha = scaled.width() <= 40 && alphaGamma > 0.0 && alphaGamma < 1.0;
    QImage out(scaled.size(), QImage::Format_ARGB32_Premultiplied);
    const int r = color.red();
    const int g = color.green();
    const int b = color.blue();
    for (int y = 0; y < scaled.height(); ++y) {
        const auto* src = reinterpret_cast<const QRgb*>(scaled.constScanLine(y));
        auto* dst = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < scaled.width(); ++x) {
            int a = qAlpha(src[x]);
            if (a == 0) {
                dst[x] = 0;
                continue;
            }
            if (boostAlpha && a < 255) {
                a = qBound(1, int(std::lround(std::pow(a / 255.0, alphaGamma) * 255.0)), 255);
            }
            dst[x] = qRgba((r * a + 127) / 255, (g * a + 127) / 255, (b * a + 127) / 255, a);
        }
    }
    return out;
}

class UtilityIcons : public QQuickImageProvider {
public:
    UtilityIcons() : QQuickImageProvider(Image), atlas_(":/art/utilities.png"), supplement_(":/art/utility-supplement.png") {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const QSize target = (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0)
            ? requestedSize : QSize(32, 32);
        const QString cacheKey = QStringLiteral("%1@%2x%3").arg(id).arg(target.width()).arg(target.height());
        {
            QMutexLocker lock(&mutex_);
            const auto it = cache_.constFind(cacheKey);
            if (it != cache_.constEnd()) {
                if (size) *size = it->size();
                return *it;
            }
        }
        const int index = id.section('/', 0, 0).toInt();
        const auto color = QColor("#" + id.section('/', 1));
        QImage glyph;
        const bool directVector = (index == 12 || index == 13 || index == 15 || index == 16 || index == 18 ||
                                   index == 25 || index == 28 || index == 29 || index == 30 || index == 31 ||
                                   index == 32 || index == 34);
        if (directVector) {
            glyph = QImage(target, QImage::Format_ARGB32_Premultiplied);
            glyph.fill(Qt::transparent);
            QPainter painter(&glyph);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.scale(target.width() / 24.0, target.height() / 24.0);
            painter.setPen(QPen(color, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (index == 12) {
                painter.drawPolyline(QPolygonF() << QPointF(5, 9) << QPointF(12, 16) << QPointF(19, 9));
            } else if (index == 13) {
                painter.drawPolyline(QPolygonF() << QPointF(15, 5) << QPointF(8, 12) << QPointF(15, 19));
            } else if (index == 15) {
                painter.setPen(QPen(color, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawPolyline(QPolygonF() << QPointF(4.5, 12.5) << QPointF(9.5, 17.5) << QPointF(19.5, 6.5));
            } else if (index == 16) {
                QPainterPath path;
                path.moveTo(3, 7);
                path.lineTo(3, 5);
                path.quadTo(3, 4, 4, 4);
                path.lineTo(10, 4);
                path.lineTo(12, 7);
                path.lineTo(20, 7);
                path.quadTo(21, 7, 21, 8);
                path.lineTo(21, 19);
                path.quadTo(21, 20, 20, 20);
                path.lineTo(4, 20);
                path.quadTo(3, 20, 3, 19);
                path.closeSubpath();
                painter.drawPath(path);
            } else if (index == 18) {
                painter.drawPolyline(QPolygonF() << QPointF(5, 15) << QPointF(12, 8) << QPointF(19, 15));
            } else if (index == 25) {
                painter.drawRoundedRect(QRectF(3, 4, 18, 16), 2.5, 2.5);
                painter.drawLine(QPointF(9, 4), QPointF(9, 20));
                painter.drawLine(QPointF(13, 9.5), QPointF(17, 9.5));
                painter.drawLine(QPointF(13, 14.5), QPointF(17, 14.5));
            } else if (index == 28 || index == 29) {
                painter.setPen(QPen(color, 2.2, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(6, 6), QPointF(18, 18));
                painter.drawLine(QPointF(6, 18), QPointF(18, 6));
            } else if (index == 30) {
                painter.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawLine(QPointF(12, 19), QPointF(12, 5));
                painter.drawPolyline(QPolygonF() << QPointF(6, 11) << QPointF(12, 5) << QPointF(18, 11));
            } else if (index == 31) {
                painter.drawEllipse(QRectF(9, 3, 6, 10));
                painter.drawArc(QRectF(6, 6, 12, 12), 0, -180 * 16);
                painter.drawLine(QPointF(12, 18), QPointF(12, 21));
                painter.drawLine(QPointF(9, 21), QPointF(15, 21));
            } else if (index == 32) {
                painter.setPen(QPen(color, 2.15, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawArc(QRectF(4.5, 4.5, 15, 15), -24 * 16, -298 * 16);
                painter.drawPolyline(QPolygonF() << QPointF(19.5, 4.2) << QPointF(19.5, 9.2) << QPointF(14.5, 9.2));
            } else if (index == 34) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(color);
                painter.drawPolygon(QPolygonF() << QPointF(12, 0) << QPointF(14.64, 9.36) << QPointF(24, 12)
                    << QPointF(14.64, 14.64) << QPointF(12, 24) << QPointF(9.36, 14.64) << QPointF(0, 12) << QPointF(9.36, 9.36));
            }
            painter.end();
        } else {
            const int extra = index == 27 ? 0 : index == 33 ? 2 : index == 35 ? 3 : -1;
            const bool inAtlas = (index >= 0 && index < atlas_.width() / 96) || extra >= 0;
            if (inAtlas) {
                const QImage tile = extra >= 0 ? supplement_.copy(extra * 96, 0, 96, 96)
                                               : atlas_.copy(index * 96, 0, 96, 96);
                glyph = tintAndScaleMonochrome(tile, color, target, 0.88);
            } else {
                glyph = QImage(target, QImage::Format_ARGB32_Premultiplied);
                glyph.fill(Qt::transparent);
            }
        }
        {
            QMutexLocker lock(&mutex_);
            if (cache_.size() > 512) cache_.clear();
            cache_.insert(cacheKey, glyph);
        }
        if (size) *size = glyph.size();
        return glyph;
    }
private:
    QImage atlas_, supplement_;
    QMutex mutex_;
    QHash<QString, QImage> cache_;
};

class ToolbarImages : public QQuickImageProvider {
public:
    ToolbarImages() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const int index = id.section('/', 0, 0).toInt();
        const int tile = black_.width() / 10;
        if (index < 0 || index >= 10 || !tile) return {};
        const QSize target = (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0)
            ? requestedSize : QSize(tile, black_.height());
        const QString cacheKey = QStringLiteral("%1@%2x%3").arg(id).arg(target.width()).arg(target.height());
        {
            QMutexLocker lock(&mutex_);
            const auto it = cache_.constFind(cacheKey);
            if (it != cache_.constEnd()) {
                if (size) *size = it->size();
                return *it;
            }
        }
        const QString colorToken = id.section('/', 1, 1);
        const QColor color = colorToken == QStringLiteral("white") ? QColor(Qt::white)
                           : (colorToken == QStringLiteral("black") || colorToken.isEmpty()) ? QColor(Qt::black)
                           : QColor(QStringLiteral("#") + colorToken);
        const QImage slice = black_.copy(index * tile, 0, tile, black_.height());
        const QImage result = tintAndScaleMonochrome(slice, color, target, 0.90);
        {
            QMutexLocker lock(&mutex_);
            if (cache_.size() > 256) cache_.clear();
            cache_.insert(cacheKey, result);
        }
        if (size) *size = result.size();
        return result;
    }
private:
    const QImage black_{":/art/toolbar.png"};
    QMutex mutex_;
    QHash<QString, QImage> cache_;
};

class ArtImages : public QQuickImageProvider {
public:
    ArtImages() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        const QString cacheKey = QStringLiteral("%1@%2x%3").arg(id).arg(requestedSize.width()).arg(requestedSize.height());
        {
            QMutexLocker lock(&mutex_);
            const auto it = cache_.constFind(cacheKey);
            if (it != cache_.constEnd()) {
                if (size) *size = it->size();
                return *it;
            }
        }
        QImage master;
        {
            QMutexLocker lock(&mutex_);
            auto it = masters_.constFind(id);
            if (it == masters_.constEnd()) {
                master = QImage(QStringLiteral(":/art/%1.png").arg(id));
                if (!master.isNull()) masters_.insert(id, master);
            } else {
                master = *it;
            }
        }
        if (master.isNull()) return {};
        QImage result = master;
        if (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0 && master.size() != requestedSize) {
            result = master.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                           .scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        {
            QMutexLocker lock(&mutex_);
            if (cache_.size() > 128) cache_.clear();
            cache_.insert(cacheKey, result);
        }
        if (size) *size = result.size();
        return result;
    }
private:
    QMutex mutex_;
    QHash<QString, QImage> masters_;
    QHash<QString, QImage> cache_;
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
#if defined(SERIALCTL_QT_EMBEDDED_TERMINAL_HOST) || defined(SERIALCTL_QT_EMBEDDED_POWER_HOST) || defined(SERIALCTL_QT_OFFLINE_VOICE)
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
#ifdef SERIALCTL_QT_OFFLINE_VOICE
        if (args && count>=2 && std::wstring_view(args[1])==serialctl::ai::VoiceWorkerArgument) {
            const int result=count==4 ? serialctl::ai::RunVoiceWorker(args[2],args[3]) : 1;
            LocalFree(args);
            return result;
        }
#endif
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
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);
    QApplication app(argc, argv);
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    app.setProperty("serialctlEmbeddedTerminal",app.applicationFilePath());
#endif
    qmlRegisterUncreatableType<serialctl::qt::TerminalSession>("SerialCtl", 1, 0, "TerminalSession", "Owned by main");
    qmlRegisterRevision<QQuickItem, 11>("SerialCtl", 1, 0);
    qmlRegisterType<serialctl::qt::TerminalView>("SerialCtl", 1, 0, "TerminalView");
    qmlRegisterType<serialctl::qt::RoundedBox>("SerialCtl", 1, 0, "RoundedBox");
    qmlRegisterType<serialctl::qt::NotebookHighlighter>("SerialCtl", 1, 0, "NotebookHighlighter");

    qmlRegisterUncreatableType<serialctl::qt::TerminalShortcuts>("SerialCtl", 1, 0, "TerminalShortcuts", "Owned by main");
    if (app.arguments().value(1) == "--verify-qt-resources")
        return serialctl::qt::checkPackage(app.arguments().value(2));

    const auto families = QFontDatabase().families();
    QString family = app.font().family();
#ifdef Q_OS_WIN
    const auto candidates = {"HarmonyOS Sans SC", "MiSans", "PingFang SC", "Microsoft YaHei", "Microsoft YaHei UI", "SimSun", "Segoe UI"};
#else
    const auto candidates = {"Microsoft YaHei", "Microsoft YaHei UI", "Noto Sans CJK SC", "SimSun"};
#endif
    for (const auto& candidate : candidates) {
        if (families.contains(QString::fromLatin1(candidate), Qt::CaseInsensitive)) {
            family = QString::fromLatin1(candidate);
            break;
        }
    }
    const QString monoFamily =
#ifdef Q_OS_WIN
        QStringLiteral("Consolas");
#else
        QStringLiteral("DejaVu Sans Mono");
#endif
    app.setProperty("serialctlMonoFont", monoFamily);

    QFont uiFont(family);
    uiFont.setPixelSize(14);
    uiFont.setWeight(QFont::Normal);
    uiFont.setHintingPreference(QFont::PreferDefaultHinting);
    uiFont.setStyleStrategy(QFont::PreferAntialias);
    QApplication::setFont(uiFont);
    QFont titleFont(family);
    titleFont.setPixelSize(18);
    titleFont.setWeight(QFont::Bold);
    titleFont.setHintingPreference(QFont::PreferFullHinting);
    titleFont.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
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
        [](serialctl::qt::TerminalSession* session, const QString&, const QString&) {
            if (session) session->answerIdentity(true);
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
    serialctl::qt::PetController petController(data);
    serialctl::qt::BoardController board(power,sessions,tftp);
    serialctl::qt::AiCards ai(settings,petController);
    ai.bindBoard=[&board](QJsonObject msg){ board.server(msg); };
    ai.boardLocked=[&board]{ return board.fullRun() || board.pending() || board.state().value("running").toBool(); };
    auto resolveAiCard = [&ai](const QJsonObject& args) -> serialctl::qt::AiController* {
        if (args.contains(QStringLiteral("cardIndex")))
            return ai.cardAt(args.value(QStringLiteral("cardIndex")).toInt(-1));
        return ai.currentController();
    };
    mcp.setPowerContextProvider([&power] {
        return QJsonObject{
            {QStringLiteral("testUnlocked"), power.authorized()},
            {QStringLiteral("selectedChannels"), power.selectedChannelsJson()}
        };
    });
    mcp.setUiStatusProvider([&settings] {
        return QJsonObject{
            {QStringLiteral("themeMode"), settings.value(QStringLiteral("themeMode"), 0).toInt()}
        };
    });
    mcp.setAsyncExecutor([&power, &mcp, &ai](const QString& method, const QJsonObject& args, std::function<void(QJsonObject)> reply) -> bool {
        auto resolveLocalCmdCwd = [&ai](const QJsonObject& params) -> QString {
            QString cwd = params.value(QStringLiteral("cwd")).toString().trimmed();
            if (cwd.isEmpty()) cwd = params.value(QStringLiteral("workingDirectory")).toString().trimmed();
            if (cwd.isEmpty()) {
                if (auto* card = ai.currentController(); card && card->connected() &&
                    card->activeLocalLevel() >= 3 && !card->activeLocalFolder().isEmpty()) {
                    cwd = card->activeLocalFolder();
                }
            }
            return cwd;
        };
        if (method == QStringLiteral("power.output")) {
            QJsonObject params = args;
            params[QStringLiteral("source")] = QStringLiteral("mcp");
            power.submitAiPower(QStringLiteral("output"), params, std::move(reply));
            return true;
        }
        if (method == QStringLiteral("power.action")) {
            power.submitAiPower(QStringLiteral("action"), args, std::move(reply));
            return true;
        }
        if (method == QStringLiteral("cmd.exec")) {
            serialctl::qt::runLocalCmdAsync(
                &mcp,
                args.value(QStringLiteral("command")).toString(),
                resolveLocalCmdCwd(args),
                args.value(QStringLiteral("timeoutMs")).toInt(30000),
                std::move(reply));
            return true;
        }
        if (method == QStringLiteral("ps.exec")) {
            serialctl::qt::runLocalPowerShellAsync(
                &mcp,
                args.value(QStringLiteral("command")).toString(),
                resolveLocalCmdCwd(args),
                args.value(QStringLiteral("timeoutMs")).toInt(30000),
                std::move(reply));
            return true;
        }
        return false;
    });
    mcp.setExtraExecutor([&](const QString& method, const QJsonObject& args) -> QJsonObject {
        if (method == QStringLiteral("macro.list")) {
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("name"), notebook.name()},
                    {QStringLiteral("text"), notebook.text()},
                    {QStringLiteral("intervalMs"), notebook.interval()},
                    {QStringLiteral("dirty"), notebook.dirty()}};
        }
        if (method == QStringLiteral("macro.set_document")) {
            const QString text = args.value(QStringLiteral("text")).toString();
            notebook.edit(text);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("length"), text.size()}};
        }
        if (method == QStringLiteral("macro.run")) {
            auto* item = mcp.sessionForMcpId(args.value(QStringLiteral("sessionId")).toString());
            if (!item || !item->connected())
                return {{QStringLiteral("error"), QStringLiteral("目标会话不存在或未连接")}};
            const QString doc = notebook.text();
            if (doc.trimmed().isEmpty())
                return {{QStringLiteral("error"), QStringLiteral("命令笔记为空")}};
            item->runSelection(doc, 0, doc.size(), notebook.interval(), false);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("sessionId"), mcp.mcpIdForSession(item)}};
        }
        if (method == QStringLiteral("tftp.status")) {
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("listening"), tftp.listening()},
                    {QStringLiteral("busy"), tftp.busy()},
                    {QStringLiteral("status"), tftp.status()},
                    {QStringLiteral("defaultIp"), tftp.defaultIp()},
                    {QStringLiteral("serverIps"), QJsonArray::fromStringList(tftp.interfaces())},
                    {QStringLiteral("directory"), QJsonObject::fromVariantMap(tftp.directory())}};
        }
        if (method == QStringLiteral("tftp.list")) {
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("directory"), QJsonObject::fromVariantMap(tftp.directory())}};
        }
        if (method == QStringLiteral("tftp.start")) {
            const QString dir = args.value(QStringLiteral("directory")).toString().trimmed();
            const QString ip = args.value(QStringLiteral("bindIp")).toString().trimmed().isEmpty()
                ? tftp.defaultIp() : args.value(QStringLiteral("bindIp")).toString().trimmed();
            const int port = args.value(QStringLiteral("port")).toInt(69);
            if (dir.isEmpty()) return {{QStringLiteral("error"), QStringLiteral("请提供 TFTP 本地目录 directory")}};
            tftp.start(dir, ip, port);
            return {{QStringLiteral("ok"), true}, {QStringLiteral("status"), tftp.status()},
                    {QStringLiteral("bindIp"), ip}, {QStringLiteral("port"), port}};
        }
        if (method == QStringLiteral("tftp.stop")) {
            tftp.stop();
            return {{QStringLiteral("ok"), true}};
        }
        if (method == QStringLiteral("power.get")) {
            return power.powerSnapshotForAi();
        }
        if (method == QStringLiteral("ai.status")) {
            auto* card = resolveAiCard(args);
            auto* mon = card ? card->monitorTarget() : nullptr;
            const QString tabName = !card ? QStringLiteral("terminal")
                : card->sidebarTab() == 1 ? QStringLiteral("changes")
                : card->sidebarTab() == 2 ? QStringLiteral("executions") : QStringLiteral("terminal");
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("cardCount"), ai.count()},
                    {QStringLiteral("selectedCard"), ai.selected()},
                    {QStringLiteral("live"), ai.live()},
                    {QStringLiteral("connected"), card && card->connected()},
                    {QStringLiteral("busy"), card && card->busy()},
                    {QStringLiteral("status"), card ? card->status() : QStringLiteral("未打开 AI 卡片")},
                    {QStringLiteral("modelName"), card ? card->modelName() : QString()},
                    {QStringLiteral("directory"), card ? card->directory() : QString()},
                    {QStringLiteral("selectedSessionId"), mon && mon->connected() ? mcp.mcpIdForSession(mon) : QString()},
                    {QStringLiteral("selectedTerminalAddress"), mon && mon->connected() ? mon->address() : QString()},
                    {QStringLiteral("activeLocalFolder"), card ? card->activeLocalFolder() : QString()},
                    {QStringLiteral("activeLocalLevel"), card ? card->activeLocalLevel() : 0},
                    {QStringLiteral("activeRemotePath"), card ? card->activeRemotePath() : QString()},
                    {QStringLiteral("activeRemotePermission"), card ? card->activeRemotePermission() : 0},
                    {QStringLiteral("sidebarTab"), tabName}};
        }
        if (method == QStringLiteral("ai.list_terminals")) {
            auto* card = resolveAiCard(args);
            auto* mon = card ? card->monitorTarget() : nullptr;
            const QString tabName = !card ? QStringLiteral("terminal")
                : card->sidebarTab() == 1 ? QStringLiteral("changes")
                : card->sidebarTab() == 2 ? QStringLiteral("executions") : QStringLiteral("terminal");
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("cardCount"), ai.count()},
                    {QStringLiteral("selectedCard"), ai.selected()},
                    {QStringLiteral("selectedSessionId"), mon && mon->connected() ? mcp.mcpIdForSession(mon) : QString()},
                    {QStringLiteral("sidebarTab"), tabName},
                    {QStringLiteral("terminals"), mcp.connectedSessionsJson(mon)}};
        }
        if (method == QStringLiteral("ai.select_terminal")) {
            auto* card = resolveAiCard(args);
            if (!card) return {{QStringLiteral("error"), QStringLiteral("当前没有可用的 AI 卡片，请先打开 AI 面板")}};
            return card->selectMonitorForAi(args.value(QStringLiteral("sessionId")).toString(), card->busy());
        }
        if (method == QStringLiteral("ai.switch_tab")) {
            auto* card = resolveAiCard(args);
            if (!card) return {{QStringLiteral("error"), QStringLiteral("当前没有可用的 AI 卡片，请先打开 AI 面板")}};
            return card->switchTabForAi(args.value(QStringLiteral("tab")).toString());
        }
        if (method == QStringLiteral("ai.send")) {
            auto* card = resolveAiCard(args);
            if (!card || !card->connected())
                return {{QStringLiteral("error"), QStringLiteral("当前 AI 卡片未连接")}};
            if (card->busy())
                return {{QStringLiteral("error"), QStringLiteral("当前 AI 卡片正在执行任务")}};
            const QString prompt = args.value(QStringLiteral("prompt")).toString();
            const QString useModel = !card->modelName().isEmpty() ? card->modelName() : card->models().value(0);
            if (!card->sendWithActiveWorkspace(prompt, useModel, QString()))
                return {{QStringLiteral("error"), QStringLiteral("发送 AI 提示词失败")}};
            return {{QStringLiteral("ok"), true}, {QStringLiteral("submitted"), true}};
        }
        if (method == QStringLiteral("ai.stop")) {
            auto* card = resolveAiCard(args);
            if (!card) return {{QStringLiteral("error"), QStringLiteral("当前没有可用的 AI 卡片")}};
            card->stop();
            return {{QStringLiteral("ok"), true}};
        }
        return {{QStringLiteral("error"), QStringLiteral("Unsupported Qt MCP operation: %1").arg(method)}};
    });
    ai.setHostHooks({
        [&mcp](const QString& method, const QJsonObject& args) { return mcp.invokeTool(method, args); },
        [&power]() { return power.powerSnapshotForAi(); },
        [&power](const QString& op, const QJsonObject& params, std::function<void(QJsonObject)> cb) {
            power.submitAiPower(op, params, std::move(cb));
        },
        [&mcp]() { return mcp.readOnly(); },
        [&mcp](serialctl::qt::TerminalSession* s) { return mcp.sessionNumericId(s); },
        [&mcp](const QString& id) { return mcp.sessionForMcpId(id); },
        [&mcp](serialctl::qt::TerminalSession* sel) { return mcp.connectedSessionsJson(sel); }
    });
    serialctl::qt::GitChanges gitChanges;
    serialctl::qt::AiMarkdown aiMarkdown;
#ifdef SERIALCTL_QT_OFFLINE_VOICE
    serialctl::qt::VoiceController voice;
#endif
#ifdef SERIALCTL_QT_EMBEDDED_TERMINAL_HOST
    serialctl::qt::StartupUpdate updates;
    updates.idle=[&] {
        return !QApplication::activeModalWidget() && !QWidget::mouseGrabber() && !GetCapture() &&
            sessions.updateIdle(true) && !ai.count() && !gitChanges.busy() && power.updateIdle() &&
            !board.fullRun() && !board.pending() && !board.state()["running"].toBool() &&
            tftp.updateIdle() && !notebook.dirty()
#ifdef SERIALCTL_QT_OFFLINE_VOICE
            && !voice.busy()
#endif
            ;
    };
    updates.beforeInstall=[&] {
        mcp.stopAndWait(2000);
        sessions.sharing.stopAndWait(2000);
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
    engine.rootContext()->setContextProperty("aiMarkdown", &aiMarkdown);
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
    engine.addImageProvider("art", new ArtImages);
    engine.rootContext()->setContextProperty(QStringLiteral("sessions"), &sessions);
    engine.rootContext()->setContextProperty("serialSharing", &sessions.sharing);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFontFamily"), family);
    engine.rootContext()->setContextProperty(QStringLiteral("titleFont"), titleFont);
    engine.rootContext()->setContextProperty(QStringLiteral("monoFontFamily"), monoFamily);
    engine.rootContext()->setContextProperty("terminalKeys", &keys);
    QVariantMap initial;
    const auto legacy=serialctl::qt::legacyUiPreferences(data);
    const auto preference=[&](const QString& key,const QVariant& fallback) {
        return settings.value(key,legacy.value(key,fallback));
    };
    for (auto key : {"timestamps", "rightPaste", "terminalLongLines", "sftpFollowTerminal", "collapsed", "leftCollapsed", "aiCollapsed", "powerCollapsed"})
        initial.insert(key, preference(key, key == QStringLiteral("timestamps") || key == QStringLiteral("rightPaste") || key == QStringLiteral("sftpFollowTerminal")).toBool());
    initial.insert("themeMode", qBound(0, preference("themeMode", 0).toInt(), 2));
    initial.insert("terminalFontSize", qBound(10, settings.value("terminalFontSize", 16).toInt(), 32));
    initial.insert("terminalCursorStyle", qBound(0, settings.value("terminalCursorStyle", 0).toInt(), 1));
    initial.insert("preferredLeft", qBound(178, preference("preferredLeft", 178).toInt(), 360));
    initial.insert("preferredWidth", qBound(260, preference("preferredWidth", 348).toInt(), 650));
    initial.insert("aiRatio", qBound(0.2, preference("aiRatio", 0.5).toDouble(), 0.8));
    initial.insert("powerRatio", qBound(0.2, preference("powerRatio", 0.5).toDouble(), 0.8));
    for (auto key : {"petEnabled","petFollow","petOpening","petTopmost"})
        initial.insert(key, settings.value(key,true).toBool());
    for (auto key : {"petDesktop","petRoam"}) initial.insert(key,settings.value(key,false).toBool());
    const auto savedPetCustomId = settings.value("petCustomId").toString();
    const int customPetIdx = petController.characterIndexForCustomId(savedPetCustomId);
    const int maxPetIdx = std::max(0, int(petController.characters().size()) - 1);
    initial.insert("petCharacter", customPetIdx >= 0 ? customPetIdx : qBound(0, settings.value("petCharacter", 4).toInt(), maxPetIdx));
    initial.insert("petCustomId", customPetIdx >= 0 ? savedPetCustomId : QString());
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
        if (!smoke) {
            sessions.sharing.start(false);
            mcp.startAuto();
        }
        if (startup.ShouldCheckForUpdate() && !smoke && !qEnvironmentVariableIsSet("SERIALCTL_QT_DATA_DIR"))
            updates.start(QCoreApplication::applicationFilePath().toStdWString(),SERIALCTL_APP_VERSION);
    },Qt::QueuedConnection);
#else
    if (!smoke) {
        sessions.sharing.start(false);
        mcp.startAuto();
    }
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
    QObject::connect(&app, &QCoreApplication::aboutToQuit, root, [&settings,root,initial,&mcp,&ai] {
        mcp.setExtraExecutor({});
        mcp.setAsyncExecutor({});
        ai.setHostHooks({});
        mcp.stopAndWait(1500);
        for (auto it = initial.cbegin(); it != initial.cend(); ++it)
            settings.setValue(it.key(), root->property(it.key().toLatin1().constData()));
        settings.sync();
    });
    return app.exec();
}

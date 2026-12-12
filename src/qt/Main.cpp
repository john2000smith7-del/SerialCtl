#include "TerminalSession.h"
#include "TerminalView.h"

#include <QFontDatabase>
#include <QApplication>
#include <QStandardPaths>
#include "Notebook.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickImageProvider>
#include <QPainter>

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

    const auto families = QFontDatabase().families();
    QString family = app.font().family();
    for (const auto& candidate : {"Microsoft YaHei UI", "Microsoft YaHei", "Noto Sans CJK SC", "SimSun"}) {
        if (families.contains(QString::fromLatin1(candidate), Qt::CaseInsensitive)) {
            family = QString::fromLatin1(candidate);
            break;
        }
    }

    serialctl::qt::TerminalSession session;
    QCoreApplication::setApplicationName("SerialCtl");
    serialctl::qt::Notebook notebook(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("notebook"), &notebook);
    engine.addImageProvider("utility", new UtilityIcons);
    engine.rootContext()->setContextProperty(QStringLiteral("terminalSession"), &session);
    engine.rootContext()->setContextProperty(QStringLiteral("uiFontFamily"), family);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}

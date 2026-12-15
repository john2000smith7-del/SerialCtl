#pragma once
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>

namespace serialctl::qt {
// Run before opening settings, notebooks or audit stores. Only inspect embedded
// resources, never interpret paths from the supplied inventory as local files.
inline int checkPackage(const QString& inventory) {
    QFile file(inventory);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024*1024) return 10;
    auto expected = QJsonDocument::fromJson(file.readAll()).object();
    if (expected.isEmpty()) return 11;
    for (const auto& prefix : {":/qml",":/art",":/pets"}) {
        QDirIterator it(prefix, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile resource(path);
            if (!resource.open(QIODevice::ReadOnly)) return 12;
            const auto data = resource.readAll();
            const auto hash = QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex();
            if (data.isEmpty() || expected.take(path).toString().toLatin1() != hash) {
                qCritical() << "Unexpected or outdated embedded resource" << path;
                return 13;
            }
            if (path.endsWith(".png") && QImage::fromData(data,"PNG").isNull()) return 14;
        }
    }
    if (!expected.isEmpty()) {
        qCritical() << "Missing embedded resources" << expected.keys();
        return 15;
    }
    QQmlEngine engine;
    QQmlComponent main(&engine,QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (!main.isReady()) {
        qCritical() << main.errors();
        return 16;
    }
    return 0;
}
}

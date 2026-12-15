#pragma once
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>
#include <QObject>

namespace serialctl::qt {
struct AiImages {
    struct Image { QString name, url; int bytes; };
    QVector<Image> files;
    QStringList names() const {
        QStringList list;
        for (const auto& file: files) list.append(file.name);
        return list;
    }
    QJsonArray urls() const {
        QJsonArray result;
        for (const auto& file: files)
            if (file.url.startsWith("data:image/")) result.append(file.url);
        return result;
    }

    QJsonArray localFiles(bool excludeImages=false) const {
        QJsonArray result;
        for (const auto& file: files) {
            if (excludeImages && file.url.startsWith("data:image/")) continue;
            result.append(QJsonObject{{"name",file.name},{"base64",file.url.mid(file.url.indexOf(',')+1)},
                                      {"image",file.url.startsWith("data:image/")}});
        }
        return result;
    }

    // Called on a worker with a copy of the draft. Snapshot the bytes once so
    // replacing the file between selection and submission cannot change them.
    QString load(const QList<QUrl>& paths,bool allowFiles=false) {
        constexpr int MiB=1024*1024;
        if (files.size()+paths.size()>8) return QObject::tr("每条消息最多 8 个附件");
        int total=0;
        for (const auto& file : files) total+=file.bytes;
        for (const auto& url : paths) {
            const QFileInfo info(url.toLocalFile());
            if (!url.isLocalFile() || !info.isFile()) return QObject::tr("请选择本地文件");
            if (info.size()>8*MiB) return QObject::tr("单个附件最大 8 MiB");
            QFile input(info.filePath());
            if (!input.open(QIODevice::ReadOnly)) return QObject::tr("无法打开附件");
            const auto bytes=input.read(8*MiB+1);
            if (input.error()!=QFile::NoError || bytes.size()!=info.size() || bytes.size()>8*MiB)
                return QObject::tr("附件读取失败或文件已发生变化");
            total+=bytes.size();
            if (total>16*MiB) return QObject::tr("附件总大小最大 16 MiB");
            QString type;
            if (bytes.startsWith("\x89PNG\r\n\x1a\n")) type="png";
            else if (bytes.startsWith("\xff\xd8\xff")) type="jpeg";
            else if (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a")) type="gif";
            else if (bytes.startsWith("RIFF") && bytes.mid(8,4)=="WEBP") type="webp";
            else if (bytes.startsWith("BM")) type="bmp";
            else if (!allowFiles) return QObject::tr("仅支持 PNG、JPEG、GIF、WebP 和 BMP 图片");
            const auto mime=type.isEmpty() ? QStringLiteral("application/octet-stream") : "image/"+type;
            files.append(Image{info.fileName(),"data:"+mime+";base64,"+
                               QString::fromLatin1(bytes.toBase64()),bytes.size()});
        }
        return {};
    }
};
}

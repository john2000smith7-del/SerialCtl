#pragma once
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QJsonArray>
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
        for (const auto& file: files) result.append(file.url);
        return result;
    }

    // Called on a worker with a copy of the draft. Snapshot the bytes once so
    // replacing the file between selection and submission cannot change them.
    QString load(const QList<QUrl>& paths) {
        constexpr int MiB=1024*1024;
        if (files.size()+paths.size()>8) return QObject::tr("每条消息最多 8 张图片");
        int total=0;
        for (const auto& file : files) total+=file.bytes;
        for (const auto& url : paths) {
            const QFileInfo info(url.toLocalFile());
            if (!url.isLocalFile() || !info.isFile()) return QObject::tr("请选择本地图片文件");
            if (info.size()>8*MiB) return QObject::tr("单张图片最大 8 MiB");
            QFile input(info.filePath());
            if (!input.open(QIODevice::ReadOnly)) return QObject::tr("无法打开图片");
            const auto bytes=input.read(8*MiB+1);
            if (input.error()!=QFile::NoError || bytes.size()!=info.size() || bytes.size()>8*MiB)
                return QObject::tr("图片读取失败或文件已发生变化");
            total+=bytes.size();
            if (total>16*MiB) return QObject::tr("附件总大小最大 16 MiB");
            QString type;
            if (bytes.startsWith("\x89PNG\r\n\x1a\n")) type="png";
            else if (bytes.startsWith("\xff\xd8\xff")) type="jpeg";
            else if (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a")) type="gif";
            else if (bytes.startsWith("RIFF") && bytes.mid(8,4)=="WEBP") type="webp";
            else if (bytes.startsWith("BM")) type="bmp";
            else return QObject::tr("仅支持 PNG、JPEG、GIF、WebP 和 BMP 图片");
            files.append(Image{info.fileName(),"data:image/"+type+";base64,"+
                               QString::fromLatin1(bytes.toBase64()),bytes.size()});
        }
        return {};
    }
};
}

#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <array>

namespace serialctl::qt {
// Keep decoded frames private. A manifest path never reaches the QML URL loader.
class PetPacks {
    struct Clip {
        QVector<int> frames;
        int delay;
        bool loop;
    };
    struct Pack {
        bool checked = false;
        double anchor = 231;
        QHash<QString,Clip> clips;
    };
    std::array<Pack,5> packs_;
    QVector<QImage> images_;
    const Clip* active_ = nullptr;
    quint64 started_ = 0;

    static QString root() {
        const auto path = qEnvironmentVariable("SERIALCTL_PET_PACKS_DIR");
        if (!path.isEmpty()) return QFileInfo(path).isDir() ? QDir(path).canonicalPath() : QString();
        QDir dir(QCoreApplication::applicationDirPath());
        for (int i=0; i<7; ++i) {
            QDir candidate(dir.filePath("local-pet-assets/packs"));
            if (candidate.exists()) return candidate.canonicalPath();
            if (!dir.cdUp()) break;
        }
        return {};
    }
    static QString child(const QString& parent, const QString& relative) {
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains(':')) return {};
        const auto path = QFileInfo(QDir(parent).filePath(relative)).canonicalFilePath();
        return path.startsWith(parent + "/") ? path : QString();
    }
    void load(int character, Pack& pack) {
        pack.checked = true;
        static const char* const manifests[] = {
            "whale/serialctl-whale-assets.json", "lulu/serialctl-lulu-assets.json", nullptr,
            "hello-kitty/serialctl-kitty-classic-assets.json", "red-scarf-cat/serialctl-pet-assets.json"
        };
        if (!manifests[character]) return;
        const auto dir = root();
        if (dir.isEmpty()) return;
        const QString name = QString::fromLatin1(manifests[character]);
        const auto folder = child(dir,name.section('/',0,0));
        if (folder.isEmpty()) return;
        QFile file(child(folder,name.section('/',1)));
        if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly) || file.size()>1024*1024) return;
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        const auto anchor = data[data.contains("groundAnchor") ? "groundAnchor" : "anchor"].toArray();
        if (anchor.size()>=2) pack.anchor = qBound(64.,anchor.at(1).toDouble(231.),256.);
        const auto entries = data[data.contains("actions") ? "actions" : "assets"].toArray();
        const auto first = images_.size();
        int budget = 256;
        for (const auto& item : entries) {
            const auto entry = item.toObject();
            const auto id = entry["id"].toString();
            const auto paths = entry["frames"].toArray();
            if (id.isEmpty() || pack.clips.contains(id) || paths.isEmpty() || paths.size()>budget) continue;
            budget -= paths.size();
            Clip clip{{},qMax(20,entry["frameMs"].toInt(200)),entry["loop"].toBool(true)};
            const auto start = images_.size();
            for (const auto& value : paths) {
                const auto path = child(folder,QDir::fromNativeSeparators(value.toString()));
                if (path.isEmpty() || !QFileInfo(path).isFile() || QFileInfo(path).size()>4194304) break;
                QImageReader reader(path,"png");
                const auto size = reader.size();
                if (size.isEmpty() || size.width()>1024 || size.height()>1024) break;
                auto frame = reader.read();
                if (frame.isNull()) break;
                clip.frames << images_.size();
                images_ << frame.scaled(256,256,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                               .convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }
            if (clip.frames.size()==paths.size()) pack.clips.insert(id,clip);
            else images_.resize(start);
        }
        if (!pack.clips.contains("idle")) {
            pack.clips.clear();
            images_.resize(first);
        }
    }
public:
    void reset() { active_ = nullptr; }
    QImage image(int index) const { return images_.value(index); }
    int sample(int character, const char* id, quint64 now, double& anchor) {
        if (!id || character<0 || character>=int(packs_.size())) { reset(); return -1; }
        auto& pack = packs_[character];
        if (!pack.checked) load(character,pack);
        if (pack.clips.isEmpty()) { reset(); return -1; }
        const auto& clips = pack.clips;
        auto it = clips.constFind(QString::fromLatin1(id));
        if (it==clips.cend()) it = clips.constFind("idle");
        const auto& clip = it.value();
        if (&clip!=active_ || now<started_) { active_ = &clip; started_ = now; }
        const auto index = (now-started_)/clip.delay;
        anchor = pack.anchor;
        return clip.frames.at(clip.loop ? index%clip.frames.size() : qMin<quint64>(index,clip.frames.size()-1));
    }
};
}

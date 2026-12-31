#pragma once
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStringList>
#include <QVector>
#include <array>

namespace serialctl::qt {
// Keep decoded frames private. A manifest path never reaches the QML URL loader.
class PetPacks {
    static constexpr int MaxCustomPets = 32;
    static constexpr int MaxFramesPerPack = 256;
    static constexpr qint64 MaxManifestBytes = 1024 * 1024;
    static constexpr qint64 MaxFrameBytes = 4 * 1024 * 1024;
    static constexpr int MaxFrameDimension = 1024;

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
    struct CustomPet {
        QString id;
        QString name;
        double anchor = 231;
        QStringList actionIds;
        QHash<QString,Clip> clips;
    };
    struct StagedClip {
        QString id;
        int delay = 200;
        bool loop = true;
        QStringList sourcePaths;
    };

    std::array<Pack,5> packs_;
    QVector<CustomPet> custom_;
    QVector<QImage> images_;
    const Clip* active_ = nullptr;
    quint64 started_ = 0;
    quint64 generation_ = 0;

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
    static QString sanitizeName(QString value, const QString& fallback) {
        value.remove(QRegularExpression(QStringLiteral(R"([\x00-\x1f\x7f])")));
        value = value.trimmed();
        if (value.isEmpty()) value = fallback;
        if (value.size() > 40) value = value.left(40).trimmed();
        return value.isEmpty() ? QStringLiteral("自定义宠物") : value;
    }
    static QString sanitizeActionId(QString value) {
        value.remove(QRegularExpression(QStringLiteral(R"([\x00-\x1f\x7f/\\:])")));
        value = value.trimmed();
        if (value.size() > 32) value = value.left(32);
        return value;
    }
    static QString inferActionId(const QString& fileName) {
        const QString base = QFileInfo(fileName).completeBaseName().toLower();
        static const char* const known[] = {
            "idle","walk","wave","greet","sleep","listen","think","work",
            "reply","cheer","concern","settle","hop","dance","stretch","gift","treat","apple"
        };
        for (const char* id : known) {
            const QString key = QString::fromLatin1(id);
            if (base == key || base.startsWith(key + "_") || base.startsWith(key + "-"))
                return key;
            if (base.startsWith(key) && base.size() > key.size() && base.at(key.size()).isDigit())
                return key;
        }
        return QStringLiteral("idle");
    }
    static bool validatePng(const QString& path, QString& error) {
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile() || info.size() <= 0 || info.size() > MaxFrameBytes) {
            error = QStringLiteral("图片无效或超过 4 MiB：%1").arg(info.fileName());
            return false;
        }
        QImageReader reader(path, "png");
        const auto size = reader.size();
        if (size.isEmpty() || size.width() > MaxFrameDimension || size.height() > MaxFrameDimension) {
            error = QStringLiteral("仅支持 1024×1024 以内的有效 PNG：%1").arg(info.fileName());
            return false;
        }
        if (reader.read().isNull()) {
            error = QStringLiteral("无法解码 PNG 图片：%1").arg(info.fileName());
            return false;
        }
        return true;
    }
    static QString findManifestFile(const QString& canonicalDir) {
        const QDir dir(canonicalDir);
        for (const char* name : {"pet-pack.json", "manifest.json", "pet.json"}) {
            const auto path = child(canonicalDir, QString::fromLatin1(name));
            if (!path.isEmpty() && QFileInfo(path).isFile()) return path;
        }
        const auto assetManifests = dir.entryList({QStringLiteral("serialctl-*-assets.json")}, QDir::Files, QDir::Name);
        if (!assetManifests.isEmpty()) {
            const auto path = child(canonicalDir, assetManifests.first());
            if (!path.isEmpty() && QFileInfo(path).isFile()) return path;
        }
        const auto jsonFiles = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        if (jsonFiles.size() == 1) {
            const auto path = child(canonicalDir, jsonFiles.first());
            if (!path.isEmpty() && QFileInfo(path).isFile()) return path;
        }
        return {};
    }
    static QString generateId(const QString& storageDir) {
        const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmsszzz"));
        for (int attempt = 0; attempt < 100; ++attempt) {
            const QString id = QStringLiteral("pet-%1-%2").arg(stamp).arg(attempt, 2, 10, QLatin1Char('0'));
            if (!QFileInfo::exists(QDir(storageDir).filePath(id))) return id;
        }
        return {};
    }
    bool commitPack(const QString& name, double anchor, const QVector<StagedClip>& staged,
                    const QString& storageDir, QString& outId, QString& outError) {
        if (custom_.size() >= MaxCustomPets) {
            outError = QStringLiteral("最多只能导入 %1 个自定义宠物").arg(MaxCustomPets);
            return false;
        }
        if (staged.isEmpty()) {
            outError = QStringLiteral("未找到有效的 PNG 宠物帧");
            return false;
        }
        if (!QDir().mkpath(storageDir)) {
            outError = QStringLiteral("无法创建宠物资源存储目录");
            return false;
        }
        const QString id = generateId(storageDir);
        if (id.isEmpty()) {
            outError = QStringLiteral("无法分配宠物资源标识");
            return false;
        }
        const QString destPath = QDir(storageDir).filePath(id);
        if (!QDir().mkpath(destPath)) {
            outError = QStringLiteral("无法创建目标宠物目录");
            return false;
        }
        auto cleanup = [&] { QDir(destPath).removeRecursively(); };

        QHash<QString, QString> copied;
        QJsonArray actions;
        int fileIndex = 0;
        bool hasIdle = false;
        QJsonObject firstAction;

        for (const auto& clip : staged) {
            QJsonArray frames;
            for (const auto& src : clip.sourcePaths) {
                QString rel = copied.value(src);
                if (rel.isEmpty()) {
                    rel = QStringLiteral("f%1.png").arg(fileIndex++, 3, 10, QLatin1Char('0'));
                    if (!QFile::copy(src, QDir(destPath).filePath(rel))) {
                        cleanup();
                        outError = QStringLiteral("复制宠物图片失败：%1").arg(QFileInfo(src).fileName());
                        return false;
                    }
                    copied.insert(src, rel);
                }
                frames.append(rel);
            }
            if (frames.isEmpty()) continue;
            QJsonObject entry{
                {QStringLiteral("id"), clip.id},
                {QStringLiteral("frameMs"), qMax(20, clip.delay)},
                {QStringLiteral("loop"), clip.loop},
                {QStringLiteral("frames"), frames}
            };
            if (firstAction.isEmpty()) firstAction = entry;
            if (clip.id == QStringLiteral("idle")) hasIdle = true;
            actions.append(entry);
        }
        if (actions.isEmpty()) {
            cleanup();
            outError = QStringLiteral("未找到有效的宠物动作帧");
            return false;
        }
        if (!hasIdle && !firstAction.isEmpty()) {
            QJsonObject idle = firstAction;
            idle.insert(QStringLiteral("id"), QStringLiteral("idle"));
            idle.insert(QStringLiteral("loop"), true);
            actions.prepend(idle);
        }
        QJsonObject manifest{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), sanitizeName(name, QStringLiteral("自定义宠物"))},
            {QStringLiteral("groundAnchor"), QJsonArray{128, qBound(64., anchor, 256.)}},
            {QStringLiteral("actions"), actions}
        };
        QFile file(QDir(destPath).filePath(QStringLiteral("pet-pack.json")));
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            file.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented)) < 0) {
            file.close();
            cleanup();
            outError = QStringLiteral("写入宠物清单文件失败");
            return false;
        }
        file.close();
        reloadCustom(storageDir);
        for (const auto& pet : custom_) {
            if (pet.id == id) {
                outId = id;
                return true;
            }
        }
        cleanup();
        reloadCustom(storageDir);
        outError = QStringLiteral("导入后校验宠物资源失败");
        return false;
    }
    void loadPackFrames(const QString& folder, const QJsonObject& data, double& anchorOut,
                        QHash<QString,Clip>& clipsOut, QStringList* orderOut = nullptr) {
        const auto anchor = data[data.contains("groundAnchor") ? "groundAnchor" : "anchor"].toArray();
        if (anchor.size()>=2) anchorOut = qBound(64.,anchor.at(1).toDouble(231.),256.);
        const auto entries = data[data.contains("actions") ? "actions" : "assets"].toArray();
        const auto first = images_.size();
        int budget = MaxFramesPerPack;
        for (const auto& item : entries) {
            const auto entry = item.toObject();
            const auto id = entry["id"].toString();
            const auto paths = entry["frames"].toArray();
            if (id.isEmpty() || clipsOut.contains(id) || paths.isEmpty() || paths.size()>budget) continue;
            budget -= paths.size();
            Clip clip{{},qMax(20,entry["frameMs"].toInt(200)),entry["loop"].toBool(true)};
            const auto start = images_.size();
            for (const auto& value : paths) {
                const auto path = child(folder,QDir::fromNativeSeparators(value.toString()));
                if (path.isEmpty() || !QFileInfo(path).isFile() || QFileInfo(path).size()>MaxFrameBytes) break;
                QImageReader reader(path,"png");
                const auto size = reader.size();
                if (size.isEmpty() || size.width()>MaxFrameDimension || size.height()>MaxFrameDimension) break;
                auto frame = reader.read();
                if (frame.isNull()) break;
                clip.frames << images_.size();
                images_ << frame.scaled(256,256,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                               .convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }
            if (clip.frames.size()==paths.size()) {
                clipsOut.insert(id,clip);
                if (orderOut) orderOut->append(id);
            } else images_.resize(start);
        }
        if (!clipsOut.contains("idle")) {
            clipsOut.clear();
            if (orderOut) orderOut->clear();
            images_.resize(first);
        }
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
        if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly) || file.size()>MaxManifestBytes) return;
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        loadPackFrames(folder, data, pack.anchor, pack.clips);
    }
public:
    void reset() { active_ = nullptr; }
    quint64 generation() const { return generation_; }
    QImage image(int index) const { return images_.value(index); }
    int customCount() const { return custom_.size(); }
    QString customName(int index) const { return index>=0 && index<custom_.size() ? custom_[index].name : QString(); }
    QString customId(int index) const { return index>=0 && index<custom_.size() ? custom_[index].id : QString(); }
    QStringList customActionIds(int index) const { return index>=0 && index<custom_.size() ? custom_[index].actionIds : QStringList(); }
    int findCustomById(const QString& id) const {
        for (int i=0; i<custom_.size(); ++i) if (custom_[i].id == id) return i;
        return -1;
    }
    bool customActionLoops(int index, const QString& id) const {
        if (index<0 || index>=custom_.size()) return true;
        const auto it = custom_[index].clips.constFind(id);
        return it != custom_[index].clips.cend() ? it->loop : true;
    }
    int customActionDurationMs(int index, const QString& id) const {
        if (index<0 || index>=custom_.size()) return 0;
        const auto it = custom_[index].clips.constFind(id);
        return it != custom_[index].clips.cend() ? it->delay * it->frames.size() : 0;
    }
    void reloadCustom(const QString& storageDir) {
        active_ = nullptr;
        custom_.clear();
        for (auto& pack : packs_) pack = {};
        images_.clear();
        ++generation_;
        if (storageDir.isEmpty()) return;
        const QFileInfo rootInfo(storageDir);
        if (!rootInfo.exists() || !rootInfo.isDir()) return;
        const QString canonicalRoot = QDir(storageDir).canonicalPath();
        const auto subdirs = QDir(canonicalRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const auto& entry : subdirs) {
            if (custom_.size() >= MaxCustomPets) break;
            const auto folder = child(canonicalRoot, entry);
            if (folder.isEmpty()) continue;
            QFile file(child(folder, QStringLiteral("pet-pack.json")));
            if (file.fileName().isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > MaxManifestBytes) continue;
            const auto data = QJsonDocument::fromJson(file.readAll()).object();
            CustomPet pet;
            pet.id = entry;
            pet.name = sanitizeName(data.value(QStringLiteral("name")).toString(), entry);
            loadPackFrames(folder, data, pet.anchor, pet.clips, &pet.actionIds);
            if (!pet.clips.isEmpty()) custom_.append(std::move(pet));
        }
    }
    bool importDirectory(const QString& sourceDir, const QString& storageDir, QString& outId, QString& outError) {
        const QFileInfo info(sourceDir);
        if (!info.exists() || !info.isDir()) {
            outError = QStringLiteral("请选择有效的宠物资源文件夹");
            return false;
        }
        const QString canonical = QDir(sourceDir).canonicalPath();
        QString name = info.fileName();
        double anchor = 231;
        QVector<StagedClip> staged;
        const QString manifestPath = findManifestFile(canonical);
        if (!manifestPath.isEmpty()) {
            QFile file(manifestPath);
            if (!file.open(QIODevice::ReadOnly) || file.size() > MaxManifestBytes) {
                outError = QStringLiteral("宠物清单文件无法读取或超过 1 MiB");
                return false;
            }
            QJsonParseError parseError{};
            const auto doc = QJsonDocument::fromJson(file.readAll(), &parseError);
            if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                outError = QStringLiteral("宠物清单 JSON 格式无效");
                return false;
            }
            const auto data = doc.object();
            if (data.contains(QStringLiteral("name"))) name = data.value(QStringLiteral("name")).toString();
            const auto anchorArr = data[data.contains("groundAnchor") ? "groundAnchor" : "anchor"].toArray();
            if (anchorArr.size() >= 2) anchor = qBound(64., anchorArr.at(1).toDouble(231.), 256.);
            const auto entries = data[data.contains("actions") ? "actions" : "assets"].toArray();
            int totalFrames = 0;
            QHash<QString, bool> seen;
            for (const auto& item : entries) {
                const auto entry = item.toObject();
                const auto id = sanitizeActionId(entry.value(QStringLiteral("id")).toString());
                const auto paths = entry.value(QStringLiteral("frames")).toArray();
                if (id.isEmpty() || seen.contains(id) || paths.isEmpty()) continue;
                if (totalFrames + paths.size() > MaxFramesPerPack) {
                    outError = QStringLiteral("宠物资源总帧数超过上限（最多 %1 帧）").arg(MaxFramesPerPack);
                    return false;
                }
                StagedClip clip;
                clip.id = id;
                clip.delay = qMax(20, entry.value(QStringLiteral("frameMs")).toInt(200));
                clip.loop = entry.value(QStringLiteral("loop")).toBool(true);
                for (const auto& value : paths) {
                    const auto path = child(canonical, QDir::fromNativeSeparators(value.toString()));
                    if (path.isEmpty()) {
                        outError = QStringLiteral("清单包含越界或无效的图片路径：%1").arg(value.toString());
                        return false;
                    }
                    if (!validatePng(path, outError)) return false;
                    clip.sourcePaths.append(path);
                }
                totalFrames += clip.sourcePaths.size();
                seen.insert(id, true);
                staged.append(std::move(clip));
            }
            if (staged.isEmpty()) {
                outError = QStringLiteral("清单中未包含有效的动作与 PNG 帧");
                return false;
            }
        } else {
            const auto pngs = QDir(canonical).entryList({QStringLiteral("*.png"), QStringLiteral("*.PNG")},
                                                        QDir::Files, QDir::Name);
            if (pngs.isEmpty()) {
                outError = QStringLiteral("文件夹中未找到宠物清单 JSON 或 PNG 图片");
                return false;
            }
            if (pngs.size() > MaxFramesPerPack) {
                outError = QStringLiteral("PNG 图片数量超过上限（最多 %1 张）").arg(MaxFramesPerPack);
                return false;
            }
            QStringList paths;
            for (const auto& png : pngs) {
                const auto full = child(canonical, png);
                if (full.isEmpty() || !validatePng(full, outError)) return false;
                paths.append(full);
            }
            QHash<QString, int> clipIndex;
            for (const auto& full : paths) {
                const QString id = inferActionId(full);
                if (!clipIndex.contains(id)) {
                    clipIndex.insert(id, staged.size());
                    staged.append(StagedClip{id, 200, true, {}});
                }
                staged[clipIndex.value(id)].sourcePaths.append(full);
            }
        }
        return commitPack(name, anchor, staged, storageDir, outId, outError);
    }
    bool importImages(const QStringList& files, const QString& name, const QString& storageDir,
                      QString& outId, QString& outError) {
        if (files.isEmpty()) {
            outError = QStringLiteral("请至少选择一张 PNG 图片");
            return false;
        }
        if (files.size() > MaxFramesPerPack) {
            outError = QStringLiteral("PNG 图片数量超过上限（最多 %1 张）").arg(MaxFramesPerPack);
            return false;
        }
        QStringList valid;
        for (const auto& path : files) {
            if (!validatePng(path, outError)) return false;
            valid.append(QFileInfo(path).canonicalFilePath());
        }
        QVector<StagedClip> staged;
        QHash<QString, int> clipIndex;
        for (const auto& full : valid) {
            const QString id = inferActionId(full);
            if (!clipIndex.contains(id)) {
                clipIndex.insert(id, staged.size());
                staged.append(StagedClip{id, 200, true, {}});
            }
            staged[clipIndex.value(id)].sourcePaths.append(full);
        }
        QString inferredName = name;
        if (inferredName.trimmed().isEmpty()) {
            inferredName = QFileInfo(valid.first()).completeBaseName();
            inferredName.remove(QRegularExpression(QStringLiteral(R"([_-]?\d+$)")));
        }
        return commitPack(inferredName, 231, staged, storageDir, outId, outError);
    }
    bool removeCustom(const QString& id, const QString& storageDir, QString& outError) {
        if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(QStringLiteral("..")) ||
            findCustomById(id) < 0) {
            outError = QStringLiteral("未找到可删除的自定义宠物");
            return false;
        }
        const QString canonicalRoot = QDir(storageDir).canonicalPath();
        const QString target = child(canonicalRoot, id);
        if (target.isEmpty() || !QDir(target).removeRecursively()) {
            outError = QStringLiteral("删除宠物资源目录失败");
            return false;
        }
        reloadCustom(storageDir);
        return true;
    }
    int sample(int character, const char* id, quint64 now, double& anchor) {
        if (!id || character < 0) { reset(); return -1; }
        const QHash<QString,Clip>* clips = nullptr;
        double packAnchor = 231;
        if (character < int(packs_.size())) {
            auto& pack = packs_[character];
            if (!pack.checked) load(character,pack);
            if (pack.clips.isEmpty()) { reset(); return -1; }
            clips = &pack.clips;
            packAnchor = pack.anchor;
        } else {
            const int customIdx = character - int(packs_.size());
            if (customIdx >= custom_.size() || custom_[customIdx].clips.isEmpty()) { reset(); return -1; }
            clips = &custom_[customIdx].clips;
            packAnchor = custom_[customIdx].anchor;
        }
        auto it = clips->constFind(QString::fromLatin1(id));
        if (it == clips->cend()) it = clips->constFind(QStringLiteral("idle"));
        if (it == clips->cend()) { reset(); return -1; }
        const auto& clip = it.value();
        if (&clip != active_ || now < started_) { active_ = &clip; started_ = now; }
        const auto index = (now - started_) / clip.delay;
        anchor = packAnchor;
        return clip.frames.at(clip.loop ? index % clip.frames.size() : qMin<quint64>(index, clip.frames.size() - 1));
    }
};
}

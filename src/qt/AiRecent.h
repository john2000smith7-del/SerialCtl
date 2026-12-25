#pragma once
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QSet>

namespace serialctl::qt {
// Persist only the conversation handle and a generated or explicitly chosen
// label. Do not derive persistent titles from prompts or attachment names.
class AiRecent {
    QString profile_;
    QSettings& settings_;
    QJsonArray entries_;
    QByteArray snapshot_;
    bool writable_=true;
    static constexpr auto key="ai/recent";
    bool matches(const QJsonObject& entry) const {
        return !profile_.isEmpty() && entry["profile"].toString()==profile_;
    }
    bool save(QJsonArray next) {
        settings_.sync();
        if (!writable_ || settings_.value(key,QByteArray("[]")).toByteArray()!=snapshot_) return false;
        while (next.size()>100) next.removeLast();
        auto bytes=QJsonDocument(next).toJson(QJsonDocument::Compact);
        while (bytes.size()>65536 && next.size()>1) {
            next.removeLast();
            bytes=QJsonDocument(next).toJson(QJsonDocument::Compact);
        }
        if (bytes.size()>65536) return false;
        settings_.setValue(key,bytes);
        settings_.sync();
        if (settings_.status()!=QSettings::NoError) return false;
        snapshot_=bytes;
        entries_=next;
        return true;
    }
public:
    explicit AiRecent(QSettings& settings) : settings_(settings) {}
    QString profileId() const { return profile_; }
    bool unchanged() const {
        settings_.sync();
        return writable_ && settings_.value(key,QByteArray("[]")).toByteArray()==snapshot_;
    }
    static QString identityFor(const QVariantMap& profile) {
        const int mode=profile.value("mode").toInt();
        QJsonArray identity{mode};
        if (!mode) identity.append(profile.value("url").toString().trimmed());
        else {
            identity.append(profile.value("provider").toInt());
            identity.append(profile.value("cwd").toString());
            if (mode==1) {
                identity.append(profile.value("host").toString().toLower());
                identity.append(profile.value("port",22).toInt());
                identity.append(profile.value("user").toString());
            }
        }
        return QString::fromLatin1(QCryptographicHash::hash(
            QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    }
    void load(const QVariantMap& profile) {
        profile_=identityFor(profile);
        settings_.sync();
        const auto raw=settings_.value(key,QByteArray("[]")).toByteArray();
        snapshot_=raw;
        const auto doc=QJsonDocument::fromJson(raw);
        entries_=doc.array();
        writable_=doc.isArray() && raw.size()<=65536 && entries_.size()<=100;
        for (const auto& item: entries_) {
            auto entry=item.toObject();
            if (entry["id"].toString().isEmpty() || entry["title"].toString().isEmpty() ||
                entry["profile"].toString().isEmpty()) writable_=false;
        }
        if (!writable_) entries_={};
    }
    QJsonArray visible() const {
        QJsonArray list;
        for (auto item: entries_) if (matches(item.toObject())) list.append(item);
        return list;
    }
    QVariantList search(const QString& query, const QString& directory) const {
        QVariantList here, other;
        int source=0;
        for (const auto& row: visible()) {
            const auto item=row.toObject();
            const auto title=item["title"].toString(), path=item["directory"].toString();
            if ((title+" "+path).contains(query.trimmed(),Qt::CaseInsensitive)) {
                auto& list=path==directory ? here : other;
                list.append(QVariantMap{{"sourceIndex",source},{"title",title},{"directory",path}});
            }
            ++source;
        }
        here.append(other);
        return here;
    }
    int importLegacy(const QJsonArray& rows,const QString& directory) {
        if (!writable_ || profile_.isEmpty() || rows.size()>100) return -1;
        auto next=entries_;
        QSet<QString> ids;
        for (const auto& row: visible()) ids.insert(row.toObject()["id"].toString());
        for (const auto& row: rows) {
            const auto entry=row.toObject();
            auto id=entry["id"].toString();
            if (id.isEmpty() || id.size()>1024 || id.trimmed()!=id || ids.contains(id)) continue;
            bool invalid=false;
            for (auto ch:id) if (ch.category()==QChar::Other_Control) invalid=true;
            if (invalid) continue;
            auto title=entry["title"].toString().simplified().left(80);
            if (!title.isEmpty() && title.at(title.size()-1).isHighSurrogate()) title.chop(1);
            if (title.isEmpty()) title=QStringLiteral("旧版会话");
            next.append(QJsonObject{{"id",id},{"title",title},{"profile",profile_},{"directory",directory}});
            ids.insert(id);
        }
        const int count=next.size()-entries_.size();
        if (!count) return 0;
        // A manual import must never evict current records or silently truncate a batch.
        if (next.size()>100 || QJsonDocument(next).toJson(QJsonDocument::Compact).size()>65536) return -2;
        return save(next) ? count : -1;
    }
    bool update(const QString& id, QString title={}, bool remove=false,QString directory={}) {
        if (profile_.isEmpty() || id.isEmpty() || id.size()>1024) return false;
        QJsonArray next;
        for (auto item : entries_) {
            const auto entry=item.toObject();
            if (matches(entry) && entry["id"].toString()==id) {
                if (directory.isEmpty()) directory=entry["directory"].toString();
                if (title.isEmpty()) title=entry["title"].toString();
            } else next.append(entry);
        }
        if (!remove) {
            if (title.isEmpty()) title=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss") + " · " +
                QString::fromLatin1(QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex().left(4));
            next.prepend(QJsonObject{{"id",id},{"title",title},{"profile",profile_},{"directory",directory}});
        }
        return save(next);
    }
};

// Persists bounded local conversation snapshots (messages + file change diffs +
// command executions) in <dataDir>/ai-history/<sha256>.json — never inside settings.ini
// and never containing secrets. Enables full Diff / execution inspection when restoring
// historical chats across both SSH Codex and API Gateway reconnects.
class AiHistoryStore {
    static QString historyDir(const QSettings& settings) {
        const QFileInfo info(settings.fileName());
        if (info.fileName().isEmpty()) return {};
        return info.absolutePath() + QStringLiteral("/ai-history");
    }
    static QString filePath(const QSettings& settings, const QString& profile, const QString& id) {
        if (profile.isEmpty() || id.isEmpty() || id.size() > 1024) return {};
        const QString dir = historyDir(settings);
        if (dir.isEmpty()) return {};
        const QByteArray key = QCryptographicHash::hash((profile + QLatin1Char(':') + id).toUtf8(),
                                                        QCryptographicHash::Sha256).toHex();
        return dir + QLatin1Char('/') + QString::fromLatin1(key) + QStringLiteral(".json");
    }
    static void pruneOld(const QString& dirPath) {
        QDir dir(dirPath);
        const auto files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Time);
        for (int i = 100; i < files.size(); ++i) QFile::remove(files.at(i).absoluteFilePath());
    }
public:
    static bool save(const QSettings& settings, const QString& profile, const QString& id,
                     const QString& title, const QString& directory, const QString& model, quint64 turnSeq,
                     const QJsonArray& rows, const QVariantList& changes, const QVariantList& executions) {
        const QString path = filePath(settings, profile, id);
        if (path.isEmpty()) return false;
        const QString dirPath = historyDir(settings);
        if (!QDir().mkpath(dirPath)) return false;

        QJsonArray boundedRows;
        QVector<QJsonObject> keptRows;
        int rowBytes = 0;
        const int startRow = qMax(0, rows.size() - 200);
        // Walk newest -> oldest so long chats always preserve the latest turns within the 512 KiB budget.
        for (int i = rows.size() - 1; i >= startRow; --i) {
            auto obj = rows.at(i).toObject();
            QString body = obj.value(QStringLiteral("body")).toString();
            if (body.size() > 32768) body = body.left(32768);
            const int cost = body.toUtf8().size() + 64;
            if (rowBytes + cost > 512 * 1024 && !keptRows.isEmpty()) break;
            obj[QStringLiteral("body")] = body;
            keptRows.push_back(std::move(obj));
            rowBytes += cost;
        }
        for (int i = keptRows.size() - 1; i >= 0; --i) boundedRows.append(keptRows.at(i));

        QJsonArray boundedChanges;
        int changeBytes = 0;
        for (int i = 0; i < qMin(changes.size(), 100); ++i) {
            const auto obj = QJsonObject::fromVariantMap(changes.at(i).toMap());
            const int cost = QJsonDocument(obj).toJson(QJsonDocument::Compact).size();
            if (changeBytes + cost > 2 * 1024 * 1024 && !boundedChanges.isEmpty()) break;
            boundedChanges.append(obj);
            changeBytes += cost;
        }

        QJsonArray boundedExecs;
        int execBytes = 0;
        for (int i = 0; i < qMin(executions.size(), 40); ++i) {
            auto map = executions.at(i).toMap();
            map[QStringLiteral("running")] = false;
            const auto obj = QJsonObject::fromVariantMap(map);
            const int cost = QJsonDocument(obj).toJson(QJsonDocument::Compact).size();
            if (execBytes + cost > 512 * 1024 && !boundedExecs.isEmpty()) break;
            boundedExecs.append(obj);
            execBytes += cost;
        }

        const QJsonObject root{
            {QStringLiteral("version"), 1},
            {QStringLiteral("id"), id},
            {QStringLiteral("profile"), profile},
            {QStringLiteral("title"), title.left(80)},
            {QStringLiteral("directory"), directory},
            {QStringLiteral("model"), model},
            {QStringLiteral("turnSeq"), qint64(turnSeq)},
            {QStringLiteral("rows"), boundedRows},
            {QStringLiteral("changes"), boundedChanges},
            {QStringLiteral("executions"), boundedExecs}
        };
        const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
        if (payload.size() > 4 * 1024 * 1024) return false;
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(payload) != payload.size() || !out.commit())
            return false;
        pruneOld(dirPath);
        return true;
    }

    static QJsonObject load(const QSettings& settings, const QString& profile, const QString& id) {
        const QString path = filePath(settings, profile, id);
        if (path.isEmpty()) return {};
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly) || in.size() > 4 * 1024 * 1024) return {};
        const auto doc = QJsonDocument::fromJson(in.readAll());
        if (!doc.isObject()) return {};
        const auto obj = doc.object();
        if (obj.value(QStringLiteral("id")).toString() != id ||
            obj.value(QStringLiteral("profile")).toString() != profile)
            return {};
        return obj;
    }

    static void remove(const QSettings& settings, const QString& profile, const QString& id) {
        const QString path = filePath(settings, profile, id);
        if (!path.isEmpty()) QFile::remove(path);
    }
};
}

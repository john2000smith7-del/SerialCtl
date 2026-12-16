#pragma once
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
}

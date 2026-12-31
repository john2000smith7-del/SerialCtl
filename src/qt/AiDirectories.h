#pragma once
#include <algorithm>
#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <QSet>

namespace serialctl::qt::directories {
inline bool valid(const QString& path) {
    if (!path.startsWith('/') || path.toUtf8().size()>4096) return false;
    for (const auto ch: path) if (ch.unicode()<32 || ch.unicode()==127) return false;
    return true;
}
inline QStringList children(QString path,const QJsonObject& result,bool fallback) {
    if (!valid(path)) return {};
    if (!path.endsWith('/')) path+='/';
    QSet<QString> names;
    auto add=[&](const QString& name) {
        if (!name.isEmpty() && name!="." && name!=".." && !name.contains('/') && valid(path+name))
            names.insert(path+name);
    };
    if (fallback) {
        const auto text=result["stdout"].toString();
        int start=0;
        while (names.size()<500) {
            int end=text.indexOf(QChar(0),start);
            if (end<0) break;
            auto full=text.mid(start,end-start);
            if (full.startsWith(path)) add(full.mid(path.size()));
            start=end+1;
        }
    } else {
        for (auto item: result["entries"].toArray()) {
            auto entry=item.toObject();
            if (entry["isDirectory"].toBool()) add(entry["fileName"].toString());
            if (names.size()>=500) break;
        }
    }
    auto list=names.values();
    std::sort(list.begin(),list.end());
    return list;
}
}

#pragma once
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>

namespace serialctl::qt::powerRules {
constexpr int limit = 1024 * 1024;

inline bool field(QJsonValue value, bool required = false) {
    if (value.isUndefined()) return !required;
    if (!value.isString()) return false;
    const auto text = value.toString();
    if (text.size() > 4096 || (required && text.trimmed().isEmpty())) return false;
    for (auto c : text) if (c.unicode() < 32 && c != '\t') return false;
    return true;
}

inline bool delay(QJsonValue value) {
    const auto ms = value.toInt(-1);
    return ms >= 0 && ms <= 604800000;
}

// Normalize older Win32 single-command rules before presenting them for review.
// Never silently change an unknown action or trigger to a different one.
inline QJsonObject normalize(const QJsonObject& config) {
    const auto rows = config["rules"].toArray();
    if (!field(config["ready"]) || rows.isEmpty() || rows.size() > 64) return {};
    const QStringList actions{"none","commands","stop","stop_off","off_continue","commands_stop","pause"};
    const QStringList triggers{"hit","miss","both"};
    QJsonArray rules;
    for (const auto row : rows) {
        auto rule = row.toObject();
        if (!field(rule["keyword"],true) || !field(rule.value("begin")) || !field(rule.value("end"))) return {};
        QJsonArray commands;
        if (rule.contains("commands") && !rule["commands"].isArray()) return {};
        for (auto item : rule["commands"].toArray()) {
            auto cmd = item.toObject();
            if (!field(cmd["text"],true)) return {};
            if (!cmd.contains("trigger")) cmd["trigger"] = "hit";
            if (!triggers.contains(cmd["trigger"].toString())) return {};
            for (auto key : {"delayMs","intervalMs"}) {
                if (!cmd.contains(key)) cmd[key] = 0;
                if (!delay(cmd[key])) return {};
            }
            commands.append(cmd);
        }
        for (QString side : {QString("hit"),QString("miss")}) {
            const auto legacy = rule.value(side == "hit" ? "onHit" : "onMiss");
            if (!field(legacy)) return {};
            const auto action = side + "Action";
            const auto ms = side + "DelayMs";
            if (!rule.contains(ms)) rule[ms] = 0;
            if (!delay(rule[ms])) return {};
            if (!rule.contains(action)) rule[action] = legacy.toString().isEmpty() ? "none" : "commands";
            if (!actions.contains(rule[action].toString())) return {};
            if (!legacy.toString().isEmpty()) {
                bool found = false;
                for (const auto cmd : commands) {
                    const auto trigger = cmd.toObject()["trigger"].toString();
                    if (trigger == side || trigger == "both") found = true;
                }
                if (!found) commands.append(QJsonObject{{"text",legacy},{"trigger",side},{"delayMs",0},{"intervalMs",0}});
            }
        }
        rule.remove("onHit");
        rule.remove("onMiss");
        rule["commands"] = commands;
        rules.append(rule);
    }
    return {{"ready",config["ready"].toString()},{"rules",rules}};
}

inline QVariantMap load(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto data = file.read(limit+1);
    if (data.size() > limit || file.error() != QFile::NoError) return {};
    return normalize(QJsonDocument::fromJson(data).object()).toVariantMap();
}
inline bool save(const QString& path, const QVariantMap& config) {
    const auto normalized = normalize(QJsonObject::fromVariantMap(config));
    if (normalized.isEmpty()) return false;
    const auto bytes = QJsonDocument(normalized).toJson();
    QSaveFile file(path);
    return bytes.size() <= limit && file.open(QIODevice::WriteOnly) &&
           file.write(bytes) == bytes.size() && file.commit();
}
}

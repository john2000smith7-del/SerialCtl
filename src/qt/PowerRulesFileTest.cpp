#include "PowerRulesFile.h"
#include <QDebug>
#include <QTemporaryDir>

#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

int main() {
    using namespace serialctl::qt::powerRules;
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const auto path = dir.filePath("power-keywords.json");
    QJsonObject row{{"keyword","HIT"},{"hitDelayMs",150},{"missDelayMs",100},
                    {"onHit","status"},{"onMiss","retry"}};
    auto config = [&]{ return QJsonObject{{"ready","READY"},{"rules",QJsonArray{row}}}; };
    const auto legacy = normalize(config());
    const auto converted = legacy["rules"].toArray().first().toObject();
    CHECK(converted["hitDelayMs"] == 150 && converted["missDelayMs"] == 100);
    CHECK(converted["hitAction"] == "commands" && converted["missAction"] == "commands");
    const auto cmds = converted["commands"].toArray();
    CHECK(cmds.size() == 2 && cmds[0].toObject()["trigger"] == "hit" && cmds[1].toObject()["trigger"] == "miss");
    CHECK(save(path,legacy.toVariantMap()));
    CHECK(QJsonObject::fromVariantMap(load(path)) == legacy);
    row["commands"] = QJsonArray{QJsonObject{{"text","version"},{"trigger","both"},{"delayMs",50},{"intervalMs",80}}};
    CHECK(normalize(config())["rules"].toArray().first().toObject()["commands"] == row["commands"]);
    row["missAction"] = "pause";
    row["hitDelayMs"] = -1;
    CHECK(!save(path,config().toVariantMap()));
    CHECK(QJsonObject::fromVariantMap(load(path)) == legacy);
    row["hitDelayMs"] = 0;
    row["hitAction"] = "unexpected";
    CHECK(normalize(config()).isEmpty());
    row["hitAction"] = "commands";
    row["commands"] = QJsonArray{QJsonObject{{"text","status\nother"}}};
    CHECK(normalize(config()).isEmpty());
    row["commands"] = QJsonArray{QJsonObject{{"text","status"},{"trigger","invalid"}}};
    CHECK(normalize(config()).isEmpty());
    QFile oversized(path);
    CHECK(oversized.open(QIODevice::WriteOnly));
    CHECK(oversized.write(QByteArray(limit+1,' ')) == limit+1);
    oversized.close();
    CHECK(load(path).isEmpty());
}

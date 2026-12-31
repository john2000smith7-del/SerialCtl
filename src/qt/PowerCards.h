#pragma once

#include "PowerController.h"
#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QPointer>
#include <algorithm>

namespace serialctl::qt {
class PowerCards : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int selected READ selected NOTIFY changed)
    Q_PROPERTY(QObject* current READ current NOTIFY changed)
    Q_PROPERTY(bool authorized READ authorized NOTIFY changed)
    Q_PROPERTY(bool live READ live NOTIFY changed)
    Q_PROPERTY(bool anyConnected READ anyConnected NOTIFY changed)
    Q_PROPERTY(bool anySharing READ anySharing NOTIFY changed)
    Q_PROPERTY(bool anyWarning READ anyWarning NOTIFY changed)

    static constexpr int MaxCards = 8;

    QSettings* settings_ = nullptr;
    QProcess worker_;
    bool gracefulStop_ = false;
    bool authorized_ = false;
    bool recoveryMarkerConsumed_ = false;
    int nextCardId_ = 0;
    QList<PowerController*> items_;
    PowerController* current_ = nullptr;
    QHash<QString, QPointer<PowerController>> aiActionOwners_;

    int rowFor(const QObject* target) const {
        for (int i = 0; i < items_.size(); ++i)
            if (items_[i] == target) return i;
        return -1;
    }
    PowerController* cardById(int id) const {
        for (auto* card : items_)
            if (card->cardId() == id) return card;
        return nullptr;
    }
    bool startWorkerIfNeeded() {
        if (gracefulStop_) {
            if (worker_.state() != QProcess::NotRunning && !worker_.waitForFinished(3000)) {
                worker_.kill();
                worker_.waitForFinished(1000);
            }
            gracefulStop_ = false;
        }
        if (worker_.state() != QProcess::NotRunning) return true;
#ifdef SERIALCTL_QT_POWER_SIM
        const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-power-sim.exe";
#elif defined(SERIALCTL_QT_EMBEDDED_POWER_HOST)
        const auto exe = QCoreApplication::applicationFilePath();
#else
        const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-power.exe";
#endif
        auto env = QProcessEnvironment::systemEnvironment();
        AuditStore::attach(worker_, env, true);
        worker_.setProcessEnvironment(env);
#ifdef Q_OS_WIN
        QStringList arguments;
#ifdef SERIALCTL_QT_EMBEDDED_POWER_HOST
        arguments << QString::fromWCharArray(PowerWorkerArgument);
#endif
        worker_.start(exe, arguments);
#else
        worker_.start(qEnvironmentVariable("SERIALCTL_WINE"), {exe});
#endif
        return worker_.state() != QProcess::NotRunning;
    }
    bool sendToWorker(QJsonObject msg) {
        const auto op = msg.value("type").toString();
        if (op == "poll" || op == "closeCard") {
            if (worker_.state() != QProcess::Running) return op == "closeCard";
        } else if (!startWorkerIfNeeded()) {
            return false;
        }
        auto data = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        const auto written = worker_.write(data);
        data.fill(0);
        return written == data.size();
    }
    void maybeStopIdleWorker() {
        if (!authorized_ && items_.isEmpty() && worker_.state() == QProcess::Running) {
            gracefulStop_ = true;
            worker_.closeWriteChannel();
        }
    }
    void handleWorkerCrash() {
        if (gracefulStop_) {
            gracefulStop_ = false;
            emit changed();
            return;
        }
        authorized_ = false;
        for (auto* card : items_) card->handleWorkerReset();
        if (!items_.isEmpty()) emit dataChanged(index(0), index(items_.size() - 1));
        emit changed();
    }
    void removeCard(PowerController* card) {
        const int row = rowFor(card);
        if (row < 0) return;
        const int removedId = card->cardId();
        const bool wasCurrent = card == current_;
        if (wasCurrent) current_ = nullptr;
        beginRemoveRows({}, row, row);
        items_.removeAt(row);
        endRemoveRows();
        if (worker_.state() == QProcess::Running)
            sendToWorker({{"type", "closeCard"}, {"cardId", removedId}});
        card->disconnect(this);
        card->deleteLater();
        for (auto it = aiActionOwners_.begin(); it != aiActionOwners_.end();) {
            if (!it.value() || it.value() == card) it = aiActionOwners_.erase(it);
            else ++it;
        }
        if (wasCurrent && !items_.isEmpty()) select(qMin(row, items_.size() - 1));
        else emit changed();
        maybeStopIdleWorker();
    }
    void refreshCard(PowerController* card) {
        const int row = rowFor(card);
        if (row < 0) return;
        emit dataChanged(index(row), index(row));
        emit changed();
    }
    PowerController* sharingCard() const {
        for (auto* card : items_)
            if (card->isSharing()) return card;
        return nullptr;
    }

public:
    enum Role { Power = Qt::UserRole, Title, Caption, Connected, Live, Warning };

    explicit PowerCards(QSettings* settings = nullptr, QObject* parent = nullptr)
        : QAbstractListModel(parent), settings_(settings) {
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) handleWorkerCrash();
        });
        connect(&worker_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, &PowerCards::handleWorkerCrash);
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto next = QJsonDocument::fromJson(worker_.readLine()).object();
                if (next.contains("auditCleared")) {
                    AuditStore::ack(worker_, next["auditCleared"].toBool());
                    continue;
                }
                if (next.contains("reply")) {
                    emit gatewayReply(next);
                    continue;
                }
                const int targetId = next.value("cardId").toInt(1);
                if (next.contains("authorized")) {
                    const bool nextAuth = next["authorized"].toBool();
                    if (nextAuth != authorized_) {
                        authorized_ = nextAuth;
                        for (auto* card : items_) {
                            if (card->cardId() != targetId) card->syncAuthorized(nextAuth);
                        }
                        emit changed();
                    }
                }
                if (auto* card = cardById(targetId)) card->handleWorkerMessage(next);
            }
        });
    }
    ~PowerCards() override {
        for (auto* card : items_) card->disconnect(this);
        worker_.disconnect(this);
        gracefulStop_ = true;
        worker_.closeWriteChannel();
        if (worker_.state() != QProcess::NotRunning && !worker_.waitForFinished(4000)) {
            worker_.kill();
            worker_.waitForFinished(1000);
        }
        qDeleteAll(items_);
        items_.clear();
    }

    QHash<int, QByteArray> roleNames() const override {
        return {
            {Power, "cardPower"},
            {Title, "cardTitle"},
            {Caption, "cardCaption"},
            {Connected, "cardConnected"},
            {Live, "cardLive"},
            {Warning, "cardWarning"}
        };
    }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : count(); }
    int count() const { return items_.size(); }
    int selected() const { return rowFor(current_); }
    QObject* current() const { return current_; }
    PowerController* currentController() const { return current_; }
    PowerController* cardAt(int index) const {
        if (index < 0 || index >= items_.size()) return nullptr;
        return items_[index];
    }
    bool authorized() const { return authorized_; }
    bool live() const {
        return std::any_of(items_.cbegin(), items_.cend(), [](const PowerController* c) { return c->isLive(); });
    }
    bool anyConnected() const {
        return std::any_of(items_.cbegin(), items_.cend(), [](const PowerController* c) { return c->isConnected(); });
    }
    bool anySharing() const { return sharingCard() != nullptr; }
    bool anyWarning() const {
        return std::any_of(items_.cbegin(), items_.cend(), [](const PowerController* c) { return c->hasWarning(); });
    }
    bool anyPending() const {
        return std::any_of(items_.cbegin(), items_.cend(), [](const PowerController* c) { return c->pending(); });
    }
    bool updateIdle() const {
        return worker_.state() == QProcess::NotRunning && !anyPending() && !live() && !anyWarning();
    }

    QVariant data(const QModelIndex& idx, int role) const override {
        if (!idx.isValid() || idx.row() < 0 || idx.row() >= count()) return {};
        auto* card = items_[idx.row()];
        const auto info = card->card();
        switch (role) {
        case Power: return QVariant::fromValue(static_cast<QObject*>(card));
        case Title: {
            const auto alias = info.value("alias").toString();
            return alias.isEmpty() ? info.value("address").toString() : alias;
        }
        case Caption: return info.value("label").toString();
        case Connected: return info.value("connected").toBool();
        case Live: return info.value("live").toBool();
        case Warning: return info.value("warning").toBool();
        default: return {};
        }
    }

    Q_INVOKABLE bool create() {
        if (count() >= MaxCards) return false;
        const int id = ++nextCardId_;
        int displayNum = 1;
        while (displayNum <= MaxCards &&
               std::any_of(items_.cbegin(), items_.cend(),
                           [displayNum](const PowerController* c) { return c->displayNumber() == displayNum; })) {
            ++displayNum;
        }
        const bool loadRecovery = !recoveryMarkerConsumed_;
        recoveryMarkerConsumed_ = true;
        auto* card = new PowerController(
            id, displayNum, settings_,
            [this](QJsonObject msg) { return sendToWorker(std::move(msg)); },
            [this]() { return worker_.state() == QProcess::Running; },
            [this](qint64 limit) { return worker_.bytesToWrite() > limit; },
            authorized_, loadRecovery, this);
        connect(card, &PowerController::changed, this, [this, card] { refreshCard(card); });
        connect(card, &PowerController::cardError, this, [this, card](const QString& message) { emit cardError(card, message); });
        connect(card, &PowerController::cardClosed, this, [this, card] { removeCard(card); });
        const int row = count();
        beginInsertRows({}, row, row);
        items_.append(card);
        endInsertRows();
        select(row);
        return true;
    }
    Q_INVOKABLE void select(int row) {
        if (row < 0 || row >= count()) return;
        current_ = items_[row];
        emit changed();
    }
    Q_INVOKABLE int indexOf(QObject* card) const { return rowFor(card); }

    Q_INVOKABLE QVariantMap cardInfo(QObject* owner) const {
        const int row = rowFor(owner);
        if (row < 0) return {};
        return items_[row]->card();
    }
    Q_INVOKABLE QString cardAction(QObject* owner, QString stamp, QString action, QString name = {}) {
        const int row = rowFor(owner);
        if (row < 0) return tr("电源连接已变化，请重试");
        return items_[row]->cardAction(std::move(stamp), std::move(action), std::move(name));
    }
    Q_INVOKABLE QVariantMap groupInfo() const {
        bool ready = true;
        bool anyLive = false;
        QJsonArray stamps;
        for (const auto* card : items_) {
            const auto info = card->card();
            ready &= info.value("close").toBool();
            anyLive |= info.value("live").toBool();
            stamps.append(info.value("stamp").toString());
        }
        return {
            {"stamp", QString::fromUtf8(QJsonDocument(stamps).toJson(QJsonDocument::Compact))},
            {"ready", ready},
            {"count", count()},
            {"live", anyLive}
        };
    }
    Q_INVOKABLE QString groupAction(bool disconnect) {
        if (!groupInfo().value("ready").toBool())
            return tr("电源连接已变化或正忙，请重试");
        const auto snapshot = items_;
        QString firstError;
        if (disconnect) {
            for (auto* card : snapshot) {
                if (!card->isLive()) continue;
                const auto err = card->cardAction(card->card().value("stamp").toString(), QStringLiteral("all"), {});
                if (!err.isEmpty() && firstError.isEmpty()) firstError = err;
            }
        } else if (!live()) {
            for (auto* card : snapshot) {
                const auto err = card->cardAction(card->card().value("stamp").toString(), QStringLiteral("close"), {});
                if (!err.isEmpty() && firstError.isEmpty()) firstError = err;
            }
        }
        return firstError;
    }

    void gateway(QJsonObject msg) {
        auto* hostCard = sharingCard();
        if (!authorized_ || !hostCard || worker_.state() != QProcess::Running || worker_.bytesToWrite() > 65536) {
            emit gatewayReply({
                {"reply", msg["seq"]},
                {"generation", msg["generation"]},
                {"result", QJsonObject{{"error", "Power unavailable"}}}
            });
            return;
        }
        msg["type"] = "gateway";
        msg["cardId"] = hostCard->cardId();
        sendToWorker(std::move(msg));
    }
    void unshare() {
        if (!authorized_) return;
        for (auto* card : items_) {
            if (card->isSharing()) card->unshare();
        }
    }

    PowerController* resolveCard(const QJsonObject& args = {}) const {
        if (args.contains(QStringLiteral("cardIndex")))
            return cardAt(args.value(QStringLiteral("cardIndex")).toInt(-1));
        if (current_ && (current_->isConnected() || items_.size() == 1))
            return current_;
        PowerController* soleConnected = nullptr;
        int connectedCount = 0;
        for (auto* card : items_) {
            if (card->isConnected()) {
                soleConnected = card;
                ++connectedCount;
            }
        }
        if (connectedCount == 1) return soleConnected;
        return current_;
    }
    QJsonObject mcpPowerContext() const {
        auto* card = resolveCard();
        return {
            {QStringLiteral("testUnlocked"), authorized_},
            {QStringLiteral("selectedChannels"), card ? card->selectedChannelsJson() : QJsonArray{}},
            {QStringLiteral("cardCount"), count()},
            {QStringLiteral("selectedCard"), selected()}
        };
    }
    QJsonObject powerSnapshotForAi(const QJsonObject& args = {}) const {
        QJsonArray cards;
        for (int i = 0; i < items_.size(); ++i) {
            auto* card = items_[i];
            const auto info = card->card();
            const auto st = card->state();
            cards.append(QJsonObject{
                {QStringLiteral("cardIndex"), i},
                {QStringLiteral("alias"), info.value("alias").toString()},
                {QStringLiteral("address"), info.value("address").toString()},
                {QStringLiteral("label"), info.value("label").toString()},
                {QStringLiteral("connected"), card->isConnected()},
                {QStringLiteral("remote"), card->remote()},
                {QStringLiteral("remoteHost"), st.value("remoteHost").toString()},
                {QStringLiteral("sharing"), card->isSharing()},
                {QStringLiteral("selectedChannels"), card->selectedChannelsJson()}
            });
        }
        auto* target = resolveCard(args);
        QJsonObject out;
        if (target) {
            out = target->powerSnapshotForAi();
        } else {
            out = QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("authorized"), authorized_},
                {QStringLiteral("testUnlocked"), authorized_},
                {QStringLiteral("connected"), false},
                {QStringLiteral("remote"), false},
                {QStringLiteral("remoteHost"), QString()},
                {QStringLiteral("connectionId"), QString()},
                {QStringLiteral("model"), QStringLiteral("IT6332A")},
                {QStringLiteral("identity"), QString()},
                {QStringLiteral("mode"), QString()},
                {QStringLiteral("channels"), QJsonArray{}},
                {QStringLiteral("selectedChannels"), QJsonArray{}},
                {QStringLiteral("recoveryBinding"), QJsonObject{{QStringLiteral("enabled"), false}}},
                {QStringLiteral("canControlOutput"), false},
                {QStringLiteral("pending"), false},
                {QStringLiteral("readbackStale"), false},
                {QStringLiteral("task"), QJsonObject{}},
                {QStringLiteral("error"), QString()},
                {QStringLiteral("notice"), QString()},
                {QStringLiteral("state"), QJsonObject{}},
                {QStringLiteral("hint"), authorized_
                    ? QStringLiteral("尚未打开电源卡片，请点击顶部“电源”新建并连接电源")
                    : QStringLiteral("电源未在本机解锁 Test，请先在电源页面输入密码解锁")}
            };
        }
        out[QStringLiteral("cardCount")] = count();
        out[QStringLiteral("selectedCard")] = selected();
        out[QStringLiteral("cardIndex")] = target ? rowFor(target) : -1;
        out[QStringLiteral("cards")] = cards;
        return out;
    }
    void submitAiPower(const QString& op, const QJsonObject& params, std::function<void(QJsonObject)> callback) {
        if (!callback) return;
        PowerController* target = nullptr;
        if (op == QStringLiteral("action") && !params.contains(QStringLiteral("cardIndex"))) {
            const QString id = params.value(QStringLiteral("id")).toString().trimmed();
            auto it = aiActionOwners_.find(id);
            if (it != aiActionOwners_.end() && it.value()) target = it.value();
        }
        if (!target) target = resolveCard(params);
        if (!target) {
            callback({{QStringLiteral("error"), authorized_ ? tr("尚未打开电源卡片") : tr("电源未在本机解锁 Test")}});
            return;
        }
        QPointer<PowerController> guard(target);
        target->submitAiPower(op, params, [this, op, guard, callback = std::move(callback)](QJsonObject res) {
            if (op == QStringLiteral("output") && guard) {
                const QString id = res.value(QStringLiteral("id")).toString();
                if (!id.isEmpty()) aiActionOwners_.insert(id, guard);
            }
            callback(std::move(res));
        });
    }

signals:
    void changed();
    void cardError(QObject* card, QString message);
    void gatewayReply(QJsonObject reply);
};
}

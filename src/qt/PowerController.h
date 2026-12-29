#pragma once
#include "PowerHostEntry.h"
#include "AuditStore.h"
#include <QClipboard>
#include <QCoreApplication>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <QPointer>
#include <QHash>
#include <functional>
#include "TerminalSession.h"
#include "PowerRulesFile.h"

namespace serialctl::qt {
class PowerController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(bool authorized READ authorized NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool remote READ remote NOTIFY changed)
    Q_PROPERTY(QVariantMap selfTest READ selfTest NOTIFY changed)
    Q_PROPERTY(QVariantMap keyword READ keyword NOTIFY changed)
    Q_PROPERTY(QVariantMap discovered READ discovered NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(QVariantMap card READ card NOTIFY changed)

    int cardId_ = 1;
    int displayNumber_ = 1;
    bool managed_ = false;
    std::function<bool(QJsonObject)> externalSender_;
    std::function<bool()> externalWorkerRunning_;
    std::function<bool(qint64)> externalBackpressured_;

    QProcess worker_;
    QTimer timer_;
    QJsonObject reply_;
    int inFlight_ = 0;
    bool submitting_ = false;
    QSettings* settings_;
    bool cardOpen_ = false, outputUnknown_ = false;
    unsigned cardGeneration_ = 0, cardSequence_ = 0;
    QString cardAlias_, cardRequest_, cardOperation_;
    QVariantList selectedChannels_;
    QJsonObject recoveryBinding_;
    int aiSeq_ = 0;
    QHash<int, std::function<void(QJsonObject)>> aiCallbacks_;

    bool workerRunning() const {
        if (managed_) return externalWorkerRunning_ && externalWorkerRunning_();
        return worker_.state() == QProcess::Running;
    }
    bool workerBackpressured(qint64 limit) const {
        if (managed_) return externalBackpressured_ && externalBackpressured_(limit);
        return worker_.bytesToWrite() > limit;
    }

    void loadPendingRecoveryMarker() {
        QStringList dirs;
        const QString envDir = qEnvironmentVariable("SERIALCTL_LOG_DIR");
        if (!envDir.isEmpty()) dirs << envDir;
        dirs << (QCoreApplication::applicationDirPath() + QStringLiteral("/logs"));
        for (const auto& dir : dirs) {
            QFile file(dir + QStringLiteral("/power-recovery.json"));
            if (!file.open(QIODevice::ReadOnly)) continue;
            const auto doc = QJsonDocument::fromJson(file.readAll());
            if (!doc.isObject()) continue;
            const auto marker = doc.object();
            if (!marker.value(QStringLiteral("unconfirmedPowerOff")).toBool()) continue;
            QJsonObject st{
                {QStringLiteral("connected"), false},
                {QStringLiteral("unconfirmedPowerOff"), true},
                {QStringLiteral("error"), tr("上次运行异常退出时电源仍处于活动状态，请核查硬件输出状态")}
            };
            if (marker.value(QStringLiteral("channels")).isArray())
                st[QStringLiteral("unconfirmedPowerOffChannels")] = marker.value(QStringLiteral("channels"));
            reply_ = {{QStringLiteral("state"), st}, {QStringLiteral("authorized"), false}};
            outputUnknown_ = true;
            return;
        }
    }

    bool cardLive() const { return remote() || reply_["state"].toObject()["connected"].toBool(); }
    void readCardResult(const QJsonObject& next) {
        const auto snapshot = next["state"].toObject();
        if (remote() && !next["remote"].toBool()) outputUnknown_ = true;
        if (snapshot["connected"].toBool() && !snapshot["readbackStale"].toBool()) outputUnknown_ = false;
        const auto result = next["cardResult"].toObject();
        if (cardRequest_.isEmpty() || result["request"].toString() != cardRequest_ || result["state"] == "pending") return;
        bool closedNow = false;
        if (result["state"] == "completed" && !next["remote"].toBool() && !snapshot["connected"].toBool()) {
            outputUnknown_ = remote() || cardOperation_ != "all" || snapshot["unconfirmedPowerOff"].toBool();
            if (cardOperation_ == "close") {
                cardOpen_ = false;
                closedNow = true;
            }
        } else emit cardError(next["notice"].toString(tr("电源断开未确认，请检查设备输出")));
        cardRequest_.clear();
        cardOperation_.clear();
        if (closedNow) emit cardClosed();
    }

    QPointer<TerminalSession> bound_;
    QMetaObject::Connection events_, stateChange_, destroyed_;
    QTimer prepareTimer_;
    QJsonObject task_;
    QVariantMap keyword_;
    unsigned token_ = 0;
    bool started_ = false;

    void release(const QString& reason, bool notify = true, bool finished = false) {
        if (!bound_ && task_.isEmpty()) return;
        prepareTimer_.stop();
        disconnect(events_);
        disconnect(stateChange_);
        disconnect(destroyed_);
        if (bound_) bound_->keywordRequest({{"cycle",finished ? "finish" : "cancel"},{"run",int(token_)}});
        if (notify && started_ && workerRunning())
            send({{"type","cycleReply"},{"run",int(token_)},{"ok",false}});
        bound_.clear();
        task_ = {};
        started_ = false;
        keyword_["active"] = false;
        keyword_["paused"] = false;
        keyword_["message"] = reason;
        emit changed();
    }
    void cycle(const QJsonObject& msg) {
        if (!bound_ || msg["run"].toInt() != int(token_)) return;
        if (msg["cycle"] == "cancel") return release(tr("关键词任务已取消"),false);
        if (msg["cycle"] == "finish") return release(tr("关键词任务已结束"),false,true);
        if (!bound_->keywordRequest(msg)) release(tr("关联终端不可用"));
    }
    void terminalReply(QJsonObject msg) {
        if (!bound_ || msg["run"].toInt() != int(token_)) return;
        if (msg.contains("audit")) {
            if (workerBackpressured(1024 * 1024)) return release(tr("关键词日志积压，停止任务"));
            msg["type"] = "cycleReply";
            send(msg);
            return;
        }
        if (!msg["ok"].toBool())
            return release(msg["error"].toString(tr("关联终端不可用，任务已取消")));
        if (msg["cycle"] == "prepare") {
            prepareTimer_.stop();
            if (!authorized() || remote() || state()["connectionId"] != task_["target"].toVariant())
                return release(tr("电源连接或权限已改变"));
            started_ = true;
            send(task_);
        } else if (msg["cycle"] != "resume") {
            send({{"type","cycleReply"},{"run",int(token_)},{"ok",true},
                  {"ticket",msg["ticket"]},{"done",msg["done"]},{"action",msg["action"]}});
        }
        QVariantMap next = keyword_;
        for (auto key : {"round","ready","timedOut","counts","paused"}) next[key] = msg[key].toVariant();
        if (next != keyword_) { keyword_ = next; emit changed(); }
    }

    void reset() {
        outputUnknown_ = outputUnknown_ || cardLive() || !cardRequest_.isEmpty();
        cardRequest_.clear();
        cardOperation_.clear();
        release(tr("电源组件已退出"),false);
        timer_.stop();
        inFlight_ = 0;
        submitting_ = false;
        reply_ = {{"notice", tr("电源组件不可用，授权已失效。请核对设备输出。")}};
        selectedChannels_.clear();
        recoveryBinding_ = {};
        auto callbacks = std::move(aiCallbacks_);
        aiCallbacks_.clear();
        for (auto it = callbacks.begin(); it != callbacks.end(); ++it)
            if (it.value()) it.value()({{QStringLiteral("error"), tr("电源组件已退出，操作结果未知")}});
        emit changed();
    }
    void send(QJsonObject msg) {
        const bool poll = msg["type"] == "poll";
        msg["cardId"] = cardId_;
        if (managed_) {
            if (poll && !workerRunning()) return;
            if (!externalSender_ || !externalSender_(msg)) {
                reset();
                return;
            }
        } else {
            if (worker_.state() == QProcess::NotRunning) {
                if (poll) return;
#ifdef SERIALCTL_QT_POWER_SIM
                const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-power-sim.exe";
#elif defined(SERIALCTL_QT_EMBEDDED_POWER_HOST)
                const auto exe = QCoreApplication::applicationFilePath();
#else
                const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-power.exe";
#endif
                auto env = QProcessEnvironment::systemEnvironment();
                AuditStore::attach(worker_,env,true);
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
            }
            auto data = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
            auto written = worker_.write(data);
            data.fill(0);
            if (written != data.size()) {
                reset();
                return;
            }
        }
        if (msg["type"] == "gateway" ||
            msg["type"] == "cycleReply" || msg["type"] == "aiOutput" || msg["type"] == "aiAction") return;
        ++inFlight_;
        if (!poll) {
            submitting_ = true;
            emit changed();
        }
    }
    void initTimers() {
        prepareTimer_.setSingleShot(true);
        connect(&prepareTimer_, &QTimer::timeout, this, [this] { release(tr("等待终端超时")); });
        connect(&timer_, &QTimer::timeout, this, [this] {
            if (!inFlight_) send({{"type","poll"}});
        });
    }
public:
    explicit PowerController(QSettings* settings = nullptr) : settings_(settings) {
        if (settings_) cardAlias_ = settings_->value("cards/power").toString();
        loadPendingRecoveryMarker();
        initTimers();
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) reset();
        });
        connect(&worker_, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, &PowerController::reset);
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto next = QJsonDocument::fromJson(worker_.readLine()).object();
                if (next.contains("auditCleared")) { AuditStore::ack(worker_,next["auditCleared"].toBool()); continue; }
                handleWorkerMessage(next);
            }
        });
    }
    PowerController(int cardId, int displayNumber, QSettings* settings,
                    std::function<bool(QJsonObject)> sender,
                    std::function<bool()> workerRunningFn,
                    std::function<bool(qint64)> backpressuredFn,
                    bool initialAuthorized,
                    bool loadRecoveryMarker,
                    QObject* parent = nullptr)
        : QObject(parent), cardId_(cardId), displayNumber_(displayNumber), managed_(true),
          externalSender_(std::move(sender)),
          externalWorkerRunning_(std::move(workerRunningFn)),
          externalBackpressured_(std::move(backpressuredFn)),
          settings_(settings), cardOpen_(true), cardGeneration_(1) {
        if (displayNumber_ == 1 && settings_) cardAlias_ = settings_->value("cards/power").toString();
        if (loadRecoveryMarker) loadPendingRecoveryMarker();
        if (initialAuthorized) reply_["authorized"] = true;
        initTimers();
    }
    ~PowerController() override {
        release({},false);
        timer_.stop();
        if (!managed_) {
            worker_.disconnect(this);
            worker_.closeWriteChannel();
            if (worker_.state() != QProcess::NotRunning) worker_.waitForFinished(-1);
        }
    }
    int cardId() const { return cardId_; }
    int displayNumber() const { return displayNumber_; }
    void handleWorkerReset() { reset(); }
    void syncAuthorized(bool value) {
        if (reply_.value("authorized").toBool() == value) return;
        reply_["authorized"] = value;
        if (!value) {
            selectedChannels_.clear();
            recoveryBinding_ = {};
            if (!cardLive() && !pending()) timer_.stop();
        }
        emit changed();
    }
    void handleWorkerMessage(const QJsonObject& next) {
        if (next.contains("cycle")) { cycle(next); return; }
        if (next.contains("aiReply")) {
            const int seq = next["aiReply"].toInt();
            auto it = aiCallbacks_.find(seq);
            if (it != aiCallbacks_.end()) {
                auto cb = std::move(it.value());
                aiCallbacks_.erase(it);
                if (cb) cb(next["result"].toObject());
            }
            return;
        }
        if (next.contains("reply")) {
            emit gatewayReply(next);
            return;
        }
        if (!next.contains("authorized")) return;
        const bool isSync = next.value("sync").toBool();
        if (!isSync && inFlight_ > 0) --inFlight_;
        const bool finished = !isSync && submitting_ && inFlight_ == 0;
        if (finished) submitting_ = false;
        if (started_ && !inFlight_ && next["run"].toInt() != int(token_))
            release(tr("关键词任务已停止或启动失败"),false);
        if (!next["authorized"].toBool() || !next["state"].toObject()["connected"].toBool()) {
            selectedChannels_.clear();
            recoveryBinding_ = {};
        }
        QJsonObject cleaned = next;
        cleaned.remove("sync");
        if (finished || cleaned != reply_) {
            readCardResult(cleaned);
            reply_ = cleaned;
            emit changed();
        }
        if (cardLive() || pending() || !cardRequest_.isEmpty()) timer_.start(350);
        else if (authorized()) timer_.start(managed_ ? 1200 : 350);
        else timer_.stop();
    }
    QVariantMap state() const { return reply_["state"].toObject().toVariantMap(); }
    bool authorized() const { return reply_["authorized"].toBool(); }
    bool isLive() const { return cardLive(); }
    bool isConnected() const { return authorized() && reply_["state"].toObject()["connected"].toBool(); }
    bool isSharing() const { return isConnected() && !remote() && !reply_["state"].toObject()["pairingCode"].toString().isEmpty(); }
    bool hasWarning() const {
        const auto snapshot = reply_["state"].toObject();
        return snapshot["unconfirmedPowerOff"].toBool() || snapshot["remoteLost"].toBool() || outputUnknown_;
    }
    QString defaultAddress() const {
        return displayNumber_ <= 1 ? QStringLiteral("IT6332A") : QStringLiteral("IT6332A · %1").arg(displayNumber_);
    }
    Q_INVOKABLE void setSelectedChannels(const QVariantList& channels) {
        QVariantList clean;
        for (const auto& v : channels) {
            const int ch = v.toInt();
            if (ch >= 1 && ch <= 3 && !clean.contains(ch)) clean.append(ch);
        }
        selectedChannels_ = clean;
    }
    Q_INVOKABLE void setRecoveryBinding(bool enabled, const QString& targetLabel, const QVariantList& channels) {
        if (!enabled || !authorized() || remote() || !reply_["state"].toObject()["connected"].toBool() ||
            targetLabel.trimmed().isEmpty() || channels.isEmpty()) {
            recoveryBinding_ = {};
            return;
        }
        QJsonArray arr;
        for (const auto& v : channels) {
            const int ch = v.toInt();
            if (ch >= 1 && ch <= 3 && !arr.contains(ch)) arr.append(ch);
        }
        if (arr.isEmpty()) {
            recoveryBinding_ = {};
            return;
        }
        const auto st = reply_["state"].toObject();
        recoveryBinding_ = {
            {QStringLiteral("enabled"), true},
            {QStringLiteral("label"), targetLabel.trimmed()},
            {QStringLiteral("channels"), arr},
            {QStringLiteral("identity"), st.value(QStringLiteral("identity")).toString()},
            {QStringLiteral("mode"), st.value(QStringLiteral("mode")).toString()},
            {QStringLiteral("minimumOffMs"), 10000}
        };
    }
    Q_INVOKABLE QVariantMap loadTaskDefaults() const {
        QVariantMap out{
            {QStringLiteral("onSeconds"), QStringLiteral("5")},
            {QStringLiteral("offSeconds"), QStringLiteral("5")},
            {QStringLiteral("count"), QStringLiteral("10")},
            {QStringLiteral("channels"), 1},
            {QStringLiteral("keywordEnabled"), false}
        };
        if (!settings_) return out;
        out[QStringLiteral("onSeconds")] = settings_->value(QStringLiteral("powerTask/onSeconds"), QStringLiteral("5")).toString();
        out[QStringLiteral("offSeconds")] = settings_->value(QStringLiteral("powerTask/offSeconds"), QStringLiteral("5")).toString();
        out[QStringLiteral("count")] = settings_->value(QStringLiteral("powerTask/count"), QStringLiteral("10")).toString();
        out[QStringLiteral("channels")] = settings_->value(QStringLiteral("powerTask/channels"), 1).toInt();
        out[QStringLiteral("keywordEnabled")] = settings_->value(QStringLiteral("powerTask/keywordEnabled"), false).toBool();
        const auto rulesJson = settings_->value(QStringLiteral("powerTask/keywords")).toByteArray();
        if (!rulesJson.isEmpty()) {
            const auto doc = QJsonDocument::fromJson(rulesJson);
            if (doc.isObject()) {
                const auto normalized = powerRules::normalize(doc.object());
                if (!normalized.isEmpty()) out[QStringLiteral("keywords")] = normalized.toVariantMap();
            }
        }
        return out;
    }
    Q_INVOKABLE void saveTaskDefaults(const QVariantMap& task) {
        if (!settings_) return;
        settings_->setValue(QStringLiteral("powerTask/onSeconds"), task.value(QStringLiteral("onSeconds"), QStringLiteral("5")).toString());
        settings_->setValue(QStringLiteral("powerTask/offSeconds"), task.value(QStringLiteral("offSeconds"), QStringLiteral("5")).toString());
        settings_->setValue(QStringLiteral("powerTask/count"), task.value(QStringLiteral("count"), QStringLiteral("10")).toString());
        settings_->setValue(QStringLiteral("powerTask/channels"), task.value(QStringLiteral("channels"), 0).toInt());
        settings_->setValue(QStringLiteral("powerTask/keywordEnabled"), task.value(QStringLiteral("keywordEnabled"), false).toBool());
        if (task.contains(QStringLiteral("keywords"))) {
            const auto normalized = powerRules::normalize(QJsonObject::fromVariantMap(task.value(QStringLiteral("keywords")).toMap()));
            if (!normalized.isEmpty())
                settings_->setValue(QStringLiteral("powerTask/keywords"), QJsonDocument(normalized).toJson(QJsonDocument::Compact));
        }
        settings_->sync();
    }
    Q_INVOKABLE QString saveTaskFile(const QVariantMap& task) {
        const auto path = QFileDialog::getSaveFileName(nullptr, tr("保存电源任务"), QStringLiteral("power-task.json"), tr("电源任务 (*.json)"));
        if (path.isEmpty()) return {};
        QJsonArray channels;
        for (const auto& v : task.value(QStringLiteral("channels")).toList()) {
            const int ch = v.toInt();
            if (ch >= 1 && ch <= 3 && !channels.contains(ch)) channels.append(ch);
        }
        QJsonObject fields{
            {QStringLiteral("70"), task.value(QStringLiteral("onSeconds"), QStringLiteral("5")).toString()},
            {QStringLiteral("71"), task.value(QStringLiteral("offSeconds"), QStringLiteral("5")).toString()},
            {QStringLiteral("72"), task.value(QStringLiteral("count"), QStringLiteral("10")).toString()}
        };
        const bool kwEnabled = task.value(QStringLiteral("keywordEnabled"), false).toBool();
        QJsonObject payload{
            {QStringLiteral("format"), QStringLiteral("SerialCtl.PowerTask.1")},
            {QStringLiteral("view"), 0},
            {QStringLiteral("channels"), channels},
            {QStringLiteral("fields"), fields},
            {QStringLiteral("keywordEnabled"), kwEnabled}
        };
        if (kwEnabled && task.contains(QStringLiteral("keywords"))) {
            const auto normalized = powerRules::normalize(QJsonObject::fromVariantMap(task.value(QStringLiteral("keywords")).toMap()));
            if (!normalized.isEmpty()) payload[QStringLiteral("keywords")] = normalized;
        }
        const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Indented);
        if (bytes.size() > 1024 * 1024) return tr("任务文件过大，无法保存");
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(bytes) != bytes.size() || !out.commit())
            return tr("无法保存任务文件");
        int mask = 0;
        for (const auto& v : channels) mask |= (1 << (v.toInt() - 1));
        QVariantMap defaults = task;
        defaults[QStringLiteral("channels")] = mask;
        saveTaskDefaults(defaults);
        return {};
    }
    Q_INVOKABLE QVariantMap loadTaskFile() {
        const auto path = QFileDialog::getOpenFileName(nullptr, tr("载入电源任务"), {}, tr("电源任务 (*.json)"));
        if (path.isEmpty()) return {};
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return {{QStringLiteral("error"), tr("无法读取任务文件")}};
        if (file.size() > 1024 * 1024) return {{QStringLiteral("error"), tr("任务文件过大")}};
        const auto doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject()) return {{QStringLiteral("error"), tr("任务格式不正确")}};
        const auto obj = doc.object();
        if (obj.value(QStringLiteral("format")).toString() != QStringLiteral("SerialCtl.PowerTask.1") ||
            !obj.value(QStringLiteral("channels")).isArray() || obj.value(QStringLiteral("channels")).toArray().size() > 3 ||
            !obj.value(QStringLiteral("fields")).isObject())
            return {{QStringLiteral("error"), tr("任务格式不正确")}};
        int mask = 0;
        for (const auto& v : obj.value(QStringLiteral("channels")).toArray()) {
            const int ch = v.toInt(-1);
            if (ch < 1 || ch > 3) return {{QStringLiteral("error"), tr("无效任务通道")}};
            mask |= (1 << (ch - 1));
        }
        const auto fields = obj.value(QStringLiteral("fields")).toObject();
        auto readField = [&](const char* key) -> QString {
            const auto val = fields.value(QString::fromLatin1(key));
            if (!val.isString()) return {};
            const auto text = val.toString();
            return text.size() <= 128 ? text : QString();
        };
        const QString onSec = readField("70");
        const QString offSec = readField("71");
        const QString cnt = readField("72");
        if (onSec.isEmpty() || offSec.isEmpty() || cnt.isEmpty())
            return {{QStringLiteral("error"), tr("无效任务字段")}};
        QVariantMap result{
            {QStringLiteral("ok"), true},
            {QStringLiteral("channels"), mask},
            {QStringLiteral("onSeconds"), onSec},
            {QStringLiteral("offSeconds"), offSec},
            {QStringLiteral("count"), cnt},
            {QStringLiteral("keywordEnabled"), obj.value(QStringLiteral("keywordEnabled")).toBool(obj.contains(QStringLiteral("keywords")))}
        };
        if (obj.contains(QStringLiteral("keywords")) && obj.value(QStringLiteral("keywords")).isObject()) {
            const auto normalized = powerRules::normalize(obj.value(QStringLiteral("keywords")).toObject());
            if (normalized.isEmpty()) return {{QStringLiteral("error"), tr("关键字配置格式不正确")}};
            result[QStringLiteral("keywords")] = normalized.toVariantMap();
        }
        saveTaskDefaults(result);
        return result;
    }
    QJsonArray selectedChannelsJson() const {
        QJsonArray arr;
        for (const auto& v : selectedChannels_) arr.append(v.toInt());
        return arr;
    }
    QJsonObject powerSnapshotForAi() const {
        const auto st = reply_["state"].toObject();
        const bool auth = authorized();
        const bool conn = auth && st["connected"].toBool();
        const auto selected = conn ? selectedChannelsJson() : QJsonArray{};
        QJsonObject out{
            {QStringLiteral("ok"), true},
            {QStringLiteral("authorized"), auth},
            {QStringLiteral("testUnlocked"), auth},
            {QStringLiteral("connected"), conn},
            {QStringLiteral("remote"), remote()},
            {QStringLiteral("remoteHost"), st.value(QStringLiteral("remoteHost")).toString()},
            {QStringLiteral("connectionId"), st.value(QStringLiteral("connectionId")).toString()},
            {QStringLiteral("model"), QStringLiteral("IT6332A")},
            {QStringLiteral("identity"), st.value(QStringLiteral("identity")).toString()},
            {QStringLiteral("mode"), st.value(QStringLiteral("mode")).toString()},
            {QStringLiteral("channels"), st.value(QStringLiteral("channels")).toArray()},
            {QStringLiteral("selectedChannels"), selected},
            {QStringLiteral("recoveryBinding"), conn && !remote() ? recoveryBinding_ : QJsonObject{{QStringLiteral("enabled"), false}}},
            {QStringLiteral("canControlOutput"), conn && !selected.isEmpty() && !pending() && !st.value(QStringLiteral("readbackStale")).toBool()},
            {QStringLiteral("pending"), pending()},
            {QStringLiteral("readbackStale"), st.value(QStringLiteral("readbackStale")).toBool()},
            {QStringLiteral("task"), st.value(QStringLiteral("task")).toObject()},
            {QStringLiteral("error"), st.value(QStringLiteral("error")).toString()},
            {QStringLiteral("notice"), notice()},
            {QStringLiteral("state"), st}
        };
        if (!auth)
            out[QStringLiteral("hint")] = QStringLiteral("电源未在本机解锁 Test，请先在电源页面输入密码解锁");
        else if (!conn)
            out[QStringLiteral("hint")] = remote()
                ? QStringLiteral("远程电源尚未完成连接或已断开")
                : QStringLiteral("电源未连接（支持本地串口或远程配对电源）");
        else if (selected.isEmpty())
            out[QStringLiteral("hint")] = QStringLiteral("电源已连接，但电源页面尚未勾选任何通道（CH1/CH2/CH3）；勾选后即可控制上下电");
        return out;
    }
    void submitAiPower(const QString& op, const QJsonObject& params, std::function<void(QJsonObject)> callback) {
        if (!callback) return;
        if (!workerRunning()) {
            callback({{QStringLiteral("error"), tr("电源未解锁或未连接")}});
            return;
        }
        if (op == QStringLiteral("output")) {
            if (!authorized()) {
                callback({{QStringLiteral("error"), tr("电源未在本机解锁 Test")}});
                return;
            }
            const auto st = reply_["state"].toObject();
            if (!st.value(QStringLiteral("connected")).toBool()) {
                callback({{QStringLiteral("error"), tr("电源设备未连接")}});
                return;
            }
            const auto channels = selectedChannelsJson();
            if (channels.isEmpty()) {
                callback({{QStringLiteral("error"), tr("电源页面当前未勾选任何通道（CH1/CH2/CH3）")}});
                return;
            }
            const bool enabled = params.value(QStringLiteral("enabled")).toBool();
            const bool isRemote = remote();
            const int seq = ++aiSeq_;
            aiCallbacks_.insert(seq, [callback = std::move(callback), enabled, channels, isRemote](QJsonObject res) {
                if (!res.contains(QStringLiteral("error"))) {
                    res[QStringLiteral("ok")] = true;
                    res[QStringLiteral("enabled")] = enabled;
                    res[QStringLiteral("channels")] = channels;
                    res[QStringLiteral("remote")] = isRemote;
                }
                callback(res);
            });
            QTimer::singleShot(6000, this, [this, seq] {
                auto it = aiCallbacks_.find(seq);
                if (it == aiCallbacks_.end()) return;
                auto cb = std::move(it.value());
                aiCallbacks_.erase(it);
                if (cb) cb({{QStringLiteral("error"), tr("电源控制响应超时，请核对设备输出")}});
            });
            send({
                {QStringLiteral("type"), QStringLiteral("aiOutput")},
                {QStringLiteral("seq"), seq},
                {QStringLiteral("enabled"), enabled},
                {QStringLiteral("channels"), channels},
                {QStringLiteral("target"), st.value(QStringLiteral("connectionId")).toString()},
                {QStringLiteral("expectedMode"), st.value(QStringLiteral("mode")).toString()},
                {QStringLiteral("source"), params.value(QStringLiteral("source")).toString(QStringLiteral("ai:desktop"))}
            });
            timer_.start(150);
            return;
        }
        if (op == QStringLiteral("action")) {
            const QString id = params.value(QStringLiteral("id")).toString().trimmed();
            if (id.isEmpty()) {
                callback({{QStringLiteral("error"), tr("缺少电源动作编号 id")}});
                return;
            }
            const int seq = ++aiSeq_;
            aiCallbacks_.insert(seq, std::move(callback));
            QTimer::singleShot(6000, this, [this, seq] {
                auto it = aiCallbacks_.find(seq);
                if (it == aiCallbacks_.end()) return;
                auto cb = std::move(it.value());
                aiCallbacks_.erase(it);
                if (cb) cb({{QStringLiteral("error"), tr("查询电源动作状态超时")}});
            });
            send({
                {QStringLiteral("type"), QStringLiteral("aiAction")},
                {QStringLiteral("seq"), seq},
                {QStringLiteral("id"), id}
            });
            return;
        }
        callback({{QStringLiteral("error"), tr("不支持的电源操作")}});
    }
    bool updateIdle() const { return !workerRunning() && !pending() && !cardLive() && !hasWarning(); }
    bool remote() const { return reply_["remote"].toBool(); }
    QVariantMap selfTest() const { return reply_["selfTest"].toObject().toVariantMap(); }
    bool pending() const { return reply_["selfTest"].toObject()["running"].toBool() || (bound_ && !started_) || submitting_ || reply_["pending"].toBool(); }
    QString notice() const { return reply_["notice"].toString(); }

    QVariantMap card() const {
        const auto snapshot = reply_["state"].toObject();
        const bool live = cardLive(), connected = snapshot["connected"].toBool();
        const bool warning = hasWarning();
        const bool changing = !cardRequest_.isEmpty();
        const bool ready = cardOpen_ && !changing && !pending() && !snapshot["task"].toObject()["running"].toBool();
        const auto host = snapshot["remoteHost"].toString();
        const auto port = snapshot["port"].toString();
        const auto stamp = QJsonDocument(QJsonArray{cardId_, int(cardGeneration_), snapshot["connectionId"], host,
                                                   remote(), connected, cardAlias_}).toJson(QJsonDocument::Compact);
        const auto label = changing ? tr("正在断开…") :
            snapshot["remoteLost"].toBool() && !connected ? tr("远程已断开 · %1").arg(host) :
            warning && !connected ? tr("断开 · 输出未确认") :
            remote() ? (connected ? tr("远程 · %1").arg(host) : tr("远程未连接 · %1").arg(host)) :
            connected ? (port.isEmpty() ? tr("已连接") : tr("本地 · %1").arg(port)) : tr("已断开");
        return {{"open",cardOpen_},{"stamp",cardOpen_ ? QString::fromUtf8(stamp) : QString{}},
                {"address",defaultAddress()},{"alias",cardAlias_},{"label",label},
                {"live",live},{"connected",connected},{"warning",warning},{"changing",changing},
                {"close",ready},{"rename",ready && (displayNumber_ > 1 || settings_)},{"disconnect",ready && live},
                {"reconnect",false}};
    }
    Q_INVOKABLE void openCard() {
        if (cardOpen_) return;
        ++cardGeneration_;
        cardOpen_ = true;
        emit changed();
    }
    Q_INVOKABLE QString cardAction(QString stamp, QString action, QString name = {}) {
        const auto info = card();
        const bool live = info.value("live").toBool();
        const auto permission = action == "all" ? (live ? "disconnect" : "close") : action;
        if ((action != "rename" && action != "close" && action != "disconnect" && action != "all") ||
            stamp.isEmpty() || stamp != info.value("stamp").toString() || !info.value(permission).toBool())
            return tr("电源连接状态已变化，或正被占用，请重试");
        if (action == "rename") {
            if (name.size() > 64 || name.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")))
                return tr("名称最多 64 个字符，不能包含控制字符");
            name = name.trimmed();
            if (displayNumber_ == 1 && settings_) {
                if (name.isEmpty()) settings_->remove("cards/power");
                else settings_->setValue("cards/power",name);
                settings_->sync();
                if (settings_->status() != QSettings::NoError) return tr("无法保存卡片名称");
            }
            cardAlias_ = name;
            emit changed();
        } else if (!live) {
            cardOpen_ = false;
            emit changed();
            emit cardClosed();
        } else {
            const auto snapshot = reply_["state"].toObject();
            cardRequest_ = QString::number(++cardSequence_);
            cardOperation_ = action;
            send({{"type","disconnect"},{"cardRequest",cardRequest_},{"target",snapshot["connectionId"].toString()},
                  {"remoteHost",snapshot["remoteHost"].toString()},{"paired",remote()},{"preserveOutputs",action != "all"}});
        }
        return {};
    }

    QVariantMap keyword() const { return keyword_; }
    QVariantMap discovered() const { return reply_["discovered"].toObject().toVariantMap(); }
    Q_INVOKABLE QVariantMap importRules() {
        const auto path = QFileDialog::getOpenFileName(nullptr,tr("导入关键词规则"),{},tr("规则 (*.json)"));
        if (path.isEmpty()) return {};
        const auto rules = powerRules::load(path);
        return rules.isEmpty() ? QVariantMap{{"error",tr("规则无效、超过 1 MB 或无法读取")}} : rules;
    }
    Q_INVOKABLE QString exportRules(const QVariantMap& config) {
        const auto path = QFileDialog::getSaveFileName(nullptr,tr("导出关键词规则"),"power-keywords.json",tr("规则 (*.json)"));
        if (path.isEmpty()) return {};
        return powerRules::save(path,config) ? tr("已导出规则") : tr("规则无效、超过 1 MB 或无法保存");
    }
    Q_INVOKABLE void clearKeywordResult() {
        if (bound_) return;
        keyword_.clear();
        emit changed();
    }
    Q_INVOKABLE void startKeywords(TerminalSession* target, QVariantMap command, QVariantMap config) {
        if (!authorized() || remote() || pending() || bound_) return;
        if (!target || !target->connected()) {
            keyword_ = {{"message",tr("请先选择已连接的终端")}};
            emit changed();
            return;
        }
        const auto rules = powerRules::normalize(QJsonObject::fromVariantMap(config));
        if (rules.isEmpty()) {
            keyword_ = {{"message",tr("规则格式错误，请核对单行内容、时间及规则数量")}};
            emit changed();
            return;
        }
        ++token_;
        task_ = QJsonObject::fromVariantMap(command);
        task_["type"] = "task";
        task_["run"] = int(token_);
        task_["target"] = state()["connectionId"].toString();
        task_["expectedMode"] = state()["mode"].toString();
        bound_ = target;
        keyword_ = {{"active",true},{"target",target->address()}};
        events_ = connect(target,&TerminalSession::keywordMessage,this,&PowerController::terminalReply);
        stateChange_ = connect(target,&TerminalSession::stateChanged,this,[this] {
            if (!bound_ || !bound_->connected()) release(tr("关联终端断开，任务已取消"));
        });
        destroyed_ = connect(target,&QObject::destroyed,this,[this] { release(tr("关联终端已关闭")); });
        prepareTimer_.start(3000);
        if (!target->keywordRequest({{"cycle","prepare"},{"run",int(token_)},{"target",target->address()},
                                     {"config",rules}}))
            return release(tr("规则过大或终端繁忙"));
        emit changed();
    }
    Q_INVOKABLE void resumeKeywords() {
        if (bound_ && started_) bound_->keywordRequest({{"cycle","resume"},{"run",int(token_)}});
    }
    void gateway(QJsonObject msg) {
        if (!authorized() || !state().contains("pairingCode") ||
            !workerRunning() || workerBackpressured(65536)) {
            emit gatewayReply({{"reply",msg["seq"]},{"generation",msg["generation"]},
                               {"result",QJsonObject{{"error","Power unavailable"}}}});
            return;
        }
        msg["type"] = "gateway";
        send(msg);
    }
    void unshare() {
        if (authorized()) send({{"type","unshare"}});
    }
    Q_INVOKABLE void submit(QVariantMap command) {
        const QString op = command.value("type").toString();
        if (!authorized() && op != "unlock") return;
        if (pending() && op != "stop" && op != "unshare" && op != "lock" && op != "disconnect" &&
            !(op == "output" && command.value("enabled") == false)) return;
        if (op == "lock" || op == "disconnect" || op == "stop" ||
            (op == "output" && !command.value("enabled").toBool())) release(tr("操作已停止"));
        send(QJsonObject::fromVariantMap(command));
    }
    Q_INVOKABLE void copyPairingCode() const {
        const auto code = reply_["state"].toObject()["pairingCode"].toString();
        if (code.isEmpty()) return;
        if (qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
            if (auto* cb = QGuiApplication::clipboard()) cb->setText(code);
        }
    }
    Q_INVOKABLE void exportLog(bool csv) {
        if (!authorized() || remote() || pending()) return;
        auto path = QFileDialog::getSaveFileName(nullptr, tr("导出电源记录"),
                         csv ? "power.csv" : "power.log", csv ? "CSV (*.csv)" : "Log (*.log)");
        if (path.isEmpty()) return;
#ifndef Q_OS_WIN
        path = "Z:" + path.replace('/', '\\');
#endif
        submit({{"type","export"},{"path",QDir::toNativeSeparators(path)},{"csv",csv}});
    }
signals:
    void changed();
    void cardError(QString message);
    void cardClosed();
    void gatewayReply(QJsonObject reply);
};
}

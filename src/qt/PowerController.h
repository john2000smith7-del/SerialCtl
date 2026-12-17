#pragma once
#include "PowerHostEntry.h"
#include "AuditStore.h"
#include <QCoreApplication>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QPointer>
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
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(QVariantMap card READ card NOTIFY changed)

    QProcess worker_;
    QTimer timer_;
    QJsonObject reply_;
    int inFlight_ = 0;
    bool submitting_ = false;
    QSettings* settings_;
    bool cardOpen_ = false, outputUnknown_ = false;
    unsigned cardGeneration_ = 0, cardSequence_ = 0;
    QString cardAlias_, cardRequest_, cardOperation_;

    bool cardLive() const { return remote() || reply_["state"].toObject()["connected"].toBool(); }
    void readCardResult(const QJsonObject& next) {
        const auto snapshot = next["state"].toObject();
        if (remote() && !next["remote"].toBool()) outputUnknown_ = true;
        if (snapshot["connected"].toBool() && !snapshot["readbackStale"].toBool()) outputUnknown_ = false;
        const auto result = next["cardResult"].toObject();
        if (cardRequest_.isEmpty() || result["request"].toString() != cardRequest_ || result["state"] == "pending") return;
        if (result["state"] == "completed" && !next["remote"].toBool() && !snapshot["connected"].toBool()) {
            outputUnknown_ = remote() || cardOperation_ != "all" || snapshot["unconfirmedPowerOff"].toBool();
            if (cardOperation_ == "close") cardOpen_ = false;
        } else emit cardError(next["notice"].toString(tr("电源断开未确认，请检查设备输出")));
        cardRequest_.clear();
        cardOperation_.clear();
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
        if (notify && started_ && worker_.state() == QProcess::Running)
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
            if (worker_.bytesToWrite() > 1024 * 1024) return release(tr("关键词日志积压，停止任务"));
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
        emit boardMessage({{"running",false},{"bound",false},{"notice",tr("测试组件已退出，请重连构建服务器")}});
        release(tr("电源组件已退出"),false);
        timer_.stop();
        inFlight_ = 0;
        submitting_ = false;
        reply_ = {{"notice", tr("电源组件不可用，授权已失效。请核对设备输出。")}};
        emit changed();
    }
    void send(QJsonObject msg) {
        const bool poll = msg["type"] == "poll";
        if (worker_.state() == QProcess::NotRunning) {
            if (poll) return;
#ifdef SERIALCTL_QT_BOARD_FIXTURE
            const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-board-fixture.exe";
#elif defined(SERIALCTL_QT_POWER_SIM)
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
        auto written=worker_.write(data);
        data.fill(0);
        if (written != data.size()) {
            reset();
            return;
        }
        if (msg["type"] == "boardWire" || msg["type"] == "board" || msg["type"] == "gateway" || msg["type"] == "cycleReply") return;
        ++inFlight_;
        if (!poll) {
            submitting_ = true;
            emit changed();
        }
    }
public:
    bool boardWire(QJsonObject msg) {
        if (worker_.state()!=QProcess::Running || worker_.bytesToWrite()>2*1024*1024) return false;
        msg["type"]="boardWire";
        send(msg);
        return true;
    }
    void sendBoard(QJsonObject msg) { msg["type"]="board"; send(msg); }
    explicit PowerController(QSettings* settings = nullptr) : settings_(settings) {
        if (settings_) cardAlias_ = settings_->value("cards/power").toString();
        prepareTimer_.setSingleShot(true);
        connect(&prepareTimer_, &QTimer::timeout, this, [this] { release(tr("等待终端超时")); });
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) reset();
        });
        connect(&worker_, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, &PowerController::reset);
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto next = QJsonDocument::fromJson(worker_.readLine()).object();
                if (next.contains("auditCleared")) { AuditStore::ack(worker_,next["auditCleared"].toBool()); continue; }
                if (next.contains("boardWire")) { emit wireRequest(next["boardWire"].toObject()); continue; }
                if (next.contains("board")) { emit boardMessage(next["board"].toObject()); continue; }
                if (next.contains("cycle")) { cycle(next); continue; }
                if (next.contains("reply")) {
                    emit gatewayReply(next);
                    continue;
                }
                if (!next.contains("authorized")) continue;
                if (inFlight_ > 0) --inFlight_;
                const bool finished = submitting_ && inFlight_ == 0;
                if (finished) submitting_ = false;
                if (started_ && !inFlight_ && next["run"].toInt() != int(token_))
                    release(tr("关键词任务已停止或启动失败"),false);
                if (finished || next != reply_) {
                    readCardResult(next);
                    reply_ = next;
                    emit changed();
                }
                if (authorized() || pending() || cardLive()) timer_.start(350);
                else timer_.stop();
            }
        });
        connect(&timer_, &QTimer::timeout, this, [this] {
            if (!inFlight_) send({{"type","poll"}});
        });
    }
    ~PowerController() override {
        release({},false);
        worker_.disconnect(this);
        worker_.closeWriteChannel();
        if (worker_.state() != QProcess::NotRunning) worker_.waitForFinished(-1);
    }
    QVariantMap state() const { return reply_["state"].toObject().toVariantMap(); }
    bool authorized() const { return reply_["authorized"].toBool(); }
    bool updateIdle() const { return worker_.state()==QProcess::NotRunning && !pending() && !cardLive() &&
        !card()["warning"].toBool(); }
    bool remote() const { return reply_["remote"].toBool(); }
    QVariantMap selfTest() const { return reply_["selfTest"].toObject().toVariantMap(); }
    bool pending() const { return reply_["selfTest"].toObject()["running"].toBool() || (bound_ && !started_) || submitting_ || reply_["pending"].toBool(); }
    QString notice() const { return reply_["notice"].toString(); }

    QVariantMap card() const {
        const auto snapshot = reply_["state"].toObject();
        const bool live = cardLive(), connected = snapshot["connected"].toBool();
        const bool warning = snapshot["unconfirmedPowerOff"].toBool() || snapshot["remoteLost"].toBool() || outputUnknown_;
        const bool changing = !cardRequest_.isEmpty();
        const bool ready = cardOpen_ && !changing && !pending() && !snapshot["task"].toObject()["running"].toBool();
        const auto host = snapshot["remoteHost"].toString();
        const auto stamp = QJsonDocument(QJsonArray{int(cardGeneration_), snapshot["connectionId"], host,
                                                   remote(), connected, cardAlias_}).toJson(QJsonDocument::Compact);
        const auto label = changing ? tr("正在断开…") : warning && !connected ? tr("断开 · 输出未确认") :
            remote() ? (connected ? tr("远程 · %1").arg(host) : tr("远程未连接 · %1").arg(host)) :
            connected ? tr("已连接") : tr("已断开");
        return {{"open",cardOpen_},{"stamp",cardOpen_ ? QString::fromUtf8(stamp) : QString{}},
                {"address",QStringLiteral("IT6332A")},{"alias",cardAlias_},{"label",label},
                {"live",live},{"connected",connected},{"warning",warning},{"changing",changing},
                {"close",ready},{"rename",ready && settings_},{"disconnect",ready && live}};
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
            if (name.isEmpty()) settings_->remove("cards/power");
            else settings_->setValue("cards/power",name);
            settings_->sync();
            if (settings_->status() != QSettings::NoError) return tr("无法保存卡片名称");
            cardAlias_ = name;
            emit changed();
        } else if (!live) {
            cardOpen_ = false;
            emit changed();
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
            worker_.state() != QProcess::Running || worker_.bytesToWrite() > 65536) {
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
    void gatewayReply(QJsonObject reply);
    void wireRequest(QJsonObject request);
    void boardMessage(QJsonObject reply);
};
}

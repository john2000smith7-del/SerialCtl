#pragma once
#include <QCoreApplication>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

namespace serialctl::qt {
class PowerController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(bool authorized READ authorized NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool remote READ remote NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)

    QProcess worker_;
    QTimer timer_;
    QJsonObject reply_;
    int inFlight_ = 0;
    bool submitting_ = false;

    void reset() {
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
            const auto exe = QCoreApplication::applicationDirPath() + "/serialctl-power.exe";
#ifdef Q_OS_WIN
            worker_.start(exe, QStringList{});
#else
            worker_.start(qEnvironmentVariable("SERIALCTL_WINE"), {exe});
#endif
        }
        auto data = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        if (worker_.write(data) != data.size()) {
            reset();
            return;
        }
        if (msg["type"] == "gateway") return;
        ++inFlight_;
        if (!poll) {
            submitting_ = true;
            emit changed();
        }
    }
public:
    PowerController() {
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) reset();
        });
        connect(&worker_, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, &PowerController::reset);
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto next = QJsonDocument::fromJson(worker_.readLine()).object();
                if (next.contains("reply")) {
                    emit gatewayReply(next);
                    continue;
                }
                if (!next.contains("authorized")) continue;
                if (inFlight_ > 0) --inFlight_;
                const bool finished = submitting_ && inFlight_ == 0;
                if (finished) submitting_ = false;
                if (finished || next != reply_) {
                    reply_ = next;
                    emit changed();
                }
                if (authorized()) timer_.start(350);
                else timer_.stop();
            }
        });
        connect(&timer_, &QTimer::timeout, this, [this] {
            if (!inFlight_) send({{"type","poll"}});
        });
    }
    ~PowerController() override {
        worker_.disconnect(this);
        worker_.closeWriteChannel();
        if (worker_.state() != QProcess::NotRunning) worker_.waitForFinished(-1);
    }
    QVariantMap state() const { return reply_["state"].toObject().toVariantMap(); }
    bool authorized() const { return reply_["authorized"].toBool(); }
    bool remote() const { return reply_["remote"].toBool(); }
    bool pending() const { return submitting_ || reply_["pending"].toBool(); }
    QString notice() const { return reply_["notice"].toString(); }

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
    void gatewayReply(QJsonObject reply);
};
}

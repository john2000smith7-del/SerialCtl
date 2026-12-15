#pragma once
#include "AuditStore.h"
#include "SessionList.h"
#include <QJsonArray>
#include <QJsonDocument>

namespace serialctl::qt {
class McpController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int port READ port NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY changed)
    Q_PROPERTY(int sessionCount READ sessionCount NOTIFY changed)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    SessionList& sessions_;
    QProcess worker_;
    QTimer deadline_;
    int port_ = 0, nextId_ = 0;
    bool stopping_ = false;
    int sessionCount_ = 0;
    QString status_;
    QByteArray last_;
    void publish() {
        if (!port_ || stopping_) return;
        QJsonArray rows;
        for (int row=0; row<sessions_.rowCount(); ++row) {
            auto* item = sessions_.data(sessions_.index(row),Qt::UserRole).value<TerminalSession*>();
            if (!item || item->address().isEmpty()) continue;
            if (!item->property("mcpId").isValid()) item->setProperty("mcpId",++nextId_);
            rows.append(item->mcpSummary(item->property("mcpId").toInt()));
        }
        auto data = QJsonDocument(rows).toJson(QJsonDocument::Compact) + '\n';
        if (data!=last_) {
            if (worker_.write(data)!=data.size()) { stop(); return; }
            last_ = data;
            if (sessionCount_ != rows.size()) {
                sessionCount_ = rows.size();
                emit changed();
            }
        }
    }
public:
    explicit McpController(SessionList& sessions) : sessions_(sessions) {
        connect(&sessions_,&SessionList::availabilityChanged,this,&McpController::publish);
        connect(&sessions_,&SessionList::rowsRemoved,this,&McpController::publish);
        connect(&sessions_,&SessionList::modelReset,this,&McpController::publish);
        deadline_.setSingleShot(true);
        connect(&deadline_,&QTimer::timeout,this,[this]{ worker_.kill(); });
        connect(&worker_,&QProcess::readyReadStandardOutput,this,[this] {
            while (worker_.canReadLine()) {
                const auto message = QJsonDocument::fromJson(worker_.readLine()).object();
                if (message.contains("auditCleared")) {
                    AuditStore::ack(worker_,message["auditCleared"].toBool());
                    continue;
                }
                if (stopping_ || !active() || !message.contains("port")) continue;
                deadline_.stop();
                port_ = message["port"].toInt();
                status_ = tr("运行中");
                publish();
                emit changed();
            }
        });
        connect(&worker_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
            if (error==QProcess::FailedToStart) {
                deadline_.stop();
                stopping_ = false;
                status_ = tr("无法启动 MCP 助手");
                emit changed();
            }
        });
        connect(&worker_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code) {
            deadline_.stop();
            port_ = sessionCount_ = 0;
            last_.clear();
            status_ = stopping_ ? tr("已停止") : code==3 ? tr("监听失败，请检查端口是否占用") : tr("MCP 助手已退出");
            stopping_ = false;
            emit changed();
        });
    }
    ~McpController() override {
        stop();
        if (active() && !worker_.waitForFinished(2000)) { worker_.kill(); worker_.waitForFinished(1000); }
    }
    int port() const { return port_; }
    bool active() const { return worker_.state()!=QProcess::NotRunning; }
    bool stopping() const { return stopping_; }
    int sessionCount() const { return sessionCount_; }
    QString endpoint() const {
        return port_ && !stopping_ ? QString("http://127.0.0.1:%1/mcp").arg(port_) : QString();
    }
    QString status() const { return status_; }
    Q_INVOKABLE void start(int port) {
        if (active() || port<0 || port>65535) return;
        auto env = QProcessEnvironment::systemEnvironment();
        AuditStore::attach(worker_,env,true);
        worker_.setProcessEnvironment(env);
        status_ = tr("正在启动…");
        last_.clear();
        deadline_.start(10000);
        TerminalSession::launch(worker_,{"--mcp-readonly",QString::number(port)});
        emit changed();
    }
    Q_INVOKABLE void stop() {
        if (!active() || stopping_) return;
        stopping_ = true;
        status_ = tr("正在停止…");
        worker_.closeWriteChannel();
        deadline_.start(2500);
        emit changed();
    }
signals:
    void changed();
};
}

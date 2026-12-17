#pragma once
#include "AuditStore.h"
#include "SessionList.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QSettings>

namespace serialctl::qt {
class McpController : public QObject {
    Q_OBJECT
    Q_PROPERTY(int port READ port NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY changed)
    Q_PROPERTY(int sessionCount READ sessionCount NOTIFY changed)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString preferredAddress READ preferredAddress NOTIFY changed)
    Q_PROPERTY(int preferredPort READ preferredPort NOTIFY changed)
    SessionList& sessions_;
    QSettings* settings_;
    QProcess worker_;
    QTimer deadline_;
    int port_ = 0, nextId_ = 0;
    bool stopping_ = false;
    int sessionCount_ = 0;
    QString status_;
    QString bindIp_;
    QString preferredAddress_ = QStringLiteral("127.0.0.1");
    int preferredPort_=7080, requestedPort_=7080;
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
    explicit McpController(SessionList& sessions,QSettings* settings=nullptr) : sessions_(sessions),settings_(settings) {
        if (settings_) {
            const auto address=settings_->value("mcp/bindAddress").toString();
            if (interfaces().contains(address)) preferredAddress_=address;
            bool valid=false;
            const int port=settings_->value("mcp/port",7080).toInt(&valid);
            if (valid && port>=0 && port<=65535) preferredPort_=port;
        }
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
                const int announced=message["port"].toInt();
                if (stopping_ || !active() || port_ || announced<=0 || announced>65535 ||
                    (requestedPort_ && announced!=requestedPort_)) continue;
                deadline_.stop();
                port_ = announced;
                preferredAddress_=bindIp_;
                preferredPort_=requestedPort_;
                status_ = tr("运行中");
                if (settings_) {
                    settings_->setValue("mcp/bindAddress",preferredAddress_);
                    settings_->setValue("mcp/port",preferredPort_);
                    settings_->sync();
                }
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
        return port_ && !stopping_ ? QString("http://%1:%2/mcp").arg(bindIp_).arg(port_) : QString();
    }
    QString status() const { return status_; }
    QString preferredAddress() const { return preferredAddress_; }
    int preferredPort() const { return preferredPort_; }
    Q_INVOKABLE QStringList interfaces() const {
        QStringList list{"127.0.0.1"};
        for (const auto& iface:QNetworkInterface::allInterfaces()) {
            if (!(iface.flags() & QNetworkInterface::IsUp)) continue;
            for (const auto& entry:iface.addressEntries()) {
                const auto ip=entry.ip();
                if (ip.protocol()==QAbstractSocket::IPv4Protocol && ip.toIPv4Address() && !ip.isLoopback() &&
                    !ip.isMulticast() && ip!=QHostAddress::Broadcast && !list.contains(ip.toString())) list.append(ip.toString());
            }
        }
        return list;
    }
    Q_INVOKABLE void start(int port,QString address=QStringLiteral("127.0.0.1"),QString token={}) {
        if (active() || port<0 || port>65535) return;
        const bool local=address=="127.0.0.1";
        if (!interfaces().contains(address) || (!local && !token.contains(QRegularExpression("\\A[A-Za-z0-9._~-]{16,128}\\z")))) {
            status_=tr("监听地址或访问令牌无效");
            emit changed();
            return;
        }
        bindIp_=address;
        requestedPort_=port;
        auto env = QProcessEnvironment::systemEnvironment();
        AuditStore::attach(worker_,env,true);
        worker_.setProcessEnvironment(env);
        status_ = tr("正在启动…");
        last_.clear();
        deadline_.start(10000);
        TerminalSession::launch(worker_,{"--mcp-readonly",QString::number(port),address});
        auto initial=local ? QByteArray("\n") : token.toLatin1()+'\n';
        if (worker_.write(initial)!=initial.size()) stop();
        initial.fill(0);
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

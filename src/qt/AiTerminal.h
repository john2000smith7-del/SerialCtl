#pragma once
#include "TerminalSession.h"
#include <QPointer>
#include <QJsonObject>
#include <QUuid>
#include <QTimer>
#include <QDeadlineTimer>

namespace serialctl::qt {
// Permissions last for one turn. Never resolve a requested id against the
// current UI selection, including after a disconnect/reconnect of the same tab.
class AiTerminal : public QObject {
    Q_OBJECT
    QPointer<TerminalSession> target_;
    QMetaObject::Connection receive_, state_, destroyed_;
    const QString instance_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    int session_ = 0, sequence_ = 0;
    bool write_ = false, waiting_ = false;
    QJsonValue pending_;
    QTimer timer_, poll_;
    QDeadlineTimer deadline_;
    QJsonObject frame_;
    bool observing_ = false;

    void issue() {
        frame_["seq"]=++sequence_;
        if (!target_ || !target_->deviceRequest(frame_))
            fail(tr("终端正在执行其他任务或已断开"));
    }

    void reply(QJsonValue result, bool success) {
        if (!waiting_) return;
        waiting_=false;
        timer_.stop();
        poll_.stop();
        frame_={};
        auto id=pending_;
        pending_={};
        emit finished(id,result,success);
    }
    void fail(const QString& text) { reply(QJsonObject{{"error",text}},false); }
public:
    AiTerminal() {
        timer_.setSingleShot(true);
        poll_.setSingleShot(true);
        connect(&poll_,&QTimer::timeout,this,[this]{ if (waiting_) issue(); });
        connect(&timer_,&QTimer::timeout,this,[this]{ fail(tr("终端未及时确认，执行结果未知，不能自动重试")); });
    }
    void release() {
        if (target_ && target_->connected() && session_ > 0) {
            target_->deviceRequest({{"method", QStringLiteral("release")},
                                    {"args", QJsonObject{{QStringLiteral("sessionId"), id()}}},
                                    {"session", session_},
                                    {"instance", instance_},
                                    {"name", target_->address()},
                                    {"noReply", true}});
        }
        disconnect(receive_);
        disconnect(state_);
        disconnect(destroyed_);
        target_.clear();
        write_=false;
        fail(tr("终端授权已失效，不会转发给其他会话"));
    }
    QString id() const { return "session-"+QString::number(session_); }
    TerminalSession* target() const { return target_; }
    bool writable() const { return write_; }
    QString label() const {
        return target_ ? (write_ ? tr("读写 · ") : tr("只读 · "))+target_->address() : QString();
    }
    void bind(TerminalSession* target,bool write,int sessionId = 0) {
        release();
        if (!target || !target->connected()) return;
        target_=target;
        if (sessionId > 0) session_ = sessionId;
        else ++session_;
        write_=write;
        state_=connect(target,&TerminalSession::stateChanged,this,[this] {
            if (!target_ || !target_->connected()) { release(); emit revoked(); }
        });
        destroyed_=connect(target,&QObject::destroyed,this,[this]{ release(); emit revoked(); });
        receive_=connect(target,&TerminalSession::deviceMessage,this,[this](QJsonObject msg){
            if (!waiting_ || msg["seq"].toInt()!=sequence_) return;
            const auto result=msg["result"];
            const auto data=result.toObject();
            const bool ok=!result.isUndefined() && !result.isNull() && !data.contains("error");
            if (observing_ && ok && !deadline_.hasExpired()) {
                auto args=frame_["args"].toObject();
                if (!args.contains("after")) {
                    args["after"]=data["cursor"];
                    frame_["args"]=args;
                }
                const bool hasNew = data["cursor"].toDouble() > args["after"].toDouble();
                const int idleMs = data["lastOutputAgeMs"].toInt(0);
                const bool promptReady = data["promptDetected"].toBool() && idleMs >= 150;
                const bool bootEnded = data["bootEntered"].toBool() || data["bootState"].toString() == QStringLiteral("failed");
                const bool largeStreamChunk = data["bytes"].toInt(0) >= 4096;
                const bool settled = hasNew && (promptReady || idleMs >= 600 || largeStreamChunk);
                if (!settled && !bootEnded) {
                    poll_.start(120);
                    return;
                }
            }
            reply(result,ok);
        });
    }
    void dispatch(const QJsonObject& event, const QString& mismatchHint = {}) {
        auto request=event["requestId"];
        auto reject=[&](const QString& reason) {
            emit finished(request,QJsonObject{{"error",reason}},false);
        };
        if (!target_ || !target_->connected()) return reject(tr("本轮无可用的终端授权"));
        const auto tool=event["tool"].toString();
        const auto method=tool.mid(10);
        if (!tool.startsWith("serialctl_") || !event["arguments"].isObject())
            return reject(tr("当前对话不支持此工具"));
        auto args=event["arguments"].toObject();
        const bool read = method == "sessions" || method == "read" || method == "screen" ||
                          method == "observe" || method == "boot_status";
        const bool writeAllowed = method == "key" || method == "text" || method == "command" ||
                                  method == "boot_enter" || method == "boot_stop" || method == "boot_arm";
        if (!read && (!write_ || !writeAllowed))
            return reject(tr("本轮未授权此操作"));
        if (method!="sessions" && args["sessionId"].toString()!=id())
            return reject(mismatchHint.isEmpty() ? tr("请求的终端与本轮授权不符") : mismatchHint);
        if (waiting_) return reject(tr("上一条终端请求尚未确认"));
        pending_=request;
        waiting_=true;
        observing_=method=="observe";
        const int duration=observing_ ? 1000*qBound(1,args["seconds"].toInt(5),60) : 0;
        if (observing_) {
            deadline_=QDeadlineTimer(duration);
            args["lines"]=500;
        }
        timer_.start(duration+8000);
        frame_={{"method",observing_ ? QStringLiteral("read") : method},{"args",args},{"write",write_},
                {"session",session_},{"instance",instance_},{"name",target_->address()}};
        issue();
    }
signals:
    void revoked();
    void finished(QJsonValue id,QJsonValue result,bool success);
};
}

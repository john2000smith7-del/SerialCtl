#pragma once
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <QVector>
#include "AiHostProcess.h"

namespace serialctl::qt {
// Isolate filesystem operations from the native chat client's input loop.
// A worker only sees the folder selected for this turn and has no AI secret.
class AiWorkspace : public QObject {
    Q_OBJECT
    struct QueuedRequest {
        QJsonValue id;
        QByteArray line;
        int timeoutMs = 30000;
    };
    static constexpr int kMaxQueued = 64;
    QString root_;
    int level_=0;
    QProcess* worker_=nullptr;
    QTimer timer_;
    QJsonValue request_;
    bool pending_=false;
    QVector<QueuedRequest> queue_;

    void sendNext(QueuedRequest req) {
        pending_=true;
        request_=std::move(req.id);
        timer_.start(req.timeoutMs);
        if (!worker_) launch();
        if (worker_ && worker_->write(req.line)!=req.line.size()) fail(tr("工作区请求未完整提交"));
    }
    void reply(QJsonObject result) {
        if (!pending_) return;
        const auto finishedId=request_;
        request_={};
        pending_=false;
        timer_.stop();
        emit finished(finishedId,result,result["ok"].toBool());
        if (!pending_ && level_ && !root_.isEmpty() && !queue_.isEmpty()) {
            auto next=queue_.takeFirst();
            sendNext(std::move(next));
        }
    }
    void dispose(bool killRunning) {
        if (!worker_) return;
        auto* old=worker_;
        worker_=nullptr;
        old->disconnect(this);
        if (old->state()==QProcess::NotRunning) old->deleteLater();
        else {
            connect(old,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),old,&QObject::deleteLater);
            if (killRunning) old->kill();
            else old->closeWriteChannel();
        }
    }
    void fail(const QString& message) {
        const bool hadPending=pending_;
        const auto activeId=request_;
        auto remaining=std::move(queue_);
        queue_.clear();
        request_={};
        pending_=false;
        timer_.stop();
        dispose(hadPending);
        level_=0;
        root_.clear();
        const QJsonObject errorObj{{"ok",false},{"error",message}};
        if (hadPending) emit finished(activeId,errorObj,false);
        for (const auto& item : remaining) emit finished(item.id,errorObj,false);
    }
    void launch() {
        worker_=new QProcess(this);
        connect(worker_,&QProcess::readyReadStandardOutput,this,[this]{
            while (worker_ && worker_->canReadLine()) {
                const auto obj=QJsonDocument::fromJson(worker_->readLine()).object();
                if (pending_ && obj["event"]=="fileChanged") {
                    emit fileChanged(obj);
                    continue;
                }
                if (!obj.contains("ok")) return fail(tr("工作区响应无效，已撤销授权"));
                reply(obj);
            }
        });
        connect(worker_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError){
            fail(tr("工作区组件异常，操作结果未知，请核对文件"));
        });
        connect(worker_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{
            fail(tr("工作区组件已退出，操作结果未知，请核对文件"));
        });
        startAiHost(*worker_,{"--workspace"});
        const QJsonObject config{{"root",root_},{"readOnly",level_==1},{"allowExec",level_==3}};
        if (worker_) worker_->write(QJsonDocument(config).toJson(QJsonDocument::Compact)+'\n');
    }
public:
    AiWorkspace() {
        timer_.setSingleShot(true);
        connect(&timer_,&QTimer::timeout,this,[this]{ fail(tr("工作区操作超时，已撤销授权，请核对文件")); });
    }
    ~AiWorkspace() override {
        if (worker_) worker_->disconnect(this);
        for (auto* worker: findChildren<QProcess*>()) {
            if (worker->state()!=QProcess::NotRunning) { worker->kill(); worker->waitForFinished(1500); }
        }
    }
    void release() { fail(tr("本轮工作区授权已结束")); }
    void bind(const QString& root,int level) {
        release();
        root_=root;
        level_=level;
    }
    QString root() const { return level_ ? root_ : QString(); }
    int accessLevel() const { return level_; }
    QString label() const {
        if (!level_) return {};
        return (level_==1 ? tr("只读") : level_==2 ? tr("读写") : tr("读写和执行"))+" · "+root_;
    }
    void dispatch(const QJsonObject& event) {
        const auto id=event["requestId"];
        const auto name=event["tool"].toString();
        const auto args=event["arguments"];
        auto reject=[&](const QString& error) {
            emit finished(id,QJsonObject{{"ok",false},{"error",error}},false);
        };
        if (!level_ || root_.isEmpty()) return reject(tr("本轮未授权本地工作区"));
        if (!args.isObject() || !name.startsWith("mcp_workspace_")) return reject(tr("工作区请求无效"));
        auto method="workspace."+name.mid(14);
        if (method=="workspace.exec" && level_!=3) return reject(tr("本轮未授权执行命令"));
        auto line=QJsonDocument(QJsonObject{{"method",method},{"args",args}}).toJson(QJsonDocument::Compact)+'\n';
        if (line.size()>2*1024*1024) return reject(tr("工作区请求过大"));
        const int timeoutMs=method=="workspace.exec" ? 130000 : 30000;
        if (pending_) {
            if (queue_.size()>=kMaxQueued) return reject(tr("工作区请求队列已满，请稍后再试"));
            queue_.push_back({id,std::move(line),timeoutMs});
            return;
        }
        sendNext({id,std::move(line),timeoutMs});
    }
signals:
    void fileChanged(QJsonObject change);
    void finished(QJsonValue id,QJsonObject result,bool ok);
};
}

#pragma once
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

namespace serialctl::qt {
// Isolate filesystem operations from the native chat client's input loop.
// A worker only sees the folder selected for this turn and has no AI secret.
class AiWorkspace : public QObject {
    Q_OBJECT
    QString root_;
    int level_=0;
    QProcess* worker_=nullptr;
    QTimer timer_;
    QJsonValue request_;
    bool pending_=false;

    void reply(QJsonObject result) {
        if (!pending_) return;
        pending_=false;
        timer_.stop();
        emit finished(request_,result,result["ok"].toBool());
    }
    void dispose() {
        if (!worker_) return;
        auto* old=worker_;
        worker_=nullptr;
        old->disconnect(this);
        if (old->state()==QProcess::NotRunning) old->deleteLater();
        else {
            connect(old,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),old,&QObject::deleteLater);
            if (pending_) old->kill();
            else old->closeWriteChannel();
        }
    }
    void fail(const QString& message) {
        dispose();
        level_=0;
        root_.clear();
        reply({{"ok",false},{"error",message}});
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
        auto path=QCoreApplication::applicationDirPath()+"/serialctl-ai.exe";
#ifdef Q_OS_WIN
        worker_->start(path,QStringList{"--workspace"});
#else
        worker_->start(qEnvironmentVariable("SERIALCTL_WINE"),{path,"--workspace"});
#endif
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
        if (pending_) return reject(tr("请等待上一个工作区操作完成"));
        if (!args.isObject() || !name.startsWith("mcp_workspace_")) return reject(tr("工作区请求无效"));
        auto method="workspace."+name.mid(14);
        if (method=="workspace.exec" && level_!=3) return reject(tr("本轮未授权执行命令"));
        auto line=QJsonDocument(QJsonObject{{"method",method},{"args",args}}).toJson(QJsonDocument::Compact)+'\n';
        if (line.size()>2*1024*1024) return reject(tr("工作区请求过大"));
        pending_=true;
        request_=id;
        timer_.start(method=="workspace.exec" ? 130000 : 30000);
        if (!worker_) launch();
        if (worker_ && worker_->write(line)!=line.size()) fail(tr("工作区请求未完整提交"));
    }
signals:
    void fileChanged(QJsonObject change);
    void finished(QJsonValue id,QJsonObject result,bool ok);
};
}

#pragma once
#include <QCoreApplication>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

namespace serialctl::qt {
class WorkspacePractices : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString folder READ folder NOTIFY changed)
    Q_PROPERTY(QString content READ content NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(bool loaded READ loaded NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool remote READ remote NOTIFY changed)
    bool remote_=false;
    QProcess* job_=nullptr;
    QTimer timer_;
    QString folder_, content_, notice_, pending_;
    bool loaded_=false, undo_=false;

    void stop() {
        if (remote_) emit releaseRemote();
        timer_.stop();
        pending_.clear();
        loaded_=undo_=false;
        content_.clear();
        if (!job_) return;
        auto* p=job_;
        job_=nullptr;
        p->disconnect(this);
        connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),p,&QObject::deleteLater);
        if (p->state()==QProcess::NotRunning) p->deleteLater();
        else p->kill();
    }
    void fail() {
        stop();
        notice_=tr("文件助手未响应，请重新读取并核对文件内容");
        emit changed();
    }
    void request(QJsonObject data) {
        pending_=data["op"].toString();
        notice_=pending_=="load" ? tr("读取中…") : tr("正在更新 AGENTS.md…");
        timer_.start(20000);
        if (remote_) {
            data["root"]=folder_;
            emit changed();
            emit remoteRequest(data);
            return;
        }
        job_->write(QJsonDocument(data).toJson(QJsonDocument::Compact)+'\n');
        emit changed();
    }
    void receive() {
        if (!job_->canReadLine()) return;
        accept(QJsonDocument::fromJson(job_->readLine()).object());
    }
    void accept(const QJsonObject& reply) {
        if (!busy() || !reply["loaded"].isBool() || !reply["content"].isString() ||
            !reply["error"].isString()) return fail();
        timer_.stop();
        const auto op=pending_;
        pending_.clear();
        loaded_=reply["loaded"].toBool();
        undo_=reply["undo"].toBool();
        content_=reply["content"].toString();
        notice_=reply["error"].toString();
        if (!loaded_) {
            notice_+=tr("。请重新读取。");
            stop();
        } else if (notice_.isEmpty()) {
            if (op=="append") {
                notice_=tr("已写入。关闭窗口或重新读取后将无法撤销。");
                emit saved();
            } else if (op=="undo") notice_=tr("已撤销上次写入");
            else notice_=reply["exists"].toBool() ? tr("仅显示 SerialCtl 管理的经验区") :
                                                    tr("文件不存在，首次写入时将创建");
        }
        emit changed();
    }
public:
    bool remote() const { return remote_; }
    void loadRemote(const QString& folder) {
        if (busy()) return;
        stop();
        remote_=true;
        folder_=folder;
        request({{"op","load"}});
    }
    void remoteResult(const QJsonObject& result) {
        if (remote_ && busy()) accept(result);
    }
    void disconnectRemote() {
        if (!remote_) return;
        stop();
        folder_.clear();
        notice_=tr("远程项目已切换或断开，请重新选择。若正在写入，请核对文件。");
        emit changed();
    }
    WorkspacePractices() {
        timer_.setSingleShot(true);
        connect(&timer_,&QTimer::timeout,this,&WorkspacePractices::fail);
    }
    ~WorkspacePractices() override {
        remote_=false;
        stop();
        for (auto* p : findChildren<QProcess*>())
            if (p->state()!=QProcess::NotRunning) p->waitForFinished(1500);
    }
    QString folder() const { return folder_; }
    QString content() const { return content_; }
    QString notice() const { return notice_; }
    bool loaded() const { return loaded_; }
    bool canUndo() const { return undo_; }
    bool busy() const { return !pending_.isEmpty(); }
    Q_INVOKABLE void clear() {
        if (busy()) return;
        stop();
        remote_=false;
        folder_.clear();
        notice_.clear();
        emit changed();
    }
    Q_INVOKABLE void choose() {
        if (!busy()) load(QFileDialog::getExistingDirectory(nullptr,tr("选择项目经验所在的本地目录"),remote_ ? QString() : folder_));
    }
    Q_INVOKABLE void load(QString folder) {
        if (busy() || folder.isEmpty()) return;
        stop();
        remote_=false;
        folder_=folder;
        auto* p=job_=new QProcess(this);
        connect(p,&QProcess::readyReadStandardOutput,this,&WorkspacePractices::receive);
        connect(p,&QProcess::errorOccurred,this,[this](QProcess::ProcessError){ fail(); });
        connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{ fail(); });
        const auto helper=QCoreApplication::applicationDirPath()+"/serialctl-ai.exe";
#ifdef Q_OS_WIN
        p->start(helper,{"--practices"});
#else
        if (folder.startsWith('/')) folder="Z:"+folder.replace('/','\\');
        p->start(qEnvironmentVariable("SERIALCTL_WINE"),{helper,"--practices"});
#endif
        if (job_) request({{"op","load"},{"root",folder}});
    }
    Q_INVOKABLE void append(QString entry) {
        if (loaded_ && !busy()) request({{"op","append"},{"entry",entry}});
    }
    Q_INVOKABLE void undo() {
        if (undo_ && !busy()) request({{"op","undo"}});
    }
signals:
    void remoteRequest(QJsonObject data);
    void releaseRemote();
    void changed();
    void saved();
};
}

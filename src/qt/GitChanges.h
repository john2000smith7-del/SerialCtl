#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

namespace serialctl::qt {
class GitChanges : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList entries READ entries NOTIFY updated)
    Q_PROPERTY(QString notice READ notice NOTIFY updated)
    Q_PROPERTY(QString preview READ preview NOTIFY updated)
    Q_PROPERTY(bool busy READ busy NOTIFY updated)
    QProcess* job_ = nullptr;
    QString notice_, preview_, root_;
    bool history_ = false;
    QVariantList entries_;
    void cancel() {
        if (!job_) return;
        auto* previous = job_;
        job_ = nullptr;
        previous->disconnect(this);
        connect(previous,&QProcess::errorOccurred,previous,[previous](QProcess::ProcessError error) {
            if (error==QProcess::FailedToStart) previous->deleteLater();
        });
        connect(previous,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),previous,&QObject::deleteLater);
        previous->kill();
        if (previous->state()==QProcess::NotRunning) previous->deleteLater();
    }
    void finish(QString error = {}) {
        auto* done = job_;
        job_ = nullptr;
        done->disconnect(this);
        done->deleteLater();
        auto reply = QJsonDocument::fromJson(done->readAllStandardOutput()).object();
        if (error.isEmpty() && !reply["entries"].isArray()) error = tr("Git 查询响应无效");
        entries_ = error.isEmpty() ? reply["entries"].toArray().toVariantList() : QVariantList{};
        preview_ = error.isEmpty() ? reply["preview"].toString() : QString();
        notice_ = error.isEmpty() ? reply["notice"].toString() : error;
        emit updated();
    }
public:
    QVariantList entries() const { return entries_; }
    QString notice() const { return notice_; }
    QString preview() const { return preview_; }
    bool busy() const { return job_!=nullptr; }
    ~GitChanges() override {
        cancel();
        for (auto* process : findChildren<QProcess*>())
            if (process->state()!=QProcess::NotRunning) process->waitForFinished(1500);
    }
    Q_INVOKABLE void clear() {
        cancel();
        entries_.clear();
        root_.clear();
        preview_.clear();
        notice_.clear();
        emit updated();
    }
    Q_INVOKABLE void query(QString root,bool history,QString preview) {
        if (root.isEmpty()) return clear();
        cancel();
        if (root!=root_ || history!=history_) entries_.clear();
        root_ = root;
        history_ = history;
        preview_.clear();
        notice_.clear();
        auto* process = job_ = new QProcess(this);
        connect(process,&QProcess::errorOccurred,this,[this,process](QProcess::ProcessError e){
            if (job_==process && e==QProcess::FailedToStart) finish(tr("无法启动本地 Git 查询助手"));
        });
        connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,
                [this,process](int code,QProcess::ExitStatus status) {
            if (job_==process) finish(code==0 && status==QProcess::NormalExit ? QString() : tr("Git 查询失败"));
        });
        QTimer::singleShot(25000,process,[this,process]{
            if (job_!=process) return;
            cancel();
            notice_=tr("Git 查询超时，请重试");
            emit updated();
        });
        const auto helper=QCoreApplication::applicationDirPath()+"/serialctl-ai.exe";
#ifdef Q_OS_WIN
        process->start(helper,{"--git-changes"});
#else
        if (root.startsWith('/')) root="Z:"+root.replace('/','\\');
        process->start(qEnvironmentVariable("SERIALCTL_WINE"),{helper,"--git-changes"});
#endif
        const QJsonObject request{{"root",root},{"history",history},{"preview",preview}};
        process->write(QJsonDocument(request).toJson(QJsonDocument::Compact)+'\n');
        process->closeWriteChannel();
        emit updated();
    }
signals:
    void updated();
};
}

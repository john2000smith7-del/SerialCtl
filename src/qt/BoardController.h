#pragma once
#include "PowerController.h"
#include "SessionList.h"
#include "TftpController.h"
#include <QUuid>
#include <QSaveFile>

namespace serialctl::qt {
class BoardController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(QStringList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(TerminalSession* target READ target NOTIFY devicesChanged)
    Q_PROPERTY(int selected READ selected NOTIFY devicesChanged)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool fullRun READ fullRun NOTIFY changed)
    TftpController& tftp_;
    QString run_;
    QPointer<TerminalSession> pinned_;
    QMetaObject::Connection link_,closed_,removed_;
    PowerController& power_;
    SessionList& sessions_;
    QPointer<TerminalSession> target_;
    QTimer poll_;
    QVariantMap state_;
    int inFlight_=0;
    QList<TerminalSession*> serials() const {
        QList<TerminalSession*> list;
        for (int i=0;i<sessions_.rowCount();++i) {
            auto* s=sessions_.index(i).data(Qt::UserRole).value<TerminalSession*>();
            if (s && s->serial() && s->connected()) list.append(s);
        }
        return list;
    }
    void send(QJsonObject msg) {
        ++inFlight_;
        power_.sendBoard(msg);
        if (msg["op"]!="poll") emit changed();
    }
    void lost() {
        if (run_.isEmpty()) return;
        disconnect(link_);
        disconnect(closed_);
        disconnect(removed_);
        if (pinned_ && pinned_->connected())
            pinned_->boardRequest({{"run",run_},{"op","release"}});
        pinned_.clear();
        if (!power_.boardWire({{"run",run_},{"op","lost"}})) send({{"op","cancel"}});
    }
    void release() {
        if (run_.isEmpty()) return;
        disconnect(link_);
        disconnect(closed_);
        disconnect(removed_);
        if (pinned_) pinned_->boardRequest({{"run",run_},{"op","release"}});
        pinned_.clear();
        run_.clear();
        tftp_.reserveBoard(false);
    }
    void refresh() {
        if (!serials().contains(target_)) target_.clear();
        emit devicesChanged();
    }
public:
    BoardController(PowerController& power,SessionList& sessions,TftpController& tftp) :
        tftp_(tftp),power_(power),sessions_(sessions) {
        connect(&power_,&PowerController::wireRequest,this,[this](const QJsonObject& msg) {
            if (run_.isEmpty() || msg["run"].toString()!=run_) return;
            if (!pinned_ || !pinned_->boardRequest(msg)) lost();
        });
        connect(&sessions_,&QAbstractItemModel::rowsInserted,this,[this](const QModelIndex&,int first,int last) {
            for (int i=first;i<=last;++i) {
                auto* s=sessions_.index(i).data(Qt::UserRole).value<TerminalSession*>();
                if (s) connect(s,&TerminalSession::stateChanged,this,&BoardController::refresh);
            }
            refresh();
        });
        connect(&sessions_,&QAbstractItemModel::rowsRemoved,this,&BoardController::refresh);
        connect(&sessions_,&QAbstractItemModel::modelReset,this,&BoardController::refresh);
        connect(&power_,&PowerController::boardMessage,this,[this](const QJsonObject& msg){
            if (inFlight_>0) --inFlight_;
            for (auto it=msg.begin();it!=msg.end();++it) state_[it.key()]=it.value().toVariant();
            if (state_["running"].toBool()) poll_.start(350);
            else { poll_.stop(); release(); }
            emit changed();
        });
        poll_.setSingleShot(true);
        connect(&poll_,&QTimer::timeout,this,[this]{ if (!inFlight_) send({{"op","poll"}}); });
    }
    ~BoardController() override { release(); }
    bool fullRun() const { return !run_.isEmpty(); }
    void server(QJsonObject settings) {
        settings["op"]=settings.isEmpty() ? "clear" : "bind";
        send(settings);
    }
    bool pending() const { return inFlight_>0; }
    QVariantMap state() const { return state_; }
    Q_INVOKABLE QString exportEvidence() const {
        const auto view=state_.value("view").toMap();
        const auto log=view.value("log").toString();
        const auto terminal=view.value("terminal").toString();
        if (log.isEmpty() && terminal.isEmpty()) return {};
        const auto path=QFileDialog::getSaveFileName(nullptr,tr("保存测试记录"),{},tr("测试日志 (*.log)"));
        if (path.isEmpty()) return {};
        QSaveFile output(path);
        const auto bytes=(log+QStringLiteral("\n\n")+terminal).toUtf8();
        return output.open(QIODevice::WriteOnly) && output.write(bytes)==bytes.size() && output.commit()
            ? tr("测试记录已保存") : tr("无法保存测试记录");
    }
    TerminalSession* target() const { return target_; }
    QStringList devices() const {
        QStringList labels{tr("选择板卡串口")};
        for (auto* s:serials()) labels<<s->address();
        return labels;
    }
    int selected() const { return serials().indexOf(target_)+1; }
    Q_INVOKABLE void select(int index) {
        if (fullRun() || state_["running"].toBool()) return;
        target_=serials().value(index-1);
        emit devicesChanged();
    }
    Q_INVOKABLE void init() { if (!pending() && !state_["running"].toBool()) send({{"op","init"}}); }
    Q_INVOKABLE void startFull(QString repo,QString ref,QString prompt,TerminalSession* selected,
                               QString powerId,int channel,QString address) {
        if (pending() || !state_["bound"].toBool() || state_["running"].toBool() || fullRun()) return;
        auto state=power_.state();
        const auto channels=state["channels"].toList();
        const auto output=channels.value(channel-1).toMap();
        if (!target_ || target_!=selected || !target_->serial() || !target_->connected() ||
            target_->running() || target_->transferring() || tftp_.busy() || !power_.authorized() ||
            power_.remote() || power_.pending() || powerId.isEmpty() || state["connectionId"].toString()!=powerId ||
            state["mode"].toString()!="independent" || !state["connected"].toBool() ||
            state["readbackStale"].toBool() || !output.value("paramsConfirmed").toBool() ||
            output.value("output").type()!=QVariant::Bool || output["output"].toBool() ||
            !state_["addresses"].toStringList().contains(address)) {
            state_["notice"]=tr("请重新核对串口、本机电源独立通道、已保存参数、关闭回读、网卡和 TFTP 状态");
            emit changed();
            return;
        }
        run_=QUuid::createUuid().toString(QUuid::WithoutBraces);
        pinned_=target_;
        tftp_.reserveBoard(true);
        link_=connect(pinned_,&TerminalSession::boardMessage,this,[this](const QJsonObject& msg){
            if (msg["run"].toString()==run_ && !power_.boardWire(msg)) lost();
        });
        closed_=connect(pinned_,&TerminalSession::stateChanged,this,[this]{
            if (pinned_ && !pinned_->connected()) lost();
        });
        removed_=connect(pinned_,&QObject::destroyed,this,[this]{ lost(); });
        send({{"op","start"},{"phase",7},{"confirmed",true},{"run",run_},{"serial",pinned_->address()},
              {"voltage",output["setVoltage"].toDouble()},{"current",output["setCurrent"].toDouble()},
              {"channel",channel},{"address",address},{"powerId",powerId},
              {"repo",repo.trimmed()},{"ref",ref.trimmed()},{"prompt",prompt}});
    }
    Q_INVOKABLE void start(int phase,QString repo,QString ref,QString prompt) {
        if (pending() || !state_["bound"].toBool() || state_["running"].toBool() || phase<0 || phase>2) return;
        send({{"op","start"},{"phase",phase},{"repo",repo.trimmed()},{"ref",ref.trimmed()},{"prompt",prompt}});
    }
    Q_INVOKABLE void togglePause() { if (state_["running"].toBool()) send({{"op","pause"}}); }
    Q_INVOKABLE void cancel() { if (state_["running"].toBool()) send({{"op","cancel"}}); }
signals:
    void changed();
    void devicesChanged();
};
}

#pragma once
#include "PowerController.h"
#include "SessionList.h"

namespace serialctl::qt {
class BoardController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(QStringList devices READ devices NOTIFY devicesChanged)
    Q_PROPERTY(TerminalSession* target READ target NOTIFY devicesChanged)
    Q_PROPERTY(int selected READ selected NOTIFY devicesChanged)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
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
    void refresh() {
        if (!serials().contains(target_)) target_.clear();
        emit devicesChanged();
    }
public:
    BoardController(PowerController& power,SessionList& sessions) : power_(power),sessions_(sessions) {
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
            else poll_.stop();
            emit changed();
        });
        poll_.setSingleShot(true);
        connect(&poll_,&QTimer::timeout,this,[this]{ if (!inFlight_) send({{"op","poll"}}); });
    }
    void server(QJsonObject settings) {
        settings["op"]=settings.isEmpty() ? "clear" : "bind";
        send(settings);
    }
    bool pending() const { return inFlight_>0; }
    QVariantMap state() const { return state_; }
    TerminalSession* target() const { return target_; }
    QStringList devices() const {
        QStringList labels{tr("选择板卡串口")};
        for (auto* s:serials()) labels<<s->address();
        return labels;
    }
    int selected() const { return serials().indexOf(target_)+1; }
    Q_INVOKABLE void select(int index) {
        if (state_["running"].toBool()) return;
        target_=serials().value(index-1);
        emit devicesChanged();
    }
    Q_INVOKABLE void init() { if (!state_.contains("defaultPrompt")) send({{"op","init"}}); }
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

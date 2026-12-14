#pragma once
#include <QAbstractListModel>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include "PetController.h"
#include "AiTerminal.h"
#include "AiImages.h"
#include <QFileDialog>
#include <QThread>
#include <memory>

namespace serialctl::qt {
class AiController : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString terminalLabel READ terminalLabel NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList models READ models NOTIFY changed)
    Q_PROPERTY(QStringList history READ history NOTIFY changed)
    Q_PROPERTY(int current READ current NOTIFY changed)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY changed)
    Q_PROPERTY(QVariantMap verification READ verification NOTIFY changed)
    Q_PROPERTY(QStringList images READ images NOTIFY changed)
    Q_PROPERTY(bool loadingImages READ loadingImages NOTIFY changed)
    struct Message { QString role,id,body; };
    struct Chat { QString id,title; QVector<Message> rows; AiImages images; bool loading=false; };
    QVector<Chat> chats_;
    quint64 generation_ = 0;
    int current_ = -1, token_ = 0;
    QHash<int,QString> requests_;
    QString status_ = tr("AI 未连接"), task_, cwd_, requestedModel_;
    QStringList models_;
    QVariantMap verification_, profile_;
    QSettings& settings_;
    PetController& pet_;
    bool active_ = false, ready_ = false, busy_ = false, closing_ = false, stopping_ = false;
    AiTerminal terminal_;
    QProcess worker_;

    void status(const QString& text, pet::Activity activity) {
        status_ = text;
        pet_.activity(activity);
        emit changed();
    }
    void reset() {
        active_ = ready_ = busy_ = closing_ = stopping_ = false;
        terminal_.release();
        verification_.clear();
        requests_.clear();
        task_.clear();
        status(status_.isEmpty() || status_ == tr("正在断开") ? tr("AI 未连接") : status_,pet::Activity::Offline);
    }
    bool write(const QJsonObject& message) {
        if (!active_ || worker_.state() == QProcess::NotRunning || worker_.bytesToWrite()>4*1024*1024) return false;
        auto line = QJsonDocument(message).toJson(QJsonDocument::Compact)+'\n';
        bool sent = line.size() <= 24*1024*1024 && worker_.write(line) == line.size();
        line.fill(0);
        return sent;
    }
    bool request(const QString& op,QJsonObject params = {}) {
        int token = ++token_;
        if (!write({{"op",op},{"token",token},{"params",params}})) return false;
        requests_.insert(token,op);
        return true;
    }
    void append(const QString& role,const QString& body,const QString& id = {},bool replace = false) {
        if (current_<0) return;
        auto& rows = chats_[current_].rows;
        if (!id.isEmpty()) {
            for (int i=rows.size()-1; i>=0 && rows[i].role!="user"; --i) {
                if (rows[i].id!=id || rows[i].role!=role) continue;
                if (replace) rows[i].body=body;
                else rows[i].body+=body;
                emit dataChanged(index(i),index(i),{Qt::UserRole+1});
                emit updated();
                return;
            }
        }
        beginInsertRows({},rows.size(),rows.size());
        rows.push_back({role,id,body});
        endInsertRows();
        emit updated();
    }
    void setModels(const QJsonObject& result) {
        QStringList list;
        for (const auto& model : result["models"].toArray()) {
            const auto id = model.toObject()["id"].toString(model.toString());
            if (!id.isEmpty() && !list.contains(id)) list << id;
        }
        auto preferred = result["defaultModel"].toString(requestedModel_);
        if (!preferred.isEmpty()) { list.removeAll(preferred); list.prepend(preferred); }
        if (!list.isEmpty()) models_=list;
    }
    void acceptImages() {
        if (current_>=0 && !chats_[current_].images.files.isEmpty()) {
            chats_[current_].images.files.clear();
            emit changed();
        }
    }
    void finish(QString text,pet::Activity activity) {
        terminal_.release();
        busy_=stopping_=false;
        task_.clear();
        status(text,activity);
    }
    void handle(const QJsonObject& event) {
        const auto kind = event["event"].toString();
        const auto message = event["message"].toString();
        if (closing_) return;
        if (kind=="verify") {
            verification_=event.toVariantMap();
            emit changed();
            return;
        }
        if (kind=="status") { status_=message; emit changed(); return; }
        if (kind=="ready") {
            ready_=true;
            setModels(event);
            for (auto it=profile_.cbegin(); it!=profile_.cend(); ++it)
                settings_.setValue("ai/"+it.key(),it.value());
            settings_.sync();
            if (models_.isEmpty()) request("models");
            newChat();
            return;
        }
        if (kind=="disconnected" || kind=="error") {
            const auto reason = message.isEmpty() ? (ready_ ? tr("AI 已断开") : status_) : message;
            if (kind=="disconnected" || !ready_) {
                close();
                status(reason,pet::Activity::Failed);
            } else {
                append("notice",reason);
                status(reason,pet::Activity::Failed);
            }
            return;
        }
        if (kind=="response") {
            const auto op = requests_.take(event["token"].toInt());
            if (op.isEmpty()) return;
            const auto result = event["result"].toObject();
            if (event.contains("error")) {
                const auto reason = event["error"].toString(tr("AI 请求失败"));
                if (op=="models" || op=="stop") {
                    if (op=="stop") stopping_=false;
                    status_=reason;
                    emit changed();
                    return;
                }
                append("notice",reason);
                finish(reason,pet::Activity::Failed);
            } else if (op=="models") {
                setModels(result);
                emit changed();
            } else if (op=="new") {
                const auto id=result["conversationId"].toString();
                if (id.isEmpty()) return finish(tr("服务未返回会话编号"),pet::Activity::Failed);
                beginResetModel();
                chats_.push_back({id,tr("新对话 %1").arg(chats_.size()+1),{}});
                current_=chats_.size()-1;
                endResetModel();
                finish(tr("已连接"),pet::Activity::Idle);
            } else if (op=="send" && busy_) {
                task_=result["taskId"].toString();
                acceptImages();
                if (stopping_) stopRequest();
            } else if (op=="compact") finish(tr("已压缩对话"),pet::Activity::Idle);
            return;
        }
        if (kind=="unsupportedRequest" || kind=="serverApproval") {
            write({{"op","reject"},{"requestId",event["requestId"]},
                   {"approval",kind=="serverApproval" || event["approval"].toBool()}});
            return;
        }
        if (kind=="serialToolRequest") {
            if (stopping_ || !busy_ || current_<0 || event["conversationId"].toString()!=chats_[current_].id ||
                task_.isEmpty() || event["taskId"].toString()!=task_) {
                write({{"op","reply"},{"requestId",event["requestId"]},{"ok",false},
                       {"result",QJsonObject{{"error","Inactive AI turn"}}}});
                return;
            }
            append("notice",event["tool"].toString()+"  "+terminal_.label());
            pet_.activity(pet::Activity::Working);
            terminal_.dispatch(event);
            return;
        }
        if (current_<0 || !busy_ || event["conversationId"].toString(chats_[current_].id)!=chats_[current_].id) return;
        const auto turn = event["taskId"].toString();
        if (!task_.isEmpty() && !turn.isEmpty() && turn!=task_) return;
        if (kind=="taskStarted" && task_.isEmpty()) {
            task_=turn;
            acceptImages();
            if (stopping_) stopRequest();
        } else if (kind=="taskFinished") {
            const auto outcome=event["status"].toString();
            const bool ok = outcome=="completed";
            const bool stopped = outcome=="interrupted" || outcome=="canceled";
            if (!ok && !message.isEmpty()) append("notice",message);
            finish(ok ? tr("回复完成") : stopped ? tr("已停止") : tr("任务失败"),
                ok ? pet::Activity::Done : stopped ? pet::Activity::Stopped : pet::Activity::Failed);
        } else if (!stopping_ && (kind=="textDelta" || kind=="textComplete" || kind=="thinkingDelta")) {
            const bool thinking=kind=="thinkingDelta";
            const auto text=event["text"].toString();
            if (text.isEmpty()) return;
            append(thinking ? "thinking" : "assistant",text,event["messageId"].toString("reply"),kind=="textComplete");
            if (!thinking && status_!=tr("正在回复")) status(tr("正在回复"),pet::Activity::Replying);
        }
    }
    void stopRequest() {
        if (task_.isEmpty() || requests_.values().contains("stop")) return;
        if (!request("stop",{{"conversationId",chats_[current_].id},{"taskId",task_}})) close();
    }
public:
    AiController(QSettings& settings,PetController& pet) : settings_(settings),pet_(pet) {
        for (auto key : {"mode","provider","host","user","port","url","cwd","model"}) {
            auto value=settings.value(QString("ai/")+key);
            if (value.isValid()) profile_[key]=value;
        }
        connect(&terminal_,&AiTerminal::revoked,this,[this]{
            append("notice",tr("本轮绑定的终端已断开，授权已撤销"));
            emit changed();
        });
        connect(&terminal_,&AiTerminal::finished,this,[this](QJsonValue id,QJsonValue result,bool ok) {
            if (!active_ || closing_) return;
            if (!ok) append("notice",result.toObject()["error"].toString(tr("终端请求未成功")));
            else append("notice",result.toObject().contains("accepted") ?
                        tr("终端命令已入队，设备执行结果待核对") : tr("已读取授权终端"));
            if (!write({{"op","reply"},{"requestId",id},{"ok",ok},{"result",result}})) close();
        });
        connect(&worker_,&QProcess::readyReadStandardOutput,this,[this]{
            while (worker_.canReadLine()) handle(QJsonDocument::fromJson(worker_.readLine()).object());
        });
        connect(&worker_,&QProcess::readyReadStandardError,this,[this]{ worker_.readAllStandardError(); });
        connect(&worker_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            if (error==QProcess::FailedToStart) { status_=tr("无法启动 AI 组件"); reset(); }
        });
        connect(&worker_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{
            if (!closing_) status_=tr("AI 组件已退出");
            reset();
        });
    }
    ~AiController() override {
        close();
        worker_.disconnect(this);
        if (worker_.state()!=QProcess::NotRunning && !worker_.waitForFinished(5000)) {
            worker_.kill();
            worker_.waitForFinished();
        }
    }
    QHash<int,QByteArray> roleNames() const override { return {{Qt::UserRole,"speaker"},{Qt::UserRole+1,"body"}}; }
    int rowCount(const QModelIndex& parent={}) const override {
        return parent.isValid() || current_<0 ? 0 : chats_[current_].rows.size();
    }
    QVariant data(const QModelIndex& idx,int role) const override {
        if (!idx.isValid() || idx.row()<0 || idx.row()>=rowCount()) return {};
        auto& row=chats_[current_].rows[idx.row()];
        return role==Qt::UserRole ? row.role : row.body;
    }
    QVariantMap profile() const { return profile_; }
    QVariantMap verification() const { return verification_; }
    QString terminalLabel() const { return terminal_.label(); }
    bool connected() const { return ready_; }
    bool active() const { return active_; }
    bool busy() const { return busy_; }
    int current() const { return current_; }
    QString status() const { return status_; }
    QStringList models() const { return models_; }
    QStringList history() const {
        QStringList list;
        for (const auto& chat : chats_) list << chat.title;
        return list;
    }
    Q_INVOKABLE void open(QVariantMap profile,QString secret) {
        if (active_) return;
        beginResetModel();
        ++generation_;
        chats_.clear();
        current_=-1;
        endResetModel();
        models_.clear();
        profile_.clear();
        for (auto key : {"mode","provider","host","user","port","url","cwd","model"})
            if (profile.contains(key)) profile_.insert(key,profile.value(key));
        cwd_=profile.value("cwd").toString();
        requestedModel_=profile.value("model").toString();
        auto path=QCoreApplication::applicationDirPath()+"/serialctl-ai.exe";
        active_=true;
#ifdef Q_OS_WIN
        worker_.start(path,QStringList{});
#else
        worker_.start(qEnvironmentVariable("SERIALCTL_WINE"),{path});
#endif
        auto msg=QJsonObject::fromVariantMap(profile_);
        msg["secret"]=secret;
        msg["op"]="connect";
        if (!write(msg)) { close(); return; }
        status(tr("正在连接 AI…"),pet::Activity::Connecting);
    }
    Q_INVOKABLE void verify(bool accepted) {
        if (verification_.isEmpty()) return;
        verification_.clear();
        write({{"op","verify"},{"accept",accepted}});
        emit changed();
    }
    Q_INVOKABLE void close() {
        if (!active_ || closing_) return;
        closing_=true;
        terminal_.release();
        ready_=busy_=false;
        verification_.clear();
        write({{"op","close"}});
        worker_.closeWriteChannel();
        status(tr("正在断开"),pet::Activity::Offline);
    }
    Q_INVOKABLE void newChat() {
        if (!ready_ || busy_) return;
        if (!request("new",{{"cwd",cwd_},{"defaultModel",models_.value(0)}})) return;
        busy_=true;
        status(tr("正在创建对话"),pet::Activity::Connecting);
    }
    Q_INVOKABLE void select(int i) {
        if (busy_ || i<0 || i>=chats_.size() || current_==i) return;
        beginResetModel();
        current_=i;
        endResetModel();
        emit changed();
        emit updated();
    }
    QStringList images() const { return current_<0 ? QStringList{} : chats_[current_].images.names(); }
    bool loadingImages() const { return current_>=0 && chats_[current_].loading; }
    Q_INVOKABLE void chooseImages() {
        if (!ready_ || busy_ || current_<0 || loadingImages()) return;
        const auto start=generation_;
        const int index=current_;
        auto paths=QFileDialog::getOpenFileUrls(nullptr,tr("添加图片"),{},tr("图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"));
        if (start==generation_ && index==current_) addImages(paths);
    }
    Q_INVOKABLE void removeImage(int i) {
        if (!ready_ || busy_ || current_<0 || loadingImages()) return;
        auto& files=chats_[current_].images.files;
        if (i<0 || i>=files.size()) return;
        files.removeAt(i);
        emit changed();
    }
    Q_INVOKABLE void addImages(QList<QUrl> paths) {
        if (!ready_ || busy_ || current_<0 || loadingImages() || paths.isEmpty() ||
            profile_.value("mode",-1).toInt()!=0) return;
        auto draft=std::make_shared<AiImages>(chats_[current_].images);
        auto error=std::make_shared<QString>();
        auto* loader=QThread::create([draft,error,paths]{ *error=draft->load(paths); });
        connect(loader,&QThread::finished,loader,&QObject::deleteLater);
        connect(loader,&QThread::finished,this,[this,draft,error,epoch=generation_,i=current_] {
            if (epoch!=generation_) return;
            chats_[i].loading=false;
            if (error->isEmpty()) chats_[i].images=std::move(*draft);
            if (ready_ && !busy_ && i==current_) status_=error->isEmpty() ? tr("发送时将图片提交给网关") : *error;
            emit changed();
        });
        chats_[current_].loading=true;
        loader->start();
        emit changed();
    }
    Q_INVOKABLE bool send(QString text,QString model,QString effort,TerminalSession* target=nullptr,int permission=0) {
        if (!ready_ || busy_ || current_<0 || loadingImages()) return false;
        if (text.trimmed().isEmpty()) {
            if (images().isEmpty()) return false;
            text=tr("请分析我添加的附件。");
        }
        if (text.size()>32768) {
            status_=tr("消息最多 32768 字符");
            emit changed();
            return false;
        }
        auto& chat=chats_[current_];
        QString payload=text;
        if (permission!=0) {
            if (!target || !target->connected() || permission<1 || permission>2) {
                status_=tr("终端已断开，请重新选择本轮授权");
                emit changed();
                return false;
            }
            terminal_.bind(target,permission==2);
            payload+="\n\n[SerialCtl associated terminal session: "+terminal_.id()+
                     (permission==2 ? "; read/write enabled for this turn only.]" : "; read only for this turn.]");
        }
        if (!request("send",{{"conversationId",chat.id},{"text",payload},{"imageDataUrls",chat.images.urls()},{"defaultModel",model},{"effort",effort},{"cwd",cwd_}})) {
            terminal_.release();
            return false;
        }
        if (chat.rows.isEmpty()) chat.title=text.simplified().left(28);
        busy_=true;
        const auto names=images();
        append("user",names.isEmpty() ? text : text+"\n"+tr("图片  ")+names.join(" · "));
        if (permission) append("notice",tr("本轮终端授权  ")+terminal_.label());
        status(tr("正在思考…"),pet::Activity::Thinking);
        return true;
    }
    Q_INVOKABLE void stop() {
        if (!ready_ || !busy_ || stopping_ || current_<0 || requests_.values().contains("new")) return;
        stopping_=true;
        terminal_.release();
        status(tr("正在停止…"),pet::Activity::Stopped);
        stopRequest();
    }
signals:
    void changed();
    void updated();
};
}

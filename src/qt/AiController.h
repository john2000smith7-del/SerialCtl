#pragma once
#include <QAbstractListModel>
#include <QClipboard>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include "PetController.h"
#include "AiTerminal.h"
#include "AiImages.h"
#include "AiRecent.h"
#include "AiDirectories.h"
#include "AiWorkspace.h"
#include "AiHostProcess.h"
#include "WorkspacePractices.h"
#include <QFileDialog>
#include <QGuiApplication>
#include <QThread>
#include <QTimer>
#include <memory>
#include <functional>

namespace serialctl::qt {
class AiController : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QVariantList turnChanges READ turnChanges NOTIFY changesUpdated)
    Q_PROPERTY(QVariantList changes READ changes NOTIFY changesUpdated)
    Q_PROPERTY(QVariantList executions READ executions NOTIFY executionsUpdated)
    Q_PROPERTY(QString directory READ directory NOTIFY changed)
    Q_PROPERTY(QString terminalLabel READ terminalLabel NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QStringList models READ models NOTIFY changed)
    Q_PROPERTY(QString modelName READ modelName NOTIFY changed)
    Q_PROPERTY(QStringList history READ history NOTIFY changed)
    Q_PROPERTY(int current READ current NOTIFY changed)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY changed)
    Q_PROPERTY(QVariantMap verification READ verification NOTIFY changed)
    Q_PROPERTY(QStringList recent READ recent NOTIFY changed)
    Q_PROPERTY(bool gatewayReferences READ gatewayReferences NOTIFY changed)
    Q_PROPERTY(QStringList images READ images NOTIFY changed)
    Q_PROPERTY(bool loadingImages READ loadingImages NOTIFY changed)
    struct Message { QString role,id,body; };
    struct Chat { QString id,title; QVector<Message> rows; AiImages images; bool loading=false; QString directory; QVariantList changes; quint64 turnSeq=0; QVariantList executions; QString model; };
    QVector<Chat> chats_;
    quint64 generation_ = 0;
    int current_ = -1, token_ = 0;
    QHash<int,QString> requests_;
    QString status_ = tr("AI 未连接"), task_, cwd_, requestedModel_;
    QStringList models_;
    QString connectionModel_;
    bool antigravity() const {
        return profile_.value("mode").toInt()!=0 && profile_.value("provider").toInt()==1;
    }
    static QString reportedModel(const QJsonObject& result) {
        return result["defaultModel"].toString().simplified().left(512);
    }
    int practiceToken_=0, practiceChat_=-1;
    int browseToken_=0, importToken_=0;
    QString importDirectory_;
    QString browsePath_, creatingAt_;
    QString resolvedDirectory(const QJsonObject& result,const QString& fallback) const {
        const auto reported=result["cwd"].toString();
        if (profile_.value("mode").toInt()==1 && directories::valid(reported)) return reported;
        return fallback;
    }
    void listResult(const QString& op,const QJsonObject& event,const QJsonObject& result) {
        browseToken_=0;
        const auto error=event["error"].toString();
        if (op=="home") {
            auto path=result["stdout"].toString();
            while (path.endsWith('\n') || path.endsWith('\r')) path.chop(1);
            if (error.isEmpty() && result["exitCode"].toInt(-1)==0 && directories::valid(path))
                return browseDirectory(path);
            return emit directoryResult({}, {}, tr("无法获取主目录，可手动输入绝对路径"));
        }
        if (op=="list" && !error.isEmpty() &&
            (error.contains("not found",Qt::CaseInsensitive) || error.contains("not supported",Qt::CaseInsensitive)
              || error.contains("-32601"))) return queryDirectory("fallback");
        if (!error.isEmpty() || (op=="list" && !result["entries"].isArray()) ||
            (op=="fallback" && result["exitCode"].toInt(-1)!=0))
            return emit directoryResult(browsePath_,{},error.isEmpty() ? tr("无法浏览此目录，可手动填写项目路径") : error);
        emit directoryResult(browsePath_,directories::children(browsePath_,result,op=="fallback"),{});
    }
    void queryDirectory(const QString& op) {
        if (!request(op,{{"path",browsePath_}})) return emit directoryResult({}, {}, tr("无法提交目录请求"));
        browseToken_=token_;
        QTimer::singleShot(8000,this,[this,token=token_]{
            if (browseToken_!=token) return;
            cancelBrowse();
            emit directoryResult({}, {}, tr("读取目录超时，可手动填写项目路径"));
        });
    }
    QVariantMap verification_, profile_;
    QSettings& settings_;
    AiRecent recent_{settings_};
    QJsonObject restoring_;
    bool remembered_=false;
    PetController& pet_;
    bool drivesPet_ = true;
    pet::Activity activity_ = pet::Activity::Offline;
    bool active_ = false, ready_ = false, busy_ = false, closing_ = false, stopping_ = false;
    AiTerminal terminal_;
    AiWorkspace workspace_;
    QProcess worker_;
    QTimer uploadTimer_;
    int uploadToken_=0;
    QJsonObject pendingTurn_;
    QString pendingText_;
    bool pendingAccess_=false, pendingPermission_=false;
    void showTurn(const QString& text,bool access,bool permission) {
        auto& chat=chats_[current_];
        if (chat.title==tr("新对话 %1").arg(current_+1)) chat.title=text.simplified().left(28);
        ++chat.turnSeq;
        emit changesUpdated();
        const auto names=images();
        append("user",names.isEmpty() ? text : text+"\n"+tr("附件  ")+names.join(" · "));
        if (access) append("notice",tr("本轮工作区授权  ")+workspace_.label());
        if (permission) append("notice",tr("本轮终端授权  ")+terminal_.label());
    }
    void clearUpload() {
        uploadTimer_.stop();
        if (uploadToken_) requests_.remove(uploadToken_);
        uploadToken_=0;
        pendingTurn_={};
    }
    void failUpload(const QString& reason,bool stopped=false) {
        clearUpload();
        write({{"op","uploadCancel"}});
        const auto message=reason+tr("，附件未发送，草稿已保留");
        append("notice",message);
        finish(message,stopped ? pet::Activity::Stopped : pet::Activity::Failed);
    }
    bool uploadRequest(const QString& op,const QJsonObject& data) {
        if (!request(op,data)) return false;
        uploadToken_=token_;
        uploadTimer_.start(15000);
        return true;
    }
    void uploadReply(const QJsonObject& event,const QJsonObject& result) {
        if (!uploadToken_ || event["token"].toInt()!=uploadToken_) return;
        if (event.contains("error")) return failUpload(event["error"].toString(tr("附件上传失败")));
        if (event["uploadReady"].toBool()) {
            auto params=pendingTurn_;
            params["text"]=params["text"].toString()+result["summary"].toString();
            params["images"]=result["images"].toArray();
            clearUpload();
            if (!request("send",params)) return failUpload(tr("无法提交消息"));
            return status(tr("正在提交附件消息…"),pet::Activity::Thinking);
        }
        if (result["exitCode"].toInt(-1)!=0 || !result["stdout"].isString())
            return failUpload(tr("服务器未完成附件上传"));
        if (!uploadRequest("uploadNext",{{"output",result["stdout"]}}))
            return failUpload(tr("无法继续上传附件"));

    }
    QByteArray joiningSecret_;
    bool boardLinked_=false;
    void clearBuildServer() {
        joiningSecret_.fill(0);
        joiningSecret_.clear();
        if (boardLinked_ && buildServer) buildServer({});
        boardLinked_=false;
    }

    void setActivity(pet::Activity activity) {
        activity_ = activity;
        if (drivesPet_) pet_.activity(activity);
    }
    void status(const QString& text, pet::Activity activity) {
        status_ = text;
        setActivity(activity);
        emit changed();
    }
    void reset(bool failed = false) {
        pendingText_.clear();
        clearUpload();
        clearBuildServer();
        active_ = ready_ = busy_ = closing_ = stopping_ = false;
        terminal_.release();
        workspace_.release();
        restoring_={};
        verification_.clear();
        browseToken_=0;
        importToken_=0;
        requests_.clear();
        practiceToken_=0;
        task_.clear();
        status(status_.isEmpty() || status_ == tr("正在断开") ? tr("AI 未连接") : status_,
               failed ? pet::Activity::Failed : pet::Activity::Offline);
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
    void recordChange(const QJsonObject& item,const QString& source) {
        if (current_<0 || !busy_ || stopping_ || item["path"].toString().isEmpty()) return;
        auto& entries=chats_[current_].changes;
        const auto diff=item["diff"].toString();
        if (source!=tr("本地")) {
            for (int i=0;i<entries.size();++i) {
                const auto previous=entries.at(i).toMap();
                if (previous["turn"].toString()==task_ && previous["source"].toString()==source &&
                    previous["path"].toString()==item["path"].toString()) {
                    entries.removeAt(i);
                    break;
                }
            }
        }
        entries.prepend(QVariantMap{
            {"turn",task_},{"sequence",chats_[current_].turnSeq},
            {"source",source},{"path",item["path"].toString().left(4096)},
            {"action",item["action"].toString()},{"detail",item["detail"].toString().left(4096)},
            {"diff",diff.left(49152)},{"addedLines",item["addedLines"].toInt()},
            {"removedLines",item["removedLines"].toInt()},
            {"truncated",item["truncated"].toBool() || diff.size()>49152}});
        if (entries.size()>100) entries.removeLast();
        emit changesUpdated();
    }
    void recordExec(const QJsonObject& event) {
        const bool delta=event["execDelta"].toBool();
        const auto id=event["execId"].toString();
        if (id.isEmpty() || id.size()>1024 || (!delta && event["execKind"].toString().isEmpty())) return;
        auto& entries=chats_[current_].executions;
        const auto turn=chats_[current_].turnSeq;
        int index=0;
        for (;index<entries.size();++index) {
            const auto existing=entries[index].toMap();
            if (existing["id"]==id && existing["turn"].toULongLong()==turn) break;
        }
        if (index==entries.size()) {
            entries.prepend(QVariantMap{{"id",id},{"turn",turn},{"running",true},{"command",tr("命令执行")}});
            if (entries.size()>40) entries.removeLast();
            index=0;
        }
        auto item=entries[index].toMap();
        if (!item["running"].toBool()) return;
        const auto command=event["command"].toString();
        if (!command.isEmpty()) item["command"]=command.left(4096);
        if (delta) item["output"]=(item["output"].toString()+event["text"].toString().right(32768)).right(32768);
        if (event["completed"].toBool()) {
            item["running"]=false;
            if (event["execOutput"].isString()) item["output"]=event["execOutput"].toString().right(32768);
            item["state"]=event["failed"].toBool() ? tr("执行失败") : tr("执行完成");
        } else item["state"]=tr("运行中…");
        entries[index]=item;
        emit executionsUpdated();
    }
    void endExecTracking() {
        if (current_<0) return;
        bool changed=false;
        for (auto& value:chats_[current_].executions) {
            auto entry=value.toMap();
            if (!entry["running"].toBool()) continue;
            entry["running"]=false;
            entry["state"]=tr("结束状态未确认");
            value=entry;
            changed=true;
        }
        if (changed) emit executionsUpdated();
    }
    void accepted() {
        if (current_>=0 && !pendingText_.isEmpty()) {
            const auto text=pendingText_;
            pendingText_.clear();
            showTurn(text,pendingAccess_,pendingPermission_);
        }
        if (!remembered_ && current_>=0) {
            remembered_=true;
            recent_.load(profile_);
            if (!recent_.update(chats_[current_].id,{},false,directory()))
                append("notice",tr("历史索引写入失败，原记录保留"));
            emit changed();
        }
        if (current_>=0 && !chats_[current_].images.files.isEmpty()) {
            chats_[current_].images.files.clear();
            emit attachmentsAccepted();
            emit changed();
        }
    }
    void finish(QString text,pet::Activity activity) {
        endExecTracking();
        pendingText_.clear();
        terminal_.release();
        workspace_.release();
        busy_=stopping_=false;
        task_.clear();
        status(text,activity);
    }
    void handle(const QJsonObject& event) {
        const auto kind = event["event"].toString();
        const auto message = event["message"].toString();
        if (closing_) return;
        if (kind=="uploadProgress") {
            if (!uploadToken_ || event["token"].toInt()!=uploadToken_) return;
            const auto names=images();
            const int file=event["file"].toInt(), size=event["size"].toInt(), offset=event["offset"].toInt();
            if (file>0 && file<=names.size() && size>=0 && offset>=0 && offset<=size)
                status(tr("上传 %1/%2 · %3% · %4").arg(file).arg(names.size())
                       .arg(size ? offset*100/size : 0).arg(names[file-1]),pet::Activity::Working);
            return;
        }
        if (kind=="verify") {
            verification_=event.toVariantMap();
            emit changed();
            return;
        }
        if (kind=="status") { status_=message; emit changed(); return; }
        if (kind=="ready") {
            if (buildServer && profile_["mode"].toInt()==1) {
                buildServer({{"host",profile_["host"].toString()},{"port",profile_.value("port",22).toInt()},
                             {"user",profile_["user"].toString()},{"secret",QString::fromUtf8(joiningSecret_)}});
                boardLinked_=true;
                joiningSecret_.fill(0);
                joiningSecret_.clear();
            }
            recent_.load(profile_);
            ready_=true;
            setModels(event);
            connectionModel_=reportedModel(event);
            if (profile_.value("mode").toInt()==0) {
                const auto selected=event["defaultModel"].toString();
                bool listed=false;
                for (const auto& model : event["models"].toArray())
                    if (model.toObject()["id"].toString(model.toString())==selected) { listed=true; break; }
                if (!listed) connectionModel_.clear();
            }
            for (auto it=profile_.cbegin(); it!=profile_.cend(); ++it)
                settings_.setValue("ai/"+it.key(),it.value());
            settings_.sync();
            if (models_.isEmpty()) request("models");
            if (profile_.value("mode").toInt()!=0 && !antigravity()) request("defaults");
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
            if (op=="practices") {
                practiceToken_=0;
                if (!practiceAvailable() || current_!=practiceChat_ || directory()!=practices.folder())
                    return practices.disconnectRemote();
                return practices.remoteResult(result);
            }
            if (op=="legacyHistory") {
                importToken_=0;
                if (!ready_ || busy_ || directory()!=importDirectory_ || !result["entries"].isArray())
                    return emit importFinished(tr("导入未完成，请检查旧版历史和当前连接"));
                const int count=recent_.importLegacy(result["entries"].toArray(),importDirectory_);
                if (count>0) emit changed();
                emit importFinished(count==-2 ? tr("历史容量不足，未写入任何条目") :
                    count<0 ? tr("历史文件异常或已变化，请重新连接后再试") :
                    count==0 ? tr("当前连接没有可新增的旧版记录") : tr("已导入 %1 条旧版记录").arg(count));
                return;
            }
            if (op=="uploadStart" || op=="uploadNext") return uploadReply(event,result);
            if (op=="home" || op=="list" || op=="fallback") return listResult(op,event,result);
            if (event.contains("error")) {
                const auto reason = event["error"].toString(tr("AI 请求失败"));
                if (op=="defaults") return;
                if (op=="models" || op=="stop") {
                    if (op=="stop") stopping_=false;
                    status_=reason;
                    emit changed();
                    return;
                }
                if (op=="restore") restoring_={};
                else append("notice",reason);
                finish(reason,pet::Activity::Failed);
            } else if (op=="models") {
                setModels(result);
                emit changed();
            } else if (op=="defaults") {
                connectionModel_=reportedModel(result);
                emit changed();
            } else if (op=="restore") {
                const auto entry=restoring_;
                restoring_={};
                const auto id=result["conversationId"].toString();
                if (id.isEmpty() || id!=entry["id"].toString())
                    return finish(tr("恢复失败，服务返回的会话不匹配"),pet::Activity::Failed);
                Chat restored{id,entry["title"].toString(),{}};
                restored.directory=resolvedDirectory(result,entry["directory"].toString(cwd_));
                restored.model=reportedModel(result);
                for (const auto& item: result["messages"].toArray()) {
                    const auto message=item.toObject();
                    const auto role=message["role"].toString();
                    const auto text=message["text"].toString();
                    if (text.isEmpty()) continue;
                    restored.rows.push_back({role=="我" || role=="user" ? "user" :
                        role=="AI" || role=="assistant" ? "assistant" : role=="思考" ? "thinking" : "notice",
                        message["messageId"].toString(),text});
                }
                if (restored.rows.isEmpty()) restored.rows.push_back({"notice",{},
                    profile_.value("mode").toInt()==0 ? tr("仅恢复网关会话编号。重新连接后，模型没有此前的上下文。") :
                    tr("服务未返回历史消息，请先确认上下文。")});
                beginResetModel();
                chats_.push_back(std::move(restored));
                current_=chats_.size()-1;
                endResetModel();
                finish(tr("已打开历史会话"),pet::Activity::Idle);
            } else if (op=="new") {
                const auto id=result["conversationId"].toString();
                if (id.isEmpty()) return finish(tr("服务未返回会话编号"),pet::Activity::Failed);
                beginResetModel();
                chats_.push_back({id,tr("新对话 %1").arg(chats_.size()+1),{}});
                current_=chats_.size()-1;
                chats_[current_].directory=resolvedDirectory(result,creatingAt_);
                chats_[current_].model=reportedModel(result);
                endResetModel();
                finish(tr("已连接"),pet::Activity::Idle);
            } else if (op=="send" && busy_) {
                task_=result["taskId"].toString();
                accepted();
                if (stopping_) stopRequest();
            } else if (op=="compact") finish(tr("压缩请求已提交"),pet::Activity::Idle);
            return;
        }
        if (kind=="contextCompacted" && current_>=0 && event["conversationId"].toString()==chats_[current_].id) {
            append("notice",tr("服务已压缩当前上下文"));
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
            const auto name=event["tool"].toString();
            if (name.startsWith("mcp_workspace_")) {
                const auto args=event["arguments"].toObject();
                const auto detail=name=="mcp_workspace_exec" ? args["command"].toString() : args["path"].toString();
                append("notice",name+"  "+detail.left(4096));
                setActivity(pet::Activity::Thinking);
                return workspace_.dispatch(event);
            }
            append("notice",name+"  "+terminal_.label());
            setActivity(pet::Activity::Working);
            terminal_.dispatch(event);
            return;
        }
        if (uploadToken_ || !restoring_.isEmpty() || requests_.values().contains("compact")) return;
        if (current_<0 || !busy_ || event["conversationId"].toString(chats_[current_].id)!=chats_[current_].id) return;
        const auto turn = event["taskId"].toString();
        if (!task_.isEmpty() && !turn.isEmpty() && turn!=task_) return;
        if (!stopping_ && !turn.isEmpty() && turn==task_ && (kind=="serverTool" || kind=="serverToolDelta"))
            recordExec(event);
        if ((kind=="serverTool" || kind=="turnDiff") && !event["failed"].toBool() && !turn.isEmpty() && turn==task_) {
            for (const auto& change: event["fileChanges"].toArray())
                recordChange(change.toObject(),profile_.value("mode").toInt()==1 ? tr("SSH") : tr("CLI"));
            return;
        }
        if (kind=="taskStarted" && task_.isEmpty()) {
            task_=turn;
            accepted();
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
    std::function<void(QJsonObject)> buildServer;
    WorkspacePractices practices;
    Q_PROPERTY(QObject* workspacePractices READ workspacePractices CONSTANT)
    QObject* workspacePractices() { return &practices; }
    quint64 connectionEpoch() const { return generation_; }
    QString cardThread() const { return current_>=0 ? chats_[current_].id : QString{}; }
    pet::Activity activity() const { return activity_; }
    void drivePet(bool value) {
        if (drivesPet_ == value) return;
        drivesPet_ = value;
        if (value) pet_.activity(activity_);
    }
    bool practiceAvailable() const {
        return ready_ && !busy_ && current_>=0 && profile_.value("mode").toInt()==1 &&
               profile_.value("provider").toInt()==0 && directories::valid(directory());
    }
    Q_INVOKABLE void loadRemotePractices() {
        if (!practiceAvailable() || practices.busy()) return;
        practiceChat_=current_;
        practices.loadRemote(directory());
    }
    AiController(QSettings& settings,PetController& pet) : settings_(settings),pet_(pet) {
        connect(this,&QAbstractItemModel::modelReset,this,&AiController::executionsUpdated);
        connect(this,&QAbstractItemModel::modelReset,this,&AiController::changesUpdated);
        connect(&practices,&WorkspacePractices::remoteRequest,this,[this](QJsonObject data) {
            if (!practiceAvailable() || practiceChat_!=current_ || directory()!=data["root"].toString() ||
                !request("practices",data)) return practices.disconnectRemote();
            practiceToken_=token_;
        });
        connect(&practices,&WorkspacePractices::releaseRemote,this,[this] {
            if (practiceToken_) requests_.remove(practiceToken_);
            practiceToken_=0;
            if (ready_ && !closing_) write({{"op","clearPractices"}});
        });
        connect(this,&AiController::changed,this,[this] {
            if (practices.remote() && !practices.folder().isEmpty() &&
                (!ready_ || current_!=practiceChat_ || directory()!=practices.folder()))
                practices.disconnectRemote();
        });
        for (auto key : {"mode","provider","host","user","port","url","cwd","model"}) {
            auto value=settings.value(QString("ai/")+key);
            if (value.isValid()) profile_[key]=value;
        }
        uploadTimer_.setTimerType(Qt::PreciseTimer);
        uploadTimer_.setSingleShot(true);
        connect(&uploadTimer_,&QTimer::timeout,this,[this]{
            if (uploadToken_) failUpload(tr("附件上传超时"));
        });
        connect(&terminal_,&AiTerminal::revoked,this,[this]{
            append("notice",tr("本轮绑定的终端已断开，授权已撤销"));
            emit changed();
        });
        connect(this,&QAbstractItemModel::modelReset,this,&AiController::changesUpdated);
        connect(&workspace_,&AiWorkspace::fileChanged,this,[this](QJsonObject change) {
            recordChange(change,tr("本地"));
        });
        connect(&workspace_,&AiWorkspace::finished,this,[this](QJsonValue id,QJsonObject result,bool ok){
            if (!active_ || closing_) return;
            if (result["code"]=="LOCAL_WORKSPACE_READ_ONLY") append("notice",tr("工作区仅授权读取，已拒绝修改"));
            else if (result["code"]=="INVALID_PATH") append("notice",tr("工作区路径无效或超出授权目录"));
            else if (!ok) append("notice",result["error"].toString(tr("工作区操作失败")));
            else if (result.contains("exitCode")) {
                const auto output=result["stdout"].toString()+result["stderr"].toString();
                append("notice",tr("执行退出码 %1").arg(result["exitCode"].toInt())+"\n"+
                       output.left(8192)+(output.size()>8192 || result["truncated"].toBool() ? tr("\n输出已截断") : QString()));
            }
            else append("notice",tr("工作区操作完成"));
            if (!write({{"op","reply"},{"requestId",id},{"ok",ok},{"result",result}})) close();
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
            if (error==QProcess::FailedToStart) { status_=tr("无法启动 AI 组件"); reset(true); }
        });
        connect(&worker_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{
            if (!closing_) status_=tr("AI 组件已退出");
            reset(!closing_);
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
    QString modelName() const {
        if (!ready_) return {};
        if (current_>=0 && (!chats_[current_].model.isEmpty() || antigravity())) return chats_[current_].model;
        return connectionModel_;
    }
    QStringList history() const {
        QStringList list;
        for (const auto& chat : chats_) list << chat.title;
        return list;
    }
    QStringList recent() const {
        QStringList list;
        if (ready_) for (auto item: recent_.visible()) list.append(item.toObject()["title"].toString());
        return list;
    }
    Q_INVOKABLE QVariantList searchRecent(const QString& query) const {
        return ready_ ? recent_.search(query,directory()) : QVariantList{};
    }
    Q_INVOKABLE void refreshRecent() { if (ready_ && !busy_ && !importToken_) recent_.load(profile_); }
    Q_INVOKABLE bool importHistory() {
        if (!ready_ || busy_ || importToken_ || !request("legacyHistory",{{"cwd",directory()}})) return false;
        importDirectory_=directory();
        importToken_=token_;
        QTimer::singleShot(8000,this,[this,token=token_] {
            if (token!=importToken_) return;
            cancelHistoryImport();
            emit importFinished(tr("读取旧版历史超时"));
        });
        return true;
    }
    Q_INVOKABLE void cancelHistoryImport() {
        if (importToken_) requests_.remove(importToken_);
        importToken_=0;
    }
    Q_INVOKABLE bool editRecent(int i,QString title,bool remove) {
        const auto entry=recent_.visible().at(i).toObject();
        title=title.trimmed();
        if (!ready_ || busy_ || entry.isEmpty() || (!remove && (title.isEmpty() || title.size()>80))) return false;
        const auto id=entry["id"].toString();
        if (!recent_.update(id,title,remove)) return false;
        if (!remove) for (auto& chat: chats_) if (chat.id==id) chat.title=title;
        emit changed();
        return true;
    }
    Q_INVOKABLE void resumeRecent(int i) {
        const auto entry=recent_.visible().at(i).toObject();
        if (!ready_ || busy_ || entry.isEmpty() || !recent_.unchanged()) return;
        const auto id=entry["id"].toString();
        for (int j=0; j<chats_.size(); ++j) if (chats_[j].id==id) return select(j);
        if (!request("restore",{{"conversationId",id},{"cwd",entry["directory"].toString(cwd_)},{"defaultModel",models_.value(0)}}))
            return status(tr("无法提交恢复请求"),pet::Activity::Failed);
        restoring_=entry;
        busy_=true;
        status(tr("正在打开历史会话"),pet::Activity::Connecting);
        expireOperation(token_);
    }
    Q_INVOKABLE void compact() {
        if (!ready_ || busy_ || current_<0 || profile_.value("mode").toInt()==0 ||
            profile_.value("provider").toInt()!=0 || !request("compact",{{"conversationId",chats_[current_].id}})) return;
        busy_=true;
        status(tr("正在请求压缩上下文"),pet::Activity::Thinking);
        expireOperation(token_);
    }
    void expireOperation(int token) {
        QTimer::singleShot(30000,this,[this,token]{
            if (!requests_.remove(token) || closing_) return;
            restoring_={};
            finish(tr("服务未及时响应，当前对话保持不变"),pet::Activity::Failed);
        });
    }
    Q_INVOKABLE void open(QVariantMap profile,QString secret) {
        if (active_) return;
        beginResetModel();
        ++generation_;
        chats_.clear();
        current_=-1;
        endResetModel();
        models_.clear();
        connectionModel_.clear();
        profile_.clear();
        for (auto key : {"mode","provider","host","user","port","url","cwd","model"})
            if (profile.contains(key)) profile_.insert(key,profile.value(key));
        cwd_=profile.value("cwd").toString();
        requestedModel_=profile.value("model").toString();
        active_=true;
        startAiHost(worker_);
        auto msg=QJsonObject::fromVariantMap(profile_);
        if (buildServer && profile_["mode"].toInt()==1) joiningSecret_=secret.toUtf8();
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
        endExecTracking();
        clearUpload();
        clearBuildServer();
        terminal_.release();
        workspace_.release();
        ready_=busy_=false;
        verification_.clear();
        write({{"op","close"}});
        worker_.closeWriteChannel();
        status(tr("正在断开"),pet::Activity::Offline);
    }
    QVariantList turnChanges() const {
        QVariantList result;
        if (current_<0) return result;
        const auto& chat=chats_[current_];
        for (const auto& entry : chat.changes) {
            if (entry.toMap()["sequence"].toULongLong()!=chat.turnSeq) break;
            result.append(entry);
        }
        return result;
    }
    QVariantList changes() const { return current_<0 ? QVariantList{} : chats_[current_].changes; }
    QVariantList executions() const { return current_<0 ? QVariantList{} : chats_[current_].executions; }
    Q_INVOKABLE void copyExecutionOutput(int index) const {
        if (current_<0 || index<0 || index>=chats_[current_].executions.size()) return;
        const auto record=chats_[current_].executions[index].toMap();
        auto output=record.value("output").toString();
        output.replace("\r\n","\n").replace('\r','\n').replace("\n","\r\n");
        QGuiApplication::clipboard()->setText("$ "+record.value("command").toString()+"\r\n"+output);
    }
    QString directory() const { return current_<0 ? cwd_ : chats_[current_].directory; }
    Q_INVOKABLE void cancelBrowse() {
        if (browseToken_) requests_.remove(browseToken_);
        browseToken_=0;
    }
    Q_INVOKABLE void browseDirectory(QString path) {
        cancelBrowse();
        if (!ready_ || busy_ || profile_.value("mode").toInt()!=1 || profile_.value("provider").toInt()!=0 ||
            (!path.isEmpty() && !directories::valid(path)))
            return emit directoryResult({}, {}, tr("请连接 SSH Codex 并填写 Linux 绝对路径"));
        while (path.size()>1 && path.endsWith('/')) path.chop(1);
        browsePath_=path;
        queryDirectory(path.isEmpty() ? "home" : "list");
    }
    Q_INVOKABLE void newChat(QString path=QString()) {
        if (!ready_ || busy_) return;
        if (!path.isEmpty() && (profile_.value("mode").toInt()!=1 || !directories::valid(path)))
            return status(tr("请填写有效的 Linux 绝对路径"),pet::Activity::Failed);
        creatingAt_=path.isEmpty() ? directory() : path;
        if (!request("new",{{"cwd",creatingAt_},{"defaultModel",models_.value(0)}})) return;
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
    bool gatewayReferences() const {
        if (current_<0 || profile_.value("mode").toInt()!=0) return false;
        for (const auto& file: chats_[current_].images.files)
            if (!file.url.startsWith("data:image/")) return true;
        return false;
    }
    bool loadingImages() const { return current_>=0 && chats_[current_].loading; }
    Q_INVOKABLE void chooseImages() {
        if (!ready_ || busy_ || current_<0 || loadingImages()) return;
        const auto start=generation_;
        const int index=current_;
        auto paths=QFileDialog::getOpenFileUrls(nullptr,tr("添加附件"),{},
            tr("所有文件 (*);;图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"));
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
        const auto mode=profile_.value("mode",-1).toInt();
        if (!ready_ || busy_ || current_<0 || loadingImages() || paths.isEmpty() || (mode!=0 && mode!=2 && (mode!=1 || profile_.value("provider").toInt()!=0))) return;
        auto draft=std::make_shared<AiImages>(chats_[current_].images);
        auto error=std::make_shared<QString>();
        auto* loader=QThread::create([draft,error,paths]{ *error=draft->load(paths,true); });
        connect(loader,&QThread::finished,loader,&QObject::deleteLater);
        connect(loader,&QThread::finished,this,[this,draft,error,epoch=generation_,i=current_] {
            if (epoch!=generation_) return;
            chats_[i].loading=false;
            if (error->isEmpty()) chats_[i].images=std::move(*draft);
            if (ready_ && !busy_ && i==current_) status_=!error->isEmpty() ? *error :
                profile_.value("mode").toInt()==2 ? tr("发送时暂存附件并提供给本地 CLI") :
                profile_.value("mode").toInt()==1 ? tr("发送时将附件上传到 SSH 服务器") :
                gatewayReferences() ?
                    tr("普通文件只发送文件名和暂存路径，图片会上传") : tr("发送时将图片提交给网关");
            emit changed();
        });
        chats_[current_].loading=true;
        loader->start();
        emit changed();
    }
    Q_INVOKABLE QString chooseWorkspace() {
        if (!ready_ || busy_) return {};
        return QFileDialog::getExistingDirectory(nullptr,tr("选择本轮允许访问的本地工作区"));
    }
    Q_INVOKABLE bool send(QString text,QString model,QString effort,TerminalSession* target=nullptr,
                          int permission=0,QString folder=QString(),int access=0) {
        if (access<0 || access>3 || (access && folder.trimmed().isEmpty())) return false;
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
        if (access) {
#ifndef Q_OS_WIN
            if (folder.startsWith('/')) folder="Z:"+folder;
#endif
            workspace_.bind(folder,access);
            payload+="\n\n[SerialCtl active workspace: Windows local, this turn only. Use mcp_workspace_* with relative paths. ";
            payload+=access==1 ? "Read only.]" : access==2 ? "File read/write, no execution.]" : "File read/write and execution.]";
        }
        QJsonObject params{{"conversationId",chat.id},{"text",payload},{"defaultModel",model},
                           {"effort",effort},{"cwd",directory()}};
        const bool upload=!chat.images.files.isEmpty() && profile_.value("mode").toInt()==1;
        if (upload) pendingTurn_=params;
        else if (!chat.images.files.isEmpty()) {
            if (profile_.value("mode").toInt()==2) params["localFiles"]=chat.images.localFiles();
            else {
                const auto images=chat.images.urls();
                const auto staged=chat.images.localFiles(true);
                if (!images.isEmpty()) params["imageDataUrls"]=images;
                if (!staged.isEmpty()) params["localFiles"]=staged;
            }
        }
        if (upload ? !uploadRequest("uploadStart",{{"files",chat.images.localFiles()}}) : !request("send",params)) {
            clearUpload();
            terminal_.release();
            workspace_.release();
            return false;
        }
        busy_=true;
        remembered_=false;
        if (!chat.images.files.isEmpty()) {
            pendingText_=text;
            pendingAccess_=access!=0;
            pendingPermission_=permission!=0;
        } else showTurn(text,access!=0,permission!=0);
        status(upload ? tr("正在准备 SSH 附件…") : tr("正在思考…"),pet::Activity::Thinking);
        return true;
    }
    Q_INVOKABLE void stop() {
        if (!ready_ || !busy_ || stopping_ || current_<0 || !restoring_.isEmpty() || requests_.values().contains("compact") || requests_.values().contains("new")) return;
        if (uploadToken_) return failUpload(tr("已停止上传"),true);
        stopping_=true;
        terminal_.release();
        workspace_.release();
        status(tr("正在停止…"),pet::Activity::Stopped);
        stopRequest();
    }
signals:
    void executionsUpdated();
    void importFinished(const QString& note);
    void attachmentsAccepted();
    void changesUpdated();
    void directoryResult(QString path,QStringList children,QString error);
    void changed();
    void updated();
};
}

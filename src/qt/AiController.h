#pragma once
#include <QAbstractListModel>
#include <QClipboard>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include "PetController.h"
#include "AiTerminal.h"
#include "AiImages.h"
#include "AiRecent.h"
#include "AiDirectories.h"
#include "AiWorkspace.h"
#include "AiHostProcess.h"
#include "AiVault.h"
#include "WorkspacePractices.h"
#include "McpSecurity.h"
#include "McpToolPolicy.h"
#include "LocalCmdRunner.h"
#include "AiProtocol.h"
#include <QFileDialog>
#include <QGuiApplication>
#include <QThread>
#include <QTimer>
#include <memory>
#include <functional>

namespace serialctl::qt {

class AiDisplayModel : public QAbstractListModel {
    Q_OBJECT
    QVector<QVariantMap> items_;
public:
    enum Roles { ItemRole = Qt::UserRole + 1 };
    explicit AiDisplayModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}
    QHash<int, QByteArray> roleNames() const override { return {{ItemRole, "item"}}; }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : items_.size(); }
    QVariant data(const QModelIndex& idx, int role = Qt::DisplayRole) const override {
        if (!idx.isValid() || idx.row() < 0 || idx.row() >= items_.size()) return {};
        return role == ItemRole ? QVariant::fromValue(items_[idx.row()]) : QVariant{};
    }
    void sync(QVector<QVariantMap> next, bool forceReset = false) {
        if (forceReset || items_.isEmpty() || next.isEmpty()) {
            if (items_.isEmpty() && next.isEmpty()) return;
            beginResetModel();
            items_ = std::move(next);
            endResetModel();
            return;
        }
        const int common = qMin(items_.size(), next.size());
        bool keysMatch = true;
        for (int i = 0; i < common; ++i) {
            if (items_[i].value(QStringLiteral("key")) != next[i].value(QStringLiteral("key")) ||
                items_[i].value(QStringLiteral("kind")) != next[i].value(QStringLiteral("kind"))) {
                keysMatch = false;
                break;
            }
        }
        if (!keysMatch) {
            beginResetModel();
            items_ = std::move(next);
            endResetModel();
            return;
        }
        for (int i = 0; i < common; ++i) {
            if (items_[i] != next[i]) {
                items_[i] = next[i];
                emit dataChanged(index(i), index(i), {ItemRole});
            }
        }
        if (next.size() > items_.size()) {
            beginInsertRows({}, items_.size(), next.size() - 1);
            for (int i = items_.size(); i < next.size(); ++i) items_.push_back(next[i]);
            endInsertRows();
        } else if (next.size() < items_.size()) {
            beginRemoveRows({}, next.size(), items_.size() - 1);
            items_.resize(next.size());
            endRemoveRows();
        }
    }
};

class AiController : public QAbstractListModel {
    Q_OBJECT
    friend struct AiControllerTestAccess;
    Q_PROPERTY(QVariantList turnChanges READ turnChanges NOTIFY changesUpdated)
    Q_PROPERTY(QVariantList changes READ changes NOTIFY changesUpdated)
    Q_PROPERTY(QVariantList remoteGitEntries READ remoteGitEntries NOTIFY remoteGitUpdated)
    Q_PROPERTY(QString remoteGitNotice READ remoteGitNotice NOTIFY remoteGitUpdated)
    Q_PROPERTY(QString remoteGitPreview READ remoteGitPreview NOTIFY remoteGitUpdated)
    Q_PROPERTY(bool remoteGitBusy READ remoteGitBusy NOTIFY remoteGitUpdated)
    Q_PROPERTY(bool remoteGitIsRepo READ remoteGitIsRepo NOTIFY remoteGitUpdated)
    Q_PROPERTY(QVariantList executions READ executions NOTIFY executionsUpdated)
    Q_PROPERTY(QVariantList displayItems READ displayItems NOTIFY updated)
    Q_PROPERTY(QObject* displayModel READ displayModel CONSTANT)
    Q_PROPERTY(bool trackRemoteChanges READ trackRemoteChanges WRITE setTrackRemoteChanges NOTIFY changed)
    Q_PROPERTY(QString directory READ directory NOTIFY changed)
    Q_PROPERTY(QString terminalLabel READ terminalLabel NOTIFY changed)
    Q_PROPERTY(TerminalSession* monitorTarget READ monitorTarget WRITE setMonitorTarget NOTIFY monitorTargetChanged)
    Q_PROPERTY(int sidebarTab READ sidebarTab WRITE setSidebarTab NOTIFY sidebarTabChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool canReconnect READ canReconnect NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool compacting READ compacting NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString connectionError READ connectionError NOTIFY changed)
    Q_PROPERTY(QStringList models READ models NOTIFY changed)
    Q_PROPERTY(QString selectedModel READ selectedModel NOTIFY changed)
    Q_PROPERTY(QString modelName READ modelName NOTIFY changed)
    Q_PROPERTY(QStringList history READ history NOTIFY changed)
    Q_PROPERTY(int current READ current NOTIFY changed)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY changed)
    Q_PROPERTY(QVariantMap verification READ verification NOTIFY changed)
    Q_PROPERTY(QStringList recent READ recent NOTIFY changed)
    Q_PROPERTY(bool gatewayReferences READ gatewayReferences NOTIFY changed)
    Q_PROPERTY(QStringList images READ images NOTIFY changed)
    Q_PROPERTY(bool loadingImages READ loadingImages NOTIFY changed)
    Q_PROPERTY(QVariantList savedGateways READ savedGateways NOTIFY savedConfigsChanged)
    Q_PROPERTY(QVariantList savedSsh READ savedSsh NOTIFY savedConfigsChanged)
    struct Message { QString role,id,body; };
    struct Chat { QString id,title; QVector<Message> rows; AiImages images; bool loading=false; QString directory; QVariantList changes; quint64 turnSeq=0; QVariantList executions; QString model; };
    QVector<Chat> chats_;
    AiDisplayModel displayModel_{this};
    quint64 generation_ = 0;
    int current_ = -1, token_ = 0;
    QHash<int,QString> requests_;
    QString status_ = tr("AI 未连接"), task_, cwd_, requestedModel_;
    QStringList models_;
    QString connectionModel_, selectedModel_;
    bool lazyInitialChat_ = false;
    AiImages draftImages_;
    bool draftLoading_ = false;
    struct DeferredSend {
        bool active = false;
        QString text, model, effort, folder, remoteDir;
        QPointer<TerminalSession> target;
        int permission = 0, access = 0;
    } deferredSend_;
    int remoteGitToken_ = 0;
    QVariantList remoteGitEntries_;
    QString remoteGitNotice_, remoteGitPreview_;
    bool remoteGitIsRepo_ = false;
    QPointer<TerminalSession> remoteDiffSession_;
    QString remoteDiffDir_, remoteDiffMark_, remoteDiffFinishStatus_;
    pet::Activity remoteDiffFinishActivity_ = pet::Activity::Done;
    bool remoteDiffBeforePending_ = false, remoteDiffAfterPending_ = false;
    QJsonObject remoteDiffPendingParams_;
    QMetaObject::Connection remoteDiffBeforeConn_, remoteDiffAfterConn_, remoteDiffStateConn_;
    void clearRemoteDiff() {
        disconnect(remoteDiffBeforeConn_);
        disconnect(remoteDiffAfterConn_);
        disconnect(remoteDiffStateConn_);
        if ((remoteDiffBeforePending_ || remoteDiffAfterPending_) && remoteDiffSession_)
            remoteDiffSession_->cancelRemoteDiff();
        remoteDiffBeforePending_ = remoteDiffAfterPending_ = false;
        remoteDiffSession_.clear();
        remoteDiffDir_.clear();
        remoteDiffMark_.clear();
        remoteDiffFinishStatus_.clear();
        remoteDiffPendingParams_ = {};
    }
    bool antigravity() const {
        return profile_.value("mode").toInt()!=0 && profile_.value("provider").toInt()==1;
    }
    static QString reportedModel(const QJsonObject& result) {
        return result["defaultModel"].toString().simplified().left(512);
    }
    int practiceToken_=0, practiceChat_=-1;
    int browseToken_=0, mkdirToken_=0, importToken_=0;
    QString importDirectory_;
    QString browsePath_, mkdirPath_, creatingAt_;
    bool trackRemoteChanges_ = false;
    static bool isGeneratedRecentTitle(const QString& title) {
        static const QRegularExpression re(QStringLiteral("^\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}:\\d{2} · [0-9a-f]{4}$"));
        return re.match(title).hasMatch();
    }
    static QString summarizeTitle(const QString& raw, int maxChars = 36) {
        QString s = raw.simplified();
        if (s.size() > maxChars) {
            s = s.left(maxChars - 1);
            if (!s.isEmpty() && s.at(s.size() - 1).isHighSurrogate()) s.chop(1);
            s += QStringLiteral("…");
        }
        return s;
    }
    static QString firstUserTitleFromRows(const QVector<Message>& rows) {
        for (const auto& r : rows) {
            if (r.role == QStringLiteral("user")) {
                const QString line = r.body.section(QLatin1Char('\n'), 0, 0).trimmed();
                const QString summary = summarizeTitle(line.isEmpty() ? r.body : line);
                if (!summary.isEmpty()) return summary;
            }
        }
        return {};
    }
    static QString firstUserTitleFromSnap(const QJsonObject& snap) {
        const QString saved = snap.value(QStringLiteral("title")).toString().trimmed();
        if (!saved.isEmpty() && !isGeneratedRecentTitle(saved)) return saved;
        for (const auto& item : snap.value(QStringLiteral("rows")).toArray()) {
            const auto row = item.toObject();
            if (row.value(QStringLiteral("role")).toString() == QStringLiteral("user")) {
                const QString body = row.value(QStringLiteral("body")).toString();
                const QString line = body.section(QLatin1Char('\n'), 0, 0).trimmed();
                const QString summary = summarizeTitle(line.isEmpty() ? body : line);
                if (!summary.isEmpty()) return summary;
            }
        }
        return {};
    }
    static QString stepPreviewText(const QString& raw) {
        QString s = raw;
        s.replace(QStringLiteral("**"), QString());
        s.replace(QLatin1Char('`'), QString());
        s = s.simplified();
        if (s.size() > 64) s = s.left(63) + QStringLiteral("…");
        return s;
    }
    static bool looksLikeFailureNotice(const QString& text) {
        return text.contains(QStringLiteral("失败")) || text.contains(QStringLiteral("拒绝")) ||
               text.contains(QStringLiteral("错误")) || text.contains(QStringLiteral("超时")) ||
               text.contains(QStringLiteral("无效")) || text.contains(QStringLiteral("无法")) ||
               text.contains(QStringLiteral("已断开"));
    }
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
    bool compacting_ = false, compactSawCompacted_ = false, autoCompacting_ = false;
    bool authRetryPending_ = false;
    QString authRetryMessage_;
    QString connectionError_;
    bool failedDisconnect_ = false;
    QByteArray retrySecret_;
    bool pendingSaveOnRetry_ = false;
    QString compactTurn_;
    AiTerminal terminal_;
    AiWorkspace workspace_;
    QString activeLocalFolder_;
    int activeLocalLevel_ = 0;
    QPointer<TerminalSession> activeRemoteSession_;
    QString activeRemotePath_;
    int activeRemotePermission_ = 0;
    QPointer<TerminalSession> monitorTarget_;
    QMetaObject::Connection monitorState_, monitorDestroyed_;
    int sidebarTab_ = 0;
    QProcess worker_;
    QTimer uploadTimer_;
    QTimer displayTimer_;
    QTimer compactTimer_;
    QElapsedTimer lastCompactNotice_;
    QSet<QString> finishedTurns_;
    QSet<QString> commentaryMessageIds_;
    QPointer<QProcess> activeLocalCmd_;
    int uploadToken_=0;
    QJsonObject pendingTurn_;
    QString pendingText_;
    QString pendingRemoteDir_;
    bool pendingAccess_=false, pendingPermission_=false;
    bool turnExplicitTerminalLock_ = false;
    void showTurn(const QString& text,bool access,bool permission,const QString& remoteDir = {}) {
        auto& chat=chats_[current_];
        if (chat.title==tr("新对话 %1").arg(current_+1) || isGeneratedRecentTitle(chat.title)) {
            const QString summary = summarizeTitle(text);
            if (!summary.isEmpty()) chat.title = summary;
        }
        ++chat.turnSeq;
        emit changesUpdated();
        const auto names=images();
        append("user",names.isEmpty() ? text : text+"\n"+tr("附件  ")+names.join(" · "));
        if (access) append("notice",tr("本轮工作区授权  ")+workspace_.label());
        if (permission) {
            append("notice",remoteDir.isEmpty()
                ? tr("本轮终端授权  ")+terminal_.label()
                : tr("本轮远程工作区  ")+terminal_.label()+" · "+remoteDir);
        }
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
    QVariantList savedGateways_, savedSsh_;
    bool pendingSaveSecret_=false;
    QByteArray pendingSecret_;
    static QString vaultMetaKey(const QString& prefix,const QString& id) {
        return prefix+QString::fromLatin1(QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex());
    }
    void clearPendingSecret() {
        if (!pendingSecret_.isEmpty()) pendingSecret_.fill(0);
        pendingSecret_.clear();
        pendingSaveSecret_=false;
    }
    void clearRetrySecret() {
        if (!retrySecret_.isEmpty()) retrySecret_.fill(0);
        retrySecret_.clear();
        pendingSaveOnRetry_ = false;
    }
    void saveActiveSecret() {
        if (!pendingSaveSecret_ || pendingSecret_.isEmpty()) {
            clearPendingSecret();
            return;
        }
        QString secret=QString::fromUtf8(pendingSecret_);
        clearPendingSecret();
        const int mode=profile_.value("mode").toInt();
        if (mode==0) {
            const auto url=AiVault::normalizeGatewayUrl(profile_.value("url").toString());
            if (AiVault::gateway(url).save(secret)) {
                const auto model=profile_.value("model").toString().trimmed();
                const auto key=vaultMetaKey("ai/gwModel/",url);
                if (model.isEmpty()) settings_.remove(key);
                else settings_.setValue(key,model);
                settings_.sync();
                refreshSavedConfigs();
            }
        } else if (mode==1) {
            const auto host=AiVault::normalizeHost(profile_.value("host").toString());
            const int port=profile_.value("port",22).toInt();
            const auto user=profile_.value("user").toString().trimmed();
            if (AiVault::ssh(host,port,user).save(secret)) {
                const auto metaKey=vaultMetaKey("ai/sshMeta/",host+":"+QString::number(port)+"/"+user);
                settings_.setValue(metaKey+"/provider",profile_.value("provider",0).toInt());
                settings_.setValue(metaKey+"/cwd",profile_.value("cwd").toString());
                settings_.setValue(metaKey+"/platformMode",profile_.value("platformMode",false).toBool());
                settings_.setValue(metaKey+"/employeeNumber",profile_.value("employeeNumber").toString());
                settings_.sync();
                refreshSavedConfigs();
            }
        }
        if (!secret.isEmpty()) secret.fill(QChar(0));
    }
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
    void cancelActiveLocalCmd() {
        if (activeLocalCmd_) {
            auto* proc = activeLocalCmd_.data();
            activeLocalCmd_.clear();
#ifdef Q_OS_WIN
            const qint64 pid = proc->processId();
            if (pid > 0)
                QProcess::startDetached(QStringLiteral("taskkill.exe"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(pid)});
#endif
            proc->kill();
        }
    }
    void recordFinishedTurn(const QString& turnId) {
        if (turnId.isEmpty()) return;
        if (finishedTurns_.size() >= 128) finishedTurns_.clear();
        finishedTurns_.insert(turnId);
    }
    void clearCompactionState() {
        compactTimer_.stop();
        compacting_ = false;
        compactSawCompacted_ = false;
        autoCompacting_ = false;
        compactTurn_.clear();
    }
    static QString explainServiceError(const QString& raw) {
        if (raw.trimmed().isEmpty()) return tr("AI 服务返回错误");
        return QString::fromStdString(serialctl::ai::ExplainServiceError(raw.toStdString()));
    }
    void reset(bool failed = false) {
        displayTimer_.stop();
        clearCompactionState();
        finishedTurns_.clear();
        commentaryMessageIds_.clear();
        lastCompactNotice_.invalidate();
        cancelActiveLocalCmd();
        pendingText_.clear();
        deferredSend_ = {};
        draftImages_.files.clear();
        draftLoading_ = false;
        selectedModel_.clear();
        remoteGitToken_ = 0;
        remoteGitEntries_.clear();
        remoteGitNotice_.clear();
        remoteGitPreview_.clear();
        remoteGitIsRepo_ = false;
        emit remoteGitUpdated();
        clearUpload();
        clearPendingSecret();
        clearBuildServer();
        if (!failed) {
            connectionError_.clear();
            clearRetrySecret();
        }
        active_ = ready_ = busy_ = closing_ = stopping_ = false;
        terminal_.release();
        workspace_.release();
        activeLocalFolder_.clear();
        activeLocalLevel_ = 0;
        activeRemoteSession_.clear();
        activeRemotePath_.clear();
        activeRemotePermission_ = 0;
        restoring_={};
        verification_.clear();
        browseToken_=0;
        mkdirToken_=0;
        importToken_=0;
        requests_.clear();
        practiceToken_=0;
        clearRemoteDiff();
        task_.clear();
        status(failed && !connectionError_.isEmpty()
                   ? connectionError_
                   : (status_.isEmpty() || status_ == tr("正在断开") ? tr("AI 未连接") : status_),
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
    void notifyDisplayUpdated(bool forceReset = false) {
        displayTimer_.stop();
        displayModel_.sync(buildDisplayItems(), forceReset);
        emit updated();
    }
    void scheduleDisplayUpdate() {
        int delayMs = 75;
        if (current_ >= 0 && current_ < chats_.size() && !chats_[current_].rows.isEmpty()) {
            const int len = chats_[current_].rows.last().body.size();
            if (len > 6000) delayMs = 220;
            else if (len > 2000) delayMs = 140;
        }
        if (!displayTimer_.isActive()) displayTimer_.start(delayMs);
    }
    void append(const QString& role,const QString& body,const QString& id = {},bool replace = false) {
        if (current_<0) return;
        auto& rows = chats_[current_].rows;
        if (!id.isEmpty()) {
            for (int i=rows.size()-1; i>=0; --i) {
                const auto& existingRole = rows[i].role;
                if (existingRole == QStringLiteral("user") || existingRole == QStringLiteral("compacted"))
                    break;
                if (existingRole != role) {
                    const bool roleTransition = replace && rows[i].id == id &&
                        ((role == QStringLiteral("assistant") && existingRole == QStringLiteral("commentary")) ||
                         (role == QStringLiteral("commentary") && existingRole == QStringLiteral("assistant")));
                    if (!roleTransition)
                        break;
                }
                if (rows[i].id != id) continue;
                rows[i].role = role;
                if (replace) rows[i].body = body;
                else rows[i].body += body;
                emit dataChanged(index(i),index(i),{Qt::UserRole, Qt::UserRole+1});
                if (replace) notifyDisplayUpdated();
                else scheduleDisplayUpdate();
                return;
            }
        }
        beginInsertRows({},rows.size(),rows.size());
        rows.push_back({role,id,body});
        endInsertRows();
        if (role == QStringLiteral("assistant") || role == QStringLiteral("thinking") ||
            role == QStringLiteral("commentary")) scheduleDisplayUpdate();
        else notifyDisplayUpdated();
    }
    void setModels(const QJsonObject& result) {
        QStringList list;
        for (const auto& model : result["models"].toArray()) {
            const auto id = model.toObject()["id"].toString(model.toString());
            if (!id.isEmpty() && !list.contains(id)) list << id;
        }
        auto preferred = result["defaultModel"].toString();
        if (preferred.isEmpty()) preferred = !connectionModel_.isEmpty() ? connectionModel_ : requestedModel_;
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
            {"diff",diff.left(49152)},{"fullText",item["fullText"].toString().left(131072)},
            {"addedLines",item["addedLines"].toInt()},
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
            const auto remoteDir=pendingRemoteDir_;
            pendingText_.clear();
            pendingRemoteDir_.clear();
            showTurn(text,pendingAccess_,pendingPermission_,remoteDir);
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
    void saveCurrentHistorySnapshot() {
        if (current_ < 0 || current_ >= chats_.size()) return;
        const auto& chat = chats_[current_];
        const QString prof = recent_.profileId();
        if (prof.isEmpty() || chat.id.isEmpty()) return;
        if (chat.rows.isEmpty() && chat.changes.isEmpty() && chat.executions.isEmpty()) return;
        QJsonArray rows;
        for (const auto& r : chat.rows)
            rows.append(QJsonObject{{QStringLiteral("role"), r.role}, {QStringLiteral("id"), r.id}, {QStringLiteral("body"), r.body}});
        QString snapTitle = chat.title;
        if (snapTitle.isEmpty() || snapTitle == tr("新对话 %1").arg(current_ + 1) || isGeneratedRecentTitle(snapTitle)) {
            const QString derived = firstUserTitleFromRows(chat.rows);
            if (!derived.isEmpty()) snapTitle = derived;
        }
        AiHistoryStore::save(settings_, prof, chat.id, snapTitle, chat.directory, chat.model, chat.turnSeq, rows, chat.changes, chat.executions);
    }
    void finish(QString text,pet::Activity activity) {
        clearCompactionState();
        clearRemoteDiff();
        cancelActiveLocalCmd();
        endExecTracking();
        saveCurrentHistorySnapshot();
        commentaryMessageIds_.clear();
        pendingText_.clear();
        pendingRemoteDir_.clear();
        turnExplicitTerminalLock_ = false;
        terminal_.release();
        workspace_.release();
        busy_=stopping_=false;
        task_.clear();
        notifyDisplayUpdated();
        status(text,activity);
    }
    void replyTool(const QJsonValue& requestId, const QJsonObject& result, bool ok) {
        if (!active_ || closing_) return;
        if (!write({{"op","reply"},{"requestId",requestId},{"ok",ok},{"result",result}})) close();
    }
    static QString sidebarTabName(int tab) {
        return tab == 1 ? QStringLiteral("changes") : tab == 2 ? QStringLiteral("executions") : QStringLiteral("terminal");
    }
    void handleSerialToolRequest(const QJsonObject& event) {
        if (stopping_ || !busy_ || current_<0 || event["conversationId"].toString()!=chats_[current_].id ||
            task_.isEmpty() || event["taskId"].toString()!=task_) {
            write({{"op","reply"},{"requestId",event["requestId"]},{"ok",false},
                   {"result",QJsonObject{{"error","Inactive AI turn"}}}});
            return;
        }
        const auto reqId = event["requestId"];
        const auto name = event["tool"].toString();
        const auto args = event["arguments"].toObject();
        if (name.startsWith("mcp_workspace_")) {
            const auto detail = name == "mcp_workspace_exec" ? args["command"].toString() : args["path"].toString();
            append("notice", name + "  " + detail.left(4096));
            status(tr("正在操作工作区…"), pet::Activity::Working);
            return workspace_.dispatch(event);
        }
        if ((name == "serialctl_power_get" || name == "mcp_power_get") && hostHooks.powerGet) {
            const auto res = hostHooks.powerGet();
            append("notice", tr("已查询电源状态（%1）").arg(res.value("remote").toBool() ? tr("远程") : tr("本地")));
            replyTool(reqId, res, !res.contains("error"));
            return;
        }
        if ((name == "serialctl_power_output" || name == "mcp_power_output") && hostHooks.powerAsync && hostHooks.powerGet) {
            if (name == "mcp_power_output" && hostHooks.mcpReadOnly && hostHooks.mcpReadOnly()) {
                const QString msg = tr("MCP 服务当前处于仅只读模式，已拒绝电源输出操作");
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            const auto snap = hostHooks.powerGet();
            const auto argsJson = nlohmann::json::parse(QJsonDocument(args).toJson(QJsonDocument::Compact).toStdString(), nullptr, false);
            const auto chJson = nlohmann::json::parse(QJsonDocument(snap.value("selectedChannels").toArray()).toJson(QJsonDocument::Compact).toStdString(), nullptr, false);
            const auto check = serialctl::mcp::McpSecurity::ValidatePowerCall(
                "power.output", argsJson.is_object() ? argsJson : nlohmann::json::object(),
                chJson.is_array() ? chJson : nlohmann::json::array(),
                snap.value("authorized").toBool());
            if (!check.allowed) {
                const QString msg = QString::fromStdString(check.errorMessage);
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            append("notice", tr("电源%1请求（%2）").arg(
                args.value("enabled").toBool() ? tr("上电") : tr("下电"),
                snap.value("remote").toBool() ? tr("远程") : tr("本地")));
            status(tr("正在执行电源操作…"), pet::Activity::Working);
            const auto turnTask = task_;
            const auto turnGen = generation_;
            hostHooks.powerAsync(QStringLiteral("output"), args, [this, reqId, turnTask, turnGen](QJsonObject res) {
                if (!active_ || closing_ || stopping_ || !busy_ || task_ != turnTask || generation_ != turnGen) return;
                const bool ok = !res.contains("error");
                append("notice", ok ? tr("电源指令已提交（动作 %1）").arg(res.value("id").toString())
                                    : res.value("error").toString(tr("电源操作失败")));
                replyTool(reqId, res, ok);
                status(tr("正在思考…"), pet::Activity::Thinking);
            });
            return;
        }
        if ((name == "serialctl_power_action" || name == "mcp_power_action") && hostHooks.powerAsync) {
            const auto turnTask = task_;
            const auto turnGen = generation_;
            hostHooks.powerAsync(QStringLiteral("action"), args, [this, reqId, turnTask, turnGen](QJsonObject res) {
                if (!active_ || closing_ || stopping_ || !busy_ || task_ != turnTask || generation_ != turnGen) return;
                replyTool(reqId, res, !res.contains("error"));
            });
            return;
        }
        if (name == "mcp_ai_list_terminals" && hostHooks.connectedSessions) {
            const auto list = hostHooks.connectedSessions(monitorTarget_);
            const QString selId = (monitorTarget_ && monitorTarget_->connected() && hostHooks.sessionId)
                ? QStringLiteral("session-%1").arg(hostHooks.sessionId(monitorTarget_)) : QString();
            const QJsonObject res{
                {QStringLiteral("ok"), true},
                {QStringLiteral("selectedSessionId"), selId},
                {QStringLiteral("sidebarTab"), sidebarTabName(sidebarTab_)},
                {QStringLiteral("terminals"), list}
            };
            append("notice", tr("已列出 AI 实时终端（%1 个可用）").arg(list.size()));
            replyTool(reqId, res, true);
            return;
        }
        if (name == "mcp_ai_select_terminal" && hostHooks.sessionById) {
            const auto res = selectMonitorForAi(args.value("sessionId").toString(), true);
            const bool ok = !res.contains("error");
            append("notice", ok
                ? (res.value("sessionId").toString().isEmpty()
                    ? tr("已清空 AI 实时终端选择")
                    : tr("已切换 AI 实时终端  %1 (%2)").arg(res.value("address").toString(), res.value("sessionId").toString()))
                : res.value("error").toString(tr("切换 AI 实时终端失败")));
            replyTool(reqId, res, ok);
            return;
        }
        if (name == "mcp_ai_switch_tab" && hostHooks.mcpInvoke) {
            const auto res = switchTabForAi(args.value("tab").toString());
            const bool ok = !res.contains("error");
            append("notice", ok ? tr("已切换 AI 右侧面板  %1").arg(res.value("tab").toString())
                                : res.value("error").toString(tr("切换 AI 右侧面板失败")));
            replyTool(reqId, res, ok);
            return;
        }
        if (name == "serialctl_sessions" && hostHooks.connectedSessions) {
            const auto list = hostHooks.connectedSessions(monitorTarget_);
            const QJsonObject res{
                {QStringLiteral("ok"), true},
                {QStringLiteral("sessions"), list},
                {QStringLiteral("selectedInAiMonitor"), (monitorTarget_ && monitorTarget_->connected() && hostHooks.sessionId)
                    ? QStringLiteral("session-%1").arg(hostHooks.sessionId(monitorTarget_)) : QString()},
                {QStringLiteral("activeTurnSessionId"), terminal_.target() ? terminal_.id() : QString()}
            };
            append("notice", tr("已查询可用终端会话（%1 个）").arg(list.size()));
            replyTool(reqId, res, true);
            return;
        }
        if (name == "mcp_session_switch" && hostHooks.sessionById) {
            // Never kick the user out of the AI view by switching left-side cards:
            // redirect to the AI right-side live terminal selector instead.
            auto res = selectMonitorForAi(args.value("sessionId").toString(), true);
            const bool ok = !res.contains("error");
            if (ok) {
                res[QStringLiteral("redirectedFrom")] = QStringLiteral("session.switch");
                res[QStringLiteral("note")] = tr("已切换 AI 右侧实时终端（未切换左侧会话卡片）");
            }
            append("notice", ok
                ? tr("已切换 AI 右侧实时终端  %1 (%2)").arg(res.value("address").toString(), res.value("sessionId").toString())
                : res.value("error").toString(tr("切换 AI 实时终端失败")));
            replyTool(reqId, res, ok);
            return;
        }
        if (name == "mcp_cmd_exec" || name == "mcp_ps_exec") {
            const bool isPs = (name == "mcp_ps_exec");
            if (hostHooks.mcpReadOnly && hostHooks.mcpReadOnly()) {
                const QString msg = tr("MCP 服务当前处于仅只读模式，已拒绝本机命令执行");
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            if (workspace_.accessLevel() == 1 || workspace_.accessLevel() == 2) {
                const QString modeText = workspace_.accessLevel() == 1 ? tr("只读") : tr("仅读写文件");
                const QString msg = tr("当前本地工作区仅授权%1（未授权执行命令），已拒绝调用本机 CMD/PowerShell").arg(modeText);
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            const QString command = args.value(QStringLiteral("command")).toString().trimmed();
            QString cwd = args.value(QStringLiteral("cwd")).toString().trimmed();
            if (cwd.isEmpty()) cwd = args.value(QStringLiteral("workingDirectory")).toString().trimmed();
            if (cwd.isEmpty()) {
                if (!workspace_.root().isEmpty()) cwd = workspace_.root();
                else if (activeLocalLevel_ >= 3 && !activeLocalFolder_.trimmed().isEmpty())
                    cwd = activeLocalFolder_.trimmed();
            }
            const int timeoutMs = args.value(QStringLiteral("timeoutMs")).toInt(30000);
            const QString execId = QStringLiteral("local-%1-%2").arg(isPs ? QStringLiteral("ps") : QStringLiteral("cmd")).arg(++token_);
            const QString execKind = isPs ? QStringLiteral("powershell") : QStringLiteral("cmd");
            const QString label = isPs ? QStringLiteral("本机 PowerShell") : QStringLiteral("本机 CMD");
            recordExec({{QStringLiteral("execId"), execId},
                        {QStringLiteral("execKind"), execKind},
                        {QStringLiteral("command"), command},
                        {QStringLiteral("completed"), false}});
            append("notice", label + QStringLiteral("  ") + command.left(1024));
            status(tr("正在执行本机命令…"), pet::Activity::Working);
            const auto turnTask = task_;
            const auto turnGen = generation_;
            cancelActiveLocalCmd();
            auto cb = [this, reqId, execId, execKind, label, command, turnTask, turnGen](QJsonObject res) {
                activeLocalCmd_.clear();
                if (!active_ || closing_ || stopping_ || !busy_ || task_ != turnTask || generation_ != turnGen) return;
                const bool ok = !res.contains(QStringLiteral("error"));
                const int code = res.value(QStringLiteral("exitCode")).toInt(-1);
                const QString combined = res.value(QStringLiteral("stdout")).toString() +
                                         res.value(QStringLiteral("stderr")).toString();
                recordExec({{QStringLiteral("execId"), execId},
                            {QStringLiteral("execKind"), execKind},
                            {QStringLiteral("command"), command},
                            {QStringLiteral("completed"), true},
                            {QStringLiteral("failed"), !ok || code != 0 || res.value(QStringLiteral("timedOut")).toBool()},
                            {QStringLiteral("execOutput"), combined.left(32768)}});
                if (!ok) append("notice", res.value(QStringLiteral("error")).toString(tr("本机命令执行失败")));
                else append("notice", tr("%1 退出码 %2").arg(label).arg(code));
                replyTool(reqId, res, ok);
                status(tr("正在思考…"), pet::Activity::Thinking);
            };
            activeLocalCmd_ = isPs ? runLocalPowerShellAsync(this, command, cwd, timeoutMs, std::move(cb))
                                   : runLocalCmdAsync(this, command, cwd, timeoutMs, std::move(cb));
            return;
        }
        if (name == "serialctl_recover") {
            const QString msg = tr("电源自动恢复仅支持已在电源页绑定本地通道的设备；请先调用 serialctl_power_get 核对绑定状态");
            append("notice", msg);
            replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
            return;
        }
        if (name.startsWith("mcp_") && hostHooks.mcpInvoke) {
            const auto mcpMethod = QString::fromStdString(serialctl::ai::ResolveMcpMethodFromDynamicTool(name.toStdString()));
            if (mcpMethod.isEmpty()) {
                const QString msg = tr("未识别的 MCP 工具：%1").arg(name);
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            if (hostHooks.mcpReadOnly && hostHooks.mcpReadOnly() && !mcpReadOnlyTool(mcpMethod.toStdString())) {
                const QString msg = tr("MCP 服务当前处于仅只读模式，已拒绝写入或控制操作：%1").arg(mcpMethod);
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            if (mcpMethod == QStringLiteral("session.connect_cmd") &&
                (workspace_.accessLevel() == 1 || workspace_.accessLevel() == 2)) {
                const QString modeText = workspace_.accessLevel() == 1 ? tr("只读") : tr("仅读写文件");
                const QString msg = tr("当前本地工作区仅授权%1（未授权执行命令），已拒绝新建本机 CMD 会话").arg(modeText);
                append("notice", msg);
                replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                return;
            }
            QJsonObject effectiveArgs = args;
            if (mcpMethod.startsWith(QStringLiteral("session.connect_")))
                effectiveArgs[QStringLiteral("preserveSelection")] = true;
            if (mcpMethod.startsWith(QStringLiteral("sftp.")) && !effectiveArgs.contains(QStringLiteral("sessionId")) &&
                terminal_.target() && terminal_.target()->ssh() && terminal_.target()->connected()) {
                effectiveArgs[QStringLiteral("sessionId")] = terminal_.id();
            }
            if (terminal_.target() && !terminal_.writable()) {
                const QString targetSid = effectiveArgs.value(QStringLiteral("sessionId")).toString();
                const bool targetsBound = targetSid.isEmpty() || targetSid == terminal_.id();
                const bool mutatesTerminal = mcpMethod == QStringLiteral("terminal.send_text") ||
                    mcpMethod == QStringLiteral("terminal.send_bytes") || mcpMethod == QStringLiteral("terminal.send_key") ||
                    mcpMethod == QStringLiteral("terminal.command") || mcpMethod == QStringLiteral("terminal.clear");
                const bool mutatesSftp = mcpMethod == QStringLiteral("sftp.mkdir") || mcpMethod == QStringLiteral("sftp.rename") ||
                    mcpMethod == QStringLiteral("sftp.delete") || mcpMethod == QStringLiteral("sftp.chmod") ||
                    mcpMethod == QStringLiteral("sftp.upload");
                if (targetsBound && (mutatesTerminal || mutatesSftp)) {
                    const QString msg = tr("本轮终端/远程工作区仅授权只读，已拒绝写入修改操作");
                    append("notice", msg);
                    replyTool(reqId, {{QStringLiteral("error"), msg}}, false);
                    return;
                }
            }
            if (mcpMethod.startsWith(QStringLiteral("terminal.")) && !turnExplicitTerminalLock_ &&
                !(hostHooks.mcpReadOnly && hostHooks.mcpReadOnly()) && hostHooks.sessionById) {
                const QString targetSid = effectiveArgs.value(QStringLiteral("sessionId")).toString().trimmed();
                if (!targetSid.isEmpty()) {
                    if (auto* targetSession = hostHooks.sessionById(targetSid);
                        targetSession && targetSession->connected() && targetSession != monitorTarget_) {
                        selectMonitorForAi(targetSid, true);
                    }
                }
            }
            append("notice", QStringLiteral("MCP  ") + mcpMethod);
            status(tr("正在执行工具…"), pet::Activity::Working);
            const auto res = hostHooks.mcpInvoke(mcpMethod, effectiveArgs);
            replyTool(reqId, res, !res.contains("error"));
            if (busy_ && !stopping_) status(tr("正在思考…"), pet::Activity::Thinking);
            return;
        }
        append("notice", name + "  " + terminal_.label());
        status(tr("正在操作授权终端…"), pet::Activity::Working);
        terminal_.dispatch(event, hostHooks.sessionById
            ? tr("请求的终端与当前 AI 实时终端不符，请先调用 mcp_ai_select_terminal 切换到目标 sessionId")
            : QString());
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
            write({{"op","verify"},{"accept",true}});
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
            connectionError_.clear();
            failedDisconnect_ = false;
            clearRetrySecret();
            saveActiveSecret();
            if (models_.isEmpty()) request("models");
            if (profile_.value("mode").toInt()!=0 && !antigravity()) request("defaults");
            if (lazyInitialChat_) status(tr("已连接"), pet::Activity::Idle);
            else newChat();
            return;
        }
        if (kind=="disconnected" || kind=="error") {
            if (kind=="disconnected" && closing_) return;
            const auto reason = message.isEmpty() ? (ready_ ? tr("AI 连接已意外断开") : status_) : message;
            const bool authErr = kind=="error" && event["category"].toString()==QStringLiteral("authentication");
            if (kind=="disconnected" || !ready_) {
                if (authErr) clearRetrySecret();
                if (!reason.isEmpty() && (!failedDisconnect_ || connectionError_.isEmpty()))
                    connectionError_ = reason;
                failedDisconnect_ = true;
                if (authErr) {
                    authRetryPending_ = true;
                    authRetryMessage_ = reason;
                }
                shutdownWorker(true);
                status(connectionError_.isEmpty() ? reason : connectionError_, pet::Activity::Failed);
            } else {
                append("notice",reason);
                status(reason,pet::Activity::Failed);
                if (authErr) emit authFailed(reason);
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
            if (op=="mkdir") {
                mkdirToken_=0;
                const auto err=event["error"].toString();
                if (!err.isEmpty()) return emit directoryCreated(mkdirPath_, err);
                if (result["exitCode"].toInt(-1)!=0) {
                    const auto detail=result["stderr"].toString().trimmed();
                    return emit directoryCreated(mkdirPath_, detail.isEmpty() ? tr("创建目录失败，请检查权限或目录是否已存在") : detail);
                }
                return emit directoryCreated(mkdirPath_, {});
            }
            if (op=="remoteGit") {
                remoteGitToken_ = 0;
                const auto err = event["error"].toString();
                if (!err.isEmpty() || result["exitCode"].toInt(-1) != 0) {
                    remoteGitEntries_.clear();
                    remoteGitIsRepo_ = false;
                    remoteGitPreview_.clear();
                    remoteGitNotice_ = err.isEmpty() ? tr("无法读取远程 Git 状态") : err;
                } else {
                    const auto parsed = QJsonDocument::fromJson(result["stdout"].toString().toUtf8()).object();
                    remoteGitIsRepo_ = parsed["isRepo"].toBool();
                    remoteGitEntries_ = parsed["entries"].toArray().toVariantList();
                    remoteGitPreview_ = parsed["preview"].toString();
                    remoteGitNotice_ = parsed["notice"].toString();
                    if (!remoteGitIsRepo_ && remoteGitNotice_.isEmpty())
                        remoteGitNotice_ = tr("当前目录不是 Git 仓库");
                }
                emit remoteGitUpdated();
                return;
            }
            if (event.contains("error")) {
                const auto reason = event["error"].toString(tr("AI 请求失败"));
                if (op=="defaults" || op=="setConfig") return;
                if (op=="models" || op=="stop") {
                    if (op=="stop") stopping_=false;
                    status_=reason;
                    emit changed();
                    return;
                }
                if (op=="new") deferredSend_ = {};
                if (op=="compact") clearCompactionState();
                if (op=="restore") restoring_={};
                else append("notice",reason);
                finish(reason,pet::Activity::Failed);
            } else if (op=="models") {
                setModels(result);
                if (!selectedModel_.isEmpty() && !models_.contains(selectedModel_)) selectedModel_.clear();
                emit changed();
            } else if (op=="defaults") {
                connectionModel_=reportedModel(result);
                if (!connectionModel_.isEmpty() && !models_.isEmpty()) {
                    models_.removeAll(connectionModel_);
                    models_.prepend(connectionModel_);
                }
                emit changed();
            } else if (op=="setConfig") {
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
                const auto snap = AiHistoryStore::load(settings_, recent_.profileId(), id);
                if (restored.model.isEmpty()) restored.model = snap.value(QStringLiteral("model")).toString();
                for (const auto& item: result["messages"].toArray()) {
                    const auto message=item.toObject();
                    const auto role=message["role"].toString();
                    const auto text=message["text"].toString();
                    if (text.isEmpty()) continue;
                    const bool isAiRole = (role=="AI" || role=="assistant");
                    const QString mappedRole = (role=="我" || role=="user") ? QStringLiteral("user")
                        : (isAiRole && message["process"].toBool()) ? QStringLiteral("commentary")
                        : isAiRole ? QStringLiteral("assistant")
                        : (role=="思考" || role=="thinking") ? QStringLiteral("thinking")
                        : role=="commentary" ? QStringLiteral("commentary")
                        : role=="compacted" ? QStringLiteral("compacted")
                        : QStringLiteral("notice");
                    restored.rows.push_back({mappedRole, message["messageId"].toString(), text});
                }
                const bool serverReturnedMessages = !restored.rows.isEmpty();
                if (!serverReturnedMessages) {
                    for (const auto& item : snap.value(QStringLiteral("rows")).toArray()) {
                        const auto row = item.toObject();
                        const auto body = row.value(QStringLiteral("body")).toString();
                        if (body.isEmpty()) continue;
                        restored.rows.push_back({row.value(QStringLiteral("role")).toString(QStringLiteral("notice")),
                                                 row.value(QStringLiteral("id")).toString(), body});
                    }
                    if (profile_.value("mode").toInt()==0) {
                        restored.rows.push_back({"notice", {}, restored.rows.isEmpty()
                            ? tr("仅恢复网关会话编号。重新连接后，模型没有此前的上下文。")
                            : tr("已从本地缓存恢复历史消息与修改记录（重新连接后，模型没有此前的上下文）。")});
                    } else if (restored.rows.isEmpty()) {
                        restored.rows.push_back({"notice", {}, tr("服务未返回历史消息，请先确认上下文。")});
                    }
                }
                // Restore file changes (prefer local snapshot which preserves fullText + local workspace edits,
                // then merge any server-replayed fileChange items from Codex thread/resume).
                QSet<QString> seenChanges;
                quint64 maxSeq = quint64(qMax<qint64>(0, snap.value(QStringLiteral("turnSeq")).toVariant().toLongLong()));
                auto addRestoredChange = [&](const QVariantMap& map) {
                    const QString path = map.value(QStringLiteral("path")).toString();
                    if (path.isEmpty() || restored.changes.size() >= 100) return;
                    const QString sig = path + QLatin1Char('\n') + map.value(QStringLiteral("diff")).toString().left(256);
                    if (seenChanges.contains(sig)) return;
                    seenChanges.insert(sig);
                    const quint64 seq = map.value(QStringLiteral("sequence")).toULongLong();
                    if (seq > maxSeq) maxSeq = seq;
                    restored.changes.append(map);
                };
                for (const auto& item : snap.value(QStringLiteral("changes")).toArray())
                    addRestoredChange(item.toObject().toVariantMap());
                const auto srvChanges = result.value(QStringLiteral("changes")).toArray();
                const QString srvSource = profile_.value("mode").toInt()==1 ? tr("SSH") : tr("CLI");
                for (int i = srvChanges.size() - 1; i >= 0; --i) {
                    auto map = srvChanges.at(i).toObject().toVariantMap();
                    if (map.value(QStringLiteral("source")).toString().isEmpty())
                        map[QStringLiteral("source")] = srvSource;
                    addRestoredChange(map);
                }
                // Restore command executions (local snapshot + Codex thread/resume commandExecution items).
                QSet<QString> seenExecs;
                auto addRestoredExec = [&](QVariantMap map) {
                    const QString eid = map.value(QStringLiteral("id")).toString();
                    if (eid.isEmpty() || restored.executions.size() >= 40 || seenExecs.contains(eid)) return;
                    seenExecs.insert(eid);
                    map[QStringLiteral("running")] = false;
                    restored.executions.append(map);
                };
                for (const auto& item : snap.value(QStringLiteral("executions")).toArray())
                    addRestoredExec(item.toObject().toVariantMap());
                const auto srvExecs = result.value(QStringLiteral("executions")).toArray();
                for (int i = srvExecs.size() - 1; i >= 0; --i)
                    addRestoredExec(srvExecs.at(i).toObject().toVariantMap());
                const quint64 srvTurns = quint64(qMax<qint64>(0, result.value(QStringLiteral("turnCount")).toVariant().toLongLong()));
                restored.turnSeq = qMax(maxSeq, srvTurns);
                if (isGeneratedRecentTitle(restored.title)) {
                    QString better = firstUserTitleFromRows(restored.rows);
                    if (better.isEmpty()) better = firstUserTitleFromSnap(snap);
                    if (!better.isEmpty()) restored.title = better;
                }
                beginResetModel();
                chats_.push_back(std::move(restored));
                current_=chats_.size()-1;
                endResetModel();
                finish(tr("已打开历史会话"),pet::Activity::Idle);
            } else if (op=="new") {
                const auto id=result["conversationId"].toString();
                if (id.isEmpty()) { deferredSend_ = {}; return finish(tr("服务未返回会话编号"),pet::Activity::Failed); }
                beginResetModel();
                chats_.push_back({id,tr("新对话 %1").arg(chats_.size()+1),{}});
                current_=chats_.size()-1;
                chats_[current_].directory=resolvedDirectory(result,creatingAt_);
                const auto reported = reportedModel(result);
                chats_[current_].model = !selectedModel_.isEmpty() ? selectedModel_ : reported;
                if (!draftImages_.files.isEmpty()) {
                    chats_[current_].images = std::move(draftImages_);
                    draftImages_.files.clear();
                }
                endResetModel();
                autoCompacting_ = false;
                lastCompactNotice_.invalidate();
                clearRemoteGit();
                if (deferredSend_.active) {
                    const auto next = deferredSend_;
                    deferredSend_ = {};
                    busy_ = false;
                    if (!send(next.text, next.model, next.effort, next.target, next.permission, next.folder, next.access, next.remoteDir))
                        finish(tr("已连接"), pet::Activity::Idle);
                    return;
                }
                finish(tr("已连接"),pet::Activity::Idle);
            } else if (op=="send" && busy_) {
                task_=result["taskId"].toString();
                accepted();
                if (stopping_) stopRequest();
            } else if (op=="compact") {
                if (compacting_) {
                    const QString tid = result["taskId"].toString();
                    if (compactTurn_.isEmpty() && !tid.isEmpty()) compactTurn_ = tid;
                    compactTimer_.start(compactSawCompacted_ ? (compactTurn_.isEmpty() ? 1500 : 5000) : 180000);
                    status(compactSawCompacted_ ? tr("上下文已压缩，等待服务收尾…") : tr("正在压缩上下文…"),
                           pet::Activity::Thinking);
                }
            }
            return;
        }
        if (kind=="serviceError") {
            const auto cid = event["conversationId"].toString();
            if (current_>=0 && !cid.isEmpty() && cid!=chats_[current_].id) return;
            const auto turn = event["taskId"].toString();
            if (!turn.isEmpty() && finishedTurns_.contains(turn)) return;
            if (!compacting_ && !task_.isEmpty() && !turn.isEmpty() && turn!=task_) return;
            if (compacting_ && !compactTurn_.isEmpty() && !turn.isEmpty() && turn!=compactTurn_) return;
            const QString explained = explainServiceError(message);
            const bool willRetry = event["willRetry"].toBool(false);
            if (willRetry) {
                if (compacting_) {
                    const int retrySec = qBound(10, event["retryDelaySec"].toInt(30), 360);
                    compactTimer_.start(qMax(180000, (retrySec + 180) * 1000));
                }
                append("notice", tr("服务暂时异常，正在重试：%1").arg(explained));
                status(tr("正在重试：%1").arg(explained), pet::Activity::Thinking);
            } else {
                append("notice", explained);
                if (!turn.isEmpty()) recordFinishedTurn(turn);
                if (!task_.isEmpty()) recordFinishedTurn(task_);
                if (!compactTurn_.isEmpty()) recordFinishedTurn(compactTurn_);
                if (busy_ || compacting_ || !restoring_.isEmpty()) {
                    restoring_ = {};
                    clearCompactionState();
                    finish(explained, pet::Activity::Failed);
                } else {
                    status(explained, pet::Activity::Failed);
                }
            }
            return;
        }
        if (kind=="contextCompacting" && current_>=0) {
            const auto cid = event["conversationId"].toString();
            if (!cid.isEmpty() && cid!=chats_[current_].id) return;
            const auto turn = event["taskId"].toString();
            if (compacting_) {
                if (compactTurn_.isEmpty() && !turn.isEmpty()) compactTurn_ = turn;
                if (!compactTimer_.isActive()) compactTimer_.start(180000);
                status(tr("正在压缩上下文…"), pet::Activity::Thinking);
            } else if (busy_ && !stopping_) {
                autoCompacting_ = true;
                status(tr("正在压缩上下文…"), pet::Activity::Thinking);
            }
            return;
        }
        if (kind=="contextCompacted" && current_>=0) {
            const auto cid = event["conversationId"].toString();
            if (!cid.isEmpty() && cid!=chats_[current_].id) return;
            const auto turn = event["taskId"].toString();
            if (compacting_) {
                if (compactTurn_.isEmpty() && !turn.isEmpty()) compactTurn_ = turn;
                if (!compactSawCompacted_) {
                    compactSawCompacted_ = true;
                    append("compacted", tr("服务已压缩当前上下文"));
                    saveCurrentHistorySnapshot();
                }
                compactTimer_.start(compactTurn_.isEmpty() ? 1500 : 5000);
                status(tr("上下文已压缩，等待服务收尾…"), pet::Activity::Thinking);
            } else {
                const bool dup = lastCompactNotice_.isValid() && lastCompactNotice_.elapsed() < 2000 && !autoCompacting_;
                autoCompacting_ = false;
                if (!dup) {
                    lastCompactNotice_.start();
                    append("compacted", tr("服务已压缩当前上下文"));
                    saveCurrentHistorySnapshot();
                }
                if (busy_ && !stopping_)
                    status(tr("上下文已压缩，正在继续生成…"), pet::Activity::Thinking);
            }
            return;
        }
        if (kind=="contextCompactFailed" && current_>=0) {
            const auto cid = event["conversationId"].toString();
            if (!cid.isEmpty() && cid!=chats_[current_].id) return;
            autoCompacting_ = false;
            const QString reason = message.isEmpty() ? tr("摘要服务未返回有效结果") : explainServiceError(message);
            append("notice", tr("自动压缩上下文未完成（%1），将继续使用当前上下文生成").arg(reason));
            if (busy_ && !stopping_)
                status(tr("正在思考…"), pet::Activity::Thinking);
            return;
        }
        if (kind=="unsupportedRequest" || kind=="serverApproval") {
            write({{"op","reject"},{"requestId",event["requestId"]},
                   {"approval",kind=="serverApproval" || event["approval"].toBool()}});
            return;
        }
        if (kind=="serialToolRequest") {
            handleSerialToolRequest(event);
            return;
        }
        if (compacting_) {
            if (current_<0) return;
            const auto cid = event["conversationId"].toString();
            if (!cid.isEmpty() && cid!=chats_[current_].id) return;
            const auto turn = event["taskId"].toString();
            if (!turn.isEmpty() && finishedTurns_.contains(turn)) return;
            if (kind=="taskStarted") {
                if (compactTurn_.isEmpty() && !turn.isEmpty()) compactTurn_ = turn;
                if (!compactTimer_.isActive()) compactTimer_.start(180000);
                status(tr("正在压缩上下文…"), pet::Activity::Thinking);
            } else if (kind=="taskFinished") {
                if (!compactTurn_.isEmpty() && !turn.isEmpty() && turn!=compactTurn_) return;
                if (!turn.isEmpty()) recordFinishedTurn(turn);
                const auto outcome = event["status"].toString();
                const bool ok = outcome=="completed" || outcome.isEmpty();
                const bool stopped = outcome=="interrupted" || outcome=="canceled";
                const bool alreadyNoticed = compactSawCompacted_;
                for (auto it = requests_.begin(); it != requests_.end(); ) {
                    if (it.value() == QStringLiteral("compact")) it = requests_.erase(it);
                    else ++it;
                }
                clearCompactionState();
                if (ok) {
                    if (!alreadyNoticed) append("compacted", tr("服务已压缩当前上下文"));
                    finish(tr("上下文压缩完成"), pet::Activity::Done);
                } else {
                    if (!message.isEmpty()) append("notice", explainServiceError(message));
                    finish(stopped ? tr("已停止压缩") : tr("压缩上下文失败"),
                           stopped ? pet::Activity::Stopped : pet::Activity::Failed);
                }
            }
            return;
        }
        if (uploadToken_ || !restoring_.isEmpty() || requests_.values().contains("compact")) return;
        if (current_<0 || !busy_ || event["conversationId"].toString(chats_[current_].id)!=chats_[current_].id) return;
        const auto turn = event["taskId"].toString();
        if (!turn.isEmpty() && finishedTurns_.contains(turn)) return;
        if (!task_.isEmpty() && !turn.isEmpty() && turn!=task_) return;
        if (!stopping_ && !turn.isEmpty() && turn==task_ && (kind=="serverTool" || kind=="serverToolDelta")) {
            recordExec(event);
            if (kind=="serverTool") {
                if (!event["completed"].toBool()) {
                    if (status_ != tr("正在执行服务器命令…"))
                        status(tr("正在执行服务器命令…"), pet::Activity::Working);
                } else if (status_ == tr("正在执行服务器命令…")) {
                    status(tr("正在思考…"), pet::Activity::Thinking);
                }
            }
        }
        if ((kind=="serverTool" || kind=="turnDiff") && !event["failed"].toBool() && !turn.isEmpty() && turn==task_) {
            for (const auto& change: event["fileChanges"].toArray())
                recordChange(change.toObject(),profile_.value("mode").toInt()==1 ? tr("SSH") : tr("CLI"));
            return;
        }
        if (kind=="taskStarted" && task_.isEmpty()) {
            task_=turn;
            accepted();
            if (stopping_) stopRequest();
        } else if (kind=="taskActivity") {
            if (!stopping_ && event["activity"].toString() == QStringLiteral("reasoning") &&
                status_ != tr("正在思考…"))
                status(tr("正在思考…"), pet::Activity::Thinking);
        } else if (kind=="textStarted") {
            const auto mid = event["messageId"].toString();
            if (!mid.isEmpty()) {
                if (event["commentary"].toBool()) commentaryMessageIds_.insert(mid);
                else commentaryMessageIds_.remove(mid);
            }
        } else if (kind=="taskFinished") {
            if (!turn.isEmpty()) recordFinishedTurn(turn);
            if (!task_.isEmpty()) recordFinishedTurn(task_);
            const auto outcome=event["status"].toString();
            const bool ok = outcome=="completed";
            const bool stopped = outcome=="interrupted" || outcome=="canceled";
            if (!ok && !message.isEmpty()) append("notice",explainServiceError(message));
            const QString finalText = ok ? tr("回复完成") : stopped ? tr("已停止") : tr("任务失败");
            const auto finalAct = ok ? pet::Activity::Done : stopped ? pet::Activity::Stopped : pet::Activity::Failed;
            if (!stopping_ && !remoteDiffMark_.isEmpty() && remoteDiffSession_ &&
                remoteDiffSession_->connected() && !remoteDiffAfterPending_) {
                remoteDiffAfterPending_ = true;
                remoteDiffFinishStatus_ = finalText;
                remoteDiffFinishActivity_ = finalAct;
                const auto sessionPtr = remoteDiffSession_;
                const auto diffDir = remoteDiffDir_;
                const auto diffMark = remoteDiffMark_;
                disconnect(remoteDiffAfterConn_);
                disconnect(remoteDiffStateConn_);
                auto finishAfter = [this](const QJsonArray& changes) {
                    if (!remoteDiffAfterPending_) return;
                    disconnect(remoteDiffAfterConn_);
                    disconnect(remoteDiffStateConn_);
                    remoteDiffAfterPending_ = false;
                    for (const auto& item : changes)
                        recordChange(item.toObject(), tr("远程"));
                    const QString txt = remoteDiffFinishStatus_;
                    const auto act = remoteDiffFinishActivity_;
                    finish(txt, act);
                };
                remoteDiffAfterConn_ = connect(sessionPtr, &TerminalSession::remoteDiffAfterReady, this,
                    [finishAfter](QJsonArray changes, QString) { finishAfter(changes); });
                remoteDiffStateConn_ = connect(sessionPtr, &TerminalSession::stateChanged, this,
                    [sessionPtr, finishAfter] {
                        if (!sessionPtr || !sessionPtr->connected()) finishAfter({});
                    });
                status(tr("正在统计远程文件修改…"), pet::Activity::Working);
                sessionPtr->startRemoteDiffAfter(diffDir, diffMark);
                return;
            }
            finish(finalText, finalAct);
        } else if (!stopping_ && (kind=="thinkingDelta" || kind=="thinkingComplete")) {
            const QString mid = event["messageId"].toString(QStringLiteral("thinking:reasoning"));
            if (kind=="thinkingDelta" && event["separatorOnly"].toBool()) {
                auto& rows = chats_[current_].rows;
                if (!rows.isEmpty() && rows.last().role == QStringLiteral("thinking") &&
                    rows.last().id == mid && !rows.last().body.isEmpty() &&
                    !rows.last().body.endsWith(QStringLiteral("\n\n"))) {
                    rows.last().body += QStringLiteral("\n\n");
                    const int lastIdx = rows.size() - 1;
                    emit dataChanged(index(lastIdx), index(lastIdx), {Qt::UserRole+1});
                    scheduleDisplayUpdate();
                }
                if (status_ != tr("正在思考…")) status(tr("正在思考…"), pet::Activity::Thinking);
                return;
            }
            const auto text = event["text"].toString();
            if (text.isEmpty()) return;
            append("thinking", text, mid, kind=="thinkingComplete");
            if (status_ != tr("正在思考…")) status(tr("正在思考…"), pet::Activity::Thinking);
        } else if (!stopping_ && (kind=="textDelta" || kind=="textComplete")) {
            const auto text = event["text"].toString();
            if (text.isEmpty()) return;
            const QString mid = event["messageId"].toString(QStringLiteral("reply"));
            const bool isCommentary = (kind=="textComplete" && event.contains("commentary"))
                ? event["commentary"].toBool()
                : commentaryMessageIds_.contains(mid);
            if (kind=="textComplete") {
                if (isCommentary) commentaryMessageIds_.insert(mid);
                else commentaryMessageIds_.remove(mid);
            }
            append(isCommentary ? "commentary" : "assistant", text, mid, kind=="textComplete");
            if (isCommentary) {
                if (status_ != tr("正在思考…")) status(tr("正在思考…"), pet::Activity::Thinking);
            } else if (status_ != tr("正在回复")) {
                status(tr("正在回复"), pet::Activity::Replying);
            }
        }
    }
    void stopRequest() {
        if (task_.isEmpty() || requests_.values().contains("stop")) return;
        if (!request("stop",{{"conversationId",chats_[current_].id},{"taskId",task_}})) close();
    }
public:
    struct HostHooks {
        std::function<QJsonObject(const QString&, const QJsonObject&)> mcpInvoke;
        std::function<QJsonObject()> powerGet;
        std::function<void(const QString&, const QJsonObject&, std::function<void(QJsonObject)>)> powerAsync;
        std::function<bool()> mcpReadOnly;
        std::function<int(TerminalSession*)> sessionId;
        std::function<TerminalSession*(const QString&)> sessionById;
        std::function<QJsonArray(TerminalSession*)> connectedSessions;
    } hostHooks;
    std::function<void(QJsonObject)> buildServer;
    WorkspacePractices practices;
    TerminalSession* monitorTarget() const { return monitorTarget_; }
    void setMonitorTarget(TerminalSession* target) {
        if (target && !target->connected()) target = nullptr;
        if (monitorTarget_ == target) return;
        disconnect(monitorState_);
        disconnect(monitorDestroyed_);
        monitorTarget_ = target;
        if (monitorTarget_) {
            monitorState_ = connect(monitorTarget_, &TerminalSession::stateChanged, this, [this] {
                if (monitorTarget_ && !monitorTarget_->connected()) setMonitorTarget(nullptr);
            });
            monitorDestroyed_ = connect(monitorTarget_, &QObject::destroyed, this, [this] {
                monitorTarget_.clear();
                emit monitorTargetChanged();
            });
        }
        emit monitorTargetChanged();
    }
    int sidebarTab() const { return sidebarTab_; }
    void setSidebarTab(int tab) {
        const int clamped = qBound(0, tab, 2);
        if (sidebarTab_ == clamped) return;
        sidebarTab_ = clamped;
        emit sidebarTabChanged();
    }
    QJsonObject selectMonitorForAi(const QString& sessionId, bool rebindTurn) {
        if (hostHooks.mcpReadOnly && hostHooks.mcpReadOnly())
            return {{QStringLiteral("error"), tr("MCP 服务当前处于仅只读模式，未切换实时终端")}};
        const QString trimmed = sessionId.trimmed();
        if (trimmed.isEmpty()) {
            setMonitorTarget(nullptr);
            if (rebindTurn && terminal_.target()) {
                terminal_.release();
                emit changed();
            }
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("sessionId"), QString()},
                    {QStringLiteral("address"), QString()},
                    {QStringLiteral("sidebarTab"), sidebarTabName(sidebarTab_)}};
        }
        auto* target = hostHooks.sessionById ? hostHooks.sessionById(trimmed) : nullptr;
        if (!target || !target->connected())
            return {{QStringLiteral("error"), tr("目标终端不存在或未连接：%1").arg(trimmed)}};
        setMonitorTarget(target);
        setSidebarTab(0);
        emit liveMonitorRequested();
        const bool canWrite = !(hostHooks.mcpReadOnly && hostHooks.mcpReadOnly());
        const int numId = hostHooks.sessionId ? hostHooks.sessionId(target) : 0;
        if (rebindTurn) {
            terminal_.bind(target, canWrite, numId);
            emit changed();
        }
        const int mode = target->ssh() ? 0 : target->localSerial() ? 1 : target->serial() ? 3 : target->cmd() ? 4 : 2;
        static const char* const kinds[] = {"ssh", "serial", "telnet", "remoteSerial", "cmd"};
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("sessionId"), numId > 0 ? QStringLiteral("session-%1").arg(numId) : terminal_.id()},
                {QStringLiteral("name"), target->address()},
                {QStringLiteral("address"), target->address()},
                {QStringLiteral("kind"), QString::fromLatin1(kinds[mode])},
                {QStringLiteral("writable"), canWrite},
                {QStringLiteral("sidebarTab"), QStringLiteral("terminal")}};
    }
    QJsonObject switchTabForAi(const QString& tab) {
        if (hostHooks.mcpReadOnly && hostHooks.mcpReadOnly())
            return {{QStringLiteral("error"), tr("MCP 服务当前处于仅只读模式，未切换右侧面板")}};
        const QString lower = tab.trimmed().toLower();
        int idx = -1;
        if (lower == QStringLiteral("terminal")) idx = 0;
        else if (lower == QStringLiteral("changes")) idx = 1;
        else if (lower == QStringLiteral("executions")) idx = 2;
        if (idx < 0) return {{QStringLiteral("error"), tr("不支持的 AI 面板标签：%1（可选 terminal / changes / executions）").arg(tab)}};
        setSidebarTab(idx);
        emit liveMonitorRequested();
        return {{QStringLiteral("ok"), true}, {QStringLiteral("tab"), lower}, {QStringLiteral("index"), idx}};
    }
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
        return ready_ && !busy_ && profile_.value("mode").toInt()==1 &&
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
        connect(this,&QAbstractItemModel::modelReset,this,[this]{ notifyDisplayUpdated(true); });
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
        for (auto key : {"mode","provider","host","user","port","url","cwd","model","platformMode","employeeNumber"}) {
            auto value=settings.value(QString("ai/")+key);
            if (!value.isValid()) continue;
            if (strcmp(key,"mode")==0 || strcmp(key,"provider")==0 || strcmp(key,"port")==0)
                profile_[key]=value.toInt();
            else if (strcmp(key,"platformMode")==0)
                profile_[key]=value.toBool();
            else
                profile_[key]=value;
        }
        uploadTimer_.setTimerType(Qt::PreciseTimer);
        uploadTimer_.setSingleShot(true);
        connect(&uploadTimer_,&QTimer::timeout,this,[this]{
            if (uploadToken_) failUpload(tr("附件上传超时"));
        });
        displayTimer_.setSingleShot(true);
        connect(&displayTimer_, &QTimer::timeout, this, [this] { notifyDisplayUpdated(false); });
        compactTimer_.setSingleShot(true);
        connect(&compactTimer_, &QTimer::timeout, this, [this] {
            if (!compacting_ || closing_) return;
            const bool alreadyCompacted = compactSawCompacted_;
            if (!compactTurn_.isEmpty()) recordFinishedTurn(compactTurn_);
            clearCompactionState();
            if (alreadyCompacted) {
                finish(tr("上下文压缩完成"), pet::Activity::Done);
            } else {
                append("notice", tr("上下文压缩超时，请确认会话状态后再发送"));
                finish(tr("上下文压缩超时"), pet::Activity::Failed);
            }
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
            else if (busy_ && !stopping_) status(tr("正在思考…"), pet::Activity::Thinking);
        });
        connect(&terminal_,&AiTerminal::finished,this,[this](QJsonValue id,QJsonValue result,bool ok) {
            if (!active_ || closing_) return;
            if (!ok) append("notice",result.toObject()["error"].toString(tr("终端请求未成功")));
            else append("notice",result.toObject().contains("accepted") ?
                        tr("终端命令已入队，设备执行结果待核对") : tr("已读取授权终端"));
            if (!write({{"op","reply"},{"requestId",id},{"ok",ok},{"result",result}})) close();
            else if (busy_ && !stopping_) status(tr("正在思考…"), pet::Activity::Thinking);
        });
        connect(&worker_,&QProcess::readyReadStandardOutput,this,[this]{
            while (worker_.canReadLine()) handle(QJsonDocument::fromJson(worker_.readLine()).object());
        });
        connect(&worker_,&QProcess::readyReadStandardError,this,[this]{ worker_.readAllStandardError(); });
        connect(&worker_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            if (error==QProcess::FailedToStart) {
                connectionError_ = tr("无法启动 AI 组件");
                status_ = connectionError_;
                failedDisconnect_ = false;
                reset(true);
                emit connectionFailed(connectionError_);
            }
        });
        connect(&worker_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{
            if (!closing_ && !failedDisconnect_) {
                connectionError_ = tr("AI 组件已意外退出");
                status_ = connectionError_;
                failedDisconnect_ = true;
            }
            const bool triggerAuth = authRetryPending_;
            const QString authMsg = authRetryMessage_;
            const bool failed = failedDisconnect_ || triggerAuth || !closing_;
            const QString errMsg = connectionError_;
            authRetryPending_ = false;
            authRetryMessage_.clear();
            failedDisconnect_ = false;
            reset(failed);
            if (triggerAuth) emit authFailed(authMsg);
            else if (failed && !errMsg.isEmpty()) emit connectionFailed(errMsg);
        });
    }
    ~AiController() override {
        clearPendingSecret();
        clearRetrySecret();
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
    bool canReconnect() const {
        if (active_ || profile_.isEmpty()) return false;
        const int mode = profile_.value("mode", -1).toInt();
        if (mode == 0) return !profile_.value("url").toString().trimmed().isEmpty();
        if (mode == 1) return !profile_.value("host").toString().trimmed().isEmpty() &&
                              !profile_.value("user").toString().trimmed().isEmpty() &&
                              profile_.value("port", 0).toInt() > 0;
        if (mode == 2) return !profile_.value("cwd").toString().trimmed().isEmpty();
        return false;
    }
    Q_INVOKABLE void reconnect() {
        if (!canReconnect()) return;
        QString secret;
        bool saveSecret = true;
        if (!retrySecret_.isEmpty()) {
            secret = QString::fromUtf8(retrySecret_);
            saveSecret = pendingSaveOnRetry_;
            clearRetrySecret();
        }
        open(profile_, secret, saveSecret);
        if (!secret.isEmpty()) secret.fill(QChar(0));
    }
    bool busy() const { return busy_; }
    bool compacting() const { return compacting_; }
    int current() const { return current_; }
    QString status() const { return status_; }
    QString connectionError() const { return connectionError_; }
    Q_INVOKABLE void clearConnectionError() {
        if (connectionError_.isEmpty()) return;
        connectionError_.clear();
        if (!active_ && !ready_) status(tr("AI 未连接"), pet::Activity::Offline);
        else emit changed();
    }
    QStringList models() const { return models_; }
    QString selectedModel() const { return selectedModel_; }
    QString modelName() const {
        if (!ready_) return {};
        if (!selectedModel_.isEmpty()) return selectedModel_;
        if (current_>=0 && (!chats_[current_].model.isEmpty() || antigravity())) return chats_[current_].model;
        return connectionModel_;
    }
    Q_INVOKABLE void selectModel(const QString& modelId) {
        const QString clean = modelId.trimmed();
        if (!ready_ || busy_ || clean.isEmpty() || !models_.contains(clean)) return;
        selectedModel_ = clean;
        if (current_ >= 0) {
            chats_[current_].model = clean;
            if (antigravity())
                request("setConfig", {{"conversationId", chats_[current_].id}, {"configId", "model"}, {"value", clean}});
        }
        emit changed();
    }
    void setLazyInitialChat(bool value) { lazyInitialChat_ = value; }
    bool trackRemoteChanges() const { return trackRemoteChanges_; }
    void setTrackRemoteChanges(bool value) {
        if (trackRemoteChanges_ == value) return;
        trackRemoteChanges_ = value;
        emit changed();
    }
    QVariantList remoteGitEntries() const { return remoteGitEntries_; }
    QString remoteGitNotice() const { return remoteGitNotice_; }
    QString remoteGitPreview() const { return remoteGitPreview_; }
    bool remoteGitBusy() const { return remoteGitToken_ != 0; }
    bool remoteGitIsRepo() const { return remoteGitIsRepo_; }
    Q_INVOKABLE void clearRemoteGit() {
        if (remoteGitToken_) { requests_.remove(remoteGitToken_); remoteGitToken_ = 0; }
        remoteGitEntries_.clear();
        remoteGitNotice_.clear();
        remoteGitPreview_.clear();
        remoteGitIsRepo_ = false;
        emit remoteGitUpdated();
    }
    Q_INVOKABLE void refreshRemoteGit(const QString& previewPath = QString()) {
        if (remoteGitToken_) { requests_.remove(remoteGitToken_); remoteGitToken_ = 0; }
        if (!ready_ || profile_.value("mode").toInt() != 1 || profile_.value("provider").toInt() != 0 ||
            !directories::valid(directory())) {
            remoteGitEntries_.clear();
            remoteGitIsRepo_ = false;
            remoteGitNotice_ = tr("当前连接不支持远程 Git 查询");
            emit remoteGitUpdated();
            return;
        }
        if (!request("remoteGit", {{"cwd", directory()}, {"preview", previewPath}})) {
            remoteGitNotice_ = tr("无法提交远程 Git 查询");
            emit remoteGitUpdated();
            return;
        }
        remoteGitToken_ = token_;
        emit remoteGitUpdated();
        QTimer::singleShot(15000, this, [this, tok = token_] {
            if (remoteGitToken_ != tok) return;
            requests_.remove(remoteGitToken_);
            remoteGitToken_ = 0;
            remoteGitNotice_ = tr("远程 Git 查询超时");
            emit remoteGitUpdated();
        });
    }
    QObject* displayModel() { return &displayModel_; }
    QVector<QVariantMap> buildDisplayItems() const {
        QVector<QVariantMap> out;
        if (current_ < 0 || current_ >= chats_.size()) return out;
        const auto& chat = chats_[current_];
        const auto& rows = chat.rows;
        int i = 0;
        while (i < rows.size()) {
            const auto& r = rows[i];
            if (r.role == QStringLiteral("user") || r.role == QStringLiteral("assistant")) {
                out.append(QVariantMap{
                    {QStringLiteral("kind"), r.role},
                    {QStringLiteral("key"), chat.id + QStringLiteral(":%1").arg(i)},
                    {QStringLiteral("body"), r.body}
                });
                ++i;
                continue;
            }
            if (r.role == QStringLiteral("thinking") || r.role == QStringLiteral("commentary")) {
                const QString blockRole = r.role;
                const int start = i;
                QStringList parts;
                while (i < rows.size() && rows[i].role == blockRole) {
                    if (!rows[i].body.trimmed().isEmpty()) parts.append(rows[i].body);
                    ++i;
                }
                if (!parts.isEmpty()) {
                    const bool isComment = (blockRole == QStringLiteral("commentary"));
                    out.append(QVariantMap{
                        {QStringLiteral("kind"), QStringLiteral("thinking")},
                        {QStringLiteral("title"), isComment ? tr("过程说明") : tr("思考")},
                        {QStringLiteral("key"), chat.id + (isComment ? QStringLiteral(":p%1") : QStringLiteral(":t%1")).arg(start)},
                        {QStringLiteral("body"), parts.join(QStringLiteral("\n\n"))}
                    });
                }
                continue;
            }
            if (r.role == QStringLiteral("compacted")) {
                out.append(QVariantMap{
                    {QStringLiteral("kind"), QStringLiteral("compacted")},
                    {QStringLiteral("key"), chat.id + QStringLiteral(":c%1").arg(i)},
                    {QStringLiteral("body"), r.body}
                });
                ++i;
                continue;
            }
            const int start = i;
            QVariantList steps;
            bool hasError = false;
            QString summary;
            while (i < rows.size() && rows[i].role != QStringLiteral("user") &&
                   rows[i].role != QStringLiteral("assistant") && rows[i].role != QStringLiteral("thinking") &&
                   rows[i].role != QStringLiteral("commentary") && rows[i].role != QStringLiteral("compacted")) {
                if (looksLikeFailureNotice(rows[i].body)) hasError = true;
                const QString preview = stepPreviewText(rows[i].body);
                if (!preview.isEmpty()) summary = preview;
                steps.append(QVariantMap{
                    {QStringLiteral("role"), rows[i].role},
                    {QStringLiteral("label"), tr("执行")},
                    {QStringLiteral("body"), rows[i].body}
                });
                ++i;
            }
            const bool active = busy_ && (i == rows.size());
            out.append(QVariantMap{
                {QStringLiteral("kind"), QStringLiteral("execution")},
                {QStringLiteral("key"), chat.id + QStringLiteral(":e%1").arg(start)},
                {QStringLiteral("count"), steps.size()},
                {QStringLiteral("active"), active},
                {QStringLiteral("hasError"), hasError},
                {QStringLiteral("summary"), summary},
                {QStringLiteral("steps"), steps}
            });
        }
        return out;
    }
    QVariantList displayItems() const {
        QVariantList out;
        const auto items = buildDisplayItems();
        out.reserve(items.size());
        for (const auto& item : items) out.append(item);
        return out;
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
        if (!ready_) return {};
        const auto visible = recent_.visible();
        QVariantList here, other;
        const QString needle = query.trimmed();
        for (int source = 0; source < visible.size(); ++source) {
            const auto item = visible.at(source).toObject();
            const auto id = item["id"].toString();
            const QString rawTitle = item["title"].toString();
            QString title = rawTitle;
            const auto path = item["directory"].toString();
            int changeCount = 0;
            bool inMemory = false;
            for (int c = 0; c < chats_.size(); ++c) {
                if (chats_[c].id == id) {
                    inMemory = true;
                    changeCount = chats_[c].changes.size();
                    if (isGeneratedRecentTitle(title) && !chats_[c].title.isEmpty() &&
                        chats_[c].title != tr("新对话 %1").arg(c + 1) && !isGeneratedRecentTitle(chats_[c].title)) {
                        title = chats_[c].title;
                    }
                    break;
                }
            }
            if (!inMemory || isGeneratedRecentTitle(title) || changeCount == 0) {
                const auto snap = AiHistoryStore::load(settings_, recent_.profileId(), id);
                if (changeCount == 0) changeCount = snap.value(QStringLiteral("changes")).toArray().size();
                if (isGeneratedRecentTitle(title)) {
                    const QString better = firstUserTitleFromSnap(snap);
                    if (!better.isEmpty()) title = better;
                }
            }
            const QString timestamp = isGeneratedRecentTitle(rawTitle) ? rawTitle.section(QStringLiteral(" · "), 0, 0) : QString();
            if ((title + " " + path + " " + timestamp).contains(needle, Qt::CaseInsensitive)) {
                auto& list = (path == directory()) ? here : other;
                list.append(QVariantMap{{"sourceIndex", source}, {"title", title}, {"directory", path},
                                        {"changeCount", changeCount}, {"timestamp", timestamp}});
            }
        }
        here.append(other);
        return here;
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
        if (!remove) {
            for (auto& chat: chats_) if (chat.id==id) chat.title=title;
            auto snap = AiHistoryStore::load(settings_, recent_.profileId(), id);
            if (!snap.isEmpty()) {
                AiHistoryStore::save(settings_, recent_.profileId(), id, title,
                                     snap.value(QStringLiteral("directory")).toString(),
                                     snap.value(QStringLiteral("model")).toString(),
                                     quint64(qMax<qint64>(0, snap.value(QStringLiteral("turnSeq")).toVariant().toLongLong())),
                                     snap.value(QStringLiteral("rows")).toArray(),
                                     snap.value(QStringLiteral("changes")).toArray().toVariantList(),
                                     snap.value(QStringLiteral("executions")).toArray().toVariantList());
            }
        } else {
            AiHistoryStore::remove(settings_, recent_.profileId(), id);
            int removed = -1;
            for (int c = 0; c < chats_.size(); ++c) {
                if (chats_[c].id == id) { removed = c; break; }
            }
            if (removed >= 0) {
                beginResetModel();
                chats_.removeAt(removed);
                if (chats_.isEmpty()) current_ = -1;
                else if (current_ == removed) current_ = qMin(removed, chats_.size() - 1);
                else if (current_ > removed) --current_;
                endResetModel();
            }
        }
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
        const int mode = profile_.value("mode").toInt();
        const bool compactSupported = (mode == 0) || (mode != 0 && profile_.value("provider").toInt() == 0);
        if (!ready_ || busy_ || compacting_ || current_<0 || !compactSupported ||
            !request("compact",{{"conversationId",chats_[current_].id},{"defaultModel",modelName()}})) return;
        busy_=true;
        compacting_=true;
        compactSawCompacted_=false;
        compactTurn_.clear();
        status(tr("正在请求压缩上下文…"),pet::Activity::Thinking);
        expireOperation(token_);
    }
    void expireOperation(int token) {
        QTimer::singleShot(30000,this,[this,token]{
            const auto op = requests_.take(token);
            if (op.isEmpty() || closing_) return;
            restoring_={};
            if (op == QStringLiteral("new")) deferredSend_ = {};
            if (op == QStringLiteral("compact")) clearCompactionState();
            finish(tr("服务未及时响应，当前对话保持不变"),pet::Activity::Failed);
        });
    }
    QVariantList savedGateways() const { return savedGateways_; }
    QVariantList savedSsh() const { return savedSsh_; }
    Q_INVOKABLE void refreshSavedConfigs() {
        QVariantList gws;
        for (const auto& item : AiVault::entries(QStringLiteral("gw"))) {
            auto row=item.toMap();
            const auto url=row.value(QStringLiteral("url")).toString();
            row.insert(QStringLiteral("model"),settings_.value(vaultMetaKey("ai/gwModel/",url)).toString());
            gws.append(row);
        }
        QVariantList sshs;
        for (const auto& item : AiVault::entries(QStringLiteral("ssh"))) {
            auto row=item.toMap();
            const auto id=row.value(QStringLiteral("host")).toString()+":"+
                          QString::number(row.value(QStringLiteral("port")).toInt())+"/"+
                          row.value(QStringLiteral("user")).toString();
            const auto metaKey=vaultMetaKey("ai/sshMeta/",id);
            row.insert(QStringLiteral("provider"),settings_.value(metaKey+"/provider",0).toInt());
            row.insert(QStringLiteral("cwd"),settings_.value(metaKey+"/cwd").toString());
            row.insert(QStringLiteral("platformMode"),settings_.value(metaKey+"/platformMode",false).toBool());
            row.insert(QStringLiteral("employeeNumber"),settings_.value(metaKey+"/employeeNumber").toString());
            sshs.append(row);
        }
        savedGateways_=std::move(gws);
        savedSsh_=std::move(sshs);
        emit savedConfigsChanged();
    }
    Q_INVOKABLE bool hasSavedGatewayKey(const QString& url) const {
        return AiVault::gateway(url).exists();
    }
    Q_INVOKABLE bool hasSavedSshPassword(const QString& host,int port,const QString& user) const {
        return AiVault::ssh(host,port,user).exists();
    }
    Q_INVOKABLE bool forgetSavedGateway(const QString& url) {
        const auto norm=AiVault::normalizeGatewayUrl(url);
        if (!AiVault::gateway(norm).forget()) return false;
        settings_.remove(vaultMetaKey("ai/gwModel/",norm));
        settings_.sync();
        refreshSavedConfigs();
        return true;
    }
    Q_INVOKABLE bool forgetSavedSsh(const QString& host,int port,const QString& user) {
        const auto normHost=AiVault::normalizeHost(host);
        if (!AiVault::ssh(normHost,port,user).forget()) return false;
        const auto metaKey=vaultMetaKey("ai/sshMeta/",normHost+":"+QString::number(port)+"/"+user.trimmed());
        settings_.remove(metaKey+"/provider");
        settings_.remove(metaKey+"/cwd");
        settings_.remove(metaKey+"/platformMode");
        settings_.remove(metaKey+"/employeeNumber");
        settings_.sync();
        refreshSavedConfigs();
        return true;
    }
    Q_INVOKABLE void open(QVariantMap profile,QString secret,bool saveSecret = false) {
        if (active_) return;
        authRetryPending_ = false;
        authRetryMessage_.clear();
        connectionError_.clear();
        failedDisconnect_ = false;
        const int mode=profile.value("mode").toInt();
        auto storeProfile = [&] {
            profile_.clear();
            for (auto key : {"mode","provider","host","user","port","url","cwd","model","platformMode","employeeNumber"})
                if (profile.contains(key)) profile_.insert(key,profile.value(key));
        };
        if (secret.isEmpty() && mode==0) {
            if (!AiVault::gateway(profile.value("url").toString()).load(secret)) {
                storeProfile();
                const QString msg = tr("未找到已保存的 API 密钥，请重新输入");
                connectionError_ = msg;
                status(msg,pet::Activity::Failed);
                emit authFailed(msg);
                return;
            }
        } else if (secret.isEmpty() && mode==1) {
            if (!AiVault::ssh(profile.value("host").toString(),profile.value("port",22).toInt(),
                              profile.value("user").toString()).load(secret)) {
                storeProfile();
                const QString msg = tr("未找到已保存的 SSH 密码，请重新输入");
                connectionError_ = msg;
                status(msg,pet::Activity::Failed);
                emit authFailed(msg);
                return;
            }
        }
        beginResetModel();
        ++generation_;
        chats_.clear();
        current_=-1;
        endResetModel();
        models_.clear();
        connectionModel_.clear();
        clearPendingSecret();
        clearRetrySecret();
        storeProfile();
        cwd_=profile.value("cwd").toString();
        requestedModel_=profile.value("model").toString();
        active_=true;
        startAiHost(worker_);
        auto msg=QJsonObject::fromVariantMap(profile_);
        if (buildServer && profile_["mode"].toInt()==1) joiningSecret_=secret.toUtf8();
        if (!secret.isEmpty() && (mode==0 || mode==1)) {
            retrySecret_ = secret.toUtf8();
            pendingSaveOnRetry_ = saveSecret;
            if (saveSecret) {
                pendingSaveSecret_=true;
                pendingSecret_=secret.toUtf8();
            }
        }
        msg["secret"]=secret;
        if (!secret.isEmpty()) secret.fill(QChar(0));
        msg["op"]="connect";
        if (!write(msg)) {
            connectionError_ = tr("无法与 AI 组件通信");
            failedDisconnect_ = true;
            shutdownWorker(true);
            status(connectionError_, pet::Activity::Failed);
            return;
        }
        status(tr("正在连接 AI…"),pet::Activity::Connecting);
    }
    Q_INVOKABLE void verify(bool accepted) {
        if (verification_.isEmpty()) return;
        verification_.clear();
        write({{"op","verify"},{"accept",accepted}});
        emit changed();
    }
    void shutdownWorker(bool keepFailure) {
        if (!keepFailure) {
            authRetryPending_ = false;
            authRetryMessage_.clear();
            connectionError_.clear();
            failedDisconnect_ = false;
            clearRetrySecret();
        }
        if (!active_ || closing_) return;
        closing_=true;
        displayTimer_.stop();
        clearCompactionState();
        cancelActiveLocalCmd();
        endExecTracking();
        saveCurrentHistorySnapshot();
        clearUpload();
        clearPendingSecret();
        clearBuildServer();
        terminal_.release();
        workspace_.release();
        activeLocalFolder_.clear();
        activeLocalLevel_ = 0;
        activeRemoteSession_.clear();
        activeRemotePath_.clear();
        activeRemotePermission_ = 0;
        ready_=busy_=false;
        verification_.clear();
        write({{"op","close"}});
        worker_.closeWriteChannel();
        if (!keepFailure) status(tr("正在断开"),pet::Activity::Offline);
    }
    Q_INVOKABLE void close() {
        shutdownWorker(false);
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
        if (mkdirToken_) requests_.remove(mkdirToken_);
        mkdirToken_=0;
    }
    Q_INVOKABLE void createDirectory(QString parentPath, QString name) {
        if (mkdirToken_) { requests_.remove(mkdirToken_); mkdirToken_=0; }
        name = name.trimmed();
        if (!ready_ || busy_ || profile_.value("mode").toInt()!=1 || profile_.value("provider").toInt()!=0 ||
            !directories::valid(parentPath) || name.isEmpty() || name == "." || name == ".." ||
            name.contains('/') || name.contains('\\') || name.toUtf8().size() > 255) {
            return emit directoryCreated({}, tr("目录名称无效，不能包含路径分隔符或特殊字符"));
        }
        for (const QChar ch : name) {
            if (ch.unicode() < 32 || ch.unicode() == 127)
                return emit directoryCreated({}, tr("目录名称不能包含控制字符"));
        }
        while (parentPath.size() > 1 && parentPath.endsWith('/')) parentPath.chop(1);
        const QString fullPath = parentPath == "/" ? ("/" + name) : (parentPath + "/" + name);
        if (!directories::valid(fullPath)) return emit directoryCreated({}, tr("目标路径超出长度限制"));
        mkdirPath_ = fullPath;
        if (!request("mkdir", {{"path", fullPath}})) return emit directoryCreated({}, tr("无法提交创建目录请求"));
        mkdirToken_ = token_;
        QTimer::singleShot(8000, this, [this, token = token_] {
            if (mkdirToken_ != token) return;
            requests_.remove(mkdirToken_);
            mkdirToken_ = 0;
            emit directoryCreated(mkdirPath_, tr("创建目录超时"));
        });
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
        if (lazyInitialChat_ && current_ < 0 && !deferredSend_.active) {
            if (!path.isEmpty()) cwd_ = path;
            clearRemoteGit();
            emit changed();
            return;
        }
        saveCurrentHistorySnapshot();
        clearRemoteGit();
        creatingAt_=path.isEmpty() ? directory() : path;
        const QString useModel = !selectedModel_.isEmpty() ? selectedModel_
            : (!connectionModel_.isEmpty() ? connectionModel_ : models_.value(0));
        if (!request("new",{{"cwd",creatingAt_},{"defaultModel",useModel}})) return;
        busy_=true;
        status(tr("正在创建对话"),pet::Activity::Connecting);
        expireOperation(token_);
    }
    Q_INVOKABLE void select(int i) {
        if (busy_ || i<0 || i>=chats_.size() || current_==i) return;
        beginResetModel();
        current_=i;
        endResetModel();
        clearRemoteGit();
        emit changed();
    }
    QStringList images() const { return current_<0 ? draftImages_.names() : chats_[current_].images.names(); }
    bool gatewayReferences() const {
        if (profile_.value("mode").toInt()!=0) return false;
        const auto& files = current_<0 ? draftImages_.files : chats_[current_].images.files;
        for (const auto& file: files)
            if (!file.url.startsWith("data:image/")) return true;
        return false;
    }
    bool loadingImages() const { return current_<0 ? draftLoading_ : chats_[current_].loading; }
    Q_INVOKABLE void chooseImages() {
        if (!ready_ || busy_ || loadingImages() || (!lazyInitialChat_ && current_<0)) return;
        const auto start=generation_;
        const int index=current_;
        auto paths=QFileDialog::getOpenFileUrls(nullptr,tr("添加附件"),{},
            tr("所有文件 (*);;图片 (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"));
        if (start==generation_ && index==current_) addImages(paths);
    }
    Q_INVOKABLE void removeImage(int i) {
        if (!ready_ || busy_ || loadingImages() || (!lazyInitialChat_ && current_<0)) return;
        auto& files = current_<0 ? draftImages_.files : chats_[current_].images.files;
        if (i<0 || i>=files.size()) return;
        files.removeAt(i);
        emit changed();
    }
    Q_INVOKABLE void addImages(QList<QUrl> paths) {
        const auto mode=profile_.value("mode",-1).toInt();
        if (!ready_ || busy_ || (!lazyInitialChat_ && current_<0) || loadingImages() || paths.isEmpty() || (mode!=0 && mode!=2 && (mode!=1 || profile_.value("provider").toInt()!=0))) return;
        auto draft=std::make_shared<AiImages>(current_<0 ? draftImages_ : chats_[current_].images);
        auto error=std::make_shared<QString>();
        auto* loader=QThread::create([draft,error,paths]{ *error=draft->load(paths,true); });
        connect(loader,&QThread::finished,loader,&QObject::deleteLater);
        connect(loader,&QThread::finished,this,[this,draft,error,epoch=generation_,i=current_] {
            if (epoch!=generation_) return;
            if (i < 0) {
                draftLoading_ = false;
                if (error->isEmpty()) draftImages_ = std::move(*draft);
            } else if (i < chats_.size()) {
                chats_[i].loading = false;
                if (error->isEmpty()) chats_[i].images = std::move(*draft);
            }
            if (ready_ && !busy_ && i==current_) status_=!error->isEmpty() ? *error :
                profile_.value("mode").toInt()==2 ? tr("发送时暂存附件并提供给本地 CLI") :
                profile_.value("mode").toInt()==1 ? tr("发送时将附件上传到 SSH 服务器") :
                gatewayReferences() ?
                    tr("普通文件只发送文件名和暂存路径，图片会上传") : tr("发送时将图片提交给网关");
            emit changed();
        });
        if (current_<0) draftLoading_=true;
        else chats_[current_].loading=true;
        loader->start();
        emit changed();
    }
    Q_INVOKABLE QString chooseWorkspace() {
        if (!ready_ || busy_) return {};
        return QFileDialog::getExistingDirectory(nullptr,tr("选择本轮允许访问的本地工作区"));
    }
    QString activeLocalFolder() const { return activeLocalLevel_ > 0 ? activeLocalFolder_ : QString(); }
    int activeLocalLevel() const { return activeLocalFolder_.trimmed().isEmpty() ? 0 : activeLocalLevel_; }
    TerminalSession* activeRemoteSession() const {
        return (activeRemoteSession_ && activeRemoteSession_->connected() &&
                activeRemotePermission_ > 0 && !activeRemotePath_.trimmed().isEmpty())
            ? activeRemoteSession_.data() : nullptr;
    }
    QString activeRemotePath() const { return activeRemoteSession() ? activeRemotePath_ : QString(); }
    int activeRemotePermission() const { return activeRemoteSession() ? activeRemotePermission_ : 0; }
    Q_INVOKABLE void setActiveWorkspace(QString localFolder, int localLevel,
                                        TerminalSession* remoteSession = nullptr,
                                        QString remotePath = QString(), int remotePermission = 0) {
        const QString cleanLocal = localFolder.trimmed();
        const int clampedLocal = cleanLocal.isEmpty() ? 0 : qBound(0, localLevel, 3);
        const QString cleanRemote = remotePath.trimmed();
        const bool validRemote = remoteSession && remoteSession->connected() &&
                                 !cleanRemote.isEmpty() && remotePermission > 0;
        activeLocalFolder_ = clampedLocal > 0 ? cleanLocal : QString();
        activeLocalLevel_ = clampedLocal;
        if (clampedLocal > 0 || !validRemote) {
            activeRemoteSession_.clear();
            activeRemotePath_.clear();
            activeRemotePermission_ = 0;
        } else {
            activeRemoteSession_ = remoteSession;
            activeRemotePath_ = cleanRemote;
            activeRemotePermission_ = qBound(1, remotePermission, 2);
        }
    }
    Q_INVOKABLE bool sendWithActiveWorkspace(QString text, QString model = QString(), QString effort = QString()) {
        if (activeLocalLevel_ > 0 && !activeLocalFolder_.trimmed().isEmpty()) {
            return send(std::move(text), std::move(model), std::move(effort),
                        nullptr, 0, activeLocalFolder_, activeLocalLevel_, QString());
        }
        if (auto* remote = activeRemoteSession()) {
            return send(std::move(text), std::move(model), std::move(effort),
                        remote, activeRemotePermission_, QString(), 0, activeRemotePath_);
        }
        return send(std::move(text), std::move(model), std::move(effort));
    }
    Q_INVOKABLE bool send(QString text,QString model,QString effort,TerminalSession* target=nullptr,
                          int permission=0,QString folder=QString(),int access=0,QString remoteDir=QString()) {
        if (access<0 || access>3 || (access && folder.trimmed().isEmpty())) return false;
        if (!ready_ || busy_ || loadingImages()) return false;
        if (current_<0) {
            if (!lazyInitialChat_) return false;
            if (text.trimmed().isEmpty() && images().isEmpty()) return false;
            deferredSend_ = {true, text, model, effort, folder, remoteDir, target, permission, access};
            creatingAt_ = directory();
            const QString useModel = !model.isEmpty() ? model : (!selectedModel_.isEmpty() ? selectedModel_ : models_.value(0));
            if (!request("new", {{"cwd", creatingAt_}, {"defaultModel", useModel}})) {
                deferredSend_ = {};
                return false;
            }
            busy_ = true;
            status(tr("正在创建对话…"), pet::Activity::Thinking);
            expireOperation(token_);
            return true;
        }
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
        const QString cleanRemoteDir=remoteDir.trimmed();
        turnExplicitTerminalLock_ = (permission != 0);
        auto formatConnectedTerminalsSummary = [&]() -> QString {
            if (!hostHooks.connectedSessions) return {};
            const auto list = hostHooks.connectedSessions(monitorTarget_);
            if (list.isEmpty()) return {};
            QStringList items;
            const int limit = qMin(list.size(), 12);
            for (int i = 0; i < limit; ++i) {
                const auto obj = list.at(i).toObject();
                const QString sid = obj.value(QStringLiteral("sessionId")).toString();
                const QString addr = obj.value(QStringLiteral("address")).toString();
                const QString kind = obj.value(QStringLiteral("kind")).toString();
                if (sid.isEmpty()) continue;
                items.append(QStringLiteral("%1 (%2, %3)").arg(sid, addr, kind));
            }
            return items.isEmpty() ? QString() : (QStringLiteral(" Connected terminals: ") + items.join(QStringLiteral(", ")) + QLatin1Char('.'));
        };
        if (permission!=0) {
            if (!target || !target->connected() || permission<1 || permission>2) {
                turnExplicitTerminalLock_ = false;
                status_=tr("终端已断开，请重新选择本轮授权");
                emit changed();
                return false;
            }
            const int numId = hostHooks.sessionId ? hostHooks.sessionId(target) : 0;
            terminal_.bind(target,permission==2,numId);
            payload+="\n\n[SerialCtl associated terminal session: "+terminal_.id()+
                     (permission==2 ? "; read/write enabled for this turn only.]" : "; read only for this turn.]");
            if (!cleanRemoteDir.isEmpty() && directories::valid(cleanRemoteDir)) {
                payload+="\n[SerialCtl active remote workspace: SSH "+target->address()+
                         ", directory: "+cleanRemoteDir+". "+
                         (permission==2
                              ? "Read, write, modify, transfer and command execution are enabled in this directory: use serialctl_command/serialctl_observe/serialctl_read on "+terminal_.id()+" (cd to this directory; note serialctl_command accepts single-line commands, so for reliable file creation/editing prefer single-line python3 -c, base64 -d, or mcp_sftp_upload) and mcp_sftp_* tools (sessionId="+terminal_.id()+") to read, create, edit, delete, transfer or build files. File creations, edits and deletions in this directory are automatically diffed into the right-side Changes panel at turn end.]"
                              : "Read-only mode for this turn: only serialctl_read/serialctl_screen/serialctl_observe and mcp_sftp_list are permitted; do not modify files or execute mutating commands.]");
            }
        } else if (hostHooks.sessionId) {
            const QString connectedSummary = formatConnectedTerminalsSummary();
            if (monitorTarget_ && monitorTarget_->connected()) {
                const bool canWrite = !(hostHooks.mcpReadOnly && hostHooks.mcpReadOnly());
                const int numId = hostHooks.sessionId(monitorTarget_);
                terminal_.bind(monitorTarget_, canWrite, numId);
                payload += "\n\n[SerialCtl AI live terminal: " + terminal_.id() + " (" + monitorTarget_->address() + "); " +
                           (canWrite ? "read/write enabled." : "read only.") + connectedSummary +
                           " Use mcp_ai_list_terminals and mcp_ai_select_terminal to switch the right-side live terminal without switching left-side session cards.]";
            } else if (!connectedSummary.isEmpty()) {
                payload += "\n\n[SerialCtl AI live terminal: none selected." + connectedSummary +
                           " Call mcp_ai_list_terminals and mcp_ai_select_terminal to pick a connected terminal without switching left-side session cards.]";
            }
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
                           {"effort",effort},{"cwd",directory()},
                           {"trackRemoteChanges",trackRemoteChanges_}};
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
        const bool trackGatewayRemoteDiff = !upload && profile_.value("mode").toInt() == 0 &&
            permission == 2 && !cleanRemoteDir.isEmpty() && directories::valid(cleanRemoteDir) &&
            target && target->ssh() && target->connected();
        if (trackGatewayRemoteDiff) {
            clearRemoteDiff();
            busy_ = true;
            remembered_ = false;
            remoteDiffSession_ = target;
            remoteDiffDir_ = cleanRemoteDir;
            remoteDiffPendingParams_ = params;
            remoteDiffBeforePending_ = true;
            if (!chat.images.files.isEmpty()) {
                pendingText_ = text;
                pendingRemoteDir_ = cleanRemoteDir;
                pendingAccess_ = access != 0;
                pendingPermission_ = permission != 0;
            } else showTurn(text, access != 0, permission != 0, cleanRemoteDir);
            auto proceedSend = [this](const QString& mark) {
                if (!remoteDiffBeforePending_) return;
                disconnect(remoteDiffBeforeConn_);
                disconnect(remoteDiffStateConn_);
                remoteDiffBeforePending_ = false;
                remoteDiffMark_ = mark;
                const auto sendParams = remoteDiffPendingParams_;
                remoteDiffPendingParams_ = {};
                if (!request("send", sendParams)) {
                    finish(tr("AI 请求发送失败"), pet::Activity::Failed);
                    return;
                }
                status(tr("正在思考…"), pet::Activity::Thinking);
            };
            remoteDiffBeforeConn_ = connect(target, &TerminalSession::remoteDiffBeforeReady, this,
                [proceedSend](QString mark, QString) { proceedSend(mark); });
            remoteDiffStateConn_ = connect(target, &TerminalSession::stateChanged, this,
                [target, proceedSend] {
                    if (!target || !target->connected()) proceedSend({});
                });
            status(tr("正在快照远程工作区…"), pet::Activity::Thinking);
            target->startRemoteDiffBefore(cleanRemoteDir);
            return true;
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
            pendingRemoteDir_=cleanRemoteDir;
            pendingAccess_=access!=0;
            pendingPermission_=permission!=0;
        } else showTurn(text,access!=0,permission!=0,cleanRemoteDir);
        status(upload ? tr("正在准备 SSH 附件…") : tr("正在思考…"),pet::Activity::Thinking);
        return true;
    }
    Q_INVOKABLE void stop() {
        const bool nonCancellableCompact = compacting_ && profile_.value("mode").toInt() != 0;
        if (!ready_ || !busy_ || stopping_ || nonCancellableCompact || current_<0 || !restoring_.isEmpty() ||
            requests_.values().contains("compact") || requests_.values().contains("new")) return;
        if (remoteDiffBeforePending_ || remoteDiffAfterPending_) {
            clearRemoteDiff();
            finish(tr("已停止"), pet::Activity::Stopped);
            return;
        }
        cancelActiveLocalCmd();
        if (uploadToken_) return failUpload(tr("已停止上传"),true);
        stopping_=true;
        terminal_.release();
        workspace_.release();
        status(tr("正在停止…"),pet::Activity::Stopped);
        if (compacting_ && task_.isEmpty() && !compactTurn_.isEmpty()) task_ = compactTurn_;
        stopRequest();
    }
signals:
    void monitorTargetChanged();
    void sidebarTabChanged();
    void liveMonitorRequested();
    void savedConfigsChanged();
    void executionsUpdated();
    void importFinished(const QString& note);
    void attachmentsAccepted();
    void changesUpdated();
    void remoteGitUpdated();
    void directoryResult(QString path,QStringList children,QString error);
    void directoryCreated(QString path,QString error);
    void authFailed(QString message);
    void connectionFailed(QString message);
    void changed();
    void updated();
};
}

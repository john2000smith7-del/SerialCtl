#include "AuditStore.h"
#include "TerminalSession.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include "SftpShell.h"
#include "AiDirectories.h"
#include <QUuid>
#include "SessionProtocol.h"
#include "TerminalHostEntry.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QDir>
#include <QTime>
#include <QSaveFile>
#include <QThreadPool>
#include <QPointer>
#include <atomic>
#include <QJsonDocument>
#include <QJsonObject>

namespace serialctl::qt {

bool TerminalSession::sftpAvailable() const {
    return connected() && ssh() && authenticated_ && !user_.isEmpty() &&
           QFileInfo(QCoreApplication::applicationDirPath()+"/psftp.exe").isFile();
}

int TerminalSession::sidebarTab() const {
    const bool online=sftpAvailable();
    const auto tab=preferredSidebarTab_.value_or(online ? Sftp : Commands);
    return tab==Sftp && !online ? Commands : tab;
}

void TerminalSession::setSidebarTab(int tab) {
    if (tab<Commands || tab>Transfer || (tab==Sftp && !sftpAvailable()) || preferredSidebarTab_==tab) return;
    preferredSidebarTab_=static_cast<SidebarTab>(tab);
    emit sidebarTabChanged();
}

static QString embeddedTerminal() {
    const auto* app=QCoreApplication::instance();
    return app ? app->property("serialctlEmbeddedTerminal").toString() : QString{};
}

static QString helperPath() {
    if (const auto path=embeddedTerminal(); !path.isEmpty()) return path;
    return QCoreApplication::applicationDirPath() + "/serialctl-telnet.exe";
}

TerminalSession::TerminalSession(QObject* parent) : QObject(parent) {
    connect(this,&TerminalSession::stateChanged,this,&TerminalSession::sidebarTabChanged);
    connect(&log_, &ContinuousLog::opened, this, &TerminalSession::logOpened);
    connect(&log_, &ContinuousLog::changed, this, &TerminalSession::loggingChanged);
    connect(&log_, &ContinuousLog::message, this, [this](const QString& text) {
        status_ = text;
        emit stateChanged();
        emit logMessage(text);
    });
    observe_.setSingleShot(true);
    connect(&observe_, &QTimer::timeout, this, &TerminalSession::observeDirectory);
    connect(&trace_, &ContinuousLog::opened, this, &TerminalSession::logOpened);
    connect(&trace_, &ContinuousLog::changed, this, [this] {
        if (!tracing() && tracePending_) stopTrace();
        emit loggingChanged();
    });
    connect(&trace_, &ContinuousLog::message, this, [this](const QString& text) {
        emit logMessage(tr("RX/TX 诊断 · %1").arg(text));
    });
    poll_.setSingleShot(true);
    connect(&poll_, &QTimer::timeout, this, [this] {
        if (serial()) transferAction("poll");
        else fileAction({{"op","poll"}});
    });
    next_.setSingleShot(true);
    next_.setTimerType(Qt::PreciseTimer);
    connect(&next_, &QTimer::timeout, this, [this] {
        if (connected_ && running_ && !stopping_) control(protocol::Next);
    });
    flushTimer_.setSingleShot(true);
    connect(&flushTimer_, &QTimer::timeout, this, &TerminalSession::flushOutput);
    connect(&host_, &QProcess::readyReadStandardOutput, this, &TerminalSession::readOutput);
    connect(&host_, &QProcess::readyReadStandardError, this, &TerminalSession::readStatus);
    connect(&host_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (connected_ || connecting_) finish(host_.errorString());
    });
    connect(&host_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
        readOutput();
        flushOutput();
        readStatus();
        tracePending_ = traceStopping_ = false;
        trace_.stop();
        if (connected_ || connecting_) finish(tr("已断开"));
        emit stateChanged();
        if (retry_) {
            retry_ = false;
            emit passwordNeeded(hostName_, port_, user_, save_, status_);
        }
    });
}

TerminalSession::~TerminalSession() {
    cancelExport();
    stopTrace();
    host_.disconnect(this);
    host_.closeWriteChannel();
    if (host_.state() != QProcess::NotRunning && !host_.waitForFinished(1500)) {
        host_.kill();
        host_.waitForFinished(1000);
    }
    if (tracePending_) readStatus();
}

void TerminalSession::retire() {
    if (host_.state()==QProcess::NotRunning) return deleteLater();
    connect(&host_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,&QObject::deleteLater);
    QTimer::singleShot(1500,this,[this]{
        if (host_.state()!=QProcess::NotRunning) host_.kill();
        deleteLater();
    });
}

bool TerminalSession::available() const {
    if (!QFileInfo::exists(helperPath()) || !QFileInfo::exists(QCoreApplication::applicationDirPath() + "/plink.exe")) return false;
#ifdef _WIN32
    return true;
#else
    return !qEnvironmentVariableIsEmpty("SERIALCTL_WINE");
#endif
}

void TerminalSession::connectTelnet(const QString& host, int port) {
    if (connected_ || connecting_) return;
    const QString name = host.trimmed();
    if (name.isEmpty() || name.startsWith('-') || port < 1 || port > 65535) {
        status_ = tr("请输入主机和有效端口");
        emit stateChanged();
        return;
    }
    user_.clear();
    ssh_ = false;
    authenticated_ = false;
    skipVault_ = false;
    serialArgs_.clear();
    hostName_ = name;
    port_ = port;
    cmd_ = false;
    address_ = QStringLiteral("%1:%2").arg(name).arg(port);
    start();
}

void TerminalSession::connectCmd() {
    if (connected_ || connecting_) return;
    user_.clear();
    ssh_ = false;
    authenticated_ = false;
    skipVault_ = false;
    serialArgs_.clear();
    cmd_ = true;
    encoding_ = 3;
    echo_ = false;
    address_ = tr("本地 CMD");
    start();
}

QJsonObject TerminalSession::mcpSummary(int id) const {
    const int mode = ssh() ? 0 : localSerial() ? 1 : serial() ? 3 : cmd() ? 4 : 2;
    static const char* const kinds[] = {"ssh","serial","telnet","remoteSerial","cmd"};
    return {{"id",QString("session-%1").arg(id)},{"name",address_},{"mode",mode},{"kind",kinds[mode]},
            {"connected",connected_},{"authenticated",authenticated()},{"loginPending",loginPending()},
            {"remoteCom",mode==3 ? serialArgs_.value(3) : QString()},
            {"host",serial() ? serialArgs_.value(1) : cmd() ? QString() : hostName_},
            {"port",mode==3 ? serialArgs_.value(2).toInt() : cmd() || serial() ? 0 : port_},
            {"codePage",int(reportedCodePage())}};
}

QJsonObject TerminalSession::serialResource(const QString& id) const {
    return {{"id",id},{"kind","serial"},{"name",address_},{"com",serialArgs_.value(1)},
            {"friendlyName",address_},{"baudRate",serialArgs_.value(2).toInt()},
            {"connected",true},{"xfer",true},{"codePage",int(reportedCodePage())},
            {"operations",QJsonArray{"session.get","input","subscribe","unsubscribe","events"}}};
}

bool TerminalSession::boardRequest(const QJsonObject& msg) {
    const auto run=msg["run"].toString();
    const auto op=msg["op"].toString();
    if (run.isEmpty() || !serial() || !connected_) return false;
    if (op=="begin") {
        if (running_ || transferring() || host_.bytesToWrite()>65536) return false;
        boardRun_=run;
    } else if (run!=boardRun_) return false;
    if (sendFrame(protocol::Board,msg)) return true;
    disconnectSession(); // An uncertain write must never be replayed after a reconnect.
    return false;
}

bool TerminalSession::deviceRequest(const QJsonObject& message) {
    return connected_ && !loginPending() && !running_ && boardRun_.isEmpty() && host_.bytesToWrite() <= 65536 && sendFrame(protocol::Device,message);
}

bool TerminalSession::keywordRequest(const QJsonObject& message) {
    if (!connected_ || loginPending() || (host_.bytesToWrite() > 1024 * 1024 && message["cycle"] != "cancel")) return false;
    return sendFrame(protocol::Keyword,message);
}

bool TerminalSession::sendFrame(quint32 type, const QJsonObject& message) {
    auto payload = QJsonDocument(message).toJson(QJsonDocument::Compact);
    if (payload.size() > 1024 * 1024) return false;
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << type << payload;
    return host_.write(frame) == frame.size();
}

bool TerminalSession::shareRequest(const QJsonObject& message) {
    if (!localSerial() || !connected_ || (host_.bytesToWrite() > 1024 * 1024 && message["op"] == "input")) return false;
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::Share) << QJsonDocument(message).toJson(QJsonDocument::Compact);
    return host_.write(frame) == frame.size();
}

void TerminalSession::connectSerial(const QStringList& settings, const QString& label, bool shared,
                                    int encoding, int ending, bool echo) {
    if (connected_ || connecting_ || settings.size() != (shared ? 4 : 6)) return;
    user_.clear();
    ssh_ = false;
    authenticated_ = false;
    skipVault_ = false;
    serialArgs_ = QStringList{shared ? "--shared" : "--serial"} + settings;
    cmd_ = false;
    if (encoding >= 0 && encoding <= 3) {
        encoding_ = encoding;
        detectedEncoding_ = 0;
    }
    if (ending >= 0 && ending <= 3) ending_ = ending;
    echo_ = echo;
    address_ = label;
    start();
}

QString TerminalSession::aliasKey() const {
    if (cmd_ || address_.isEmpty()) return {};
    QJsonArray key;
    if (localSerial()) key={"serial",serialArgs_.value(1)};
    else if (serial()) key={"shared",serialArgs_.value(1),serialArgs_.value(2),serialArgs_.value(3),serialArgs_.value(4)};
    else key={ssh() ? "ssh" : "telnet",hostName_,port_,user_};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(key).toJson(QJsonDocument::Compact),
                                                       QCryptographicHash::Sha256).toHex());
}

bool TerminalSession::cardTransfer() const {
    if (pendingSftp_.contains(true) || transfer_.value("busy").toBool() || sftp_.value("active").toBool()) return true;
    for (const auto& task:sftp_.value("tasks").toList())
        if (task.toMap().value("state").toInt()<2) return true;
    return false;
}

QString TerminalSession::cardStamp() const {
    // Ignore progress ticks but reject a different connection or transfer after confirmation.
    QStringList parts{cardId_,QString::number(connectionEpoch_),QString::number(transferEpoch_),
                      connected_ ? "live" : connecting_ ? "pending" : "offline",
                      transfer_.value("busy").toBool() ? "transfer" : "idle"};
    for (const auto& task:sftp_.value("tasks").toList()) {
        const auto row=task.toMap();
        if (row.value("state").toInt()<2)
            parts<<row.value("number").toString()<<row.value("state").toString();
    }
    return parts.join('/');
}

void TerminalSession::reconnect() {
    if (!address_.isEmpty() && !connected_ && !connecting_) {
        skipVault_ = false;
        start();
    }
}

void TerminalSession::connectSsh(const QString& host, int port, const QString& user,
                                 const QString& password, bool save, bool skipVault) {
    if (connected_ || connecting_) return;
    if (logging() && (user_ != user || port_ != port || hostName_ != host)) stopLog();
    serialArgs_.clear();
    cmd_ = false;
    ssh_ = true;
    authenticated_ = false;
    hostName_ = host;
    user_ = user;
    port_ = port;
    save_ = save;
    skipVault_ = skipVault;
    address_ = user.isEmpty()
        ? QStringLiteral("%1:%2").arg(host).arg(port)
        : QStringLiteral("%1@%2:%3").arg(user, host).arg(port);
    start(password);
}

void TerminalSession::answerIdentity(bool accept) {
    if (!verifying_ || !connecting_) return;
    verifying_ = false;
    host_.write(accept ? "Y" : "N", 1);
}

void TerminalSession::start(const QString& password) {
    if (host_.state() != QProcess::NotRunning) {
        status_ = tr("正在断开，请稍后重试");
        emit stateChanged();
        return;
    }
    if (!QFileInfo::exists(helperPath()) || (!cmd_ && !serial() && !available())) {
        status_ = tr("缺少连接组件");
        emit stateChanged();
        return;
    }
#ifndef _WIN32
    if (qEnvironmentVariableIsEmpty("SERIALCTL_WINE")) {
        status_ = tr("缺少 Wine 启动程序");
        emit stateChanged();
        return;
    }
#endif
    ++connectionEpoch_;
    if (cmd_) draft_ = {};
    else draft_.Clear();
    deferred_.clear();
    pendingInput_.reset();
    status_ = tr("正在连接");
    connecting_ = true;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("SERIALCTL_QT_PAGE", QString::number(codePage()));
    AuditStore::attach(host_,environment);
    host_.setProcessEnvironment(environment);
    decoder_.reset(QTextCodec::codecForName("UTF-8")->makeDecoder());
    if (hadSession_) model_.BeginConnection();
    emit modelChanged();
    emit stateChanged();
    if (ssh()) {
        const int flags = (save_ ? 1 : 0) | (skipVault_ ? 2 : 0);
        launch(host_, {"--ssh", hostName_, QString::number(port_), user_,
                       QString::number(model_.Columns()), QString::number(model_.Rows()), QString::number(flags)});
        auto secret = password.toUtf8();
        QByteArray header;
        QDataStream stream(&header, QIODevice::WriteOnly);
        stream.setByteOrder(QDataStream::LittleEndian);
        stream << quint32(secret.size());
        host_.write(header);
        if (!secret.isEmpty()) host_.write(secret.constData(), secret.size());
        secret.fill(0);
    } else if (serial()) launch(host_, serialArgs_);
    else if (cmd_) launch(host_, {"--cmd"});
    else launch(host_, {hostName_, QString::number(port_), QString::number(model_.Columns()), QString::number(model_.Rows())});
}

void TerminalSession::launch(QProcess& process, const QStringList& args) {
#ifdef _WIN32
    process.start(helperPath(),embeddedTerminal().isEmpty() ? args : QStringList{QString::fromWCharArray(TerminalWorkerArgument)}+args);
#else
    process.start(qEnvironmentVariable("SERIALCTL_WINE"), QStringList{helperPath()} + args);
#endif
}

void TerminalSession::finish(const QString& reason) {
    flushOutput();
    bootInterruptActive_ = false;
    boardRun_.clear();
    verifying_ = false;
    poll_.stop();
    observe_.stop();
    pendingOsc_.clear();
    lastPrompt_.clear();
    transfer_.clear();
    emit transferChanged();
    projectKey_.clear();
    projectToken_=0;
    diffToken_=0;
    diffIsAfter_=false;
    pendingSftp_.clear();
    sftp_.clear();
    files_.clear();
    next_.stop();
    running_ = stopping_ = false;
    deferred_.clear();
    pendingInput_.reset();
    connected_ = connecting_ = authenticated_ = false;
    emit filesChanged();
    emit sftpChanged();
    status_ = reason;
    stopTrace();
    host_.closeWriteChannel();
    emit stateChanged();
}

void TerminalSession::disconnectSession() {
    if (connected_ || connecting_) finish(tr("已断开"));
}

void TerminalSession::transferAction(QString op, QString path, int mode, bool receive, qint64 length) {
    if (!connected_ || !serial()) return;
    const QString localPath = path;
    QVariantMap request{{"op",op}};
    if (op == "start") {
        if (!transfer_.value("supported").toBool() || transferring() || running_ || path.isEmpty() ||
            mode < 0 || mode > 3 || length < 0 || length > 4294967296LL) return;
#ifdef Q_OS_WIN
        path = QDir::toNativeSeparators(path);
#else
        path = "Z:" + path.replace('/', '\\');
#endif
        request.insert("path", path);
        request.insert("protocol", mode);
        request.insert("receive", receive);
        request.insert("length", length);
    } else if (op != "poll" && (!transferring() || (op != "cancel" && op != "finish"))) return;
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::Transfer) << QJsonDocument::fromVariant(request).toJson(QJsonDocument::Compact);
    if (host_.write(frame) != frame.size()) {
        finish(tr("传输组件通信失败"));
        return;
    }
    if (op == "start") {
        ++transferEpoch_;
        transfer_ = {{"supported",true}, {"busy",true}, {"localPath",localPath}, {"protocol",mode},
                     {"receive",receive}, {"length",length}, {"note",tr("正在启动传输")}};
        emit transferChanged();
    }
}

bool TerminalSession::sftpShellAction(const QString& action, const QString& directory, const QString& name) {
    if (!ssh() || !connected_ || !authenticated_ || running_ || transferring() || host_.bytesToWrite() > 1024 * 1024 ||
        !sftp_.value("loaded").toBool() || sftp_.value("busy").toBool() ||
        directory != sftp_.value("path").toString()) return false;
    if (action == "enter") {
        for (const auto& row : files_) {
            const auto entry = row.toMap();
            if (entry.value("name").toString() != name || !entry.value("safe").toBool() ||
                !entry.value("folder").toBool()) continue;
            const auto command = sftpShell::enter(directory, name);
            if (command.isEmpty() || command.size() > 4096) return false;
            sendText(command);
            return true;
        }
        return false;
    }
    if (action != "pwd" && action != "hook") return false;
    sendText(sftpShell::query(action == "hook"));
    fileAction({{"op","follow"},{"enabled",true}});
    return true;
}

QString TerminalSession::projectKey(const QVariantMap& profile) const {
    if (!connected_ || !ssh() || !authenticated_ || user_.isEmpty() || profile.value("mode").toInt()!=1 ||
        profile.value("provider").toInt()!=0 || profile.value("user").toString()!=user_ ||
        profile.value("port",22).toInt()!=port_ ||
        hostName_.compare(profile.value("host").toString(),Qt::CaseInsensitive)!=0) return {};
    return projectKey_;
}

void TerminalSession::cancelProject() {
    const auto token=projectToken_;
    projectToken_=0;
    if (token) fileAction({{"op","projectCancel"},{"token",token}});
}

void TerminalSession::cancelRemoteDiff() {
    const auto token = diffToken_;
    diffToken_ = 0;
    diffIsAfter_ = false;
    if (token) fileAction({{"op","remoteDiffCancel"},{"token",token}});
}

void TerminalSession::startRemoteDiffBefore(const QString& directory) {
    cancelRemoteDiff();
    if (!ssh() || !connected_ || !authenticated_ || !directories::valid(directory))
        return emit remoteDiffBeforeReady({}, tr("请检查 SSH 连接和远程工作区路径"));
    if (!++diffSerial_) ++diffSerial_;
    diffToken_ = diffSerial_;
    diffIsAfter_ = false;
    fileAction({{"op","remoteDiffBefore"},{"token",diffToken_},{"target",directory}});
    QTimer::singleShot(10000, this, [this, token = diffToken_] {
        if (token != diffToken_) return;
        cancelRemoteDiff();
        emit remoteDiffBeforeReady({}, tr("远程工作区基线快照超时"));
    });
}

void TerminalSession::startRemoteDiffAfter(const QString& directory, const QString& mark) {
    cancelRemoteDiff();
    if (!ssh() || !connected_ || !authenticated_ || !directories::valid(directory) || mark.isEmpty())
        return emit remoteDiffAfterReady({}, tr("远程工作区状态无效"));
    if (!++diffSerial_) ++diffSerial_;
    diffToken_ = diffSerial_;
    diffIsAfter_ = true;
    fileAction({{"op","remoteDiffAfter"},{"token",diffToken_},{"target",directory},{"mark",mark}});
    QTimer::singleShot(13000, this, [this, token = diffToken_] {
        if (token != diffToken_) return;
        cancelRemoteDiff();
        emit remoteDiffAfterReady({}, tr("统计远程文件修改超时"));
    });
}

void TerminalSession::browseProject(const QString& path) {
    cancelProject();
    if (!ssh() || !connected_ || !authenticated_ || (!path.isEmpty() && !directories::valid(path)))
        return emit projectResult({}, {}, tr("请检查 SSH 连接和项目路径"));
    if (!++projectSerial_) ++projectSerial_;
    projectToken_=projectSerial_;
    fileAction({{"op","projectList"},{"token",projectToken_},{"target",path}});
    QTimer::singleShot(12000,this,[this,token=projectToken_] {
        if (token!=projectToken_) return;
        cancelProject();
        emit projectResult({}, {}, tr("读取 SFTP 项目目录超时"));
    });
}

void TerminalSession::createProjectDirectory(const QString& parentPath, const QString& rawName) {
    cancelProject();
    const QString name = rawName.trimmed();
    QString base = parentPath;
    if (!ssh() || !connected_ || !authenticated_ || !directories::valid(base) || name.isEmpty() || name == "." || name == ".." ||
        name.contains('/') || name.contains('\\') || name.toUtf8().size() > 255) {
        return emit projectDirectoryCreated({}, tr("目录名称无效，不能包含路径分隔符或特殊字符"));
    }
    for (const QChar ch : name) {
        if (ch.unicode() < 32 || ch.unicode() == 127)
            return emit projectDirectoryCreated({}, tr("目录名称不能包含控制字符"));
    }
    while (base.size() > 1 && base.endsWith('/')) base.chop(1);
    const QString fullPath = base == "/" ? ("/" + name) : (base + "/" + name);
    if (!directories::valid(fullPath)) return emit projectDirectoryCreated({}, tr("目标路径超出长度限制"));
    if (!++projectSerial_) ++projectSerial_;
    projectToken_ = projectSerial_;
    projectCreatePath_ = fullPath;
    fileAction({{"op","projectMkdir"},{"token",projectToken_},{"target",fullPath}});
    QTimer::singleShot(12000, this, [this, token = projectToken_] {
        if (token != projectToken_) return;
        cancelProject();
        emit projectDirectoryCreated(projectCreatePath_, tr("创建 SFTP 目录超时"));
    });
}

void TerminalSession::fileAction(QVariantMap request) {
    if (!ssh() || !connected_ || !authenticated_) return;
    if (!request.contains("path")) request.insert("path", sftp_.value("path", "."));
    const auto data = QJsonDocument::fromVariant(request).toJson(QJsonDocument::Compact);
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::Sftp) << data;
    if (data.size() > 1024 * 1024) {
        sftp_["error"] = tr("请求超过 1 MiB，请分批操作");
        emit sftpChanged();
        return;
    }
    if (host_.write(frame) != frame.size()) {
        sftp_["error"] = tr("无法提交 SFTP 操作");
        emit sftpChanged();
        return;
    }
    // The bridge responds once per command, on separate PROJECT, DIFF and SFTP streams.
    const auto op=request.value("op").toString();
    if (op!="projectList" && op!="projectMkdir" && op!="projectPoll" && op!="projectCancel" &&
        op!="remoteDiffBefore" && op!="remoteDiffAfter" && op!="remoteDiffPoll" && op!="remoteDiffCancel") {
        const bool starts=op=="uploads" || op=="downloads" || op=="retry" || op=="upload" || op=="download";
        pendingSftp_.enqueue(starts);
        if (starts) ++transferEpoch_;
    }
}

void TerminalSession::readStatus() {
    host_.setReadChannel(QProcess::StandardError);
    while (host_.canReadLine()) {
        const QByteArray line = host_.readLine().trimmed();
        if (line == "AUDIT OK" || line == "AUDIT ERROR") { AuditStore::ack(host_,line == "AUDIT OK"); continue; }
        if (connected_ && line.startsWith("BOARD ")) {
            auto msg=QJsonDocument::fromJson(line.mid(6)).object();
            if (boardRun_.isEmpty() || msg["run"].toString()!=boardRun_) continue;
            if (msg["released"].toBool()) boardRun_.clear();
            emit boardMessage(msg);
        } else if (connected_ && line.startsWith("DEVICE ")) {
            emit deviceMessage(QJsonDocument::fromJson(line.mid(7)).object());
        } else if (connected_ && line.startsWith("KEYWORD ")) {
            emit keywordMessage(QJsonDocument::fromJson(line.mid(8)).object());
        } else if (localSerial() && connected_ && line.startsWith("SHARE ")) {
            auto msg = QJsonDocument::fromJson(line.mid(6)).object();
            if (msg.contains("event")) msg["codePage"] = int(reportedCodePage());
            emit shareMessage(msg);
        } else if (serial() && connected_ && line.startsWith("BOOT ")) {
            bootInterruptActive_ = line.mid(5).toInt() != 0;
        } else if (serial() && connected_ && line.startsWith("ENCODING ")) {
            const int next = line.mid(9).toInt() == 936 ? 1 : 0;
            if (detectedEncoding_ != next) {
                detectedEncoding_ = next;
                emit stateChanged();
            }
        } else if (tracePending_ && line.startsWith("TRACE ")) {
            trace_.append(line.mid(6) + "\r\n");
        } else if (tracePending_ && line == "TRACE_END") {
            tracePending_ = traceStopping_ = false;
            trace_.stop();
        } else if (serial() && connected_ && line.startsWith("XFER ")) {
            const auto path = transfer_.value("localPath");
            transfer_ = QJsonDocument::fromJson(line.mid(5)).object().toVariantMap();
            transfer_.insert("localPath", path);
            if (transferring()) poll_.start(125);
            else poll_.stop();
            emit transferChanged();
        } else if (ssh() && connected_ && line.startsWith("PROJECT ")) {
            const auto reply=QJsonDocument::fromJson(line.mid(8)).object();
            if (!projectToken_ || reply["token"].toDouble()!=projectToken_) continue;
            if (reply["pending"].toBool()) {
                QTimer::singleShot(100,this,[this,token=projectToken_] {
                    if (token==projectToken_) fileAction({{"op","projectPoll"},{"token",token}});
                });
                continue;
            }
            projectToken_=0;
            if (reply.contains("created")) {
                emit projectDirectoryCreated(projectCreatePath_, reply["created"].toBool()
                    ? QString()
                    : reply["error"].toString(tr("创建目录失败")));
                continue;
            }
            const auto path=reply["path"].toString();
            if (!directories::valid(path) || !reply["children"].isArray())
                emit projectResult({}, {}, reply["error"].toString(tr("目录响应无效")));
            else emit projectResult(path,reply["children"].toVariant().toStringList(),{});
        } else if (ssh() && connected_ && line.startsWith("DIFF ")) {
            const auto reply = QJsonDocument::fromJson(line.mid(5)).object();
            if (!diffToken_ || reply["token"].toDouble() != diffToken_) continue;
            if (reply["pending"].toBool()) {
                QTimer::singleShot(100, this, [this, token = diffToken_] {
                    if (token == diffToken_) fileAction({{"op","remoteDiffPoll"},{"token",token}});
                });
                continue;
            }
            const bool isAfter = diffIsAfter_ || reply["phase"].toString() == QStringLiteral("after");
            diffToken_ = 0;
            diffIsAfter_ = false;
            if (isAfter) {
                emit remoteDiffAfterReady(reply["changes"].toArray(), reply["error"].toString());
            } else {
                emit remoteDiffBeforeReady(reply["mark"].toString(), reply["error"].toString());
            }
        } else if (ssh() && connected_ && line.startsWith("SFTP ")) {
            if (!pendingSftp_.isEmpty()) pendingSftp_.dequeue();
            auto update = QJsonDocument::fromJson(line.mid(5)).object().toVariantMap();
            if (update.isEmpty()) continue;
            if (update.contains("files")) {
                if (!sftp_.contains("loaded")) observe_.start(0);
                files_ = update.take("files").toList();
                sftp_["loaded"] = true;
                emit filesChanged();
            }
            for (auto it = update.begin(); it != update.end(); ++it) sftp_[it.key()] = it.value();
            if (sftp_.value("busy").toBool() || sftp_.value("active").toBool()) poll_.start(125);
            else poll_.stop();
            emit sftpChanged();
        } else if (ssh() && connecting_ && line.startsWith("VERIFY ")) {
            const auto challenge = QJsonDocument::fromJson(line.mid(7)).object();
            verifying_ = true;
            const auto next = challenge["next"].toString();
            if (next.isEmpty()) answerIdentity(false);
            else emit identityChanged(challenge["old"].toString(), next);
        } else if (ssh() && connecting_ && (line == "AUTH_FAILED" || line == "NEED_PASSWORD")) {
            retry_ = true;
            finish(line == "AUTH_FAILED" ? tr("认证失败，请输入新密码") : tr("请输入登录密码"));
        } else if (ssh() && connected_ && line == "SAVE_FAILED") {
            status_ = tr("SSH 已连接，凭据保存失败");
            emit stateChanged();
        } else if (line == "LOGIN_PENDING" && ssh() && connecting_) {
            AuditStore::ready(host_);
            connecting_ = false;
            connected_ = true;
            authenticated_ = false;
            hadSession_ = true;
            status_ = tr("SSH 登录中，请在终端按提示输入");
            sendOptions();
            sendGrid();
            emit stateChanged();
        } else if (ssh() && connected_ && !authenticated_ && (line == "AUTHENTICATED" || line.startsWith("AUTHENTICATED "))) {
            authenticated_ = true;
            if (line.startsWith("AUTHENTICATED ")) {
                const auto info = QJsonDocument::fromJson(line.mid(14)).object();
                const auto resolvedUser = info.value(QStringLiteral("user")).toString().trimmed();
                if (user_.isEmpty() && !resolvedUser.isEmpty()) {
                    user_ = resolvedUser;
                    address_ = QStringLiteral("%1@%2:%3").arg(user_, hostName_).arg(port_);
                }
            }
            projectKey_ = QUuid::createUuid().toString();
            status_ = tr("已连接：") + address_;
            emit stateChanged();
        } else if (line == "CONNECTED" && connecting_) {
            AuditStore::ready(host_);
            connecting_ = false;
            connected_ = true;
            authenticated_ = true;
            if (ssh()) projectKey_=QUuid::createUuid().toString();
            hadSession_ = true;
            status_ = tr("已连接：") + address_;
            if (serial()) transferAction("poll");
            sendOptions();
            sendGrid();
            emit stateChanged();
        } else if (!cmd_ && connected_ && line.startsWith("ECHO ")) {
            const auto text = QJsonDocument::fromJson(line.mid(5)).object().value("text").toString();
            model_.FeedLocalEcho(text.toStdWString(), QTime::currentTime().toString("hh:mm:ss.zzz").toStdWString());
            emit modelChanged();
        } else if (cmd_ && connected_ && line == "SUBMITTED") {
            if (!pendingInput_) continue;
            draft_.CommitPaste(*pendingInput_);
            pendingInput_.reset();
            while (!pendingInput_ && !deferred_.isEmpty()) {
                const auto stroke = deferred_.dequeue();
                cmdKey(stroke.key, stroke.text, stroke.flags);
            }
            emit modelChanged();
        } else if (cmd_ && connected_ && line == "INTERRUPTED") {
            draft_.Clear();
            emit modelChanged();
        } else if (cmd_ && connected_ && line.startsWith("REJECT ")) {
            pendingInput_.reset();
            deferred_.clear();
            status_ = QString::fromUtf8(line.mid(7));
            emit stateChanged();
        } else if (line.startsWith("ROUND ") && running_ && !stopping_) {
            status_ = tr("持续发送 · 第 %1 轮 · 点击停止").arg(line.mid(6).toULongLong());
            emit stateChanged();
        } else if (line.startsWith("WAIT ") && running_ && !stopping_) {
            const int interval = line.mid(5).toInt();
            if (interval > 0 && interval <= 60000) next_.start(interval);
            else stopSelection();
        } else if (line.startsWith("DONE ") && running_) {
            next_.stop();
            running_ = stopping_ = false;
            status_ = QString::fromUtf8(line.mid(5));
            emit stateChanged();
        } else if (line.startsWith("WARN ") && connected_) {
            status_ = QString::fromUtf8(line.mid(5));
            if (localSerial()) {
                QTimer::singleShot(4000, this, [this, warning = status_] {
                    if (!connected_ || status_ != warning) return;
                    status_ = tr("已连接：") + address_;
                    emit stateChanged();
                });
            }
            emit stateChanged();
        } else if (line.startsWith("ERROR ") && (connected_ || connecting_)) {
            finish(QString::fromUtf8(line.mid(6)));
        }
    }
    host_.setReadChannel(QProcess::StandardOutput);
}

void TerminalSession::clearScreen() {
    flushOutput();
    model_.ClearCurrentScreen();
    emit modelChanged();
}

bool TerminalSession::startTrace(const QString& path) {
    if (!connected_ || tracePending_ || tracing() || !trace_.start(path, {})) return false;
    tracePending_ = true;
    control(protocol::TraceStart);
    return true;
}

void TerminalSession::stopTrace() {
    if (!tracePending_ || traceStopping_) return;
    traceStopping_ = true;
    if (host_.state() == QProcess::Running) control(protocol::TraceStop);
    else trace_.stop();
}

bool TerminalSession::startLog(const QString& path) {
    if (!connected_ || logging()) return false;
    flushOutput();
    auto initial = QString::fromStdWString(model_.PlainText(true)).toUtf8();
    if (!initial.isEmpty() && !model_.CursorColumn()) initial.append("\r\n");
    return log_.start(path, initial);
}

struct TerminalSession::Export {
    enum State { Writing, Canceled, Committing, Saved, Failed };
    std::atomic<State> state{Writing};
    std::atomic_bool done{false};

    void write(const QString& path,const TerminalModel& snapshot,bool timestamps) {
        if (state!=Writing) return;
        QSaveFile file(path);
        bool ok=file.open(QIODevice::WriteOnly);
        QByteArray chunk;
        // Delay line separators until content follows them, as in PlainText().
        int breaks=0;
        const auto count=snapshot.DisplayLineCount();
        for (size_t i=0;ok && i<count;++i) {
            if (state!=Writing) return;
            const auto& line=snapshot.DisplayLine(i);
            auto text=snapshot.LineText(i);
            if (timestamps && !line.timestamp.empty()) text=line.timestamp+L" "+text;
            if (!text.empty()) {
                for (;breaks>0;--breaks) chunk.append("\r\n");
                chunk.append(QString::fromStdWString(text).toUtf8());
            }
            if (!line.wrapped) ++breaks;
            if (chunk.size()>=65536) {
                ok=file.write(chunk)==chunk.size();
                chunk.clear();
            }
        }
        if (ok && !chunk.isEmpty()) ok=file.write(chunk)==chunk.size();
        State expected=Writing;
        if (state.compare_exchange_strong(expected,Committing))
            state=ok && file.commit() ? Saved : Failed;
    }
};

void TerminalSession::cancelExport() {
    if (!export_) return;
    Export::State expected=Export::Writing;
    export_->state.compare_exchange_strong(expected,Export::Canceled);
}

bool TerminalSession::exportLog(const QString& path,bool timestamps) {
    if (exporting()) return false;
    flushOutput();
    const auto key=ContinuousLog::reserveExport(path);
    if (key.isEmpty()) return false;
    auto job=export_=std::make_shared<Export>();
    // Immutable history is shared. The active screen and projection cache are copied.
    auto snapshot=std::make_shared<TerminalModel>(model_);
    const auto target=QFileInfo(path).absoluteFilePath();
    auto finish=[job,key,target,owner=QPointer<TerminalSession>(this)] {
        ContinuousLog::releaseExport(key);
        if (!owner) return;
        owner->export_.reset();
        emit owner->loggingChanged();
        if (job->state==Export::Saved) {
            emit owner->logOpened(QFileInfo(target).absolutePath());
            emit owner->logMessage(tr("已保存当前终端及回滚记录"));
        } else emit owner->logMessage(job->state==Export::Canceled ? tr("日志导出已取消") :
                                       tr("日志保存失败，请检查文件路径和写入权限"));
    };
    // Keep the reservation until the temporary file has closed, even if its
    // session disappears. The worker never accesses a GUI object.
    auto* completion=new QTimer(QCoreApplication::instance());
    connect(completion,&QTimer::timeout,completion,[job,completion,finish] {
        if (!job->done) return;
        completion->stop();
        completion->deleteLater();
        finish();
    });
    QTimer::singleShot(0,completion,[job,target,snapshot,timestamps,completion] {
        completion->start(50);
        QThreadPool::globalInstance()->start([job,target,snapshot,timestamps] {
            try { job->write(target,*snapshot,timestamps); }
            catch (...) { job->state=Export::Failed; }
            job->done=true;
        });
    });
    emit loggingChanged();
    return true;
}

void TerminalSession::observeDirectory() {
    if (!ssh() || !connected_ || !authenticated_) return;
    auto prompt = model_.AlternateScreen()
        ? QString()
        : QString::fromStdWString(model_.CurrentLogicalLineText(true, 64, true)).trimmed();
    if (!prompt.endsWith('$') && !prompt.endsWith('#') && !prompt.endsWith('%')) prompt.clear();
    if (pendingOsc_.isEmpty() && (prompt.isEmpty() || prompt == lastPrompt_)) return;
    lastPrompt_ = prompt;
    fileAction({{"op","observe"},{"prompt",prompt},{"osc",pendingOsc_}});
    pendingOsc_.clear();
}

void TerminalSession::readOutput() {
    const QByteArray bytes = host_.readAllStandardOutput();
    if (bytes.isEmpty() || (!connected_ && !connecting_)) return;
    pendingOutput_.append(bytes);
    if (!lastFlush_.isValid() || lastFlush_.elapsed() >= 16 || pendingOutput_.size() >= 65536) {
        flushOutput();
    } else if (!flushTimer_.isActive()) {
        flushTimer_.start(16);
    }
}

void TerminalSession::flushOutput() {
    flushTimer_.stop();
    if (pendingOutput_.isEmpty()) return;
    QByteArray bytes;
    bytes.swap(pendingOutput_);
    lastFlush_.restart();
    if (!decoder_) return;
    const auto result = model_.Feed(decoder_->toUnicode(bytes).toStdWString(),
                                    QTime::currentTime().toString("hh:mm:ss.zzz").toStdWString());
    if (logging() && !result.logText.empty())
        log_.append(QString::fromStdWString(result.logText).replace("\n", "\r\n").toUtf8());
    if (ssh()) {
        if (!result.workingDirectory.empty()) pendingOsc_ = QString::fromStdWString(result.workingDirectory);
        if (sftp_.contains("loaded") && !observe_.isActive()) observe_.start(100);
    }
    if (!cmd_ && !result.response.empty()) send(QByteArray::fromStdString(result.response));
    if (!cmd_ && model_.AlternateScreen() && !draft_.Text().empty()) draft_.Clear();
    emit modelChanged();
}

void TerminalSession::resize(int columns, int rows) {
    if (columns == model_.Columns() && rows == model_.Rows()) return;
    model_.Resize(columns, rows);
    if (connected_) sendGrid();
    emit modelChanged();
}

void TerminalSession::control(quint32 opcode) {
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << opcode;
    host_.write(frame);
}

void TerminalSession::runSelection(const QString& text, int start, int end, int interval, bool repeat) {
    if (!connected_ || loginPending() || transferring() || running_ || pendingInput_ || text.isEmpty()) return;
    const auto data = text.toUtf8();
    if (data.size() > int(protocol::MaxDocument) || host_.bytesToWrite() > 1024 * 1024) {
        status_ = tr("命令笔记过大或队列已满");
        emit stateChanged();
        return;
    }
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(repeat ? protocol::BeginRepeat : protocol::Begin) << quint32(start) << quint32(end) << quint32(interval) << data;
    if (host_.write(frame) != frame.size()) return;
    running_ = true;
    status_ = tr("正在提交命令");
    emit stateChanged();
}

void TerminalSession::stopSelection() {
    if (!running_ || stopping_) return;
    stopping_ = true;
    next_.stop();
    control(protocol::Stop);
}

void TerminalSession::submitCmd(CmdLineEditor::PastePlan plan) {
    const auto lines = QString::fromStdWString(plan.submitted).toUtf8();
    const auto tail = QString::fromStdWString(plan.tail).toUtf8();
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::CmdSubmit) << quint32(lines.size()) << quint32(tail.size());
    frame.append(lines).append(tail);
    if (host_.write(frame) == frame.size()) pendingInput_ = std::move(plan);
}

void TerminalSession::setLineEditor(bool enabled) {
    if (testHelperLineEditor_ == enabled) return;
    testHelperLineEditor_ = enabled;
    if (!cmd_ && !draft_.Text().empty()) {
        draft_.Clear();
        emit modelChanged();
    }
    emit stateChanged();
}

bool TerminalSession::isPasswordPrompt() const {
    const QString line = QString::fromStdWString(model_.CurrentLogicalLineText()).trimmed().toLower();
    return line.contains(QStringLiteral("password")) ||
           line.contains(QStringLiteral("passphrase")) ||
           line.contains(QStringLiteral("密码"));
}

void TerminalSession::insertCmd(const QString& text) {
    cmdKey(0, text, {});
}

void TerminalSession::insertLineEditor(const QString& text) {
    if (cmd_) return insertCmd(text);
    lineEditorKey(0, text, {});
}

void TerminalSession::lineEditorKey(int key, const QString& text, Qt::KeyboardModifiers flags) {
    if (cmd_) return cmdKey(key, text, flags);
    if (!connected_ || !lineEditorActive()) return;
    if (key == Qt::Key_C && flags == Qt::ControlModifier) {
        draft_.Clear();
        stopSelection();
        send(QByteArray(1, '\x03'));
        emit modelChanged();
        return;
    }
    if (flags == Qt::ControlModifier) {
        if (key == Qt::Key_D) { draft_.Clear(); send(QByteArray(1, '\x04')); emit modelChanged(); return; }
        if (key == Qt::Key_Z) { draft_.Clear(); send(QByteArray(1, '\x1a')); emit modelChanged(); return; }
        if (key == Qt::Key_Backslash) { draft_.Clear(); send(QByteArray(1, '\x1c')); emit modelChanged(); return; }
        return;
    }
    if (running_ || (flags & Qt::AltModifier)) return;
    if (text.size() > 65536) {
        status_ = tr("粘贴内容过长，未发送");
        emit stateChanged();
        return;
    }
    static const QByteArray endings[] = {"\r", "\n", "\r\n", ""};
    const QByteArray eol = endings[ending()];
    using Key = CmdLineEditor::Key;
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter: {
        if (draft_.Text().empty()) {
            sendEnter();
            return;
        }
        const std::wstring line = draft_.Text();
        draft_.Submitted();
        emit modelChanged();
        QByteArray out = QString::fromStdWString(line).toUtf8();
        out.append(eol);
        if (!out.isEmpty()) sendText(out);
        return;
    }
    case Qt::Key_Tab:
        if (draft_.Text().empty()) {
            send(QByteArray(1, '\t'));
            return;
        }
        return;
    case Qt::Key_Escape:
        if (draft_.Text().empty()) {
            send(QByteArray(1, '\x1b'));
            return;
        }
        draft_.Clear();
        break;
    case Qt::Key_Left: draft_.Edit(Key::Left); break;
    case Qt::Key_Right: draft_.Edit(Key::Right); break;
    case Qt::Key_Up: draft_.Edit(Key::Up); break;
    case Qt::Key_Down: draft_.Edit(Key::Down); break;
    case Qt::Key_Home: draft_.Edit(Key::Home); break;
    case Qt::Key_End: draft_.Edit(Key::End); break;
    case Qt::Key_Backspace: draft_.Edit(Key::Backspace); break;
    case Qt::Key_Delete: draft_.Edit(Key::Delete); break;
    default: {
        if (text.isEmpty()) return;
        CmdLineEditor::PastePlan plan;
        if (!draft_.PreparePaste(text.toStdWString(), plan)) {
            status_ = tr("输入含控制字符或超长行，已保留草稿");
            emit stateChanged();
            return;
        }
        if (!plan.submitted.empty()) {
            QString normalized = QString::fromStdWString(plan.submitted);
            normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            normalized.replace(QLatin1Char('\r'), QLatin1Char('\n'));
            const QStringList lines = normalized.split(QLatin1Char('\n'));
            QByteArray batch;
            // plan.submitted always ends with a newline, so skip the empty element after the final '\n'.
            for (int i = 0; i + 1 < lines.size(); ++i) {
                batch.append(lines.at(i).toUtf8());
                batch.append(eol);
            }
            draft_.CommitPaste(plan);
            emit modelChanged();
            if (!batch.isEmpty()) sendText(batch);
            return;
        }
        draft_.CommitPaste(plan);
        break;
    }
    }
    emit modelChanged();
}

void TerminalSession::cmdKey(int key, const QString& text, Qt::KeyboardModifiers flags) {
    if (!connected_ || !cmd_) return;
    if (key == Qt::Key_C && flags == Qt::ControlModifier) {
        deferred_.clear();
        stopSelection();
        control(protocol::Interrupt);
        return;
    }
    if (running_ || (flags & (Qt::ControlModifier | Qt::AltModifier))) return;
    if (text.size() > 65536) {
        status_ = tr("CMD 粘贴内容过长，未发送");
        emit stateChanged();
        return;
    }
    if (pendingInput_) {
        if (deferred_.size() < 256) deferred_.enqueue({key, text, flags});
        else {
            status_ = tr("输入队列已满，请等待当前命令提交");
            emit stateChanged();
        }
        return;
    }
    using Key = CmdLineEditor::Key;
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return submitCmd({draft_.Text() + L"\r\n", {}, 0});
    case Qt::Key_Left: draft_.Edit(Key::Left); break;
    case Qt::Key_Right: draft_.Edit(Key::Right); break;
    case Qt::Key_Up: draft_.Edit(Key::Up); break;
    case Qt::Key_Down: draft_.Edit(Key::Down); break;
    case Qt::Key_Home: draft_.Edit(Key::Home); break;
    case Qt::Key_End: draft_.Edit(Key::End); break;
    case Qt::Key_Backspace: draft_.Edit(Key::Backspace); break;
    case Qt::Key_Delete: draft_.Edit(Key::Delete); break;
    case Qt::Key_Escape: draft_.Clear(); break;
    default: {
        if (text.isEmpty()) return;
        CmdLineEditor::PastePlan plan;
        if (!draft_.PreparePaste(text.toStdWString(), plan)) {
            status_ = tr("CMD 输入含控制字符或超长行，已保留草稿");
            emit stateChanged();
            return;
        }
        if (!plan.submitted.empty()) return submitCmd(std::move(plan));
        draft_.CommitPaste(plan);
        break;
    }
    }
    emit modelChanged();
}

bool TerminalSession::setTextOptions(int encoding, int ending, bool echo) {
    if (running_ || pendingInput_ || encoding < 0 || encoding > ((cmd_ || serial()) ? 3 : 2) ||
        ending < 0 || ending > 3 || ((cmd_ || ssh()) && ending != this->ending())) return false;
    if (encoding_ != encoding) detectedEncoding_ = 0;
    encoding_ = encoding;
    ending_ = ending;
    echo_ = !cmd_ && echo;
    if (connected_) sendOptions();
    emit stateChanged();
    return true;
}

unsigned TerminalSession::codePage() const {
    static constexpr unsigned pages[] = {65001, 936, 20936, 0};
    return pages[encoding_];
}

unsigned TerminalSession::reportedCodePage() const {
    if (encoding_ == 3 && serial()) return detectedEncoding_ == 1 ? 936u : 65001u;
    return codePage();
}

void TerminalSession::sendOptions() {
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::Options) << quint32(codePage()) << quint32(ending()) << quint32(echo_);
    host_.write(frame);
}

void TerminalSession::sendSerialShortcut() {
    if (!serial()) return;
    // The Win32 physical F2 shortcut always terminates the command, even in no-append mode.
    static const QByteArray endings[] = {"\r", "\n", "\r\n", "\r"};
    sendText("232start" + endings[ending()]);
}

void TerminalSession::sendEnter() {
    static const QByteArray endings[] = {"\r","\n","\r\n",""};
    if (!cmd_) sendText(endings[ending()]);
}

void TerminalSession::sendText(const QByteArray& utf8, bool bracketed) {
    if (cmd_ || !connected_ || transferring() || utf8.isEmpty()) return;
    if (utf8.size() > 1024 * 1024 || host_.bytesToWrite() > 1024 * 1024) {
        status_ = tr("发送内容过大或队列已满");
        emit stateChanged();
        return;
    }
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(bracketed ? protocol::Paste : protocol::Text) << utf8;
    host_.write(frame);
}

void TerminalSession::sendGrid() {
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(protocol::Resize) << quint32(model_.Columns()) << quint32(model_.Rows());
    host_.write(frame);
}

void TerminalSession::send(const QByteArray& data) {
    if (cmd_ || !connected_ || transferring() || data.isEmpty()) return;
    if (data.size() > 1024 * 1024 || host_.bytesToWrite() > 1024 * 1024) {
        status_ = tr("发送内容过大或队列已满");
        emit stateChanged();
        return;
    }
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << data;
    host_.write(frame);
}

} // namespace serialctl::qt

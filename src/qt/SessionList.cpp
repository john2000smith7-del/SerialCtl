#include "SessionList.h"
#include <algorithm>
#include <QDir>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

namespace serialctl::qt {
SessionList::SessionList(QSettings* settings) : settings_(settings) {
    connect(&historyProcess_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        const auto doc = QJsonDocument::fromJson(historyProcess_.readAllStandardOutput());
        if (code || status != QProcess::NormalExit || !doc.isArray())
            historyError_ = tr("无法读取或更新 SSH 连接记录");
        else {
            historyError_.clear();
            history_ = doc.array().toVariantList();
        }
        emit historyChanged();
    });
    connect(&historyProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        historyError_ = tr("无法启动 SSH 连接组件");
        emit historyChanged();
    });
    connect(&scan_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        scanning_ = false;
        scanError_ = tr("无法启动串口枚举组件");
        emit portsChanged();
    });
    connect(&scan_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        scanning_ = false;
        const auto doc = QJsonDocument::fromJson(scan_.readAllStandardOutput());
        if (code || status != QProcess::NormalExit || !doc.isArray()) {
            scanError_ = tr("串口枚举失败，请重新查找");
        } else {
            const QRegularExpression valid("^COM[0-9]+$");
            for (const QJsonValue port : doc.array()) {
                const auto name = port["name"].toString();
                if (!valid.match(name).hasMatch()) continue;
                names_ << name;
                labels_ << port["label"].toString(name);
            }
#ifdef Q_OS_LINUX
            // Wine may open dosdevices mappings even when QueryDosDevice cannot list them.
            const QString prefix = qEnvironmentVariable("WINEPREFIX");
            if (!prefix.isEmpty()) {
                const QDir devices(prefix + "/dosdevices");
                for (const auto& link : devices.entryInfoList({"com*"}, QDir::System | QDir::Files)) {
                    const auto name = link.fileName().toUpper();
                    if (!link.isSymLink() || !link.exists() || !valid.match(name).hasMatch() || names_.contains(name)) continue;
                    names_ << name;
                    labels_ << name;
                }
            }
#endif
        }
        emit portsChanged();
    });
}

void SessionList::refreshHistory() {
    if (historyProcess_.state() == QProcess::NotRunning)
        TerminalSession::launch(historyProcess_, {"--ssh-history"});
}

void SessionList::forget(int index) {
    if (index < 0 || index >= history_.size() || historyProcess_.state() != QProcess::NotRunning) return;
    const auto row = history_.at(index).toMap();
    TerminalSession::launch(historyProcess_, {"--forget-ssh", row["host"].toString(),
                                             row["port"].toString(), row["user"].toString()});
}

void SessionList::openSsh(const QString& host, int port, const QString& user, const QString& password,
                          bool save, TerminalSession* retry) {
    const auto name = host.trimmed(), account = user.trimmed();
    if (name.isEmpty() || name.startsWith('-') || name.contains('@') ||
        account.size() > 128 || account.contains('\r') || account.contains('\n') ||
        port <= 0 || port > 65535 || password.size() > 1024) return;
    const bool reuse = retry && items_.contains(retry) && retry->ssh() && !retry->connecting() && !retry->connected();
    const bool skipVault = retry != nullptr && password.isEmpty();
    if (reuse) select(items_.indexOf(retry));
    (reuse ? retry : append())->connectSsh(name, port, account, password, save, skipVault);
}

void SessionList::discoverShared(const QString& address) {
    if (discovery_) {
        discovery_->disconnect(this);
        discovery_->kill();
        discovery_->deleteLater();
        discovery_ = nullptr;
    }
    sharedHost_ = address.trimmed();
    sharedNames_.clear();
    sharedLabels_.clear();
    sharedError_.clear();
    instance_.clear();
    const QHostAddress ip(sharedHost_);
    if (ip.isNull() || !ip.scopeId().isEmpty() ||
        (ip.protocol() == QAbstractSocket::IPv4Protocol && ip.toString() != sharedHost_)) {
        if (!sharedHost_.isEmpty()) sharedError_ = tr("请输入完整的 IP 地址");
        emit sharedChanged();
        return;
    }
    discovery_ = new QProcess(this);
    connect(discovery_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finishDiscovery(false);
    });
    connect(discovery_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        finishDiscovery(!code && status == QProcess::NormalExit);
    });
    TerminalSession::launch(*discovery_, {"--discover", sharedHost_});
    emit sharedChanged();
}

void SessionList::finishDiscovery(bool success) {
    const auto doc = QJsonDocument::fromJson(discovery_->readAllStandardOutput());
    discovery_->deleteLater();
    discovery_ = nullptr;
    sharedPort_ = doc["port"].toInt();
    instance_ = doc["instance"].toString();
    if (success && sharedPort_ > 0 && sharedPort_ <= 65535 &&
        !instance_.isEmpty() && !instance_.contains(QChar::Null)) {
        for (const QJsonValue entry : doc["ports"].toArray()) {
            const auto name = entry["name"].toString();
            if (name.isEmpty() || name.contains(QChar::Null) || sharedNames_.contains(name)) continue;
            sharedNames_ << name;
            sharedLabels_ << entry["label"].toString(name);
        }
    }
    if (sharedNames_.isEmpty()) sharedError_ = doc["error"].toString(tr("共享串口查询失败，请重新查找"));
    emit sharedChanged();
}

bool SessionList::openShared(const QString& address, int index, bool all, int encoding, int ending, bool echo) {
    if (discovery_ || address.trimmed() != sharedHost_ || index < 0 || index >= sharedNames_.size() ||
        encoding < 0 || encoding > 3 || ending < 0 || ending > 3) return false;
    for (int i = 0; i < sharedNames_.size(); ++i) {
        if (!all && i != index) continue;
        auto* item = append();
        item->connectSerial({sharedHost_, QString::number(sharedPort_), sharedNames_[i], instance_},
                            sharedNames_[i] + " @ " + sharedHost_, true, encoding, ending, echo);
    }
    return true;
}

void SessionList::refreshPorts() {
    if (scanning_) return;
    names_.clear();
    labels_.clear();
    scanError_.clear();
    scanning_ = true;
    emit portsChanged();
    TerminalSession::launch(scan_, {"--ports"});
}

bool SessionList::openSerial(int index, int baud, int bits, int parity, int stop, int flow,
                             int encoding, int ending, bool echo) {
    if (scanning_ || index < 0 || index >= names_.size()) return false;
    return openSerialByName(names_[index], baud, bits, parity, stop, flow, encoding, ending, echo) != nullptr;
}

TerminalSession* SessionList::openSerialByName(const QString& portName, int baud, int bits, int parity, int stop, int flow,
                                               int encoding, int ending, bool echo) {
    const QString clean = portName.trimmed().toUpper();
    if (!QRegularExpression(QStringLiteral("^COM[0-9]+$")).match(clean).hasMatch()) return nullptr;
    if (baud < 1 || bits < 5 || bits > 8 || parity < 0 || parity > 2 || stop < 0 || stop > 2 || flow < 0 || flow > 2)
        return nullptr;
    if ((bits == 5 && stop == 2) || (bits != 5 && stop == 1) ||
        encoding < 0 || encoding > 3 || ending < 0 || ending > 3) return nullptr;
    const int knownIdx = names_.indexOf(clean);
    const QString label = knownIdx >= 0 && knownIdx < labels_.size() ? labels_[knownIdx] : clean;
    auto* item = append();
    sharing.watch(item);
    item->connectSerial({clean, QString::number(baud), QString::number(bits),
                             QString::number(parity), QString::number(stop), QString::number(flow)},
                        label, false, encoding, ending, echo);
    return item;
}

TerminalSession* SessionList::openSharedByParams(const QString& host, int port, const QString& remoteCom,
                                                 const QString& instance, int encoding, int ending, bool echo) {
    const QString cleanHost = host.trimmed();
    const QString cleanCom = remoteCom.trimmed();
    if (cleanHost.isEmpty() || port < 1 || port > 65535 || cleanCom.isEmpty() ||
        encoding < 0 || encoding > 3 || ending < 0 || ending > 3) return nullptr;
    const QString cleanInst = instance.trimmed().isEmpty() ? QStringLiteral("default") : instance.trimmed();
    auto* item = append();
    item->connectSerial({cleanHost, QString::number(port), cleanCom, cleanInst},
                        QStringLiteral("%1 @ %2").arg(cleanCom, cleanHost), true, encoding, ending, echo);
    return item;
}

QVariant SessionList::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= items_.size()) return {};
    if (role==AliasRole) return alias(items_.at(index.row()));
    if (role==UnreadRole) return unread_.contains(items_.at(index.row()));
    if (role!=Qt::UserRole) return {};
    return QVariant::fromValue(items_.at(index.row()));
}

QVariantList SessionList::projectSources(const QVariantMap& profile) const {
    QVariantList sources;
    for (int row=0;row<items_.size();++row) {
        const auto* item=items_[row];
        const auto key=item->projectKey(profile);
        if (!key.isEmpty()) sources.append(QVariantMap{{"key",key},
            {"label",tr("SFTP · 会话 %1 · %2").arg(row+1).arg(item->address())}});
    }
    return sources;
}

QObject* SessionList::projectSource(const QVariantMap& profile,const QString& key) const {
    if (!key.isEmpty())
        for (auto* item:items_) if (item->projectKey(profile)==key) return item;
    return nullptr;
}

QVariantList SessionList::sshProjectSources() const {
    QVariantList sources;
    for (int row=0;row<items_.size();++row) {
        const auto* item=items_[row];
        const auto key=item->sshProjectKey();
        if (key.isEmpty()) continue;
        const auto name=alias(items_[row]);
        const auto display=name.isEmpty() ? item->address() : name + QStringLiteral(" (") + item->address() + QStringLiteral(")");
        const auto sftpPath=item->sftp().value(QStringLiteral("loaded")).toBool()
            ? item->sftp().value(QStringLiteral("path")).toString() : QString();
        sources.append(QVariantMap{
            {QStringLiteral("key"), key},
            {QStringLiteral("label"), tr("SSH · 会话 %1 · %2").arg(row+1).arg(display)},
            {QStringLiteral("address"), item->address()},
            {QStringLiteral("path"), sftpPath}
        });
    }
    return sources;
}

QObject* SessionList::sshProjectSource(const QString& key) const {
    if (!key.isEmpty())
        for (auto* item:items_) if (item->sshProjectKey()==key) return item;
    return nullptr;
}

bool SessionList::busy() const {
    for (auto* item : items_)
        if (item->connected() || item->connecting()) return true;
    return false;
}

bool SessionList::updateIdle(bool allowBackgroundSharing) const {
    const bool sharingBusy = sharing.exporting() || sharing.pending() ||
                             (sharing.active() && (!allowBackgroundSharing || sharing.count() > 0));
    if (scanning_ || discovery_ || historyProcess_.state()!=QProcess::NotRunning || sharingBusy) return false;
    for (auto* item:findChildren<TerminalSession*>(QString(),Qt::FindDirectChildrenOnly))
        if (!item->canReconnect() || item->running() || item->transferring() || item->logging() ||
            item->tracing() || item->exporting()) return false;
    return !empty_.exporting();
}

TerminalSession* SessionList::append() {
    auto* item = new TerminalSession(this);
    item->resize(current()->model().Columns(), current()->model().Rows());
    connect(item, &TerminalSession::stateChanged, this, &SessionList::availabilityChanged);
    connect(item,&TerminalSession::stateChanged,this,[this,item,previous=item->status()]() mutable {
        if (item->status()==previous) return;
        previous=item->status();
        if (current()==item || previous.isEmpty() || unread_.contains(item)) return;
        const int row=items_.indexOf(item);
        if (row<0) return;
        unread_.insert(item);
        emit dataChanged(index(row),index(row),{UnreadRole});
    });
    connect(item,&TerminalSession::passwordNeeded,this,[this,item](QString host,int port,QString user,bool save,QString reason) {
        if (items_.contains(item)) emit passwordNeeded(item,host,port,user,save,reason);
    });
    connect(item,&TerminalSession::stateChanged,this,[this,item,wasConnected=false]() mutable {
        const bool now = item->connected();
        if (now && !wasConnected && item->ssh()) refreshHistory();
        wasConnected = now;
    });
    connect(item,&TerminalSession::stateChanged,this,[this,item,key=QString()]() mutable {
        const auto next=item->aliasKey();
        if (key==next) return;
        key=next;
        const auto row=items_.indexOf(item);
        if (row>=0) emit dataChanged(index(row),index(row),{AliasRole});
    });
    connect(item, &TerminalSession::identityChanged, this, [this,item](const QString& oldKey, const QString& next) {
        emit challenge(item, oldKey, next);
    });
    const int row = items_.size();
    beginInsertRows({}, row, row);
    items_.append(item);
    endInsertRows();
    select(row);
    return item;
}

void SessionList::openTelnet(const QString& host, int port) {
    const auto name = host.trimmed();
    if (name.isEmpty() || name.startsWith('-') || port <= 0 || port > 65535) return;
    append()->connectTelnet(name, port);
}

void SessionList::openCmd() {
    append()->connectCmd();
}

void SessionList::acknowledge() {
    if (selected_>=0 && unread_.remove(current()))
        emit dataChanged(index(selected_),index(selected_),{UnreadRole});
}

void SessionList::select(int row) {
    if (row < 0 || row >= items_.size() || row == selected_) return;
    current()->stopSelection();
    selected_ = row;
    acknowledge();
    emit currentChanged();
}

QString SessionList::alias(TerminalSession* item) const {
    if (!item) return {};
    if (!item->customAlias().isEmpty()) return item->customAlias();
    const auto key=item->aliasKey();
    if (!settings_ || key.isEmpty()) return {};
    const bool unique=std::none_of(items_.cbegin(),items_.cend(),
        [&](const auto* other){return other!=item && other->aliasKey()==key;});
    return unique ? settings_->value("cards/"+key).toString() : QString();
}

QVariantMap SessionList::cardInfo(QObject* target) const {
    auto* item=qobject_cast<TerminalSession*>(target);
    if (!item || !items_.contains(item)) return {};
    const bool available=!item->boardOwned() && !item->connecting();
    return {{"stamp",item->cardStamp()},{"alias",alias(item)},{"address",item->address()},
            {"close",available},{"disconnect",!item->boardOwned() && (item->connected() || item->connecting())},
            {"reconnect",available && item->canReconnect()},{"rename",available},
            {"transfer",item->cardTransfer()}};
}

QString SessionList::cardAction(QObject* target,QString stamp,QString action,QString name,bool confirmed) {
    const auto info=cardInfo(target);
    if (stamp.isEmpty() || stamp!=info.value("stamp").toString() || !info.value(action).toBool())
        return tr("连接或传输状态已改变，请重新打开菜单");
    auto* item=qobject_cast<TerminalSession*>(target);
    const int row=items_.indexOf(item);
    if (action=="rename") {
        if (name.size()>64 || name.contains(QRegularExpression("[\\x00-\\x1f\\x7f]")))
            return tr("名称最多 64 个字符，不能包含控制字符");
        name=name.trimmed();
        const auto rawKey=item->aliasKey();
        const bool persist=settings_ && !rawKey.isEmpty() && std::none_of(items_.cbegin(),items_.cend(),
            [&](const auto* other){return other!=item && other->aliasKey()==rawKey;});
        if (persist) {
            item->setCustomAlias({});
            const auto key="cards/"+rawKey;
            if (name.isEmpty()) settings_->remove(key);
            else settings_->setValue(key,name);
            settings_->sync();
            if (settings_->status()!=QSettings::NoError) return tr("无法保存卡片名称");
        } else {
            item->setCustomAlias(name);
        }
        emit dataChanged(index(row),index(row),{AliasRole});
    } else if (action=="reconnect") item->reconnect();
    else if (action=="disconnect" || action=="close") {
        if (item->cardTransfer() && !confirmed) return tr("需要确认中断传输");
        item->disconnectSession();
        if (action=="close") removeCard(row);
    } else return tr("无效操作");
    return {};
}

QVariantMap SessionList::groupInfo() const {
    QStringList stamps;
    bool transfer=false;
    for (auto* item:items_) {
        stamps<<item->cardStamp();
        transfer |= item->cardTransfer();
    }
    return {{"stamp",stamps.join('|')},{"transfer",transfer}};
}

QString SessionList::groupAction(QString stamp,bool confirmed,bool disconnectOnly) {
    const auto info=groupInfo();
    if (stamp.isEmpty() || stamp!=info.value("stamp").toString())
        return tr("连接或传输已变化，请重试");
    if (info.value("transfer").toBool() && !confirmed) return tr("需要确认中断传输");
    for (auto* item:items_) if (item->boardOwned()) return tr("板卡测试正在使用串口");
    if (disconnectOnly) disconnectAll();
    else closeAll();
    return {};
}

void SessionList::closeCurrent() {
    if (selected_ < 0) return;
    if (current()->connected() || current()->connecting()) {
        current()->disconnectSession();
        return;
    }
    removeCard(selected_);
}

void SessionList::removeCard(int row) {
    beginRemoveRows({},row,row);
    auto* removed=items_.takeAt(row);
    if (selected_>row) --selected_;
    else selected_=std::min(selected_,items_.size()-1);
    unread_.remove(removed);
    endRemoveRows();
    emit availabilityChanged();
    acknowledge();
    emit currentChanged();
    removed->retire();
}

void SessionList::disconnectAll() {
    for (auto* item : items_) item->disconnectSession();
}

void SessionList::closeAll() {
    if (busy()) return disconnectAll();
    beginResetModel();
    for (auto* item : items_) item->retire();
    items_.clear();
    unread_.clear();
    selected_ = -1;
    endResetModel();
    emit currentChanged();
}
}

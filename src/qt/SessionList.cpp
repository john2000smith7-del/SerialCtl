#include "SessionList.h"
#include <algorithm>
#include <QDir>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

namespace serialctl::qt {
SessionList::SessionList() {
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
    if (name.isEmpty() || name.startsWith('-') || name.contains('@') || account.isEmpty() ||
        port <= 0 || port > 65535 || password.size() > 1024) return;
    const bool reuse = retry && items_.contains(retry) && retry->ssh() && !retry->connecting() && !retry->connected();
    if (reuse) select(items_.indexOf(retry));
    (reuse ? retry : append())->connectSsh(name, port, account, password, save);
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
        encoding < 0 || encoding > 2 || ending < 0 || ending > 3) return false;
    for (int i = 0; i < sharedNames_.size(); ++i) {
        if (!all && i != index) continue;
        auto* item = append();
        item->setTextOptions(encoding, ending, echo);
        item->connectSerial({sharedHost_, QString::number(sharedPort_), sharedNames_[i], instance_},
                            sharedNames_[i] + " @ " + sharedHost_, true);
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
    if (scanning_ || index < 0 || index >= names_.size() || baud < 1 || bits < 5 || bits > 8 ||
        parity < 0 || parity > 2 || stop < 0 || stop > 2 || flow < 0 || flow > 2) return false;
    if ((bits == 5 && stop == 2) || (bits != 5 && stop == 1) ||
        encoding < 0 || encoding > 2 || ending < 0 || ending > 3) return false;
    auto* item = append();
    item->setTextOptions(encoding, ending, echo);
    sharing.watch(item);
    item->connectSerial({names_[index], QString::number(baud), QString::number(bits),
                             QString::number(parity), QString::number(stop), QString::number(flow)}, labels_[index]);
    return true;
}

QVariant SessionList::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= items_.size()) return {};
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

bool SessionList::busy() const {
    for (auto* item : items_)
        if (item->connected() || item->connecting()) return true;
    return false;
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

void SessionList::closeCurrent() {
    if (selected_ < 0) return;
    if (current()->connected() || current()->connecting()) {
        current()->disconnectSession();
        return;
    }
    beginRemoveRows({}, selected_, selected_);
    auto* removed = items_.takeAt(selected_);
    selected_ = std::min(selected_, items_.size() - 1);
    unread_.remove(removed);
    endRemoveRows();
    acknowledge();
    emit currentChanged();
    removed->deleteLater();
}

void SessionList::disconnectAll() {
    for (auto* item : items_) item->disconnectSession();
}

void SessionList::closeAll() {
    if (busy()) return disconnectAll();
    beginResetModel();
    for (auto* item : items_) item->deleteLater();
    items_.clear();
    unread_.clear();
    selected_ = -1;
    endResetModel();
    emit currentChanged();
}
}

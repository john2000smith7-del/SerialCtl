#include "SessionList.h"
#include <algorithm>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

namespace serialctl::qt {
SessionList::SessionList() {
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

void SessionList::refreshPorts() {
    if (scanning_) return;
    names_.clear();
    labels_.clear();
    scanError_.clear();
    scanning_ = true;
    emit portsChanged();
    TerminalSession::launch(scan_, {"--ports"});
}

bool SessionList::openSerial(int index, int baud, int bits, int parity, int stop, int flow) {
    if (scanning_ || index < 0 || index >= names_.size() || baud < 1 || bits < 5 || bits > 8 ||
        parity < 0 || parity > 2 || stop < 0 || stop > 2 || flow < 0 || flow > 2) return false;
    append()->connectSerial({names_[index], QString::number(baud), QString::number(bits),
                             QString::number(parity), QString::number(stop), QString::number(flow)}, labels_[index]);
    return true;
}

QVariant SessionList::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || role != Qt::UserRole || index.row() >= items_.size()) return {};
    return QVariant::fromValue(items_.at(index.row()));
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

void SessionList::select(int row) {
    if (row < 0 || row >= items_.size() || row == selected_) return;
    current()->stopSelection();
    selected_ = row;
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
    endRemoveRows();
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
    selected_ = -1;
    endResetModel();
    emit currentChanged();
}
}

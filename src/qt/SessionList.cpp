#include "SessionList.h"
#include <algorithm>

namespace serialctl::qt {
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

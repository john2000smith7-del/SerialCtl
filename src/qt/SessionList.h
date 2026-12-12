#pragma once
#include "TerminalSession.h"
#include <QAbstractListModel>

namespace serialctl::qt {
class SessionList : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(TerminalSession* current READ current NOTIFY currentChanged)
    Q_PROPERTY(int selected READ selected NOTIFY currentChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY availabilityChanged)
public:
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : items_.size(); }
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole, "channel"}}; }
    QVariant data(const QModelIndex& index, int role) const override;
    TerminalSession* current() { return items_.value(selected_, &empty_); }
    int selected() const { return selected_; }
    bool busy() const;
    Q_INVOKABLE void openTelnet(const QString& host, int port);
    Q_INVOKABLE void openCmd();
    Q_INVOKABLE void select(int row);
    Q_INVOKABLE void closeCurrent();
    Q_INVOKABLE void disconnectAll();
    Q_INVOKABLE void closeAll();
signals:
    void currentChanged();
    void availabilityChanged();
private:
    TerminalSession* append();
    QList<TerminalSession*> items_;
    TerminalSession empty_;
    int selected_ = -1;
};
}

#pragma once
#include "SerialSharing.h"
#include "TerminalSession.h"
#include <QAbstractListModel>
#include <QSet>
#include <QSettings>

namespace serialctl::qt {
class SessionList : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(TerminalSession* current READ current NOTIFY currentChanged)
    Q_PROPERTY(int selected READ selected NOTIFY currentChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QString historyError READ historyError NOTIFY historyChanged)
    Q_PROPERTY(QStringList ports READ ports NOTIFY portsChanged)
    Q_PROPERTY(QStringList portNames READ portNames NOTIFY portsChanged)
    Q_PROPERTY(bool scanning READ scanning NOTIFY portsChanged)
    Q_PROPERTY(QString scanError READ scanError NOTIFY portsChanged)
    Q_PROPERTY(QStringList sharedPorts READ sharedPorts NOTIFY sharedChanged)
    Q_PROPERTY(bool discovering READ discovering NOTIFY sharedChanged)
    Q_PROPERTY(QString sharedError READ sharedError NOTIFY sharedChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY availabilityChanged)
    Q_PROPERTY(QVariantList monitorTargets READ monitorTargets NOTIFY availabilityChanged)
public:
    explicit SessionList(QSettings* settings=nullptr);
    SerialSharing sharing;
    QVariantList history() const { return history_; }
    QString historyError() const { return historyError_; }
    Q_INVOKABLE QVariantList projectSources(const QVariantMap& profile) const;
    Q_INVOKABLE QObject* projectSource(const QVariantMap& profile,const QString& key) const;
    Q_INVOKABLE QVariantList sshProjectSources() const;
    Q_INVOKABLE QObject* sshProjectSource(const QString& key) const;
    Q_INVOKABLE void refreshHistory();
    Q_INVOKABLE void forget(int index);
    Q_INVOKABLE void openSsh(const QString& host, int port, const QString& user, const QString& password,
                             bool save, TerminalSession* retry);
    QStringList sharedPorts() const { return sharedLabels_; }
    QString sharedError() const { return sharedError_; }
    bool discovering() const { return discovery_ != nullptr; }
    Q_INVOKABLE void discoverShared(const QString& address);
    Q_INVOKABLE bool openShared(const QString& address, int index, bool all, int encoding, int ending, bool echo);
    TerminalSession* openSharedByParams(const QString& host, int port, const QString& remoteCom,
                                        const QString& instance, int encoding = 3, int ending = 0, bool echo = false);
    QStringList ports() const { return labels_; }
    QStringList portNames() const { return names_; }
    bool scanning() const { return scanning_; }
    QString scanError() const { return scanError_; }
    Q_INVOKABLE void refreshPorts();
    Q_INVOKABLE bool openSerial(int index, int baud, int bits, int parity, int stop, int flow,
                                int encoding = 0, int ending = 0, bool echo = false);
    TerminalSession* openSerialByName(const QString& portName, int baud, int bits, int parity, int stop, int flow,
                                      int encoding = 3, int ending = 0, bool echo = false);
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : items_.size(); }
    enum { UnreadRole=Qt::UserRole+1, AliasRole };
    QHash<int, QByteArray> roleNames() const override {
        return {{Qt::UserRole,"channel"},{UnreadRole,"unreadStatus"},{AliasRole,"cardAlias"}};
    }
    QVariant data(const QModelIndex& index, int role) const override;
    TerminalSession* current() { return items_.value(selected_, &empty_); }
    int selected() const { return selected_; }
    bool busy() const;
    bool updateIdle(bool allowBackgroundSharing = false) const;
    QVariantList monitorTargets() const {
        QVariantList result{QVariantMap{{"label",tr("选择实时终端…")},{"target",QVariant::fromValue(static_cast<QObject*>(nullptr))}}};
        for (auto* item:items_) if (item->connected())
            result.append(QVariantMap{{"label",alias(item).isEmpty() ? item->address() : alias(item)},
                                     {"target",QVariant::fromValue(static_cast<QObject*>(item))}});
        return result;
    }
    Q_INVOKABLE void openTelnet(const QString& host, int port);
    Q_INVOKABLE void openCmd();
    Q_INVOKABLE void select(int row);
    Q_INVOKABLE QVariantMap cardInfo(QObject* target) const;
    Q_INVOKABLE QString cardAction(QObject* target,QString stamp,QString action,QString name,bool confirmed);
    Q_INVOKABLE QVariantMap groupInfo() const;
    Q_INVOKABLE QString groupAction(QString stamp,bool confirmed,bool disconnectOnly = false);
    Q_INVOKABLE void closeCurrent();
    Q_INVOKABLE void disconnectAll();
    Q_INVOKABLE void closeAll();
signals:
    void sharedChanged();
    void portsChanged();
    void historyChanged();
    void challenge(TerminalSession* session, const QString& previous, const QString& next);
    void currentChanged();
    void availabilityChanged();
    void passwordNeeded(QObject* target, QString serverHost, int serverPort, QString serverUser, bool savePassword, QString reason);
private:
    QSettings* settings_;
    QString alias(TerminalSession* item) const;
    void removeCard(int row);
    QProcess historyProcess_;
    QVariantList history_;
    QString historyError_;
    void finishDiscovery(bool success);
    QProcess* discovery_ = nullptr;
    QString sharedHost_, instance_, sharedError_;
    QStringList sharedNames_, sharedLabels_;
    int sharedPort_ = 0;
    QProcess scan_;
    bool scanning_ = false;
    QString scanError_;
    QStringList names_, labels_;
    TerminalSession* append();
    QSet<TerminalSession*> unread_;
    void acknowledge();
    QList<TerminalSession*> items_;
    TerminalSession empty_;
    int selected_ = -1;
};
}

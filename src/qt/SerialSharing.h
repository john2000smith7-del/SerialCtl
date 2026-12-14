#pragma once
#include <QSet>
#include "TerminalSession.h"
#include <QJsonObject>

namespace serialctl::qt {
class SerialSharing : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
public:
    SerialSharing();
    ~SerialSharing() override;
    void powerReply(const QJsonObject& reply);
    void watch(TerminalSession* session);
    bool active() const { return port_ != 0; }
    bool pending() const { return pending_; }
    QString status() const { return status_; }
    int count() const { return resources_.size(); }
    int port() const { return port_; }
    Q_INVOKABLE void start(bool readOnly);
    Q_INVOKABLE void stop();
signals:
    void changed();
    void powerMessage(QJsonObject request);
    void stopped();
private:
    void sync(TerminalSession* session);
    void read();
    void publish(const QJsonObject& msg);
    void detach();
    QProcess process_;
    QSet<TerminalSession*> watched_;
    QHash<QString, TerminalSession*> resources_;
    QString status_;
    int port_ = 0;
    unsigned next_ = 0, generation_ = 0;
    bool pending_ = false;
};
}

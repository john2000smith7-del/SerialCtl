#pragma once
#include <QSet>
#include "TerminalSession.h"
#include <QJsonObject>

namespace serialctl::qt {
class SerialSharing : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool exporting READ exporting NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
public:
    SerialSharing();
    ~SerialSharing() override;
    void powerReply(const QJsonObject& reply);
    void watch(TerminalSession* session);
    bool active() const { return port_ != 0; }
    bool exporting() const { return !exportPath_.isEmpty(); }
    bool pending() const { return pending_; }
    QString status() const { return status_; }
    int count() const { return resources_.size(); }
    int port() const { return port_; }
    Q_INVOKABLE void start(bool readOnly);
    Q_INVOKABLE void stop();
    void stopAndWait(int timeoutMs = 2000);
    Q_INVOKABLE void saveDiagnostics(const QString& path);
signals:
    void changed();
    void powerMessage(QJsonObject request);
    void stopped();
    void diagnosticsSaved(QString message);
private:
    void sync(TerminalSession* session);
    void read();
    void publish(const QJsonObject& msg);
    void detach();
    void finishExport(const QString& message);
    QString exportPath_;
    QTimer exportTimer_;
    unsigned exportId_=0;
    QProcess process_;
    QSet<TerminalSession*> watched_;
    QHash<QString, TerminalSession*> resources_;
    QString status_;
    int port_ = 0;
    unsigned next_ = 0, generation_ = 0;
    bool pending_ = false;
};
}

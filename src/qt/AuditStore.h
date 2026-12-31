#pragma once
#include <QProcess>
#include <QHash>
#include <QLockFile>
#include <QSharedPointer>
#include <QTimer>

namespace serialctl::qt {
class AuditStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool autoDelete READ autoDelete WRITE setAutoDelete NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
public:
    explicit AuditStore(const QString& data);
    ~AuditStore() override;
    static void attach(QProcess& process, QProcessEnvironment& env, bool jsonWire = false);
    static void ready(QProcess& process);
    static void ack(QProcess& process, bool success);
    bool autoDelete() const { return auto_; }
    void setAutoDelete(bool enabled);
    bool busy() const { return timeout_.isActive(); }
    QString status() const { return status_; }
    Q_INVOKABLE bool save(const QString& path);
    Q_INVOKABLE void clear();
signals:
    void changed();
private:
    struct Writer {
        QSharedPointer<QLockFile> lock;
        bool jsonWire, ready, pending = false;
    };
    static AuditStore* current_;
    QString root_, settings_, status_;
    QHash<QProcess*,Writer> writers_;
    QTimer timeout_;
    bool auto_ = false, failed_ = false;
    void release(QProcess* process);
    bool prune(int keep);
    void complete();
    bool report(const QString& message, bool success = false);
};
}

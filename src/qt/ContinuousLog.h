#pragma once
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

namespace serialctl::qt {
class ContinuousLog : public QObject {
    Q_OBJECT
public:
    ContinuousLog();
    ~ContinuousLog() override;
    bool start(const QString& destination, const QByteArray& initial);
    void append(const QByteArray& text);
    void stop();
    static QString reserveExport(const QString& path);
    static void releaseExport(const QString& key);
    static bool reserved(const QString& path);
    bool active() const { return !key_.isEmpty(); }
    QString label() const;
signals:
    void opened(const QString& directory);
    void changed();
    void message(const QString& text);
private:
    void complete(bool success);
    QProcess writer_;
    QTimer heartbeat_;
    std::unique_ptr<QTemporaryDir> work_;
    QString key_, error_, directory_;
    bool ready_ = false;
    bool stopping_ = false;
};
}

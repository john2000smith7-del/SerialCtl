#pragma once

#include "TerminalModel.h"

#include <QObject>
#include <QString>
#include <QProcess>
#include <QTextCodec>
#include <memory>

namespace serialctl::qt {

class TerminalSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)

public:
    explicit TerminalSession(QObject* parent = nullptr);
    ~TerminalSession() override;

    bool available() const;
    bool connected() const { return connected_; }
    bool connecting() const { return connecting_; }
    QString address() const { return address_; }
    QString status() const { return status_; }
    const TerminalModel& model() const { return model_; }
    void resize(int columns, int rows);
    void send(const QByteArray& data);

    Q_INVOKABLE void connectTelnet(const QString& host, int port);
    Q_INVOKABLE void disconnectTelnet();

signals:
    void stateChanged();
    void modelChanged();

private:
    void readOutput();
    void readStatus();
    void sendGrid();
    void finish(const QString& reason);
    QProcess host_;
    std::unique_ptr<QTextDecoder> decoder_;
    TerminalModel model_;
    bool connected_ = false;
    bool hadSession_ = false;
    bool connecting_ = false;
    QString address_;
    QString status_;
};

} // namespace serialctl::qt

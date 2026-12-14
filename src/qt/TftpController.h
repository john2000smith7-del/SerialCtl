#pragma once
#include "TerminalSession.h"
#include <QFileDialog>
#include <QHostAddress>

namespace serialctl::qt {
class TftpController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool listening READ listening NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    QProcess worker_;
    QTimer poll_;
    bool reserved_=false;
    bool busy_ = false, listening_ = false, stopping_ = false;
    QString status_, endpoint_;

    void finish(const QString& message) {
        poll_.stop();
        busy_ = listening_ = stopping_ = false;
        status_ = message;
        emit changed();
    }
public:
    TftpController() {
        connect(&poll_, &QTimer::timeout, this, [this] {
            if (worker_.bytesToWrite() == 0) worker_.write("?", 1);
        });
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                if (worker_.readLine().trimmed() == "READY" && !stopping_) {
                    listening_ = true;
                    poll_.start(1000);
                    status_ = tr("只读服务运行中 · ") + endpoint_;
                    emit changed();
                }
            }
        });
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) finish(tr("无法启动 TFTP 组件"));
        });
        connect(&worker_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
            const auto error = QString::fromUtf8(worker_.readAllStandardError()).trimmed();
            finish(stopping_ ? tr("服务已停止") : error.isEmpty() ? tr("TFTP 组件异常退出") : error);
        });
    }
    ~TftpController() override {
        worker_.disconnect(this);
        worker_.closeWriteChannel();
        if (worker_.state() != QProcess::NotRunning && !worker_.waitForFinished(3500)) {
            worker_.kill();
            worker_.waitForFinished(1000);
        }
    }
    void reserveBoard(bool value) { reserved_=value; }
    bool busy() const { return busy_; }
    bool listening() const { return listening_; }
    QString status() const { return status_; }
    Q_INVOKABLE QString browse() {
        return QFileDialog::getExistingDirectory(nullptr, tr("选择 TFTP 下载目录"));
    }
    Q_INVOKABLE void start(QString path, QString ip, int port) {
        if (busy_) return;
        if (reserved_) return finish(tr("板卡测试正在使用 TFTP，请等待测试结束"));
        const QFileInfo root(path);
        if (path.trimmed().isEmpty() || !root.isAbsolute() || !root.isDir() || !root.isReadable())
            return finish(tr("请选择可读取的本地目录"));
        const QHostAddress address(ip.trimmed());
        if (address.protocol() != QAbstractSocket::IPv4Protocol || !address.toIPv4Address() ||
            address.isMulticast() || address == QHostAddress::Broadcast || port < 1 || port > 65535)
            return finish(tr("请填写本机 IPv4 地址和 1 到 65535 的端口"));
        path = root.canonicalFilePath();
        if (path.isEmpty() || QDir(path).isRoot()) return finish(tr("请选择专用下载目录"));
#ifndef Q_OS_WIN
        path = "Z:" + path.replace('/', '\\');
#endif
        busy_ = true;
        endpoint_ = address.toString() + ":" + QString::number(port);
        status_ = tr("正在启动…");
        TerminalSession::launch(worker_, {"--tftp", QDir::toNativeSeparators(path),
                                          address.toString(), QString::number(port)});
        emit changed();
    }
    Q_INVOKABLE void stop() {
        if (!busy_ || stopping_) return;
        poll_.stop();
        stopping_ = true;
        listening_ = false;
        status_ = tr("正在停止…");
        worker_.closeWriteChannel();
        emit changed();
    }
signals:
    void changed();
};
}

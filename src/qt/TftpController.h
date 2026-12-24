#pragma once
#include "LocalInterfaces.h"
#include "TerminalSession.h"
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QHostAddress>
#include <QJsonDocument>

namespace serialctl::qt {
class TftpController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool listening READ listening NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY changed)
    Q_PROPERTY(QVariantMap directory READ directory NOTIFY directoryChanged)
    QProcess worker_, listing_;
    QString requested_, reading_;
    QVariantMap progress_, directory_;
    QFileSystemWatcher watcher_;
    QTimer refreshTimer_;

    static QString native(QString path) {
#ifndef Q_OS_WIN
        path="Z:"+path.replace('/', '\\');
#endif
        return QDir::toNativeSeparators(path);
    }
    void loadDirectory() {
        if (requested_.isEmpty() || listing_.state()!=QProcess::NotRunning) return;
        reading_=requested_;
        TerminalSession::launch(listing_, {"--tftp-list",native(reading_)});
    }
    QTimer poll_;
    bool reserved_=false;
    bool busy_ = false, listening_ = false, stopping_ = false;
    QString status_, error_, endpoint_;

    void finish(const QString& message, bool isError = true) {
        poll_.stop();
        progress_.clear();
        busy_ = listening_ = stopping_ = false;
        status_ = message;
        error_ = isError ? message : QString();
        emit changed();
    }
public:
    QVariantMap progress() const { return progress_; }
    QVariantMap directory() const { return directory_; }
    Q_INVOKABLE QStringList interfaces() const {
        return prioritizedIpv4Interfaces();
    }
    Q_INVOKABLE QString defaultIp() const {
        return defaultOutboundIpv4();
    }
    Q_INVOKABLE void inspect(const QString& path) {
        requested_.clear();
        directory_.clear();
        if (!error_.isEmpty()) {
            error_.clear();
            emit changed();
        }
        const QFileInfo root(path);
        const auto watched = watcher_.directories();
        if (!watched.isEmpty()) watcher_.removePaths(watched);
        if (!path.isEmpty()) {
            if (root.isAbsolute() && !QDir(path).isRoot()) {
                requested_=QDir::cleanPath(path);
                if (root.isDir()) watcher_.addPath(requested_);
                directory_["loading"]=true;
                loadDirectory();
            } else directory_["error"]=tr("请选择专用下载目录");
        }
        emit directoryChanged();
    }
    TftpController() {
        refreshTimer_.setSingleShot(true);
        connect(&refreshTimer_, &QTimer::timeout, this, [this] {
            if (!requested_.isEmpty()) loadDirectory();
        });
        connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, [this] {
            if (!requested_.isEmpty()) refreshTimer_.start(200);
        });
        connect(&listing_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            if (error!=QProcess::FailedToStart) return;
            directory_={{"error",tr("无法启动目录读取组件")}};
            emit directoryChanged();
        });
        connect(&listing_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this]{
            auto result=QJsonDocument::fromJson(listing_.readAllStandardOutput()).object().toVariantMap();
            if (requested_!=reading_) return loadDirectory();
            if (result.isEmpty()) result["error"]=tr("无法读取目录");
            directory_=result;
            emit directoryChanged();
        });
        connect(&poll_, &QTimer::timeout, this, [this] {
            if (worker_.bytesToWrite() == 0) worker_.write("?", 1);
        });
        connect(&worker_, &QProcess::readyReadStandardOutput, this, [this] {
            while (worker_.canReadLine()) {
                const auto line=worker_.readLine().trimmed();
                if (stopping_) continue;
                if (line=="READY") {
                    listening_ = true;
                    poll_.start(500);
                    error_.clear();
                    status_ = tr("服务运行中 · ") + endpoint_;
                    emit changed();
                } else if (listening_) {
                    const auto next=QJsonDocument::fromJson(line).object().toVariantMap();
                    if (next!=progress_) {
                        const bool hadActive = progress_.value(QStringLiteral("active")).toInt() > 0;
                        const bool nowIdle = next.value(QStringLiteral("active")).toInt() == 0;
                        const bool completedChanged = next.value(QStringLiteral("completed")) != progress_.value(QStringLiteral("completed"));
                        progress_=next;
                        emit changed();
                        if (!requested_.isEmpty() && ((hadActive && nowIdle) || completedChanged))
                            refreshTimer_.start(200);
                    }
                }
            }
        });
        connect(&worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) finish(tr("无法启动 TFTP 组件"));
        });
        connect(&worker_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
            const auto error = QString::fromUtf8(worker_.readAllStandardError()).trimmed();
            if (stopping_) finish(tr("服务已停止"), false);
            else finish(error.isEmpty() ? tr("TFTP 组件异常退出") : error, true);
        });
    }
    ~TftpController() override {
        listing_.disconnect(this);
        if (listing_.state()!=QProcess::NotRunning) {
            listing_.kill();
            listing_.waitForFinished(1000);
        }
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
    bool updateIdle() const { return worker_.state()==QProcess::NotRunning && listing_.state()==QProcess::NotRunning; }
    QString status() const { return status_; }
    QString error() const { return error_; }
    Q_INVOKABLE QString browse() {
        return QFileDialog::getExistingDirectory(nullptr, tr("选择 TFTP 目录"));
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
        if (path.isEmpty() || QDir(path).isRoot()) return finish(tr("请选择专用工作目录"));
        inspect(path);
        busy_ = true;
        error_.clear();
        endpoint_ = address.toString() + ":" + QString::number(port);
        status_ = tr("正在启动…");
        TerminalSession::launch(worker_, {"--tftp", native(path),
                                          address.toString(), QString::number(port)});
        emit changed();
    }
    Q_INVOKABLE void stop() {
        if (!busy_ || stopping_) return;
        poll_.stop();
        stopping_ = true;
        listening_ = false;
        error_.clear();
        status_ = tr("正在停止…");
        worker_.closeWriteChannel();
        emit changed();
    }
signals:
    void changed();
    void directoryChanged();
};
}

#include "SerialSharing.h"
#include "AppData.h"
#include "ContinuousLog.h"
#include <QDir>
#include <QSaveFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QtEndian>

namespace serialctl::qt {
SerialSharing::SerialSharing() {
    exportTimer_.setSingleShot(true);
    connect(&exportTimer_, &QTimer::timeout, this, [this] {
        finishExport(tr("网络诊断读取超时，请重试"));
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this, &SerialSharing::read);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            pending_ = false;
            status_ = tr("无法启动串口共享组件");
            emit changed();
        }
    });
    connect(&process_, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this, [this] {
        read();
        if (active() || status_.isEmpty()) status_ = tr("串口共享服务已退出");
        detach();
        pending_ = false;
        emit changed();
    });
}

SerialSharing::~SerialSharing() {
    process_.disconnect(this);
    process_.closeWriteChannel();
    if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(2000)) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void SerialSharing::start(bool readOnly) {
    if (pending_ || process_.state() != QProcess::NotRunning) return;
    pending_ = true;
    status_.clear();
    auto path = appDataDirectory() + "/settings.ini";
#ifndef Q_OS_WIN
    path = "Z:" + path.replace('/', '\\');
#endif
    TerminalSession::launch(process_, {"--serial-share", QDir::toNativeSeparators(path), readOnly ? "ro" : "rw"});
    emit changed();
}

void SerialSharing::saveDiagnostics(const QString& path) {
    if (path.isEmpty() || exporting()) return;
    if (!active()) {
        emit diagnosticsSaved(tr("共享服务已关闭，无法读取网络诊断"));
        return;
    }
    exportPath_=path;
    exportTimer_.start(5000);
    publish({{"diagnosticsRequest",QString::number(++exportId_)}});
    emit changed();
}

void SerialSharing::finishExport(const QString& message) {
    if (!exporting()) return;
    exportTimer_.stop();
    exportPath_.clear();
    emit changed();
    emit diagnosticsSaved(message);
}

void SerialSharing::detach() {
    finishExport(tr("共享服务已关闭，诊断导出已取消"));
    if (port_ != 0) {
        port_ = 0;
        ++generation_;
        emit stopped();
    }
    const auto ids = resources_.keys();
    for (const auto& id : ids)
        resources_.take(id)->shareRequest({{"op","detach"},{"id",id}});
}

void SerialSharing::stop() {
    if (!active()) return;
    pending_ = true;
    detach();
    status_ = tr("串口共享已关闭");
    process_.closeWriteChannel();
    emit changed();
}

void SerialSharing::stopAndWait(int timeoutMs) {
    if (active()) stop();
    else if (process_.state() != QProcess::NotRunning) process_.closeWriteChannel();
    if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(timeoutMs)) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

void SerialSharing::publish(const QJsonObject& msg) {
    if (!active()) return;
    const auto bytes = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    const auto size = qToLittleEndian(quint32(bytes.size()));
    const qint64 queued = process_.bytesToWrite();
    // High-throughput serial floods must not kill the sharing daemon: drop live
    // text stream chunks under pipe backpressure while keeping control & Xfer frames intact.
    if (msg.value(QStringLiteral("event")).toString() == QStringLiteral("output") && queued + bytes.size() > 1024 * 1024)
        return;
    if (queued + bytes.size() > 4 * 1024 * 1024 ||
        process_.write(reinterpret_cast<const char*>(&size), sizeof size) != sizeof size ||
        process_.write(bytes) != bytes.size()) {
        stop();
        status_ = tr("共享管道已满或中断，已停止共享");
        emit changed();
    }
}

void SerialSharing::watch(TerminalSession* session) {
    watched_.insert(session);
    connect(session, &QObject::destroyed, this, [this,session] {
        watched_.remove(session);
        const auto id = resources_.key(session);
        if (!id.isEmpty()) {
            resources_.remove(id);
            publish({{"id",id}});
            emit changed();
        }
    });
    connect(session, &TerminalSession::stateChanged, this, [this,session] { sync(session); });
    connect(session, &TerminalSession::shareMessage, this, [this,session](const QJsonObject& msg) {
        if (resources_.value(msg["id"].toString()) == session) publish(msg);
    });
}

void SerialSharing::sync(TerminalSession* session) {
    if (!active()) return;
    auto id = resources_.key(session);
    if (!session->connected() || !session->localSerial()) {
        if (id.isEmpty()) return;
        resources_.remove(id);
        publish({{"id",id}});
    } else {
        if (!id.isEmpty()) return;
        id = QStringLiteral("session-%1").arg(++next_);
        const auto resource = session->serialResource(id);
        if (!session->shareRequest({{"op","attach"},{"id",id},{"resource",resource}})) return;
        resources_.insert(id,session);
        publish({{"id",id},{"resource",resource}});
    }
    emit changed();
}

void SerialSharing::powerReply(const QJsonObject& reply) {
    if (active() && reply["generation"].toInt() == int(generation_))
        publish({{"id","power-1"},{"reply",reply["reply"]},{"result",reply["result"]}});
}

void SerialSharing::read() {
    while (process_.canReadLine()) {
        auto msg = QJsonDocument::fromJson(process_.readLine()).object();
        if (msg.contains("diagnosticsReply")) {
            if (!exporting() || msg["diagnosticsReply"].toString()!=QString::number(exportId_)) continue;
            const auto data=msg["snapshot"].toObject();
            if (data["port"].toInt()!=port_ || data["protocol"]!="serialctl.v1" || !data["records"].isArray()) {
                finishExport(tr("网络诊断数据无效"));
                continue;
            }
            if (ContinuousLog::reserved(exportPath_)) {
                finishExport(tr("所选文件正在记录日志，请选择其他文件"));
                continue;
            }
            const auto bytes=QJsonDocument(data).toJson();
            QSaveFile file(exportPath_);
            if (file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit())
                finishExport(tr("网络连接诊断已保存"));
            else finishExport(tr("网络诊断写入失败，%1").arg(file.errorString()));
        } else if (msg.contains("error")) {
            status_ = msg["error"].toString();
        } else if (msg["port"].toInt() > 0) {
            port_ = msg["port"].toInt();
            pending_ = false;
            status_ = tr("%1:%2 · %3\n%4 · %5").arg(msg["bind"].toString()).arg(port_)
                .arg(msg["readOnly"].toBool() ? tr("只读") : tr("读写"))
                .arg(msg["auth"].toBool() ? tr("已启用口令") : tr("未设置口令"))
                .arg(msg["restricted"].toBool() ? tr("已限制来源") : tr("未限制来源"));
            for (auto* session : watched_) sync(session);
            emit changed();
        } else if (active() && msg["op"] == "transfer.release_owner") {
            for (auto it = resources_.cbegin(); it != resources_.cend(); ++it) {
                msg["id"] = it.key();
                it.value()->shareRequest(msg);
            }
        } else if (active() && msg.contains("seq") && msg["id"] == "power-1" &&
                   msg["op"].toString().startsWith("power.remote.")) {
            msg["generation"] = int(generation_);
            emit powerMessage(msg);
        } else if (active() && msg.contains("seq")) {
            auto* session = resources_.value(msg["id"].toString());
            if (!session || !session->shareRequest(msg))
                publish({{"id",msg["id"]},{"reply",msg["seq"]},{"result",QJsonObject{{"error","Port unavailable"}}}});
        }
    }
}
}

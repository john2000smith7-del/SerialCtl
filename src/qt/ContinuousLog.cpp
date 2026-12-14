#include "ContinuousLog.h"
#include "TerminalSession.h"
#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QtEndian>

namespace serialctl::qt {
namespace {
// Accessed only from the Qt application thread, including start and final flush.
QSet<QString> destinations;
constexpr int QueueLimit = 16 * 1024 * 1024;
QString keyFor(const QString& path) {
    QFileInfo info(path);
    auto key = info.canonicalFilePath();
    if (key.isEmpty()) key = QDir(info.absoluteDir().canonicalPath()).absoluteFilePath(info.fileName());
    return QDir::cleanPath(key).toCaseFolded();
}
QString native(const QString& path) {
#ifdef Q_OS_WIN
    return QDir::toNativeSeparators(path);
#else
    return "Z:" + QString(path).replace('/', '\\');
#endif
}
}

ContinuousLog::ContinuousLog() {
    connect(&writer_, &QProcess::readyReadStandardOutput, this, [this] {
        if (!writer_.canReadLine() || writer_.readLine().trimmed() != "READY") return;
        ready_ = true;
        emit opened(directory_);
        if (!stopping_) {
            emit changed();
            emit message(tr("正在持续保存会话日志"));
        }
    });
    connect(&writer_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError value) {
        if (value == QProcess::FailedToStart) complete(false);
        else if (value == QProcess::WriteError) {
            error_ = tr("日志写入管道中断");
            stop();
        }
    });
    connect(&writer_, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        complete(stopping_ && status == QProcess::NormalExit && code == 0);
    });
    // Empty frames let the helper report disk failures even while the terminal is idle.
    connect(&heartbeat_, &QTimer::timeout, this, [this] { append({}); });
}

ContinuousLog::~ContinuousLog() {
    disconnect(this, nullptr, nullptr, nullptr);
    stop();
    if (writer_.state() != QProcess::NotRunning && !writer_.waitForFinished(10000)) {
        writer_.kill();
        writer_.waitForFinished(1000);
        qWarning("Continuous log flush timed out");
    }
    destinations.remove(key_);
}

QString ContinuousLog::label() const {
    if (!active()) return error_.isEmpty() ? QString() : tr("保存失败");
    if (stopping_) return tr("收尾中");
    return ready_ ? tr("记录中") : tr("启动中");
}

QString ContinuousLog::reserveExport(const QString& path) {
    const QFileInfo info(path);
    if (path.isEmpty() || info.isDir() || info.isSymLink() || !info.absoluteDir().exists()) return {};
    const auto key=keyFor(path);
    if (destinations.contains(key)) return {};
    destinations.insert(key);
    return key;
}

void ContinuousLog::releaseExport(const QString& key) {
    destinations.remove(key);
}

bool ContinuousLog::reserved(const QString& path) {
    return destinations.contains(keyFor(path));
}

bool ContinuousLog::start(const QString& destination, const QByteArray& initial) {
    if (active() || destination.isEmpty()) return false;
    // Reject oversized initial snapshots before the helper opens the destination.
    if (initial.size() > QueueLimit) {
        emit message(tr("现有记录超过 16 MiB，请先手动导出并清理记录"));
        return false;
    }
    const QFileInfo info(destination);
    if (reserved(destination) || info.isDir() || info.isSymLink() || !info.absoluteDir().exists()) {
        emit message(tr("日志目标不可用或已被其他会话占用"));
        return false;
    }
    work_ = std::make_unique<QTemporaryDir>();
    if (!work_->isValid()) {
        emit message(tr("无法创建临时日志目录"));
        return false;
    }
    directory_ = info.absolutePath();
    key_ = keyFor(destination);
    destinations.insert(key_);
    ready_ = stopping_ = false;
    error_.clear();
    TerminalSession::launch(writer_, {"--continuous-log", native(work_->path()), native(info.absoluteFilePath())});
    if (!active()) return false;
    heartbeat_.start(1000);
    if (!initial.isEmpty()) append(initial);
    emit changed();
    return true;
}

void ContinuousLog::append(const QByteArray& text) {
    if (!active() || stopping_) return;
    if (writer_.bytesToWrite() + text.size() > QueueLimit) {
        error_ = tr("日志队列已满，部分输出未保存");
        return stop();
    }
    int offset = 0;
    do {
        const int size = qMin(256 * 1024, text.size() - offset);
        const auto length = qToLittleEndian(quint32(size));
        if (writer_.write(reinterpret_cast<const char*>(&length), sizeof length) != sizeof length ||
            (size && writer_.write(text.constData() + offset, size) != size)) {
            error_ = tr("日志数据未完整提交");
            return stop();
        }
        offset += size;
    } while (offset < text.size());
}

void ContinuousLog::stop() {
    if (!active() || stopping_) return;
    heartbeat_.stop();
    stopping_ = true;
    writer_.closeWriteChannel();
    emit changed();
}

void ContinuousLog::complete(bool success) {
    if (!active()) return;
    heartbeat_.stop();
    destinations.remove(key_);
    key_.clear();
    work_.reset();
    if (!success && error_.isEmpty()) {
        error_ = QString::fromUtf8(writer_.readAllStandardError()).trimmed();
        if (error_.isEmpty()) error_ = tr("日志组件异常退出");
    }
    emit changed();
    emit message(error_.isEmpty() ? tr("持续日志已保存并停止") : tr("持续保存失败，%1").arg(error_));
}
}

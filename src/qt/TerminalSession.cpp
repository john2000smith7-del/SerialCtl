#include "TerminalSession.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QTime>

namespace serialctl::qt {

static QString helperPath() {
    return QCoreApplication::applicationDirPath() + "/serialctl-telnet.exe";
}

TerminalSession::TerminalSession(QObject* parent) : QObject(parent) {
    connect(&host_, &QProcess::readyReadStandardOutput, this, &TerminalSession::readOutput);
    connect(&host_, &QProcess::readyReadStandardError, this, &TerminalSession::readStatus);
    connect(&host_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (connected_ || connecting_) finish(host_.errorString());
    });
    connect(&host_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
        readOutput();
        readStatus();
        if (connected_ || connecting_) finish(tr("已断开"));
        emit stateChanged();
    });
}

TerminalSession::~TerminalSession() {
    host_.disconnect(this);
    host_.closeWriteChannel();
    if (host_.state() != QProcess::NotRunning && !host_.waitForFinished(1500)) {
        host_.kill();
        host_.waitForFinished(1000);
    }
}

bool TerminalSession::available() const {
    if (!QFileInfo::exists(helperPath())) return false;
#ifdef _WIN32
    return true;
#else
    return !qEnvironmentVariableIsEmpty("SERIALCTL_WINE");
#endif
}

void TerminalSession::connectTelnet(const QString& host, int port) {
    if (!available() || connected_ || connecting_) return;
    if (host_.state() != QProcess::NotRunning) {
        status_ = tr("正在断开，请稍后重试");
        emit stateChanged();
        return;
    }
    const QString name = host.trimmed();
    if (name.isEmpty() || name.startsWith('-') || port < 1 || port > 65535) {
        status_ = tr("请输入主机和有效端口");
        emit stateChanged();
        return;
    }
    address_ = QStringLiteral("%1:%2").arg(name).arg(port);
    status_ = tr("正在连接");
    connecting_ = true;
    decoder_.reset(QTextCodec::codecForName("UTF-8")->makeDecoder());
    if (hadSession_) model_.BeginConnection();
    emit modelChanged();
    emit stateChanged();
    const QStringList args{name, QString::number(port)};
#ifdef _WIN32
    host_.start(helperPath(), args);
#else
    host_.start(qEnvironmentVariable("SERIALCTL_WINE"), QStringList{helperPath()} + args);
#endif
}

void TerminalSession::finish(const QString& reason) {
    connected_ = connecting_ = false;
    status_ = reason;
    host_.closeWriteChannel();
    emit stateChanged();
}

void TerminalSession::disconnectTelnet() {
    if (connected_ || connecting_) finish(tr("已断开"));
}

void TerminalSession::readStatus() {
    host_.setReadChannel(QProcess::StandardError);
    while (host_.canReadLine()) {
        const QByteArray line = host_.readLine().trimmed();
        if (line == "CONNECTED" && connecting_) {
            connecting_ = false;
            connected_ = true;
            hadSession_ = true;
            status_ = tr("已连接：") + address_;
            sendGrid();
            emit stateChanged();
        } else if (line.startsWith("ERROR ") && (connected_ || connecting_)) {
            finish(QString::fromUtf8(line.mid(6)));
        }
    }
    host_.setReadChannel(QProcess::StandardOutput);
}

void TerminalSession::readOutput() {
    const QByteArray bytes = host_.readAllStandardOutput();
    if (bytes.isEmpty() || (!connected_ && !connecting_)) return;
    const auto result = model_.Feed(decoder_->toUnicode(bytes).toStdWString(),
                                    QTime::currentTime().toString("hh:mm:ss.zzz").toStdWString());
    if (!result.response.empty()) send(QByteArray::fromStdString(result.response));
    emit modelChanged();
}

void TerminalSession::resize(int columns, int rows) {
    if (columns == model_.Columns() && rows == model_.Rows()) return;
    model_.Resize(columns, rows);
    if (connected_) sendGrid();
    emit modelChanged();
}

void TerminalSession::sendGrid() {
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(0) << quint32(model_.Columns()) << quint32(model_.Rows());
    host_.write(frame);
}

void TerminalSession::send(const QByteArray& data) {
    if (!connected_ || data.isEmpty()) return;
    if (data.size() > 1024 * 1024 || host_.bytesToWrite() > 1024 * 1024) {
        status_ = tr("发送内容过大或队列已满");
        emit stateChanged();
        return;
    }
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << data;
    host_.write(frame);
}

} // namespace serialctl::qt

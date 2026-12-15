#include <QDateTime>
#include <algorithm>
#include "AuditStore.h"
#include "ContinuousLog.h"
#include "SessionProtocol.h"
#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>
#include <QtEndian>

namespace serialctl::qt {
namespace {
QStringList folders(const QString& root) {
    QStringList result;
    static const QRegularExpression id("^[a-f0-9]{32}$");
    if (!QFileInfo(root).isSymLink())
        for (const auto& dir : QDir(root).entryInfoList(QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot))
            if (id.match(dir.fileName()).hasMatch()) result << dir.absoluteFilePath();
    return result;
}

QFileInfoList parts(const QString& dir) {
    QFileInfoList result;
    static const QRegularExpression part("^operations-[0-9]{8}-[0-9]{6}-[0-9]{4,}\\.jsonl$");
    for (const auto& file : QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks))
        if (part.match(file.fileName()).hasMatch()) result << file;
    return result;
}
}

AuditStore* AuditStore::current_ = nullptr;

AuditStore::AuditStore(const QString& data)
    : root_(data + "/qt-operations"), settings_(data + "/qt-ui.ini") {
    current_ = this;
    auto_ = QSettings(settings_,QSettings::IniFormat).value("audit/autoDelete",false).toBool();
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        report(tr("清理未确认，请等待会话响应或断开后重试。"));
    });
    prune(10);
}

AuditStore::~AuditStore() {
    current_ = nullptr;
    prune(auto_ ? 0 : 10);
}

void AuditStore::setAutoDelete(bool enabled) {
    QSettings settings(settings_,QSettings::IniFormat);
    settings.setValue("audit/autoDelete",enabled);
    settings.sync();
    if (settings.status() != QSettings::NoError) { report(tr("无法保存清理设置")); return; }
    auto_ = enabled;
    emit changed();
}

void AuditStore::attach(QProcess& process, QProcessEnvironment& env, bool jsonWire) {
    auto* store = current_;
    env.remove("SERIALCTL_QT_AUDIT_DIR");
    if (!store) return;
    auto* key = &process;
    const auto dir = store->root_ + "/" + QUuid::createUuid().toString(QUuid::Id128);
    auto lock = QSharedPointer<QLockFile>::create(dir + ".lock");
    lock->setStaleLockTime(0);
    if (QFileInfo(store->root_).isSymLink() || !QDir().mkpath(store->root_) ||
        !lock->tryLock() || !QDir().mkdir(dir)) {
        store->report(tr("无法创建操作审计目录"));
        return;
    }
    store->writers_.insert(key, Writer{lock,jsonWire,jsonWire});
    auto* lifetime = new QObject(store);
    auto finish = [store,key,lifetime] {
        QObject::disconnect(key,nullptr,lifetime,nullptr);
        lifetime->deleteLater();
        store->release(key);
    };
    connect(key, qOverload<int,QProcess::ExitStatus>(&QProcess::finished), lifetime, finish);
    connect(key, &QProcess::errorOccurred, lifetime, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish();
    });
    connect(key, &QObject::destroyed, lifetime, finish);
#ifdef Q_OS_WIN
    env.insert("SERIALCTL_QT_AUDIT_DIR",QDir::toNativeSeparators(dir));
#else
    env.insert("SERIALCTL_QT_AUDIT_DIR","Z:" + QString(dir).replace('/','\\'));
#endif
}

void AuditStore::release(QProcess* process) {
    if (!writers_.contains(process)) return;
    const bool pending = writers_[process].pending;
    writers_.remove(process);
    prune(10);
    if (pending && busy()) { failed_ = true; complete(); }
}

void AuditStore::ready(QProcess& process) {
    if (current_ && current_->writers_.contains(&process)) current_->writers_[&process].ready = true;
}

void AuditStore::ack(QProcess& process, bool success) {
    auto* store = current_;
    if (!store || !store->writers_.contains(&process) || !store->writers_[&process].pending) return;
    store->writers_[&process].pending = false;
    if (!success) store->failed_ = true;
    if (store->busy()) store->complete();
}

// Worker directories are unique and never reused. Only prune after the writer exits.
bool AuditStore::prune(int keep) {
    QFileInfoList files;
    QStringList inactive;
    for (const auto& dir : folders(root_)) {
        QLockFile lock(dir + ".lock");
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) continue;
        inactive << dir;
        files += parts(dir);
    }
    std::sort(files.begin(),files.end(),[](const QFileInfo& a,const QFileInfo& b) {
        return a.lastModified() > b.lastModified();
    });
    bool ok = true;
    for (int i=keep; i<files.size(); ++i)
        if (!QFile::remove(files[i].absoluteFilePath())) ok = false;
    for (const auto& dir : inactive) QDir().rmdir(dir);
    return ok;
}

bool AuditStore::report(const QString& message, bool success) {
    status_ = message;
    emit changed();
    return success;
}

void AuditStore::clear() {
    if (busy()) return;
    for (const auto& w : writers_)
        if (!w.ready || w.pending) { report(tr("请等待连接或上次清理结束后重试。")); return; }
    failed_ = !prune(0);
    timeout_.start(5000);
    const quint32 code = qToLittleEndian<quint32>(protocol::ClearAudit);
    for (auto i=writers_.begin(); i!=writers_.end(); ++i) {
        const QByteArray frame = i->jsonWire ? QByteArray("{\"clearAudit\":true}\n")
                                          : QByteArray(reinterpret_cast<const char*>(&code),sizeof code);
        i->pending = i.key()->write(frame) == frame.size();
        if (!i->pending) failed_ = true;
    }
    complete();
}

void AuditStore::complete() {
    for (const auto& w : writers_) if (w.pending) { report(tr("正在清理…")); return; }
    timeout_.stop();
    report(failed_ ? tr("部分记录未清理，请重试。") : tr("已清理操作记录。"));
}

bool AuditStore::save(const QString& path) {
    if (path.isEmpty() || busy()) return false;
    const auto dir = QFileInfo(path).absoluteDir().canonicalPath() + "/";
    const auto base = QFileInfo(root_).canonicalFilePath();
    if (ContinuousLog::reserved(path) || (!base.isEmpty() && dir.startsWith(base + "/",Qt::CaseInsensitive)))
        return report(tr("请选择审计目录之外的空闲文件。"));
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return report(out.errorString());
    int count = 0;
    for (const auto& folder : folders(root_)) {
        for (const auto& file : parts(folder)) {
            QFile in(file.absoluteFilePath());
            if (!in.open(QIODevice::ReadOnly)) return report(in.errorString());
            // Snapshot a bounded prefix so a busy terminal cannot prolong export.
            auto remaining = in.size();
            while (remaining > 0) {
                const auto line = in.readLine(remaining+1);
                if (!line.endsWith('\n') || !QJsonDocument::fromJson(line).isObject())
                    return report(tr("审计记录不完整，未覆盖目标文件。"));
                if (out.write(line) != line.size()) return report(out.errorString());
                remaining -= line.size();
                ++count;
            }
        }
    }
    if (!count) return report(tr("暂无可导出的操作记录。"));
    if (!out.commit()) return report(out.errorString());
    return report(tr("已导出 %1 条操作记录。").arg(count),true);
}
}

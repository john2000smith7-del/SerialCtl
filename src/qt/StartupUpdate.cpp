#include "StartupUpdate.h"
#include "UpdateClient.h"
#include "UpdateInstaller.h"
#include <QApplication>
#include <QMessageBox>
#include <QMetaObject>
#include <QFileInfo>
#include <QLoggingCategory>
#include <chrono>
#include <memory>

namespace serialctl::qt {
namespace {
Q_LOGGING_CATEGORY(updateLog, "serialctl.update", QtWarningMsg)

const char* statusName(update::UpdateStatus status) {
    switch (status) {
    case update::UpdateStatus::Disabled: return "disabled";
    case update::UpdateStatus::NoUpdate: return "no-update";
    case update::UpdateStatus::Ready: return "ready";
    case update::UpdateStatus::Failed: return "failed";
    case update::UpdateStatus::Cancelled: return "cancelled";
    }
    return "unknown";
}

void removeStage(const std::filesystem::path& path) {
    if (path.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(path,ignored);
}
struct PendingStage {
    std::filesystem::path path;
    ~PendingStage() { removeStage(path); }
};
}

StartupUpdate::StartupUpdate(QObject* parent) : QObject(parent) {
    periodicTimer_.setSingleShot(true);
    connect(&periodicTimer_, &QTimer::timeout, this, [this] {
        if (cancel_.load() || ready() || worker_.joinable() || executable_.empty()) return;
        if (!QFileInfo(QString::fromStdWString((executable_.parent_path() / L"update.ini").wstring())).isFile()) {
            scheduleNextCheck();
            return;
        }
        launchCheck(/*withInitialJitter=*/false);
    });
}

StartupUpdate::~StartupUpdate() {
    periodicTimer_.stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancel_=true;
    }
    condition_.notify_all();
    if (worker_.joinable()) worker_.join();
    discard();
}

void StartupUpdate::setPeriodicIntervalMsForTest(int intervalMs, bool disableInitialJitter) {
    if (intervalMs > 0) periodicIntervalMs_ = intervalMs;
    initialJitterEnabled_ = !disableInitialJitter;
}

void StartupUpdate::discard() {
    removeStage(stage_);
    stage_.clear();
}

void StartupUpdate::scheduleNextCheck() {
    if (!started_ || cancel_.load() || ready() || periodicIntervalMs_ <= 0) return;
    periodicTimer_.start(periodicIntervalMs_);
}

void StartupUpdate::start(std::filesystem::path executable,std::string version) {
    if (started_ || worker_.joinable() || _wcsicmp(executable.filename().c_str(),L"serialctl.exe")!=0 ||
        !QFileInfo(QString::fromStdWString((executable.parent_path()/L"update.ini").wstring())).isFile()) return;
    started_=true;
    executable_=std::move(executable);
    version_=std::move(version);
    launchCheck(/*withInitialJitter=*/true);
}

void StartupUpdate::launchCheck(bool withInitialJitter) {
    if (cancel_.load() || ready() || worker_.joinable() || executable_.empty()) return;
    periodicTimer_.stop();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        answer_.reset();
    }
    const bool applyJitter = withInitialJitter && initialJitterEnabled_;
    try {
        worker_=std::thread([this, executable=executable_, applyJitter] {
            if (applyJitter) {
                const auto delay=std::chrono::milliseconds(GetTickCount64()%15001);
                std::unique_lock<std::mutex> lock(mutex_);
                if (condition_.wait_for(lock,delay,[this]{return cancel_.load();})) return;
            }
            update::UpdateCallbacks callbacks;
            callbacks.confirm=[this](const std::string& next) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    answer_.reset();
                }
                QMetaObject::invokeMethod(this,[this, next=QString::fromStdString(next)] {
                    auto* prompt=new QMessageBox(QMessageBox::Question,tr("SerialCtl 更新"),
                        tr("发现新版本 %1。是否下载？").arg(next),QMessageBox::Yes | QMessageBox::No);
                    prompt->setTextFormat(Qt::PlainText);
                    prompt->setDefaultButton(QMessageBox::No);
                    prompt->setAttribute(Qt::WA_DeleteOnClose);
                    connect(this,&QObject::destroyed,prompt,&QWidget::close);
                    connect(prompt,&QDialog::finished,this,[this](int result){
                        {
                            std::lock_guard<std::mutex> lock(mutex_);
                            answer_=result==QMessageBox::Yes;
                        }
                        condition_.notify_all();
                    });
                    prompt->open();
                },Qt::QueuedConnection);
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait(lock,[this]{return cancel_.load() || answer_.has_value();});
                return !cancel_.load() && answer_.value_or(false);
            };
            auto result=update::CheckAndStage(executable,version_,cancel_,callbacks);
            qCInfo(updateLog) << "Update check:" << statusName(result.status);
            auto pending=std::make_shared<PendingStage>();
            pending->path.swap(result.stagingDirectory);
            QMetaObject::invokeMethod(this,[this,pending,status=result.status,message=std::move(result.message)] {
                if (worker_.joinable()) worker_.join();
                if (status==update::UpdateStatus::Ready) {
                    stage_.swap(pending->path);
                    emit changed();
                } else {
                    if (status==update::UpdateStatus::Failed) emit notice(QString::fromStdWString(message));
                    if (status!=update::UpdateStatus::Disabled) scheduleNextCheck();
                }
            },Qt::QueuedConnection);
        });
    } catch (const std::exception&) {
        emit notice(tr("无法启动自动更新检查"));
        scheduleNextCheck();
    }
}

void StartupUpdate::install() {
    if (!ready()) return;
    if (!idle || !idle()) {
        emit notice(tr("请先保存命令笔记，并关闭活动连接、服务和任务，再更新重启。"));
        return;
    }
    if (beforeInstall) beforeInstall();
    std::wstring error;
    if (update::LaunchUpdateWorker(stage_,version_,error)) {
        periodicTimer_.stop();
        stage_.clear();
        QCoreApplication::quit();
        return;
    }
    discard();
    emit changed();
    emit notice(tr("更新安装未启动：%1").arg(QString::fromStdWString(error)));
    scheduleNextCheck();
}
}

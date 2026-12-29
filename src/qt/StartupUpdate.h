#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace serialctl::qt {
class StartupUpdate : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
public:
    static constexpr int kPeriodicCheckIntervalMs = 12 * 60 * 60 * 1000;

    explicit StartupUpdate(QObject* parent = nullptr);
    ~StartupUpdate() override;
    void start(std::filesystem::path executable, std::string version);
    bool ready() const { return !stage_.empty(); }
    int periodicIntervalMs() const { return periodicIntervalMs_; }
    void setPeriodicIntervalMsForTest(int intervalMs, bool disableInitialJitter = true);
    Q_INVOKABLE void install();
    std::function<bool()> idle;
    std::function<void()> beforeInstall;
signals:
    void changed();
    void notice(QString message);
private:
    void launchCheck(bool withInitialJitter);
    void scheduleNextCheck();
    void discard();
    std::atomic<bool> cancel_{false};
    std::mutex mutex_;
    std::condition_variable condition_;
    std::optional<bool> answer_;
    std::thread worker_;
    QTimer periodicTimer_;
    std::filesystem::path executable_;
    std::filesystem::path stage_;
    std::string version_;
    bool started_ = false;
    bool initialJitterEnabled_ = true;
    int periodicIntervalMs_ = kPeriodicCheckIntervalMs;
};
}

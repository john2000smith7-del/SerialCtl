#pragma once

#include <QObject>
#include <QString>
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
    ~StartupUpdate() override;
    void start(std::filesystem::path executable, std::string version);
    bool ready() const { return !stage_.empty(); }
    Q_INVOKABLE void install();
    std::function<bool()> idle;
    std::function<void()> beforeInstall;
signals:
    void changed();
    void notice(QString message);
private:
    void discard();
    std::atomic<bool> cancel_{false};
    std::mutex mutex_;
    std::condition_variable condition_;
    std::optional<bool> answer_;
    std::thread worker_;
    std::filesystem::path stage_;
    std::string version_;
};
}

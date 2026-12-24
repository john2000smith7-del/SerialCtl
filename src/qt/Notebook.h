#pragma once
#include <QObject>
#include <QUrl>

namespace serialctl::qt {
class Notebook : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString text READ text NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(bool doubleClickRun READ doubleClickRun WRITE setDoubleClickRun NOTIFY optionsChanged)
    Q_PROPERTY(int interval READ interval WRITE setInterval NOTIFY optionsChanged)
public:
    bool doubleClickRun() const { return doubleClickRun_; }
    int interval() const { return interval_; }
    void setDoubleClickRun(bool enabled);
    void setInterval(int value);
    explicit Notebook(const QString& directory);
    QString text() const { return text_; }
    QString name() const { return name_; }
    QString status() const { return status_; }
    bool dirty() const { return imported_ || text_ != saved_; }
    Q_INVOKABLE void edit(const QString& text);
    Q_INVOKABLE bool save();
    Q_INVOKABLE QUrl chooseFile(bool exporting);
    Q_INVOKABLE bool loadFile(const QUrl& file);
    Q_INVOKABLE bool exportFile(const QUrl& file);
    Q_INVOKABLE int remarkColumn(const QString& line) const;
    Q_INVOKABLE bool lineRunnable(const QString& line) const;
signals:
    void optionsChanged();
    void changed();
    void statusChanged();
    void loaded();
private:
    void saveOptions();
    bool doubleClickRun_ = true;
    int interval_ = 500;
    bool document(const QString& path, QString& text, bool writing);
    bool report(const QString& status, bool success = false);
    QString path_, protectedPath_, directory_, text_, saved_, status_;
    QString name_ = QStringLiteral("命令笔记.txt");
    bool imported_ = false;
};
}

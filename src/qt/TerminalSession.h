#pragma once

#include "TerminalModel.h"
#include "ContinuousLog.h"
#include "CmdLineEditor.h"

#include <QObject>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVariantMap>
#include <QProcess>
#include <QTextCodec>
#include <QTimer>
#include <QElapsedTimer>
#include <QQueue>
#include <QUuid>
#include <optional>
#include <memory>

namespace serialctl::qt {

class TerminalSession : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList files READ files NOTIFY filesChanged)
    Q_PROPERTY(QVariantMap transfer READ transfer NOTIFY transferChanged)
    Q_PROPERTY(QVariantMap sftp READ sftp NOTIFY sftpChanged)
    Q_PROPERTY(bool sftpAvailable READ sftpAvailable NOTIFY stateChanged)
    Q_PROPERTY(int sidebarTab READ sidebarTab WRITE setSidebarTab NOTIFY sidebarTabChanged)
    Q_PROPERTY(bool exporting READ exporting NOTIFY loggingChanged)
    Q_PROPERTY(bool tracing READ tracing NOTIFY loggingChanged)
    Q_PROPERTY(bool logging READ logging NOTIFY loggingChanged)
    Q_PROPERTY(QString logLabel READ logLabel NOTIFY loggingChanged)
    Q_PROPERTY(int encoding READ encoding NOTIFY stateChanged)
    Q_PROPERTY(int detectedEncoding READ detectedEncoding NOTIFY stateChanged)
    Q_PROPERTY(int ending READ ending NOTIFY stateChanged)
    Q_PROPERTY(bool localEcho READ localEcho NOTIFY stateChanged)
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool ssh READ ssh NOTIFY stateChanged)
    Q_PROPERTY(bool serial READ serial NOTIFY stateChanged)
    Q_PROPERTY(bool localSerial READ localSerial NOTIFY stateChanged)
    Q_PROPERTY(bool testHelper READ testHelper NOTIFY stateChanged)
    Q_PROPERTY(bool lineEditor READ lineEditor WRITE setLineEditor NOTIFY stateChanged)
    Q_PROPERTY(bool cmd READ cmd NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(bool loginPending READ loginPending NOTIFY stateChanged)
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)

public:
    enum SidebarTab { Commands, Sftp, Transfer };
    explicit TerminalSession(QObject* parent = nullptr);
    ~TerminalSession() override;

    QVariantList files() const { return files_; }
    QVariantMap transfer() const { return transfer_; }
    bool transferring() const { return !boardRun_.isEmpty() || transfer_.value("busy").toBool(); }
    Q_INVOKABLE void transferAction(QString op, QString path = {}, int mode = 0, bool receive = false, qint64 length = 0);
    QVariantMap sftp() const { return sftp_; }
    bool sftpAvailable() const;
    int sidebarTab() const;
    void setSidebarTab(int tab);
    Q_INVOKABLE bool sftpShellAction(const QString& action, const QString& directory, const QString& name);
    QString projectKey(const QVariantMap& profile) const;
    QString sshProjectKey() const { return connected_ && ssh_ && authenticated_ ? projectKey_ : QString(); }
    Q_INVOKABLE void browseProject(const QString& path);
    Q_INVOKABLE void createProjectDirectory(const QString& parentPath, const QString& name);
    Q_INVOKABLE void cancelProject();
    void startRemoteDiffBefore(const QString& directory);
    void startRemoteDiffAfter(const QString& directory, const QString& mark);
    void cancelRemoteDiff();
    Q_INVOKABLE void fileAction(QVariantMap request);
    bool available() const;
    void clearScreen();
    bool tracing() const { return trace_.active(); }
    bool startTrace(const QString& path);
    void stopTrace();
    bool logging() const { return log_.active(); }
    QString logLabel() const { return exporting() ? tr("导出中") : tracing() ? tr("RX/TX") : log_.label(); }
    bool startLog(const QString& path);
    void stopLog() { log_.stop(); }
    bool exporting() const { return bool(export_); }
    bool exportLog(const QString& path, bool timestamps);
    Q_INVOKABLE void cancelExport();
    bool ssh() const { return ssh_; }
    bool localSerial() const { return serialArgs_.value(0) == "--serial"; }
    bool testHelper() const {
        return serialArgs_.value(0) == QStringLiteral("--shared") &&
               (serialArgs_.value(4) == QStringLiteral("testhelper") ||
                serialArgs_.value(2) == QStringLiteral("10000"));
    }
    bool lineEditor() const { return testHelper() && testHelperLineEditor_; }
    Q_INVOKABLE void setLineEditor(bool enabled);
    bool isPasswordPrompt() const;
    bool lineEditorActive() const {
        return !cmd_ && lineEditor() && !model_.AlternateScreen() && !isPasswordPrompt();
    }
    bool usesLineEditor() const { return cmd_ || lineEditorActive(); }
    QJsonObject mcpSummary(int id) const;
    QJsonObject serialResource(const QString& id) const;
    bool shareRequest(const QJsonObject& message);
    bool serial() const { return !serialArgs_.isEmpty(); }
    bool cmd() const { return cmd_; }
    bool connected() const { return connected_; }
    bool connecting() const { return connecting_; }
    bool authenticated() const { return connected_ && (!ssh_ || authenticated_); }
    bool loginPending() const { return connected_ && ssh_ && !authenticated_; }
    bool running() const { return running_; }
    bool bootInterruptActive() const { return bootInterruptActive_; }
    void flushOutput();
    QString address() const { return address_; }
    QString aliasKey() const;
    QString customAlias() const { return customAlias_; }
    void setCustomAlias(const QString& alias) { customAlias_ = alias; }
    QString cardStamp() const;
    bool boardOwned() const { return !boardRun_.isEmpty(); }
    bool canReconnect() const { return !connecting_ && !connected_ && host_.state()==QProcess::NotRunning; }
    bool cardTransfer() const;
    void retire();
    QString status() const { return status_; }
    const TerminalModel& model() const { return model_; }
    void setLineWrapView(bool enabled) {
        if (model_.LineWrapView() != enabled) {
            model_.SetLineWrapView(enabled);
            emit modelChanged();
        }
    }
    void resize(int columns, int rows);
    void send(const QByteArray& data);
    bool boardRequest(const QJsonObject& message);
    bool deviceRequest(const QJsonObject& message);
    bool keywordRequest(const QJsonObject& message);
    void sendText(const QByteArray& utf8, bool bracketed = false);
    void sendEnter();
    void sendSerialShortcut();
    int encoding() const { return encoding_; }
    int detectedEncoding() const { return detectedEncoding_; }
    int ending() const { return cmd_ ? 2 : ssh() ? 0 : ending_; }
    bool localEcho() const { return echo_; }
    Q_INVOKABLE bool setTextOptions(int encoding, int ending, bool echo);

    Q_INVOKABLE void connectTelnet(const QString& host, int port);
    void connectCmd();
    void connectSsh(const QString& host, int port, const QString& user, const QString& password,
                    bool save, bool skipVault = false);
    void answerIdentity(bool accept);
    void connectSerial(const QStringList& settings, const QString& label, bool shared = false,
                       int encoding = -1, int ending = -1, bool echo = false);
    static void launch(QProcess& process, const QStringList& args);
    void disconnectSession();
    Q_INVOKABLE void reconnect();
    void cmdKey(int key, const QString& text, Qt::KeyboardModifiers flags);
    void insertCmd(const QString& text);
    void lineEditorKey(int key, const QString& text, Qt::KeyboardModifiers flags);
    void insertLineEditor(const QString& text);
    const CmdLineEditor& draft() const { return draft_; }
    Q_INVOKABLE void runSelection(const QString& text, int start, int end, int interval, bool repeat = false);
    Q_INVOKABLE void stopSelection();

signals:
    void sidebarTabChanged();
    void boardMessage(QJsonObject message);
    void deviceMessage(QJsonObject message);
    void keywordMessage(QJsonObject message);
    void shareMessage(const QJsonObject& message);
    void loggingChanged();
    void logOpened(const QString& directory);
    void logMessage(const QString& text);
    void projectResult(QString path,QStringList children,QString error);
    void projectDirectoryCreated(QString path,QString error);
    void remoteDiffBeforeReady(QString mark, QString error);
    void remoteDiffAfterReady(QJsonArray changes, QString error);
    void filesChanged();
    void transferChanged();
    void sftpChanged();
    void stateChanged();
    void identityChanged(const QString& previous, const QString& next);
    void passwordNeeded(const QString& host, int port, const QString& user, bool save, const QString& reason);
    void modelChanged();

private:
    std::optional<SidebarTab> preferredSidebarTab_;
    bool sendFrame(quint32 type, const QJsonObject& message);
    QVariantList files_;
    const QString cardId_=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QQueue<bool> pendingSftp_;
    quint64 connectionEpoch_=0, transferEpoch_=0;
    QString boardRun_;
    QVariantMap transfer_, sftp_;
    QTimer poll_, observe_;
    QString projectKey_;
    unsigned projectSerial_=0, projectToken_=0;
    QString projectCreatePath_;
    unsigned diffSerial_=0, diffToken_=0;
    bool diffIsAfter_=false;
    QString pendingOsc_, lastPrompt_;
    void observeDirectory();
    void start(const QString& password = {});
    QString user_;
    bool ssh_ = false;
    bool authenticated_ = false;
    bool save_ = false;
    bool skipVault_ = false;
    bool verifying_ = false;
    bool retry_ = false;
    CmdLineEditor draft_;
    bool cmd_ = false;
    bool testHelperLineEditor_ = true;
    int encoding_ = 0, detectedEncoding_ = 0, ending_ = 0;
    bool echo_ = false;
    void sendOptions();
    unsigned codePage() const;
    unsigned reportedCodePage() const;
    struct KeyStroke { int key; QString text; Qt::KeyboardModifiers flags; };
    QQueue<KeyStroke> deferred_;
    std::optional<CmdLineEditor::PastePlan> pendingInput_;
    void submitCmd(CmdLineEditor::PastePlan plan);
    QStringList serialArgs_;
    QString hostName_;
    int port_ = 0;
    void control(quint32 opcode);
    QTimer next_;
    bool running_ = false;
    bool stopping_ = false;
    void readOutput();
    void readStatus();
    void sendGrid();
    void finish(const QString& reason);
    bool bootInterruptActive_ = false;
    QByteArray pendingOutput_;
    QTimer flushTimer_;
    QElapsedTimer lastFlush_;
    struct Export;
    std::shared_ptr<Export> export_;
    ContinuousLog log_, trace_;
    bool tracePending_ = false, traceStopping_ = false;
    QProcess host_;
    std::unique_ptr<QTextDecoder> decoder_;
    TerminalModel model_;
    bool connected_ = false;
    bool hadSession_ = false;
    bool connecting_ = false;
    QString address_;
    QString status_;
    QString customAlias_;
};

} // namespace serialctl::qt

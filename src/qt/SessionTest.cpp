#include "TerminalSession.h"
#include "SftpShell.h"
#include <QStandardPaths>
#include <QDir>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QFile>
#include <QTemporaryDir>
#include <QDebug>

template<class Condition>
static bool waitUntil(Condition condition) {
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > 8000) return false;
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return true;
}

static bool checkSftpShell() {
    using namespace serialctl::qt::sftpShell;
    if (!enter("/home", "../other").isEmpty() || !enter("/home", "..").isEmpty() ||
        !enter("/home", "bad\rname").isEmpty() || !enter("/bad\x1b", "ok").isEmpty() ||
        !enter(".", "relative").isEmpty()) return false;
#ifdef Q_OS_UNIX
    QTemporaryDir tmp;
    const QString name = QStringLiteral("中文 50% ' $(echo test);");
    if (!tmp.isValid() || !QDir(tmp.path()).mkdir(name)) return false;
    const auto osc = "\033]7;file://localhost" + (tmp.path()+"/"+name).toUtf8().replace("%","%25") + "\007";
    for (const QString shell : {"bash", "zsh"}) {
        const auto exe = QStandardPaths::findExecutable(shell);
        if (exe.isEmpty()) { qWarning() << "Skipped missing shell" << shell; continue; }
        const bool bash = shell == "bash";
        for (QByteArray setup : { "PROMPT_COMMAND='true'", "PROMPT_COMMAND='true;'", "PROMPT_COMMAND=(true)" }) {
            if (!bash) setup = "precmd_functions=(true)";
            const auto hooks = bash ? R"sh(printf '%s' "${PROMPT_COMMAND[*]}")sh" : R"sh(printf '%s' "${precmd_functions[*]}")sh";
            auto script = enter(tmp.path(),name) + query(false) + setup + "\n" + query(true) + query(true) + hooks;
            QProcess process;
            QStringList args = bash ? QStringList{"--noprofile","--norc"} : QStringList{"-f"};
            process.start(exe,args << "-c" << QString::fromUtf8(script.replace('\r','\n')));
            if (!process.waitForFinished(5000)) return false;
            const auto result = process.readAllStandardOutput();
            if (process.exitCode() || !result.startsWith(osc+osc+osc+"true") ||
                result.count("__serialctl_cwd") != 1) {
                qCritical() << shell << result << process.readAllStandardError();
                return false;
            }
            if (!bash) break;
        }
        qInfo() << "PASS shell directory query, quoting and repeated hook" << shell;
    }
#endif
    return true;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size()==2) app.setProperty("serialctlEmbeddedTerminal",app.arguments().at(1));
    if (!checkSftpShell()) return 101;
    QTcpServer server;
    serialctl::qt::TerminalSession session;
    if (!session.available() || !server.listen(QHostAddress::LocalHost)) {
        qCritical() << "Missing Telnet helper or local listener";
        return 1;
    }
    session.connectTelnet("127.0.0.1", server.serverPort());
    if (!waitUntil([&] { return server.hasPendingConnections() && session.connected(); })) {
        qCritical() << "Connection failed" << session.status();
        return 2;
    }
    if (session.sftpShellAction("pwd", "/", {})) return 102;
    auto* peer = server.nextPendingConnection();
    peer->write("SerialCtl ");
    peer->write(QStringLiteral("回环").toUtf8());
    if (!waitUntil([&] { return session.model().LineText(0) == L"SerialCtl 回环"; })) {
        qCritical() << "UTF-8 receive failed" << session.status();
        return 3;
    }
    QTemporaryDir logs;
    const QString path = logs.filePath("回环.log");
    if (!logs.isValid() || !session.exportLog(path, false)) return 17;
    if (!waitUntil([&]{return !session.exporting();})) return 51;
    QFile log(path);
    if (!log.open(QIODevice::ReadOnly) || log.readAll() != QStringLiteral("SerialCtl 回环").toUtf8()) return 18;
    log.close();
    if (session.exportLog(logs.path(), true) || !session.exportLog(path, true)) return 19;
    if (!session.exporting() || session.startLog(path) || session.exportLog(path,false)) return 52;
    session.cancelExport();
    if (!waitUntil([&]{return !session.exporting();}) ||
        !log.open(QIODevice::ReadOnly) || log.readAll()!=QStringLiteral("SerialCtl 回环").toUtf8()) return 53;
    log.close();
    if (!session.exportLog(path,true) || !waitUntil([&]{return !session.exporting();})) return 54;
    if (!log.open(QIODevice::ReadOnly) ||
        !log.readAll().endsWith(QStringLiteral(" SerialCtl 回环").toUtf8())) return 20;
    log.close();
    const auto expected=QString::fromStdWString(session.model().PlainText(false)).toUtf8();
    if (!session.exportLog(path,false)) return 55;
    peer->write(" next-record");
    if (!waitUntil([&]{return !session.exporting() && session.model().PlainText(false).find(L"next-record")!=std::wstring::npos;})
        || !log.open(QIODevice::ReadOnly) || log.readAll()!=expected) return 56;
    log.close();
    {
        serialctl::qt::TerminalSession closed;
        if (!closed.exportLog(path,true)) return 57;
    }
    if (!waitUntil([&]{return !serialctl::qt::ContinuousLog::reserved(path);}) ||
        !log.open(QIODevice::ReadOnly) || log.readAll()!=expected) return 58;
    log.close();
    QFile trace(logs.filePath("trace.log"));
    if (session.tracing() || !session.startTrace(trace.fileName()) ||
        session.exportLog(trace.fileName(), false) || session.startLog(trace.fileName())) return 30;
    session.resize(104, 30);
    session.send("keyboard");
    QByteArray received;
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("keyboard");
        })) {
        qCritical() << "Send failed" << session.status();
        return 4;
    }
    if (session.setTextOptions(3, 0, false) || session.setTextOptions(1, 4, false) ||
        !session.setTextOptions(1, 1, true)) return 22;
    const auto gbk = QByteArray::fromHex("d6d0cec4");
    session.sendText(QStringLiteral("中文").toUtf8(), true);
    session.sendEnter();
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("\033[200~" + gbk + "\033[201~\n") &&
                   session.model().LineText(0).find(L"中文") != std::wstring::npos;
        })) return 23;
    peer->write(QByteArray::fromHex("b2"));
    peer->flush();
    QThread::msleep(50);
    peer->write(QByteArray::fromHex("e2cad4"));
    if (!waitUntil([&]{ return session.model().LineText(1).find(L"测试") != std::wstring::npos; })) return 24;
    session.sendText(QStringLiteral("skip🚀").toUtf8());
    if (!waitUntil([&]{ return session.status().contains("未发送"); })) return 25;
    if (!session.setTextOptions(2, 3, false)) return 26;
    session.sendText("start");
    session.sendEnter();
    session.runSelection(QStringLiteral("你好"), 0, 2, 100);
    if (!waitUntil([&]{ return !session.running(); })) return 27;
    session.sendText("end");
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("start" + QByteArray::fromHex("c4e3bac3") + "end");
        }) || received.contains("skip") || session.model().LineText(1).find(L"start") != std::wstring::npos)
        return 28;
    if (!session.setTextOptions(0, 0, false)) return 29;
    session.stopTrace();
    session.sendText("outside-trace");
    if (!waitUntil([&]{ return !session.tracing(); }) || !trace.open(QIODevice::ReadOnly)) return 31;
    QByteArray rx, tx;
    for (const auto& line : trace.readAll().split('\n')) {
        const auto parts = line.trimmed().split(' ');
        if (parts.size() < 3 || parts.at(parts.size() - 2) != "Base64") continue;
        auto& wire = parts.at(parts.size() - 3) == "TX" ? tx : rx;
        wire += QByteArray::fromBase64(parts.last());
    }
    if (tx != "keyboard\033[200~" + gbk + "\033[201~\nstart" + QByteArray::fromHex("c4e3bac3") + "end" ||
        rx != QByteArray::fromHex("b2e2cad4")) {
        qCritical() << "Trace mismatch" << tx.toHex() << rx.toHex();
        return 32;
    }
    // Only complete selected commands should cross the Telnet connection.
    const QString plan = QStringLiteral("# 备注\nfirst # ignored\n\nsecond\n[[/macro]]");
    session.runSelection(plan, 0, plan.size(), 100);
    if (!waitUntil([&] {
            received += peer->readAll();
            return !session.running() && received.contains("second");
        }) || !received.contains("first") || received.contains("ignored") || received.contains("macro")) {
        qCritical() << "Selection or comment handling failed" << session.status();
        return 6;
    }
    session.runSelection(plan, 0, plan.size(), 100);
    if (!waitUntil([&] { return !session.running(); }) ||
        !session.status().contains(QStringLiteral("重复"))) {
        qCritical() << "Repeated submission was not filtered" << session.status();
        return 7;
    }
    session.runSelection(QStringLiteral("before\nafter"), 0, 12, 500);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("before");
        })) return 8;
    session.stopSelection();
    if (!waitUntil([&] { return !session.running(); })) return 9;
    QElapsedTimer quiet;
    quiet.start();
    waitUntil([&] { return quiet.elapsed() > 650; });
    received += peer->readAll();
    if (received.contains("after") || received.count("first") != 1) {
        qCritical() << "Cancelled or duplicate step reached peer";
        return 10;
    }
    QString oversized = QStringLiteral("excess\n").repeated(1001);
    session.runSelection(oversized, 0, oversized.size(), 100);
    if (!waitUntil([&] { return !session.running(); }) || !session.status().contains("1000")) return 11;
    const QString single = QStringLiteral("skip\ncurrent\nunused");
    session.runSelection(single, 7, 7, 500);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.contains("current") && !session.running();
        }) || received.contains("excess") || received.contains("skip") || received.contains("unused")) return 12;
    const auto loop = QStringLiteral("tickA\ntickB");
    session.runSelection(loop, 0, loop.size(), 150, true);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.count("tickA") >= 2;
        }) || received.count("tickB") != 1 || !session.running()) return 13;
    session.stopSelection();
    if (!waitUntil([&] { return !session.running(); }) ||
        !session.status().contains(QStringLiteral("累计提交 3 条"))) return 14;
    quiet.restart();
    waitUntil([&] { return quiet.elapsed() > 350; });
    received += peer->readAll();
    if (received.count("tickA") != 2 || received.count("tickB") != 1) return 15;
    session.runSelection(QStringLiteral("pulse"), 0, 0, 100, true);
    if (!waitUntil([&] {
            received += peer->readAll();
            return received.count("pulse") >= 2;
        })) return 16;
    // Cover hard breaks, soft wrapping and multiple UTF-8 output chunks.
    peer->write((QByteArray(128,'x')+"\r\n\r\n").repeated(640)+"end-of-snapshot");
    if (!waitUntil([&]{return session.model().CurrentLineText().find(L"end-of-snapshot")!=std::wstring::npos;})) return 59;
    for (const bool stamps : {false,true}) {
        const auto baseline=QString::fromStdWString(session.model().PlainText(stamps)).toUtf8();
        if (baseline.size()<65536 || !session.exportLog(path,stamps) ||
            !waitUntil([&]{return !session.exporting();}) || !log.open(QIODevice::ReadOnly) ||
            log.readAll()!=baseline) return 60;
        log.close();
    }
    if (!session.startTrace(logs.filePath("disconnect.log"))) return 33;
    peer->disconnectFromHost();
    if (!waitUntil([&] { return !session.connected() && !session.running(); })) {
        qCritical() << "Remote disconnect not detected";
        return 5;
    }
    if (!waitUntil([&]{ return !session.tracing(); })) return 34;
    session.clearScreen();
    if (!session.model().LineText(session.model().CursorDisplayLine()).empty()) return 21;
    return 0;
}

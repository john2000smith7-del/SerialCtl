#pragma once
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QTextCodec>
#include <QTimer>
#include <functional>
#include <memory>

namespace serialctl::qt {

inline QString decodeConsoleBytes(const QByteArray& raw) {
    if (raw.isEmpty()) return {};
    if (auto* utf8 = QTextCodec::codecForName("UTF-8")) {
        QTextCodec::ConverterState state;
        const QString text = utf8->toUnicode(raw.constData(), raw.size(), &state);
        if (state.invalidChars == 0 && state.remainingChars == 0) return text;
    }
    return QString::fromLocal8Bit(raw);
}

inline QPointer<QProcess> runLocalCmdAsync(QObject* context, const QString& rawCommand,
                                           const QString& rawCwd, int timeoutMs,
                                           std::function<void(QJsonObject)> callback) {
    if (!callback) return {};
    const QString command = rawCommand.trimmed();
    if (command.isEmpty() || command.toUtf8().size() > 4096) {
        callback({{QStringLiteral("error"), QStringLiteral("本机命令不能为空且不超过 4096 字节")}});
        return {};
    }
    for (QChar ch : command) {
        if (ch.unicode() < 32 || ch.unicode() == 127) {
            callback({{QStringLiteral("error"), QStringLiteral("本机命令必须是单行命令，不能包含控制字符或换行")}});
            return {};
        }
    }
    QString workDir = rawCwd.trimmed();
    if (!workDir.isEmpty()) {
        const QFileInfo info(workDir);
        if (!info.exists() || !info.isDir()) {
            callback({{QStringLiteral("error"), QStringLiteral("指定的工作目录不存在：%1").arg(workDir)}});
            return {};
        }
        workDir = info.absoluteFilePath();
    } else {
        workDir = QDir::homePath();
    }
    const int boundedTimeout = qBound(100, timeoutMs > 0 ? timeoutMs : 30000, 120000);
    auto* proc = new QProcess(context);
    proc->setWorkingDirectory(workDir);

    struct State {
        QByteArray out, err;
        bool truncated = false;
        bool timedOut = false;
        bool finished = false;
        QElapsedTimer elapsed;
        std::function<void(QJsonObject)> cb;
        QString cmd, dir;
    };
    auto st = std::make_shared<State>();
    st->cb = std::move(callback);
    st->cmd = command;
    st->dir = workDir;
    st->elapsed.start();

    static constexpr int kMaxBytes = 65536;
    auto appendBounded = [](QByteArray& dst, const QByteArray& chunk, bool& truncated) {
        if (chunk.isEmpty()) return;
        const int room = kMaxBytes - dst.size();
        if (room <= 0) { truncated = true; return; }
        if (chunk.size() > room) {
            dst.append(chunk.left(room));
            truncated = true;
        } else {
            dst.append(chunk);
        }
    };

    QObject::connect(proc, &QProcess::readyReadStandardOutput, proc, [proc, st, appendBounded] {
        appendBounded(st->out, proc->readAllStandardOutput(), st->truncated);
    });
    QObject::connect(proc, &QProcess::readyReadStandardError, proc, [proc, st, appendBounded] {
        appendBounded(st->err, proc->readAllStandardError(), st->truncated);
    });

    auto* timer = new QTimer(proc);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, proc, [proc, st] {
        if (st->finished) return;
        st->timedOut = true;
#ifdef Q_OS_WIN
        const qint64 pid = proc->processId();
        if (pid > 0)
            QProcess::startDetached(QStringLiteral("taskkill.exe"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(pid)});
#endif
        proc->kill();
    });

    auto deliver = [proc, timer, st](int exitCode, const QString& spawnError) {
        if (st->finished) return;
        st->finished = true;
        timer->stop();
        if (proc->bytesAvailable() > 0) {
            const auto rem = proc->readAllStandardOutput();
            if (st->out.size() < kMaxBytes) st->out.append(rem.left(kMaxBytes - st->out.size()));
            if (rem.size() > kMaxBytes - st->out.size()) st->truncated = true;
        }
        const auto remErr = proc->readAllStandardError();
        if (!remErr.isEmpty()) {
            if (st->err.size() < kMaxBytes) st->err.append(remErr.left(kMaxBytes - st->err.size()));
            if (remErr.size() > kMaxBytes - st->err.size()) st->truncated = true;
        }
        auto cb = std::move(st->cb);
        proc->deleteLater();
        if (!cb) return;
        if (!spawnError.isEmpty()) {
            cb({{QStringLiteral("error"), spawnError}});
            return;
        }
        cb({{QStringLiteral("ok"), true},
            {QStringLiteral("exitCode"), exitCode},
            {QStringLiteral("stdout"), decodeConsoleBytes(st->out)},
            {QStringLiteral("stderr"), decodeConsoleBytes(st->err)},
            {QStringLiteral("truncated"), st->truncated},
            {QStringLiteral("timedOut"), st->timedOut},
            {QStringLiteral("cwd"), st->dir},
            {QStringLiteral("command"), st->cmd},
            {QStringLiteral("elapsedMs"), qint64(st->elapsed.elapsed())}});
    };

    QObject::connect(proc, &QProcess::errorOccurred, proc, [deliver](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            deliver(-1, QStringLiteral("无法启动本机 cmd.exe 执行命令"));
    });
    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), proc,
                     [deliver](int code, QProcess::ExitStatus) { deliver(code, {}); });

    timer->start(boundedTimeout);
#ifdef Q_OS_WIN
    proc->setNativeArguments(QStringLiteral("/d /s /c \"") + command + QStringLiteral("\""));
    proc->start(QStringLiteral("cmd.exe"));
#else
    proc->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), command});
#endif
    return QPointer<QProcess>(proc);
}

inline QPointer<QProcess> runLocalPowerShellAsync(QObject* context, const QString& rawScript,
                                                  const QString& rawCwd, int timeoutMs,
                                                  std::function<void(QJsonObject)> callback) {
    if (!callback) return {};
    const QString script = rawScript.trimmed();
    if (script.isEmpty() || script.toUtf8().size() > 8192) {
        callback({{QStringLiteral("error"), QStringLiteral("PowerShell 脚本不能为空且不超过 8192 字节")}});
        return {};
    }
    if (script.contains(QChar(0))) {
        callback({{QStringLiteral("error"), QStringLiteral("PowerShell 脚本不能包含 NUL 字符")}});
        return {};
    }
    QString workDir = rawCwd.trimmed();
    if (!workDir.isEmpty()) {
        const QFileInfo info(workDir);
        if (!info.exists() || !info.isDir()) {
            callback({{QStringLiteral("error"), QStringLiteral("指定的工作目录不存在：%1").arg(workDir)}});
            return {};
        }
        workDir = info.absoluteFilePath();
    } else {
        workDir = QDir::homePath();
    }
    const int boundedTimeout = qBound(100, timeoutMs > 0 ? timeoutMs : 30000, 120000);
    auto* proc = new QProcess(context);
    proc->setWorkingDirectory(workDir);

    struct State {
        QByteArray out, err;
        bool truncated = false;
        bool timedOut = false;
        bool finished = false;
        QElapsedTimer elapsed;
        std::function<void(QJsonObject)> cb;
        QString script, dir;
    };
    auto st = std::make_shared<State>();
    st->cb = std::move(callback);
    st->script = script;
    st->dir = workDir;
    st->elapsed.start();

    static constexpr int kMaxBytes = 65536;
    auto appendBounded = [](QByteArray& dst, const QByteArray& chunk, bool& truncated) {
        if (chunk.isEmpty()) return;
        const int room = kMaxBytes - dst.size();
        if (room <= 0) { truncated = true; return; }
        if (chunk.size() > room) {
            dst.append(chunk.left(room));
            truncated = true;
        } else {
            dst.append(chunk);
        }
    };

    QObject::connect(proc, &QProcess::readyReadStandardOutput, proc, [proc, st, appendBounded] {
        appendBounded(st->out, proc->readAllStandardOutput(), st->truncated);
    });
    QObject::connect(proc, &QProcess::readyReadStandardError, proc, [proc, st, appendBounded] {
        appendBounded(st->err, proc->readAllStandardError(), st->truncated);
    });

    auto* timer = new QTimer(proc);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, proc, [proc, st] {
        if (st->finished) return;
        st->timedOut = true;
#ifdef Q_OS_WIN
        const qint64 pid = proc->processId();
        if (pid > 0)
            QProcess::startDetached(QStringLiteral("taskkill.exe"), {QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"), QString::number(pid)});
#endif
        proc->kill();
    });

    auto deliver = [proc, timer, st](int exitCode, const QString& spawnError) {
        if (st->finished) return;
        st->finished = true;
        timer->stop();
        if (proc->bytesAvailable() > 0) {
            const auto rem = proc->readAllStandardOutput();
            if (st->out.size() < kMaxBytes) st->out.append(rem.left(kMaxBytes - st->out.size()));
            if (rem.size() > kMaxBytes - st->out.size()) st->truncated = true;
        }
        const auto remErr = proc->readAllStandardError();
        if (!remErr.isEmpty()) {
            if (st->err.size() < kMaxBytes) st->err.append(remErr.left(kMaxBytes - st->err.size()));
            if (remErr.size() > kMaxBytes - st->err.size()) st->truncated = true;
        }
        auto cb = std::move(st->cb);
        proc->deleteLater();
        if (!cb) return;
        if (!spawnError.isEmpty()) {
            cb({{QStringLiteral("error"), spawnError}});
            return;
        }
        cb({{QStringLiteral("ok"), true},
            {QStringLiteral("shell"), QStringLiteral("powershell")},
            {QStringLiteral("exitCode"), exitCode},
            {QStringLiteral("stdout"), decodeConsoleBytes(st->out)},
            {QStringLiteral("stderr"), decodeConsoleBytes(st->err)},
            {QStringLiteral("truncated"), st->truncated},
            {QStringLiteral("timedOut"), st->timedOut},
            {QStringLiteral("cwd"), st->dir},
            {QStringLiteral("command"), st->script},
            {QStringLiteral("elapsedMs"), qint64(st->elapsed.elapsed())}});
    };

    QObject::connect(proc, &QProcess::errorOccurred, proc, [deliver](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            deliver(-1, QStringLiteral("无法启动本机 powershell.exe 执行命令"));
    });
    QObject::connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), proc,
                     [deliver](int code, QProcess::ExitStatus) { deliver(code, {}); });

    timer->start(boundedTimeout);
#ifdef Q_OS_WIN
    // Ensure Windows PowerShell 5.1 resolves its own system modules (e.g., Microsoft.PowerShell.Utility / Get-FileHash)
    // even when SerialCtl was launched from a stripped or PowerShell-Core-polluted environment.
    QProcessEnvironment psEnv = QProcessEnvironment::systemEnvironment();
    QString systemRoot = psEnv.value(QStringLiteral("SystemRoot")).trimmed();
    if (systemRoot.isEmpty()) systemRoot = QStringLiteral("C:\\Windows");
    psEnv.insert(QStringLiteral("SystemRoot"), systemRoot);
    QString programFiles = psEnv.value(QStringLiteral("ProgramFiles")).trimmed();
    if (programFiles.isEmpty()) programFiles = QStringLiteral("C:\\Program Files");
    const QString psHome = QDir::toNativeSeparators(systemRoot + QStringLiteral("\\System32\\WindowsPowerShell\\v1.0"));
    const QString sys32 = QDir::toNativeSeparators(systemRoot + QStringLiteral("\\System32"));
    const QString sysModules = psHome + QStringLiteral("\\Modules");
    const QString pfModules = QDir::toNativeSeparators(programFiles + QStringLiteral("\\WindowsPowerShell\\Modules"));
    QStringList cleanModules;
    auto addModuleDir = [&](const QString& rawDir) {
        const QString dir = QDir::toNativeSeparators(rawDir.trimmed());
        if (dir.isEmpty() || dir.contains(QLatin1Char('%'))) return;
        const QString lower = dir.toLower();
        if (lower.contains(QStringLiteral("\\powershell\\6")) ||
            lower.contains(QStringLiteral("\\powershell\\7")) ||
            lower.contains(QStringLiteral("\\powershell\\8")) ||
            lower.contains(QStringLiteral("\\pwsh"))) return;
        for (const QString& existing : cleanModules) {
            if (existing.compare(dir, Qt::CaseInsensitive) == 0) return;
        }
        cleanModules.append(dir);
    };
    addModuleDir(sysModules);
    addModuleDir(pfModules);
    const QString userProfile = psEnv.value(QStringLiteral("USERPROFILE")).trimmed();
    if (!userProfile.isEmpty())
        addModuleDir(userProfile + QStringLiteral("\\Documents\\WindowsPowerShell\\Modules"));
    for (const QString& part : psEnv.value(QStringLiteral("PSModulePath")).split(QLatin1Char(';'), Qt::SkipEmptyParts))
        addModuleDir(part);
    psEnv.insert(QStringLiteral("PSModulePath"), cleanModules.join(QLatin1Char(';')));
    psEnv.remove(QStringLiteral("POWERSHELL_DISTRIBUTION_CHANNEL"));
    psEnv.remove(QStringLiteral("PSExecutionPolicyPreference"));
    QString curPath = psEnv.value(QStringLiteral("PATH"));
    if (!curPath.contains(psHome, Qt::CaseInsensitive))
        curPath = psHome + QLatin1Char(';') + curPath;
    if (!curPath.contains(sys32, Qt::CaseInsensitive))
        curPath = sys32 + QLatin1Char(';') + curPath;
    psEnv.insert(QStringLiteral("PATH"), curPath);
    proc->setProcessEnvironment(psEnv);

    // Win7 SP1 (PS 2.0) and Win10/11 (PS 5.1) compatible UTF-8 wrapper via UTF-16LE -EncodedCommand.
    QString wrapped = QStringLiteral(
        "try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8; "
        "$OutputEncoding = [System.Text.Encoding]::UTF8; "
        "$ProgressPreference = 'SilentlyContinue' } catch {};\n");
    if (script.contains(QStringLiteral("Get-FileHash"), Qt::CaseInsensitive)) {
        wrapped += QStringLiteral(
            "if (-not (Get-Command Get-FileHash -ErrorAction SilentlyContinue)) {\n"
            "  try { Import-Module (Join-Path $PSHOME 'Modules\\Microsoft.PowerShell.Utility') -ErrorAction SilentlyContinue } catch {}\n"
            "}\n"
            "if (-not (Get-Command Get-FileHash -ErrorAction SilentlyContinue)) {\n"
            "  function global:Get-FileHash {\n"
            "    param([Parameter(Position=0,ValueFromPipeline=$true)][string[]]$Path,[string[]]$LiteralPath,[string]$Algorithm='SHA256')\n"
            "    process {\n"
            "      $targets = @()\n"
            "      if ($LiteralPath) { foreach ($lp in $LiteralPath) { $targets += @(Resolve-Path -LiteralPath $lp -ErrorAction SilentlyContinue) } }\n"
            "      elseif ($Path) { foreach ($p in $Path) { $targets += @(Resolve-Path -Path $p -ErrorAction SilentlyContinue) } }\n"
            "      foreach ($rp in $targets) {\n"
            "        $alg = $Algorithm.ToUpperInvariant()\n"
            "        $ha = [System.Security.Cryptography.HashAlgorithm]::Create($alg)\n"
            "        $fs = [System.IO.File]::OpenRead($rp.ProviderPath)\n"
            "        try { $bytes = $ha.ComputeHash($fs) } finally { $fs.Dispose(); $ha.Dispose() }\n"
            "        $hex = ([System.BitConverter]::ToString($bytes) -replace '-','')\n"
            "        New-Object PSObject -Property @{ Algorithm=$alg; Hash=$hex; Path=$rp.ProviderPath }\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "}\n");
    }
    wrapped += script;
    QByteArray utf16le;
    utf16le.reserve(wrapped.size() * 2);
    for (QChar ch : wrapped) {
        const ushort u = ch.unicode();
        utf16le.append(char(u & 0xFF));
        utf16le.append(char((u >> 8) & 0xFF));
    }
    const QString encoded = QString::fromLatin1(utf16le.toBase64());
    const QString psFullPath = psHome + QStringLiteral("\\powershell.exe");
    const QString psProgram = QFileInfo::exists(psFullPath) ? psFullPath : QStringLiteral("powershell.exe");
    proc->start(psProgram,
                {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                 QStringLiteral("-InputFormat"), QStringLiteral("None"),
                 QStringLiteral("-OutputFormat"), QStringLiteral("Text"),
                 QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                 QStringLiteral("-EncodedCommand"), encoded});
#else
    proc->start(QStringLiteral("pwsh"), {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
                                         QStringLiteral("-Command"), script});
#endif
    return QPointer<QProcess>(proc);
}

} // namespace serialctl::qt

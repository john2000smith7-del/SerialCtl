#include "Notebook.h"
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QFileDialog>
#include <QProcess>
#include <QUuid>
#ifdef Q_OS_WIN
#include "CommandDocument.h"
#include <windows.h>
#endif

namespace serialctl::qt {

static bool validInterval(int value) {
    return value >= 1 && value <= 60000;
}

void Notebook::setDoubleClickRun(bool enabled) {
    if (doubleClickRun_ == enabled) return;
    doubleClickRun_ = enabled;
    saveOptions();
}

void Notebook::setInterval(int value) {
    if (!validInterval(value) || interval_ == value) return;
    interval_ = value;
    saveOptions();
}

void Notebook::saveOptions() {
    QSettings settings(QDir(directory_).filePath("qt-notebook.ini"), QSettings::IniFormat);
    settings.setValue("DoubleClickRun", doubleClickRun_);
    settings.setValue("IntervalMs", interval_);
    settings.sync();
    if (settings.status() != QSettings::NoError) report(tr("命令笔记选项未能保存"));
    emit optionsChanged();
}

Notebook::Notebook(const QString& directory) : directory_(directory) {
    QDir dir(directory);
    QSettings settings(dir.filePath("qt-notebook.ini"), QSettings::IniFormat);
    bool legacyDoubleClick = true;
    int legacyInterval = 500;
#ifdef Q_OS_WIN
    const auto legacyPath = QDir::toNativeSeparators(dir.absoluteFilePath("settings.ini")).toStdWString();
    legacyDoubleClick = GetPrivateProfileIntW(L"Commands", L"DoubleClickRun", 1, legacyPath.c_str()) != 0;
    legacyInterval = int(qBound(1u, static_cast<unsigned>(GetPrivateProfileIntW(
        L"Commands", L"IntervalMs", 500, legacyPath.c_str())), 60000u));
#endif
    doubleClickRun_ = settings.value("DoubleClickRun", legacyDoubleClick).toBool();
    const int interval = settings.value("IntervalMs", legacyInterval).toInt();
    if (validInterval(interval)) interval_ = interval;
    path_ = dir.filePath("command-notebook.txt");
    QString source = dir.exists("command-notebook.txt") ? path_ : dir.filePath("commands.txt");
    if (!dir.mkpath(".")) {
        report(tr("无法创建命令目录"));
        protectedPath_ = path_;
        return;
    }
    if (QFileInfo::exists(source)) {
        if (!document(source, text_, false)) {
            protectedPath_ = source;
            return;
        }
    } else {
        text_ = QStringLiteral("# 帮助\nhelp\n\n# 启动信息\nprintenv\nmmc list\n");
    }
    saved_ = text_;
    if (!dir.exists("command-notebook.txt") && !document(path_, text_, true))
        protectedPath_ = path_;
}

bool Notebook::report(const QString& message, bool success) {
    status_ = message;
    emit statusChanged();
    return success;
}

bool Notebook::document(const QString& path, QString& text, bool writing) {
    if (path.isEmpty()) return report(tr("请选择本地文件"));
    if (writing) {
        for (const QChar ch : text)
            if (ch.unicode() < 32 && ch != '\t' && ch != '\r' && ch != '\n')
                return report(tr("命令文本包含不支持的控制字符"));
        if (text.size() > 4194304 || text.toUtf8().size() + text.count('\n') > 4194304)
            return report(tr("命令文件不能超过 4 MB"));
    }
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    std::wstring value, error;
    if (writing) {
        if (!WriteCommandDocument(native, text.toStdWString(), error))
            return report(QString::fromStdWString(error));
    } else {
        if (!ReadCommandDocument(native, value, error)) return report(QString::fromStdWString(error));
        text = QString::fromStdWString(value);
    }
#else
    // Run the same Win32 document implementation under Wine in the Linux harness.
    QProcess helper;
    const QString runner = qEnvironmentVariable("SERIALCTL_WINE");
    const QString exe = QCoreApplication::applicationDirPath() + "/serialctl-document.exe";
    if (runner.isEmpty() || !QFileInfo::exists(exe)) return report(tr("缺少 Wine 命令文档组件"));
    helper.start(runner, {exe, writing ? "write" : "read",
                          "Z:" + QFileInfo(path).absoluteFilePath().replace('/', '\\')});
    if (!helper.waitForStarted()) return report(helper.errorString());
    if (writing) helper.write(text.toUtf8());
    helper.closeWriteChannel();
    if (!helper.waitForFinished() || helper.exitStatus() != QProcess::NormalExit)
        return report(tr("命令文档组件运行失败"));
    const auto value = QString::fromUtf8(helper.readAllStandardOutput());
    if (helper.exitCode()) return report(value.isEmpty() ? tr("命令文件操作失败") : value);
    if (!writing) text = value;
#endif
    if (!writing) text.replace("\r\n", "\n").replace('\r', '\n');
    return true;
}

void Notebook::edit(const QString& text) {
    if (text_ == text) return;
    text_ = text;
    emit changed();
}

bool Notebook::save() {
    if (!protectedPath_.isEmpty()) return report(tr("原文件已保护，请先导入有效文件"));
    if (!document(path_, text_, true)) return false;
    saved_ = text_;
    imported_ = false;
    name_ = tr("命令笔记.txt");
    emit changed();
    return report(tr("命令笔记已保存"), true);
}

QUrl Notebook::chooseFile(bool exporting) {
    QFileDialog dialog(nullptr, exporting ? tr("导出命令") : tr("导入命令"), directory_,
                       tr("命令文本 (*.txt);;所有文件 (*)"));
    if (exporting) {
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("txt");
        dialog.selectFile(tr("常用命令.txt"));
    } else dialog.setFileMode(QFileDialog::ExistingFile);
    if (!dialog.exec()) return {};
    const auto file = dialog.selectedFiles().first();
    directory_ = QFileInfo(file).absolutePath();
    return QUrl::fromLocalFile(file);
}

bool Notebook::loadFile(const QUrl& file) {
    QString value;
    if (!document(file.toLocalFile(), value, false)) return false;
    if (!protectedPath_.isEmpty()) {
        if (QFileInfo::exists(protectedPath_) &&
            !QFile::copy(protectedPath_, protectedPath_ + ".unreadable-" + QUuid::createUuid().toString() + ".bak"))
            return report(tr("原笔记备份失败，已保留当前内容"));
        protectedPath_.clear();
    }
    text_ = value;
    name_ = file.fileName();
    imported_ = true;
    emit changed();
    emit loaded();
    return report(tr("已导入命令，保存后写入本地笔记"), true);
}

bool Notebook::exportFile(const QUrl& file) {
    if (!protectedPath_.isEmpty() && (QFileInfo(file.toLocalFile()) == QFileInfo(protectedPath_) ||
                                      QFileInfo(file.toLocalFile()) == QFileInfo(path_)))
        return report(tr("无法覆盖受保护的命令文件"));
    if (!document(file.toLocalFile(), text_, true)) return false;
    return report(tr("命令笔记已导出"), true);
}

int Notebook::remarkColumn(const QString& line) const {
#ifdef Q_OS_WIN
    const std::wstring w = line.toStdWString();
    const size_t pos = FindCommandRemark(w);
    return pos == std::wstring_view::npos ? -1 : int(pos);
#else
    Q_UNUSED(line);
    return -1;
#endif
}

bool Notebook::lineRunnable(const QString& line) const {
#ifdef Q_OS_WIN
    const std::wstring w = line.toStdWString();
    return !CommandLineText(w, {0, w.size(), w.size()}).empty();
#else
    return !line.trimmed().isEmpty();
#endif
}
}

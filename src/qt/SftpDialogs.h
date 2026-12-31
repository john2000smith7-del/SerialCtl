#pragma once
#include <QFileDialog>
#include <QGuiApplication>
#include <QClipboard>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>
#include <QVariantMap>

class SftpDialogs : public QObject {
    Q_OBJECT
    static QString native(const QFileInfo& info) {
#ifdef Q_OS_WIN
        return QDir::toNativeSeparators(info.absoluteFilePath());
#else
        return "Z:" + info.absoluteFilePath().replace('/', '\\');
#endif
    }

    // Remote names become local paths only after Windows component validation.
    static bool validName(const QString& name) {
        static const QRegularExpression invalid(
            QStringLiteral(R"([<>:\x22/\\|?*\x00-\x1f]|[. ]$|^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]) *(\.|$))"),
            QRegularExpression::CaseInsensitiveOption);
        return !name.isEmpty() && !invalid.match(name).hasMatch();
    }

    void skipped(int count) {
        if (count) QMessageBox::information(nullptr, tr("SFTP 文件操作"),
            tr("已跳过 %1 个文件夹、无效路径或同名项目。").arg(count));
    }

public:
    Q_INVOKABLE void copyRemotePaths(const QStringList& paths) {
        if (!paths.isEmpty()) QGuiApplication::clipboard()->setText(paths.join("\r\n"));
    }
    Q_INVOKABLE QString gitDirectory() {
        return QFileDialog::getExistingDirectory(nullptr,tr("选择本地 Git 工作区（仅预览）"));
    }
    Q_INVOKABLE QString auditPath() {
        return QFileDialog::getSaveFileName(nullptr,tr("导出操作日志"),"serialctl-operations-audit.jsonl","JSON Lines (*.jsonl)");
    }
    Q_INVOKABLE QString diagnosticsPath() {
        return QFileDialog::getSaveFileName(nullptr, tr("保存网络连接诊断"),
            "SerialCtl-network-diagnostics.json", tr("JSON 文件 (*.json)"));
    }
    Q_INVOKABLE QString petPackDirectory() {
        return QFileDialog::getExistingDirectory(nullptr, tr("选择宠物资源文件夹（含清单 JSON 或 PNG 图片）"));
    }
    Q_INVOKABLE QStringList petPackImages() {
        return QFileDialog::getOpenFileNames(nullptr, tr("选择宠物 PNG 图片"), {}, tr("PNG 图片 (*.png)"));
    }

    Q_INVOKABLE QString serialFile(bool receive) {
        if (!receive) return QFileDialog::getOpenFileName(nullptr, tr("选择发送文件"));
        const auto path = QFileDialog::getSaveFileName(nullptr, tr("选择新的接收文件"), {}, {}, nullptr,
                                                       QFileDialog::DontConfirmOverwrite);
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            QMessageBox::information(nullptr, tr("串口文件传输"), tr("文件已存在，请选择新的文件名。"));
            return {};
        }
        return path;
    }

    Q_INVOKABLE QVariantList uploads(const QVariantList& urls, const QStringList& existing,
                                     const QString& destination) {
        QStringList paths;
        for (const auto& value : urls) paths.append(value.toUrl().toLocalFile());
        if (urls.isEmpty()) paths = QFileDialog::getOpenFileNames(nullptr, tr("上传文件"));
        QVariantList items;
        QSet<QString> seen;
        int rejected = 0;
        for (const auto& path : paths) {
            const QFileInfo info(path);
            const auto name = info.fileName();
            if (!info.isFile() || !info.isReadable() || seen.contains(name)) { ++rejected; continue; }
            const bool replace = existing.contains(name);
            if (replace && !confirm(tr("覆盖远端同名文件？"), destination + "/" + name)) continue;
            seen.insert(name);
            items.append(QVariantMap{{"name",name},{"local",native(info)},{"replace",replace}});
        }
        skipped(rejected);
        return items;
    }

    Q_INVOKABLE QVariantList downloads(const QStringList& names) {
        QVariantList items;
        if (names.isEmpty()) return items;
        QString directory;
        if (names.size() > 1) {
            directory = QFileDialog::getExistingDirectory(nullptr, tr("选择下载目录"));
            if (directory.isEmpty()) return items;
        }
        int rejected = 0;
        QSet<QString> seen;
        for (const auto& name : names) {
            QString path;
            if (names.size() == 1) {
                path = QFileDialog::getSaveFileName(nullptr, tr("下载文件"),
                    validName(name) ? name : QString(), {}, nullptr, QFileDialog::DontConfirmOverwrite);
                if (path.isEmpty()) return {};
            } else {
                if (!validName(name) || seen.contains(name.toCaseFolded())) { ++rejected; continue; }
                seen.insert(name.toCaseFolded());
                path = QDir(directory).filePath(name);
            }
            const QFileInfo info(path);
            if (info.isSymLink() || info.isDir()) { ++rejected; continue; }
            const bool replace = info.exists();
            if (replace && !confirm(tr("覆盖本地文件？"), path)) continue;
            items.append(QVariantMap{{"name",name},{"local",native(info)},{"replace",replace}});
        }
        skipped(rejected);
        return items;
    }

    Q_INVOKABLE bool confirm(const QString& question, const QString& detail) {
        QMessageBox dialog(QMessageBox::Warning, tr("SFTP 文件操作"), question + "\n" + detail,
                           QMessageBox::Yes | QMessageBox::No);
        dialog.setTextFormat(Qt::PlainText);
        dialog.setDefaultButton(QMessageBox::No);
        return dialog.exec() == QMessageBox::Yes;
    }
};

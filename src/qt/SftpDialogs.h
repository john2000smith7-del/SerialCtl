#pragma once
#include <QFileDialog>
#include <QMessageBox>
#include <QVariantMap>

class SftpDialogs : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE QVariantMap choose(bool upload, const QString& remoteName) {
        const auto path = upload ? QFileDialog::getOpenFileName(nullptr, tr("上传文件"))
            : QFileDialog::getSaveFileName(nullptr, tr("下载文件"),
                QFileInfo(remoteName).fileName(), {}, nullptr, QFileDialog::DontConfirmOverwrite);
        if (path.isEmpty()) return {};
        const QFileInfo info(path);
        const bool replace = !upload && info.exists();
        if (replace && !confirm(tr("覆盖本地文件？"), path)) return {};
#ifdef Q_OS_WIN
        const auto local = QDir::toNativeSeparators(info.absoluteFilePath());
#else
        const auto local = "Z:" + info.absoluteFilePath().replace('/', '\\');
#endif
        return {{"local",local},{"name",info.fileName()},{"replace",replace}};
    }

    Q_INVOKABLE bool confirm(const QString& question, const QString& detail) {
        QMessageBox dialog(QMessageBox::Warning, tr("SFTP 文件操作"), question + "\n" + detail,
                           QMessageBox::Yes | QMessageBox::No);
        dialog.setTextFormat(Qt::PlainText);
        dialog.setDefaultButton(QMessageBox::No);
        return dialog.exec() == QMessageBox::Yes;
    }
};

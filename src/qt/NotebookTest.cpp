#include "Notebook.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#define CHECK(condition) do { if (!(condition)) { qCritical() << "Failed at line" << __LINE__ << #condition; return 1; } } while (false)

static bool write(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

static QByteArray read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    using serialctl::qt::Notebook;
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString path = dir.filePath("command-notebook.txt");
    const auto input = QUrl::fromLocalFile(dir.filePath("中文 demo.txt"));
    const auto output = QUrl::fromLocalFile(dir.filePath("copy.txt"));
    const QString legacy = dir.filePath("commands.txt");
    CHECK(write(legacy, "help\r\n"));
    Notebook notes(dir.path());
    CHECK(notes.text() == "help\n" && !notes.dirty());
    CHECK(read(path) == "help\r\n");
    CHECK(notes.interval() == 500 && notes.doubleClickRun());
    notes.setInterval(1500);
    notes.setInterval(0);
    notes.setDoubleClickRun(false);
    Notebook optionsCheck(dir.path());
    CHECK(optionsCheck.interval() == 1500 && !optionsCheck.doubleClickRun() && !notes.dirty());
    notes.edit("pending");
    CHECK(notes.dirty());
    for (const auto& bad : {QByteArray("a\0b", 3), QByteArray("\xff"), QByteArray("\x03"), QByteArray(4194305, 'x')}) {
        CHECK(write(input.toLocalFile(), bad));
        CHECK(!notes.loadFile(input));
        CHECK(notes.text() == "pending" && notes.dirty());
    }
    CHECK(write(input.toLocalFile(), "\xef\xbb\xbf# 测试\rhelp\n"));
    CHECK(notes.loadFile(input));
    CHECK(notes.dirty() && notes.text() == "# 测试\nhelp\n");
    CHECK(notes.exportFile(output));
    CHECK(read(output.toLocalFile()) == "# 测试\r\nhelp\r\n" && notes.dirty());
    CHECK(read(path) == "help\r\n");
    CHECK(notes.save() && !notes.dirty());
    CHECK(read(legacy) == "help\r\n");
    Notebook reopened(dir.path());
    CHECK(reopened.text() == notes.text());
    reopened.edit(QString(2100000, '\n'));
    CHECK(!reopened.save() && read(path) == read(output.toLocalFile()));
    CHECK(write(path, "\xff"));
    Notebook protectedNotes(dir.path());
    CHECK(!protectedNotes.save() && !protectedNotes.exportFile(QUrl::fromLocalFile(path)));
    CHECK(protectedNotes.loadFile(input) && protectedNotes.save());
    auto backups = QDir(dir.path()).entryList({"*.bak"}, QDir::Files);
    CHECK(backups.size() == 1 && read(dir.filePath(backups.first())) == "\xff");
    CHECK(read(path) == read(output.toLocalFile()));
    return 0;
}

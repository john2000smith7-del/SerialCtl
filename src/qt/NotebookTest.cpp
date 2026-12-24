#include "Notebook.h"
#include "LegacyUiPreferences.h"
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
#ifdef Q_OS_WIN
    QTemporaryDir profile;
    CHECK(profile.isValid());
    const auto win32 = profile.filePath("settings.ini");
    const QByteArray preferences("[Commands]\r\nDoubleClickRun=0\r\nIntervalMs=2375\r\n"
        "[Theme]\r\nMode=0\r\n[Terminal]\r\nTimestamp=0\r\n"
        "[Layout]\r\nSavedDpi=120\r\nRightPanelWidth=500\r\nLeftPanelCollapsed=1\r\n"
        "AiMonitorRatio=650\r\nAiMonitorCollapsed=1\r\n");
    CHECK(write(win32, preferences));
    CHECK(write(profile.filePath("command-notebook.txt"), "echo old notebook\r\n"));
    Notebook migrated(profile.path());
    CHECK(!migrated.doubleClickRun() && migrated.interval()==2375 && !migrated.dirty());
    CHECK(migrated.text()=="echo old notebook\n");
    CHECK(!QFile::exists(profile.filePath("qt-notebook.ini")));
    const auto ui=serialctl::qt::legacyUiPreferences(profile.path());
    CHECK(ui["themeMode"].toInt()==2 && !ui["timestamps"].toBool());
    CHECK(ui["preferredWidth"].toInt()==400 && ui["leftCollapsed"].toBool());
    CHECK(ui["aiRatio"].toDouble()==0.65 && ui["aiCollapsed"].toBool());
    migrated.setInterval(1500);
    migrated.setDoubleClickRun(true);
    Notebook preferred(profile.path());
    CHECK(preferred.interval()==1500 && preferred.doubleClickRun());
    CHECK(read(win32)==preferences && read(profile.filePath("command-notebook.txt"))=="echo old notebook\r\n");
    CHECK(preferred.remarkColumn("# 帮助") == 0 && !preferred.lineRunnable("# 帮助"));
    CHECK(preferred.remarkColumn("printenv //sss") == 9 && preferred.lineRunnable("printenv //sss"));
    CHECK(preferred.remarkColumn("ls //sss") == 3 && preferred.lineRunnable("ls //sss"));
    CHECK(preferred.remarkColumn("//172.20.160.1:7892") == -1 && preferred.lineRunnable("//172.20.160.1:7892"));
    CHECK(preferred.remarkColumn("/run/user/1000") == -1 && preferred.lineRunnable("/run/user/1000"));
    CHECK(preferred.remarkColumn("//172.20.160.1:7892 // 代理") == 20 && preferred.lineRunnable("//172.20.160.1:7892 // 代理"));
    CHECK(preferred.remarkColumn("curl http://172.20.160.1:7892/api") == -1 && preferred.lineRunnable("curl http://172.20.160.1:7892/api"));
    CHECK(preferred.remarkColumn("// 备注") == 0 && !preferred.lineRunnable("// 备注"));
#endif
    return 0;
}

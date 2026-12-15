#include "GitChanges.h"
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <QDebug>

using serialctl::qt::GitChanges;

static bool waitFor(GitChanges& changes) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (changes.busy() && elapsed.elapsed()<28000) {
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    return !changes.busy();
}

#define CHECK(x) do { if (!(x)) { qCritical()<<__LINE__<<#x<<changes.notice(); return 1; } } while(false)
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir repo;
    GitChanges changes;
    CHECK(repo.isValid());
    auto git=[&](QStringList args) {
        QProcess p;
        p.setWorkingDirectory(repo.path());
        p.start("git",args);
        return p.waitForFinished(10000) && p.exitStatus()==QProcess::NormalExit && !p.exitCode();
    };
    auto write=[&](QString name,QByteArray data) {
        QFile f(repo.filePath(name));
        return f.open(QIODevice::WriteOnly|QIODevice::Append) && f.write(data)==data.size();
    };
    CHECK(git({"init","-q"}));
    CHECK(write("notes.txt","initial\n") && git({"add","notes.txt"}));
    CHECK(git({"-c","user.name=QtTest","-c","user.email=test@example.org","-c","commit.gpgSign=false",
               "commit","-qm","First revision"}));
    changes.query(repo.path(),false,{});
    CHECK(waitFor(changes));
    if (changes.notice().contains(QStringLiteral("未找到 Git"))) return 77;
    CHECK(changes.entries().isEmpty() && changes.notice().contains(QStringLiteral("干净")));
    CHECK(write("notes.txt","stage\n") && git({"add","notes.txt"}) && write("notes.txt","edit\n"));
    const auto name=QStringLiteral("说明 文件.txt");
    CHECK(write(name,"new\n"));
    changes.query(repo.path(),false,{});
    CHECK(waitFor(changes) && changes.entries().size()==3);
    for (const auto& item : changes.entries()) {
        const auto id=item.toMap()["id"].toString();
        changes.query(repo.path(),false,id);
        CHECK(waitFor(changes) && changes.preview()==id);
        QString diff;
        for (const auto& r : changes.entries())
            if (r.toMap()["id"]==id) diff=r.toMap()["diff"].toString();
        if (id.startsWith("git:1:")) CHECK(diff.contains("+stage") && !diff.contains("+edit"));
        else if (id.startsWith("git:2:")) CHECK(diff.contains("+edit") && !diff.contains("+stage"));
        else CHECK(id.endsWith(name) && diff.contains("+new"));
    }
    changes.query(repo.path(),false,{});
    changes.query(repo.path(),true,{});
    CHECK(waitFor(changes) && changes.entries().size()==1);
    const auto history=changes.entries().first().toMap();
    CHECK(history["detail"].toString().contains("First revision"));
    CHECK(history["diff"].toString().contains("+initial"));
    changes.query(repo.path(),false,{});
    changes.clear();
    CHECK(!changes.busy() && changes.entries().isEmpty() && changes.preview().isEmpty());
    qInfo()<<"PASS Git clean, staged, unstaged, untracked Unicode, commit preview and scope cancellation";
}

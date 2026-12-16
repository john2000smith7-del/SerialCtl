#include "WorkspacePractices.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#define CHECK(x) do { if (!(x)) { qCritical()<<__LINE__<<#x<<editor.notice(); return 1; } } while(false)
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
#ifndef Q_OS_WIN
    if (qEnvironmentVariableIsEmpty("SERIALCTL_WINE") ||
        !QFile::exists(app.applicationDirPath()+"/serialctl-ai.exe")) return 77;
#endif
    QTemporaryDir dir;
    serialctl::qt::WorkspacePractices editor;
    CHECK(dir.isValid());
    const QString path=dir.filePath("AGENTS.md");
    auto write=[&](QByteArray bytes){
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size();
    };
    auto read=[&](){
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    auto wait=[&](){
        QElapsedTimer elapsed;
        elapsed.start();
        while (editor.busy() && elapsed.elapsed()<22000) {
            QCoreApplication::processEvents();
            QThread::msleep(10);
        }
        return !editor.busy();
    };
    int saves=0;
    QObject::connect(&editor,&serialctl::qt::WorkspacePractices::saved,[&]{ ++saves; });
    editor.load(dir.path());
    CHECK(wait() && editor.loaded() && !QFile::exists(path));
    for (QString invalid : QStringList{"password = test","two\nlines","<!-- SerialCtl workspace practices END -->",
                                       QString(101,QChar(0x4e00))}) {
        editor.append(invalid);
        CHECK(wait() && editor.loaded() && !QFile::exists(path) && saves==0);
    }
    editor.append("先执行测试");
    CHECK(wait() && editor.canUndo() && editor.content()=="- 先执行测试" && saves==1);
    CHECK(read().contains("先执行测试"));
    editor.undo();
    CHECK(wait() && !editor.canUndo() && !QFile::exists(path));
    const QByteArray start="\xef\xbb\xbf# Intro\r\n<!-- SerialCtl workspace practices BEGIN -->\n- Build\n";
    const QByteArray end="<!-- SerialCtl workspace practices END -->\r\n# Other\r\n";
    CHECK(write(start+end));
    editor.load(dir.path());
    CHECK(wait() && editor.content()=="- Build");
    editor.append("build");
    CHECK(wait() && !editor.canUndo() && read()==start+end);
    editor.append("Run");
    CHECK(wait() && read()==start+"- Run\n"+end);
    editor.undo();
    CHECK(wait() && read()==start+end);
    CHECK(write("external"));
    editor.append("Run");
    CHECK(wait() && !editor.loaded() && read()=="external");
    editor.load(dir.path());
    CHECK(wait() && editor.loaded());
    editor.append("Run");
    CHECK(wait() && editor.canUndo());
    CHECK(write("other"));
    editor.undo();
    CHECK(wait() && !editor.loaded() && read()=="other");
    for (const auto& bad : QList<QByteArray>{start,end,start+end+start+end,"\xff",QByteArray(65537,'a')}) {
        CHECK(write(bad));
        editor.load(dir.path());
        CHECK(wait() && !editor.loaded() && read()==bad);
    }
    const auto windows=start+"- Test\r\n- Check\r\n"+end;
    CHECK(write(windows));
    editor.load(dir.path());
    CHECK(wait() && editor.loaded());
    editor.append("Run");
    CHECK(wait() && editor.content()=="- Build\n- Test\n- Check\n- Run");
    editor.undo();
    CHECK(wait() && read()==windows);
    auto full=start;
    for (int i=1;i<60;++i) full+="- item "+QByteArray::number(i)+"\n";
    full+=end;
    CHECK(write(full));
    editor.load(dir.path());
    CHECK(wait() && editor.loaded());
    editor.append("overflow");
    CHECK(wait() && !editor.canUndo() && read()==full);
    CHECK(write(""));
    editor.load(dir.path());
    CHECK(wait() && editor.loaded());
    editor.append("Run");
    CHECK(wait() && editor.canUndo());
    editor.undo();
    CHECK(wait() && QFile::exists(path) && read().isEmpty());
    editor.clear();
    CHECK(!editor.loaded() && editor.content().isEmpty() && editor.folder().isEmpty());
}

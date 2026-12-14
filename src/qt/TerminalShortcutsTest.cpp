#include "TerminalShortcuts.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QDebug>

using Keys = serialctl::qt::TerminalShortcuts;
#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const auto path = dir.filePath("keys.ini");
    {
        QSettings settings(path, QSettings::IniFormat);
        Keys keys(settings);
        CHECK(keys.labels() == keys.defaults() && keys.serialF2());
        CHECK(keys.action(Qt::Key_A, Qt::CTRL | Qt::SHIFT)==Keys::Quote);
        QStringList previous=keys.defaults().mid(0,Keys::Quote);
        previous[Keys::Save]="F9";
        settings.setValue("terminal/shortcuts",previous);
        Keys upgraded(settings);
        CHECK(upgraded.action(Qt::Key_F9,0)==Keys::Save && upgraded.action(Qt::Key_A,Qt::CTRL|Qt::SHIFT)==Keys::Quote);
        CHECK(keys.action(Qt::Key_Insert, Qt::SHIFT) == Keys::Alternate);
        CHECK(keys.action(Qt::Key_C, Qt::CTRL | Qt::SHIFT) == Keys::Clear);
        CHECK(keys.action(Qt::Key_C, Qt::CTRL) == Keys::Copy);
        CHECK(keys.labelFor(Qt::Key_Return, Qt::CTRL) == keys.labelFor(Qt::Key_Enter, Qt::CTRL | Qt::KeypadModifier));
        CHECK(keys.labelFor(Qt::Key_F2, 0).isEmpty());
        CHECK(keys.labelFor(Qt::Key_F10, Qt::SHIFT).isEmpty());
        CHECK(keys.action(Qt::Key_F6,Qt::CTRL)==Keys::NextPane);
        CHECK(keys.action(Qt::Key_F6,Qt::CTRL|Qt::SHIFT,Keys::Editor)==Keys::PreviousPane);
        CHECK(keys.action(Qt::Key_O,Qt::CTRL,Keys::Editor)==Keys::ImportNotes);
        CHECK(keys.action(Qt::Key_O,Qt::CTRL)==Keys::Open);
        CHECK(keys.action(Qt::Key_Delete,0,Keys::Sftp)==Keys::SftpDelete);
        CHECK(keys.action(Qt::Key_Delete,0)==Keys::Native);
        CHECK(keys.action(Qt::Key_Return,Qt::CTRL,Keys::Editor)==Keys::Run);
        CHECK(keys.action(Qt::Key_L,Qt::CTRL,Keys::Sftp)==Keys::SftpPath);
        auto draft=keys.defaults();
        draft[Keys::ImportNotes]=draft[Keys::Save];
        CHECK(!keys.apply(draft,true));
        draft[Keys::ImportNotes]=draft[Keys::Find];
        CHECK(keys.apply(draft,true));
        CHECK(keys.action(Qt::Key_F,Qt::CTRL,Keys::Editor)==Keys::ImportNotes);
        CHECK(keys.action(Qt::Key_O,Qt::CTRL,Keys::Editor)==Keys::Suppress);
        draft[Keys::NextPane]=draft[Keys::SftpPath];
        CHECK(!keys.apply(draft,true));
        CHECK(keys.apply(keys.defaults(),true));
        CHECK(keys.labelFor(Qt::Key_P, Qt::CTRL | Qt::ALT).isEmpty());
        CHECK(keys.labelFor(Qt::Key_A, 0).isEmpty());
        auto labels = keys.labels();
        labels[Keys::Find] = labels[Keys::Save];
        CHECK(!keys.apply(labels, false) && keys.serialF2());
        labels[Keys::Find] = "Ctrl+P, Ctrl+T";
        CHECK(!keys.apply(labels, false));
        labels[Keys::Find] = "F8";
        labels[Keys::Paste].clear();
        labels[Keys::Alternate].clear();
        labels[Keys::Quote]="F7";
        CHECK(keys.apply(labels, false));
    }
    QSettings settings(path, QSettings::IniFormat);
    Keys restored(settings);
    CHECK(!restored.serialF2() && restored.isFind(Qt::Key_F8, 0));
    CHECK(restored.action(Qt::Key_F7,0)==Keys::Quote && restored.action(Qt::Key_A,Qt::CTRL|Qt::SHIFT)==Keys::Suppress);
    CHECK(restored.action(Qt::Key_F, Qt::CTRL) == Keys::Suppress);
    CHECK(restored.action(Qt::Key_V, Qt::CTRL | Qt::SHIFT) == Keys::Suppress);
    CHECK(restored.action(Qt::Key_Insert, Qt::SHIFT) == Keys::Suppress);
    CHECK(restored.apply(restored.defaults(), true));
    CHECK(restored.isFind(Qt::Key_F, Qt::CTRL) && restored.serialF2());
    settings.setValue("terminal/shortcuts", QStringList{"broken"});
    CHECK(Keys(settings).labels() == restored.defaults());
    return 0;
}

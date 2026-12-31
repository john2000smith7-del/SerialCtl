#pragma once
#include <QObject>
#include <QKeySequence>
#include <QSettings>
#include <QSet>

namespace serialctl::qt {

// Preserve the first nine indices from earlier Qt profiles.
class TerminalShortcuts : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList labels READ labels NOTIFY changed)
    Q_PROPERTY(bool serialF2 READ serialF2 NOTIFY changed)
public:
    enum Action { Find, Save, Open, Clear, Timestamp, Copy, Paste, Alternate, Quote,
                  ImportNotes, SelectAll, Run, PasteEditor, Cut, Undo, Redo,
                  NextPane, PreviousPane, SftpPath, SftpDelete, Count, Suppress, Native };
    Q_ENUM(Action)
    enum Scope { Terminal=1, Editor=2, Sftp=4, All=15 };
    Q_ENUM(Scope)
    explicit TerminalShortcuts(QSettings& settings) : settings_(settings) {
        auto saved = settings.value("terminal/shortcuts").toStringList();
        if (saved.size()==Quote || saved.size()==ImportNotes) {
            const auto standard=defaults();
            while (saved.size()<Count) {
                auto label=standard.at(saved.size());
                if (conflict(saved,saved.size(),label)>=0) label.clear();
                saved.append(label);
            }
        }
        setBindings(valid(saved) ? saved : defaults());
        serialF2_ = settings.value("terminal/serialF2", true).toBool();
    }

    Q_INVOKABLE QStringList defaults() const {
        return {"Ctrl+F", "Ctrl+S", "Ctrl+O", "Ctrl+Shift+C", "Ctrl+Shift+T",
                "Ctrl+C", "Ctrl+Shift+V", "Shift+Ins", "Ctrl+Shift+A",
                "Ctrl+O","Ctrl+A","Ctrl+Return","Ctrl+V","Ctrl+X","Ctrl+Z","Ctrl+Y",
                "Ctrl+F6","Ctrl+Shift+F6","Ctrl+L","Del"};
    }
    QStringList labels() const { return labels_; }
    bool serialF2() const { return serialF2_; }

    Q_INVOKABLE QString labelFor(int key, int modifiers) const {
        const int value = chord(key, modifiers);
        return allowed(value) ? QKeySequence(value).toString(QKeySequence::PortableText) : QString();
    }
    Q_INVOKABLE bool isFind(int key, int modifiers) const {
        return action(key, modifiers) == Find;
    }
    Q_INVOKABLE bool apply(const QStringList& labels, bool serialF2) {
        if (!valid(labels)) return false;
        settings_.setValue("terminal/shortcuts", labels);
        settings_.setValue("terminal/serialF2", serialF2);
        settings_.sync();
        if (settings_.status() != QSettings::NoError) return false;
        setBindings(labels);
        serialF2_ = serialF2;
        emit changed();
        return true;
    }
    Q_INVOKABLE int conflict(const QStringList& list,int index,const QString& label) const {
        if (index<0 || index>=Count || label.isEmpty()) return -1;
        const auto key=QKeySequence::fromString(label,QKeySequence::PortableText);
        for (int i=0;i<list.size() && i<Count;++i) {
            if (i!=index && (scope(i)&scope(index)) &&
                key==QKeySequence::fromString(list[i],QKeySequence::PortableText)) return i;
        }
        return -1;
    }
    Q_INVOKABLE int scopedAction(int key,int modifiers,int area) const {
        return action(key,modifiers,area);
    }
    Action action(int key, int modifiers, int area=Terminal) const {
        const int value = chord(key, modifiers);
        if (!value) return Native;
        for (int i=0;i<Count;++i)
            if (keys_[i]==value && (scope(i)&area)) return static_cast<Action>(i);
        if (area!=Terminal) {
            for (int i=0;i<Count;++i)
                if (standard_[i]==value && (scope(i)&area)) return Suppress;
            return Native;
        }
        // Do not forward displaced copy, paste or find bindings to the device.
        if (value == (Qt::CTRL | Qt::SHIFT | Qt::Key_A) || value == (Qt::CTRL | Qt::Key_C) || value == (Qt::CTRL | Qt::Key_F) ||
            value == (Qt::CTRL | Qt::SHIFT | Qt::Key_V) || value == (Qt::SHIFT | Qt::Key_Insert))
            return Suppress;
        return Native;
    }

signals:
    void changed();

private:
    static int chord(int key, int modifiers) {
        if (key == Qt::Key_Enter) key = Qt::Key_Return;
        return key | (modifiers & ~int(Qt::KeypadModifier));
    }
    static bool allowed(int value) {
        const int mods = value & Qt::KeyboardModifierMask;
        const int key = value & ~Qt::KeyboardModifierMask;
        if (mods & ~(Qt::CTRL | Qt::SHIFT)) return false;
        if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
            return key != Qt::Key_F2 && !(key == Qt::Key_F10 && (mods & Qt::SHIFT));
        if (value == Qt::Key_Delete || value == (Qt::SHIFT | Qt::Key_Insert)) return true;
        if (!(mods & Qt::CTRL) || key == Qt::Key_B || key == Qt::Key_I || key == Qt::Key_U) return false;
        return (key >= Qt::Key_A && key <= Qt::Key_Z) ||
               (key >= Qt::Key_0 && key <= Qt::Key_9) || key == Qt::Key_Return;
    }
    static int scope(int i) {
        if (i==Save || i==Copy) return Terminal|Editor;
        if (i<ImportNotes) return Terminal;
        if (i<NextPane) return Editor;
        return i<SftpPath ? All : Sftp;
    }
    bool valid(const QStringList& labels) const {
        if (labels.size()!=Count) return false;
        for (int i=0;i<Count;++i) {
            const auto& label=labels[i];
            if (label.isEmpty()) continue;
            const auto key=QKeySequence::fromString(label,QKeySequence::PortableText);
            if (key.count()!=1 || !allowed(key[0]) || conflict(labels,i,label)>=0) return false;
        }
        return true;
    }
    void setBindings(const QStringList& labels) {
        labels_ = labels;
        keys_.clear();
        standard_.clear();
        for (const auto& label:defaults())
            standard_.append(QKeySequence::fromString(label,QKeySequence::PortableText)[0]);
        for (const auto& label : labels)
            keys_.append(label.isEmpty() ? 0 : QKeySequence::fromString(label, QKeySequence::PortableText)[0]);
    }
    QSettings& settings_;
    QStringList labels_;
    QList<int> keys_,standard_;
    bool serialF2_ = true;
};
}

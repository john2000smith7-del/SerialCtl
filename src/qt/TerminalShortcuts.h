#pragma once
#include <QObject>
#include <QKeySequence>
#include <QSettings>
#include <QSet>

namespace serialctl::qt {

// Terminal focus only. Notebook and SFTP shortcuts have independent scopes.
class TerminalShortcuts : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList labels READ labels NOTIFY changed)
    Q_PROPERTY(bool serialF2 READ serialF2 NOTIFY changed)
public:
    enum Action { Find, Save, Open, Clear, Timestamp, Copy, Paste, Alternate, Quote, Count, Suppress, Native };
    explicit TerminalShortcuts(QSettings& settings) : settings_(settings) {
        auto saved = settings.value("terminal/shortcuts").toStringList();
        if (saved.size()==Quote) saved.append(defaults().at(Quote));
        setBindings(valid(saved) ? saved : defaults());
        serialF2_ = settings.value("terminal/serialF2", true).toBool();
    }

    Q_INVOKABLE QStringList defaults() const {
        return {"Ctrl+F", "Ctrl+S", "Ctrl+O", "Ctrl+Shift+C", "Ctrl+Shift+T",
                "Ctrl+C", "Ctrl+Shift+V", "Shift+Ins", "Ctrl+Shift+A"};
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
    Action action(int key, int modifiers) const {
        const int value = chord(key, modifiers);
        if (!value) return Native;
        const int index = keys_.indexOf(value);
        if (index >= 0) return static_cast<Action>(index);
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
            return key != Qt::Key_F2 && !(key == Qt::Key_F10 && (mods & Qt::SHIFT)) &&
                   !(key == Qt::Key_F6 && (mods & Qt::CTRL));
        if (value == Qt::Key_Delete || value == (Qt::SHIFT | Qt::Key_Insert)) return true;
        if (!(mods & Qt::CTRL) || key == Qt::Key_B || key == Qt::Key_I || key == Qt::Key_U) return false;
        return (key >= Qt::Key_A && key <= Qt::Key_Z) ||
               (key >= Qt::Key_0 && key <= Qt::Key_9) || key == Qt::Key_Return;
    }
    static bool valid(const QStringList& labels) {
        if (labels.size() != Count) return false;
        QSet<int> seen;
        for (const auto& label : labels) {
            if (label.isEmpty()) continue;
            const auto key = QKeySequence::fromString(label, QKeySequence::PortableText);
            if (key.count() != 1 || !allowed(key[0]) || seen.contains(key[0])) return false;
            seen.insert(key[0]);
        }
        return true;
    }
    void setBindings(const QStringList& labels) {
        labels_ = labels;
        keys_.clear();
        for (const auto& label : labels)
            keys_.append(label.isEmpty() ? 0 : QKeySequence::fromString(label, QKeySequence::PortableText)[0]);
    }
    QSettings& settings_;
    QStringList labels_;
    QList<int> keys_;
    bool serialF2_ = true;
};
}

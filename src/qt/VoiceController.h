#pragma once

#include "AiVoiceInput.h"
#include <QObject>
#include <QPointer>
#include <QTimer>

namespace serialctl::qt {
class VoiceController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* owner READ owner NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool recording READ recording NOTIFY changed)
    Q_PROPERTY(QString preview READ preview NOTIFY changed)

    ai::VoiceInput input_;
    QPointer<QObject> owner_;
    QTimer poll_;
    bool recording_=false;
    QString preview_;

public:
    VoiceController() {
        poll_.setInterval(80);
        connect(&poll_,&QTimer::timeout,this,[this] {
            if (!owner_) input_.Cancel();
            if (auto result=input_.TakeResult()) {
                QPointer<QObject> target=owner_;
                owner_.clear(); recording_=false; preview_.clear(); poll_.stop();
                emit changed();
                if (target) emit completed(target,QString::fromStdWString(result->text),QString::fromStdWString(result->error));
            } else {
                const bool next=input_.Status()==ai::VoiceInput::State::Recording;
                bool updated=next!=recording_;
                recording_=next;
                if (recording_ && owner_) {
                    if (auto preview=input_.TakePreview()) {
                        const auto text=QString::fromStdWString(*preview).simplified().left(512);
                        if (text!=preview_) { preview_=text; updated=true; }
                    }
                } else if (!preview_.isEmpty()) { preview_.clear(); updated=true; }
                if (updated) emit changed();
            }
        });
    }
    QObject* owner() const { return owner_; }
    bool busy() const { return poll_.isActive(); }
    bool recording() const { return recording_; }
    QString preview() const { return preview_; }
    Q_INVOKABLE void toggle(QObject* owner) {
        if (!owner) return;
        if (busy()) {
            if (owner_!=owner) return;
            if (recording_) { input_.FinishRecording(); recording_=false; preview_.clear(); emit changed(); }
            else cancel(owner);
            return;
        }
        std::wstring error;
        if (!input_.Start(error)) {
            emit completed(owner,{},QString::fromStdWString(error));
            return;
        }
        owner_=owner; recording_=true; poll_.start(); emit changed();
    }
    Q_INVOKABLE void cancel(QObject* owner) {
        if (owner_!=owner || !busy()) return;
        owner_.clear(); recording_=false; preview_.clear(); input_.Cancel(); emit changed();
    }
signals:
    void changed();
    void completed(QObject* target,QString text,QString error);
};
}

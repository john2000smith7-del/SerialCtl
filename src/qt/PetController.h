#pragma once
#include "PetClips.h"
#include "PetPacks.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QCursor>
#include <QScreen>
#include <QVariantMap>
#include <QImage>
#include <QBitmap>
#include <QRegion>
#include <QWindow>

namespace serialctl::qt {
class PetController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList characters READ characters CONSTANT)
    Q_PROPERTY(QStringList actions READ actions NOTIFY actionsChanged)
    PetPacks packs_;
    QElapsedTimer clock_;
    pet::Model model_;
    pet::RoamingClock roaming_;
    const clips::EmbeddedPackAction* active_ = nullptr;
    quint64 started_ = 0;
    bool initialized_ = false;
    bool left_ = false;
    QImage maskAtlas_;
    QString maskSource_;
    QRegion mask_;
    QRect lastRect_;
    int lastCell_ = -1;
    bool lastFacing_ = false, lastLabel_ = false;
public:
    QImage packImage(int index) const { return packs_.image(index); }
    PetController() { clock_.start(); }
    QStringList characters() const {
        QStringList labels;
        for (int i=0; i<5; ++i) labels << QString::fromWCharArray(pet::CharacterName(pet::Character(i)));
        return labels;
    }
    QStringList actions() const {
        const auto list = pet::ActionsFor(model_.Preferences().character);
        QStringList names;
        for (unsigned i=0; i<list.count; ++i) names << QString::fromWCharArray(list.items[i].name);
        return names;
    }
    Q_INVOKABLE void configure(int character, bool enabled, bool follow, bool opening, bool desktop, bool roam) {
        auto prefs = model_.Preferences();
        const auto old = prefs.character;
        prefs.character = pet::Character(qBound(0,character,4));
        prefs.enabled = enabled;
        prefs.follow = follow;
        prefs.opening = opening;
        prefs.desktop = desktop;
        prefs.roaming = roam;
        const auto now = clock_.elapsed();
        model_.Configure(prefs,now);
        model_.Persistent(true,now);
        if (!initialized_ || old != prefs.character) {
            active_ = nullptr; packs_.reset();
            if (enabled && opening && prefs.character == pet::Character::RedScarfCat)
                model_.Play(pet::Action::Treat,now,true);
            emit actionsChanged();
        }
        if (!desktop || !roam || old != prefs.character) {
            roaming_ = {};
            left_ = false;
        }
        initialized_ = true;
    }
    Q_INVOKABLE void play(int index) {
        const auto list = pet::ActionsFor(model_.Preferences().character);
        active_ = nullptr; packs_.reset();
        if (index < 0 || unsigned(index) >= list.count) model_.Stop(clock_.elapsed());
        else model_.Play(list.items[index].action,clock_.elapsed());
    }
    Q_INVOKABLE void tap() {
        const auto c = model_.Preferences().character;
        active_ = nullptr; packs_.reset();
        model_.Play(c == pet::Character::Cat ? pet::Action::Listen :
                    c == pet::Character::RedScarfCat ? pet::Action::Treat : pet::Action::Wave,clock_.elapsed());
    }
    Q_INVOKABLE QRect desktopBounds(int x, int y) const {
        auto* screen = QGuiApplication::screenAt(QPoint(x,y));
        return (screen ? screen : QGuiApplication::primaryScreen())->availableGeometry();
    }
    // Preserve a shaped, click-through silhouette on desktops without composition.
    Q_INVOKABLE void shape(QWindow* window, const QVariantMap& frame, int side) {
        const auto source = frame.value("atlas").toString();
        const bool external = source.startsWith("image://petpack/");
        if (!window || !window->isVisible() || (!external && !source.startsWith("qrc:/pets/"))) return;
        if (source != maskSource_) {
            maskSource_ = source;
            maskAtlas_ = external ? packImage(source.section('/',-1).toInt()) : QImage(source.mid(3));
            lastCell_ = -1;
        }
        if (maskAtlas_.isNull()) return;
        const int cell = frame.value("cell").toInt();
        const bool facing = frame.value("left").toBool();
        const bool label = !frame.value("label").toString().isEmpty();
        const int height = qRound(side * frame.value("breath").toDouble());
        const QRect rect((window->width()-side)/2 + qBound(-20,qRound(side*frame.value("shift").toDouble()),20),
                         window->height()-5-height-qRound(side*frame.value("lift").toDouble()),side,height);
        if (cell != lastCell_ || rect != lastRect_ || facing != lastFacing_ || label != lastLabel_) {
            const int tile = maskAtlas_.width()/(external ? 1 : 8);
            auto image = maskAtlas_.copy(cell%8*tile,cell/8*tile,tile,tile).mirrored(facing,false)
                            .scaled(rect.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            mask_ = QRegion(QBitmap::fromImage(image.createAlphaMask(Qt::ThresholdDither))).translated(rect.topLeft());
            if (label) {
                const int w = window->width();
                mask_ += QRect(12,0,w-24,28);
                mask_ += QRegion(0,0,28,28,QRegion::Ellipse);
                mask_ += QRegion(w-28,0,28,28,QRegion::Ellipse);
            }
            lastCell_ = cell;
            lastRect_ = rect;
            lastFacing_ = facing;
            lastLabel_ = label;
        }
        if (window->mask() != mask_) window->setMask(mask_);
    }
    void activity(pet::Activity state) { model_.SetActivity(state,clock_.elapsed()); }
    quint64 elapsed() const { return clock_.elapsed(); }
    Q_INVOKABLE QVariantMap tick(bool present, bool interacting) {
        auto* focused = QGuiApplication::focusWindow();
        const bool overWindow = focused && focused->frameGeometry().contains(QCursor::pos());
        return sample(clock_.elapsed(),present,interacting || overWindow);
    }
    QVariantMap sample(quint64 now, bool present, bool interacting) {
        auto frame = model_.At(now,present);
        const auto c = model_.Preferences().character;
        const auto action = model_.CurrentAction();
        const bool sleeping = c != pet::Character::Cat && frame.pose == pet::PoseFor(c,pet::Action::Sleep);
        const auto pos = roaming_.Step(now,present && model_.CanRoam() && !sleeping && !interacting);
        if (pos.moving) {
            left_ = pos.facingLeft;
            frame.label.clear();
            if (c == pet::Character::Cat) frame.pose = pet::CatPoseFrame(pet::Action::Walk,now);
        }
        static const char* atlas[] = {"-whale-v2","-lulu-v2","-cat","-kitty-classic","-red-cat"};
        QString name = QString::fromLatin1(atlas[int(c)]);
        const char* clip = c == pet::Character::Whale ?
            clips::ClipIdForWhale(frame.pose,action,pos.moving,frame.punching) :
            pos.moving ? "walk" : clips::ActionIdForStandardPose(c,frame.pose);
        double anchor = 231;
        const int custom = packs_.sample(int(c),clip,now,anchor);
        const auto entry = custom<0 && clip ? clips::FindEmbeddedAction(c,clip) : nullptr;
        unsigned cell = 0;
        if (entry != active_) { active_ = entry; started_ = now; }
        if (custom>=0) { name = QString("image://petpack/%1").arg(custom); }
        else if (entry) {
            const auto index = (now-started_)/entry->frameMs;
            cell = entry->startCell + unsigned(entry->loop ? index%entry->count :
                std::min<quint64>(index,entry->count-1));
        } else if (c == pet::Character::Cat) cell = frame.pose - pet::CatPoseBase;
        else {
            name = frame.pose >= 36 ? "-actions" : "";
            cell = frame.pose >= 36 ? frame.pose-36 : frame.pose;
        }
        return {{"atlas",custom>=0 ? name : "qrc:/pets/ai-pet"+name+".png"},{"external",custom>=0},{"cell",cell},
                {"label",QString::fromStdWString(frame.label)},{"breath",frame.breath},
                {"shift",frame.x},{"lift",frame.lift+(anchor-231.)/256.},{"walkX",pos.x},{"walkY",pos.y},{"left",left_}};
    }
signals:
    void actionsChanged();
};
}

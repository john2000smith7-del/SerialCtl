#pragma once
#include "PetClips.h"
#include "PetPacks.h"
#include <QBitmap>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QRegion>
#include <QScreen>
#include <QVariantMap>
#include <QWindow>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace serialctl::qt {
class PetController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList characters READ characters NOTIFY charactersChanged)
    Q_PROPERTY(QStringList actions READ actions NOTIFY actionsChanged)
    Q_PROPERTY(bool customSelected READ customSelected NOTIFY actionsChanged)
    Q_PROPERTY(QString currentCustomId READ currentCustomId NOTIFY actionsChanged)

    static constexpr int BuiltinCount = 5;

    PetPacks packs_;
    QString storageDir_;
    QElapsedTimer clock_;
    pet::Model model_;
    pet::RoamingClock roaming_;
    pet::Activity activityState_ = pet::Activity::Idle;
    int selectedIndex_ = 4;
    QString customAction_;
    quint64 customActionUntil_ = 0;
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

    static QString actionLabel(const QString& id) {
        static const QHash<QString, QString> labels{
            {QStringLiteral("idle"), QStringLiteral("待机")},
            {QStringLiteral("wave"), QStringLiteral("挥手")},
            {QStringLiteral("greet"), QStringLiteral("问候")},
            {QStringLiteral("walk"), QStringLiteral("走动")},
            {QStringLiteral("sleep"), QStringLiteral("休息")},
            {QStringLiteral("listen"), QStringLiteral("倾听")},
            {QStringLiteral("think"), QStringLiteral("思考")},
            {QStringLiteral("work"), QStringLiteral("工作")},
            {QStringLiteral("reply"), QStringLiteral("回复")},
            {QStringLiteral("cheer"), QStringLiteral("开心")},
            {QStringLiteral("concern"), QStringLiteral("担忧")},
            {QStringLiteral("settle"), QStringLiteral("平静")},
            {QStringLiteral("hop"), QStringLiteral("跳跃")},
            {QStringLiteral("dance"), QStringLiteral("跳舞")},
            {QStringLiteral("stretch"), QStringLiteral("伸懒腰")},
            {QStringLiteral("gift"), QStringLiteral("送礼")},
            {QStringLiteral("treat"), QStringLiteral("互动")},
            {QStringLiteral("apple"), QStringLiteral("苹果")}
        };
        return labels.value(id, id);
    }
    static const char* clipForActivity(pet::Activity state) {
        switch (state) {
        case pet::Activity::Connecting: return "listen";
        case pet::Activity::Thinking: return "think";
        case pet::Activity::Working: return "work";
        case pet::Activity::Replying: return "reply";
        case pet::Activity::Done: return "cheer";
        case pet::Activity::Failed: return "concern";
        case pet::Activity::Stopped: return "settle";
        case pet::Activity::Offline:
        case pet::Activity::Idle:
        default: return "idle";
        }
    }
    QString packUrl(int frameIndex) const {
        return packs_.generation() > 0
            ? QStringLiteral("image://petpack/%1/%2").arg(packs_.generation()).arg(frameIndex)
            : QStringLiteral("image://petpack/%1").arg(frameIndex);
    }
    void clearMaskCache() {
        maskSource_.clear();
        maskAtlas_ = {};
        lastCell_ = -1;
    }

public:
    QImage packImage(int index) const { return packs_.image(index); }
    explicit PetController(const QString& dataDir = {}) {
        clock_.start();
        if (!dataDir.isEmpty()) {
            storageDir_ = QDir(dataDir).filePath(QStringLiteral("pet-packs"));
            packs_.reloadCustom(storageDir_);
        }
    }
    bool customSelected() const {
        return selectedIndex_ >= BuiltinCount && (selectedIndex_ - BuiltinCount) < packs_.customCount();
    }
    QString currentCustomId() const {
        return customSelected() ? packs_.customId(selectedIndex_ - BuiltinCount) : QString();
    }
    Q_INVOKABLE int characterIndexForCustomId(const QString& id) const {
        if (id.isEmpty()) return -1;
        const int idx = packs_.findCustomById(id);
        return idx >= 0 ? BuiltinCount + idx : -1;
    }
    QStringList characters() const {
        QStringList labels;
        for (int i=0; i<BuiltinCount; ++i) labels << QString::fromWCharArray(pet::CharacterName(pet::Character(i)));
        for (int i=0; i<packs_.customCount(); ++i) labels << packs_.customName(i);
        return labels;
    }
    QStringList actions() const {
        if (customSelected()) {
            QStringList names;
            for (const auto& id : packs_.customActionIds(selectedIndex_ - BuiltinCount))
                names << actionLabel(id);
            return names;
        }
        const auto list = pet::ActionsFor(model_.Preferences().character);
        QStringList names;
        for (unsigned i=0; i<list.count; ++i) names << QString::fromWCharArray(list.items[i].name);
        return names;
    }
    Q_INVOKABLE void configure(int character, bool enabled, bool follow, bool opening, bool desktop, bool roam) {
        const int maxIndex = BuiltinCount + packs_.customCount() - 1;
        const int bounded = qBound(0, character, maxIndex);
        const int oldSelected = selectedIndex_;
        selectedIndex_ = bounded;

        auto prefs = model_.Preferences();
        prefs.character = bounded < BuiltinCount ? pet::Character(bounded) : pet::Character::RedScarfCat;
        prefs.enabled = enabled;
        prefs.follow = follow;
        prefs.opening = opening;
        prefs.desktop = desktop;
        prefs.roaming = roam;
        const auto now = clock_.elapsed();
        model_.Configure(prefs, now);
        model_.Persistent(true, now);
        if (!initialized_ || oldSelected != selectedIndex_) {
            active_ = nullptr;
            customAction_.clear();
            customActionUntil_ = 0;
            packs_.reset();
            if (enabled && opening && selectedIndex_ == int(pet::Character::RedScarfCat))
                model_.Play(pet::Action::Treat, now, true);
            emit actionsChanged();
        }
        if (!desktop || !roam || oldSelected != selectedIndex_) {
            roaming_ = {};
            left_ = false;
        }
        initialized_ = true;
    }
    Q_INVOKABLE void play(int index) {
        active_ = nullptr;
        packs_.reset();
        if (customSelected()) {
            const int customIdx = selectedIndex_ - BuiltinCount;
            const auto ids = packs_.customActionIds(customIdx);
            if (index < 0 || index >= ids.size()) {
                customAction_.clear();
                customActionUntil_ = 0;
            } else {
                customAction_ = ids.at(index);
                const bool loops = packs_.customActionLoops(customIdx, customAction_);
                const int duration = packs_.customActionDurationMs(customIdx, customAction_);
                customActionUntil_ = loops ? 0 : clock_.elapsed() + qMax(1200, duration);
            }
            return;
        }
        const auto list = pet::ActionsFor(model_.Preferences().character);
        if (index < 0 || unsigned(index) >= list.count) model_.Stop(clock_.elapsed());
        else model_.Play(list.items[index].action, clock_.elapsed());
    }
    Q_INVOKABLE void tap() {
        active_ = nullptr;
        packs_.reset();
        if (customSelected()) {
            const int customIdx = selectedIndex_ - BuiltinCount;
            const auto ids = packs_.customActionIds(customIdx);
            QString chosen;
            for (const char* candidate : {"wave", "greet", "gift", "treat", "cheer", "hop", "dance"}) {
                const QString key = QString::fromLatin1(candidate);
                if (ids.contains(key)) { chosen = key; break; }
            }
            if (chosen.isEmpty()) {
                for (const auto& id : ids) {
                    if (id != QStringLiteral("idle")) { chosen = id; break; }
                }
            }
            if (!chosen.isEmpty()) {
                customAction_ = chosen;
                const int duration = packs_.customActionDurationMs(customIdx, chosen);
                customActionUntil_ = clock_.elapsed() + qMax(2000, duration);
            }
            return;
        }
        const auto c = model_.Preferences().character;
        model_.Play(c == pet::Character::Cat ? pet::Action::Listen :
                    c == pet::Character::RedScarfCat ? pet::Action::Treat : pet::Action::Wave, clock_.elapsed());
    }
    Q_INVOKABLE int importPackDirectory(const QString& dirPath) {
        if (dirPath.isEmpty()) return -1;
        if (storageDir_.isEmpty()) {
            emit notice(QStringLiteral("未配置宠物资源存储目录"));
            return -1;
        }
        QString newId, error;
        if (!packs_.importDirectory(dirPath, storageDir_, newId, error)) {
            emit notice(QStringLiteral("导入宠物失败：%1").arg(error));
            return -1;
        }
        clearMaskCache();
        const int idx = characterIndexForCustomId(newId);
        emit charactersChanged();
        if (idx >= BuiltinCount) {
            emit notice(QStringLiteral("已导入宠物：%1").arg(packs_.customName(idx - BuiltinCount)));
        }
        return idx;
    }
    Q_INVOKABLE int importPackImages(const QStringList& files, const QString& name = {}) {
        if (files.isEmpty()) return -1;
        if (storageDir_.isEmpty()) {
            emit notice(QStringLiteral("未配置宠物资源存储目录"));
            return -1;
        }
        QString newId, error;
        if (!packs_.importImages(files, name, storageDir_, newId, error)) {
            emit notice(QStringLiteral("导入宠物失败：%1").arg(error));
            return -1;
        }
        clearMaskCache();
        const int idx = characterIndexForCustomId(newId);
        emit charactersChanged();
        if (idx >= BuiltinCount) {
            emit notice(QStringLiteral("已导入宠物：%1").arg(packs_.customName(idx - BuiltinCount)));
        }
        return idx;
    }
    Q_INVOKABLE int removeCurrentCustom() {
        if (!customSelected()) return -1;
        const int customIdx = selectedIndex_ - BuiltinCount;
        const QString id = packs_.customId(customIdx);
        const QString name = packs_.customName(customIdx);
        QString error;
        if (!packs_.removeCustom(id, storageDir_, error)) {
            emit notice(QStringLiteral("删除宠物失败：%1").arg(error));
            return -1;
        }
        clearMaskCache();
        selectedIndex_ = 4;
        customAction_.clear();
        customActionUntil_ = 0;
        emit charactersChanged();
        emit actionsChanged();
        emit notice(QStringLiteral("已删除自定义宠物：%1").arg(name));
        return selectedIndex_;
    }
    Q_INVOKABLE QRect desktopBounds(int x, int y) const {
        auto* screen = QGuiApplication::screenAt(QPoint(x,y));
        return (screen ? screen : QGuiApplication::primaryScreen())->availableGeometry();
    }
    Q_INVOKABLE void ensureFloating(QWindow* window, bool topmost) {
        if (!window) return;
        window->setTransientParent(nullptr);
#ifdef Q_OS_WIN
        if (const auto hwnd = reinterpret_cast<HWND>(window->winId())) {
            if (GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) != 0)
                SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
            if (window->isVisible()) {
                if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                SetWindowPos(hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                             0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
#else
        Q_UNUSED(topmost);
#endif
    }
    static constexpr bool usesWindowMask() {
#ifdef Q_OS_WIN
        return false;
#else
        return true;
#endif
    }
    // Preserve a shaped, click-through silhouette on desktops without composition.
    Q_INVOKABLE void shape(QWindow* window, const QVariantMap& frame, int side) {
        if (!usesWindowMask()) {
            // Windows FramelessWindowHint + transparent QQuickWindow uses WS_EX_LAYERED +
            // UpdateLayeredWindowIndirect(ULW_ALPHA), providing smooth per-pixel alpha blending
            // and native click-through on alpha==0 pixels without hard 1-bit SetWindowRgn edges.
            if (window && !window->mask().isEmpty()) window->setMask(QRegion());
            Q_UNUSED(frame);
            Q_UNUSED(side);
            return;
        }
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
    void activity(pet::Activity state) {
        activityState_ = state;
        model_.SetActivity(state, clock_.elapsed());
    }
    quint64 elapsed() const { return clock_.elapsed(); }
    Q_INVOKABLE QVariantMap tick(bool present, bool interacting) {
        auto* focused = QGuiApplication::focusWindow();
        const bool overWindow = focused && focused->frameGeometry().contains(QCursor::pos());
        return sample(clock_.elapsed(),present,interacting || overWindow);
    }
    QVariantMap sample(quint64 now, bool present, bool interacting) {
        auto frame = model_.At(now,present);
        if (customSelected()) {
            if (!customAction_.isEmpty() && customActionUntil_ > 0 && now >= customActionUntil_) {
                customAction_.clear();
                customActionUntil_ = 0;
            }
            const bool sleeping = customAction_ == QStringLiteral("sleep");
            const auto pos = roaming_.Step(now, present && model_.CanRoam() && !sleeping && !interacting);
            if (pos.moving) {
                left_ = pos.facingLeft;
                frame.label.clear();
            }
            QByteArray clipName;
            if (!customAction_.isEmpty()) clipName = customAction_.toUtf8();
            else if (pos.moving) clipName = "walk";
            else if (model_.Preferences().follow && activityState_ != pet::Activity::Idle)
                clipName = clipForActivity(activityState_);
            else clipName = "idle";
            double anchor = 231;
            const int custom = packs_.sample(selectedIndex_, clipName.constData(), now, anchor);
            if (custom >= 0) {
                return {{"atlas", packUrl(custom)}, {"external", true}, {"cell", 0},
                        {"label", QString::fromStdWString(frame.label)}, {"breath", frame.breath},
                        {"shift", frame.x}, {"lift", frame.lift + (anchor - 231.) / 256.},
                        {"walkX", pos.x}, {"walkY", pos.y}, {"left", left_}};
            }
        }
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
        if (custom>=0) { name = packUrl(custom); }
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
    void charactersChanged();
    void actionsChanged();
    void notice(const QString& message);
};
}

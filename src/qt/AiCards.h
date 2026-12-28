#pragma once

#include "AiController.h"
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>

namespace serialctl::qt {
class AiCards : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int selected READ selected NOTIFY changed)
    Q_PROPERTY(QObject* current READ current NOTIFY changed)
    Q_PROPERTY(QObject* boardChat READ boardChat NOTIFY changed)
    Q_PROPERTY(bool live READ live NOTIFY changed)

    struct Card {
        AiController* chat;
        unsigned id;
        bool closePending=false;
        int unread=0;
        pet::Activity activity=pet::Activity::Offline;
        QString customAlias;
    };
    QList<Card> items_;
    QSettings& settings_;
    PetController& pet_;
    AiController* current_=nullptr;
    AiController* board_=nullptr;
    unsigned sequence_=0;
    bool visible_=false;

    int rowFor(const QObject* chat) const {
        for (int i=0;i<items_.size();++i) if (items_[i].chat==chat) return i;
        return -1;
    }
    QString address(const Card& card) const {
        if (card.chat==board_) return tr("构建服务器");
        const auto profile=card.chat->profile();
        if (!card.chat->connectionEpoch()) return card.id==1 ? tr("AI") : tr("AI · %1").arg(card.id);
        if (profile.value("mode").toInt()==1) return profile.value("user").toString()+"@"+profile.value("host").toString();
        if (profile.value("mode").toInt()==2) return profile.value("provider").toInt() ? tr("本机 Antigravity") : tr("本机 Codex");
        const QUrl endpoint(profile.value("url").toString());
        return endpoint.host().isEmpty() ? tr("API 网关") : endpoint.host();
    }
    bool available(const Card& card) const {
        return !card.closePending && !card.chat->busy() && (!card.chat->active() || card.chat->connected()) &&
               (card.chat!=board_ || !boardLocked || !boardLocked());
    }
    QString identity(const Card& card) const {
        if (card.chat==board_) return QStringLiteral("board-build");
        const auto thread=card.chat->cardThread();
        const auto profile=card.chat->profile();
        if (thread.isEmpty()) return {};
        if (!profile.value("mode").toInt() && profile.value("url").toString().contains(QRegularExpression("[@?#]"))) return {};
        return AiRecent::identityFor(profile)+"/"+QString::fromLatin1(QCryptographicHash::hash(thread.toUtf8(),QCryptographicHash::Sha256).toHex());
    }
    QString aliasKey(const Card& card) const {
        const auto key=identity(card);
        if (key.isEmpty()) return {};
        for (const auto& other:items_) if (other.chat!=card.chat && identity(other)==key) return {};
        return "ai/cards/"+key;
    }
    QString alias(const Card& card) const {
        if (!card.customAlias.isEmpty()) return card.customAlias;
        const auto key=aliasKey(card);
        return key.isEmpty() ? QString{} : settings_.value(key).toString();
    }
    void remove(int row) {
        auto* chat=items_[row].chat;
        const bool current=chat==current_;
        if (current) { current_=nullptr; chat->drivePet(false); }
        if (chat==board_) board_=nullptr;
        beginRemoveRows({},row,row);
        items_.removeAt(row);
        endRemoveRows();
        chat->deleteLater();
        if (!items_.isEmpty()) emit dataChanged(index(0),index(count()-1),{Title});
        if (current && !items_.isEmpty()) select(qMin(row,items_.size()-1));
        else {
            if (current) pet_.activity(pet::Activity::Offline);
            emit changed();
        }
    }
    void refresh(AiController* chat) {
        const auto row=rowFor(chat);
        if (row<0) return;
        auto& card=items_[row];
        if (card.closePending && !chat->active()) return remove(row);
        const auto activity=chat->activity();
        if (activity==pet::Activity::Connecting) card.unread=0;
        if ((!visible_ || chat!=current_) && card.activity!=activity) {
            if (activity==pet::Activity::Done) card.unread=1;
            if (activity==pet::Activity::Failed) card.unread=2;
        }
        card.activity=activity;
        emit dataChanged(index(0),index(count()-1));
        emit changed();
    }

public:
    enum Role { Chat=Qt::UserRole, Title, Caption, Alert };
    std::function<void(QJsonObject)> bindBoard;
    std::function<bool()> boardLocked;
    AiController::HostHooks hostHooks;
    void setHostHooks(AiController::HostHooks hooks) {
        hostHooks = std::move(hooks);
        for (const auto& card : items_) card.chat->hostHooks = hostHooks;
    }
    AiController* cardAt(int index) const {
        if (index < 0 || index >= items_.size()) return nullptr;
        return items_[index].chat;
    }
    AiController* currentController() const { return current_; }
    AiCards(QSettings& settings,PetController& pet) : settings_(settings),pet_(pet) {}
    ~AiCards() override {
        for (const auto& card: items_) {
            card.chat->disconnect(this);
            card.chat->close();
        }
        for (const auto& card: items_) delete card.chat;
    }
    QHash<int,QByteArray> roleNames() const override {
        return {{Chat,"cardChat"},{Title,"cardTitle"},{Caption,"cardCaption"},{Alert,"cardAlert"}};
    }
    int rowCount(const QModelIndex& parent={}) const override { return parent.isValid() ? 0 : count(); }
    int count() const { return items_.size(); }
    int selected() const { return rowFor(current_); }
    QObject* current() const { return current_; }
    QObject* boardChat() const { return board_; }
    bool live() const {
        return std::any_of(items_.cbegin(),items_.cend(),[](const Card& c){ return c.chat->active(); });
    }
    QVariant data(const QModelIndex& idx,int role) const override {
        if (!idx.isValid() || idx.row()<0 || idx.row()>=count()) return {};
        const auto& card=items_[idx.row()];
        switch (role) {
        case Chat: return QVariant::fromValue(static_cast<QObject*>(card.chat));
        case Title: {
            const auto name=alias(card);
            return name.isEmpty() ? address(card) : name;
        }
        case Caption:
            if (card.chat->busy()) return tr("运行中…");
            if (!card.chat->connected() && !card.chat->active() && !card.chat->connectionError().isEmpty())
                return tr("连接失败");
            if (card.unread==2) return tr("任务失败");
            if (card.unread==1) return tr("已完成");
            if (card.chat->connected()) return tr("已连接");
            return card.chat->active() ? card.chat->status() : tr("已断开");
        case Alert: return card.unread;
        default: return {};
        }
    }
    Q_INVOKABLE bool create(bool board) {
        if (board && board_) { select(rowFor(board_)); return true; }
        if (count()>=12) return false;
        auto* chat=new AiController(settings_,pet_);
        chat->setParent(this);
        chat->setTrackRemoteChanges(true);
        chat->setLazyInitialChat(true);
        chat->drivePet(false);
        chat->hostHooks = hostHooks;
        connect(chat,&AiController::changed,this,[this,chat]{ refresh(chat); });
        connect(chat,&AiController::liveMonitorRequested,this,[this,chat]{ emit liveMonitorRequested(chat); });
        connect(chat,&AiController::authFailed,this,[this,chat](const QString& message){ emit authFailed(chat,message); });
        connect(chat,&AiController::connectionFailed,this,[this,chat](const QString& message){ emit connectionFailed(chat,message); });
        if (board) {
            board_=chat;
            chat->buildServer=[this](QJsonObject profile){ if (bindBoard) bindBoard(std::move(profile)); };
        }
        const int row=count();
        beginInsertRows({},row,row);
        items_.append({chat,++sequence_});
        endInsertRows();
        select(row);
        return true;
    }
    Q_INVOKABLE void select(int row) {
        if (row<0 || row>=count()) return;
        auto& card=items_[row];
        if (current_!=card.chat) {
            if (current_) current_->drivePet(false);
            current_=card.chat;
            current_->drivePet(true);
        }
        if (visible_) card.unread=0;
        emit dataChanged(index(row),index(row),{Caption,Alert});
        emit changed();
    }
    Q_INVOKABLE void setVisible(bool value) {
        visible_=value;
        const auto row=selected();
        if (value && row>=0 && items_[row].unread) {
            items_[row].unread=0;
            emit dataChanged(index(row),index(row),{Caption,Alert});
        }
    }
    Q_INVOKABLE int indexOf(QObject* chat) const { return rowFor(chat); }
    Q_INVOKABLE QVariantMap cardInfo(QObject* owner) const {
        const auto row=rowFor(owner);
        if (row<0) return {};
        const auto& card=items_[row];
        const bool ready=available(card);
        const auto key=aliasKey(card);
        const auto name=alias(card);
        const auto stamp=QString("%1:%2:%3:%4:%5:%6:%7:%8").arg(card.id).arg(card.chat->connectionEpoch())
            .arg(card.chat->active()).arg(card.chat->connected()).arg(card.chat->canReconnect()).arg(ready).arg(key,name);
        return {{"stamp",stamp},{"address",address(card)},{"alias",name},{"close",ready},
                {"disconnect",ready && card.chat->connected()},
                {"reconnect",ready && card.chat->canReconnect()},{"rename",ready}};
    }
    Q_INVOKABLE QString cardAction(QObject* owner,QString stamp,QString action,QString name) {
        const auto info=cardInfo(owner);
        if (stamp.isEmpty() || stamp!=info.value("stamp").toString() || !info.value(action).toBool())
            return tr("AI 连接已变化或正忙，请重试");
        const auto row=rowFor(owner);
        auto& card=items_[row];
        if (action=="rename") {
            if (name.size()>64 || name.contains(QRegularExpression("[\x00-\x1f\x7f]"))) return tr("卡片名称无效");
            const auto key=aliasKey(card);
            name=name.trimmed();
            if (!key.isEmpty()) {
                card.customAlias.clear();
                if (name.isEmpty()) settings_.remove(key);
                else settings_.setValue(key,name);
                settings_.sync();
                if (settings_.status()!=QSettings::NoError) return tr("无法保存卡片名称");
            } else {
                card.customAlias=name;
            }
            refresh(card.chat);
        } else if (action=="reconnect") card.chat->reconnect();
        else if (action=="disconnect") card.chat->close();
        else if (action=="close") {
            if (!card.chat->active()) remove(row);
            else { card.closePending=true; card.chat->close(); }
        }
        return {};
    }
    Q_INVOKABLE QVariantMap groupInfo() const {
        bool ready=true;
        QJsonArray stamps;
        for (const auto& card:items_) {
            ready &= available(card);
            stamps.append(cardInfo(card.chat).value("stamp").toString());
        }
        return {{"stamp",QString::fromUtf8(QJsonDocument(stamps).toJson(QJsonDocument::Compact))},{"ready",ready}};
    }
    Q_INVOKABLE void groupAction(bool disconnect) {
        if (!groupInfo().value("ready").toBool()) return;
        if (disconnect) {
            for (const auto& card:items_) if (card.chat->active()) card.chat->close();
        } else if (!live()) {
            while (!items_.isEmpty()) remove(items_.size()-1);
        }
    }
signals:
    void changed();
    void liveMonitorRequested(AiController* chat);
    void authFailed(QObject* chat, const QString& message);
    void connectionFailed(QObject* chat, const QString& message);
};
}

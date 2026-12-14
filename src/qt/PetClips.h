#pragma once
#include "../app/AiPetModel.h"
#include <cstring>
#include <iterator>

// Frame ranges and pose selection mirror the built-in packs in AiPetPane.cpp.
// Keep the source atlases embedded so no external pack is required.
namespace serialctl::qt::clips {
inline const char *ActionIdForStandardPose(pet::Character character, unsigned pose) {
    const auto actions = pet::ActionsFor(character);
    unsigned idx = 0;
    if (character == pet::Character::HelloKitty) {
        if (pose < pet::HelloKittyPoseBase) return "idle";
        idx = pose - pet::HelloKittyPoseBase;
    } else if (character == pet::Character::RedScarfCat) {
        if (pose < pet::RedScarfCatPoseBase) return "idle";
        idx = pose - pet::RedScarfCatPoseBase;
    } else {
        if (pose < 36 + actions.offset) return "idle";
        idx = pose - 36 - actions.offset;
    }
    if (idx >= actions.count) return "idle";
    switch (actions.items[idx].action) {
    case pet::Action::Idle: return "idle";
    case pet::Action::Wave: return character == pet::Character::HelloKitty ? "greet" : "wave";
    case pet::Action::Walk: return "walk";
    case pet::Action::Sleep: return "sleep";
    case pet::Action::Listen: return "listen";
    case pet::Action::Think: return "think";
    case pet::Action::Work: return "work";
    case pet::Action::Reply: return "reply";
    case pet::Action::Cheer: return "cheer";
    case pet::Action::Concern: return "concern";
    case pet::Action::Settle: return "settle";
    case pet::Action::Hop: return "hop";
    case pet::Action::Dance: return "dance";
    case pet::Action::Stretch: return "stretch";
    case pet::Action::Treat:
        if (character == pet::Character::HelloKitty) return "apple";
        if (character == pet::Character::RedScarfCat) return "gift";
        return "treat";
    default: return "idle";
    }
}
inline const char *ClipIdForWhale(unsigned pose, pet::Action currentAction, bool walking, bool punching) {
    if (punching || currentAction == pet::Action::Boxing) return nullptr;
    if (walking) return "walk";
    if (pose == 28) return "idle";
    if (pose == 29 || pose == 30 || pose == 31) return "wave";
    if (pose == 32) return "think";
    if (pose == 33) return "work";
    if (pose == 34) return "cheer";
    if (pose == 35) return "concern";
    if (pose >= 36) return ActionIdForStandardPose(pet::Character::Whale, pose);
    if (currentAction == pet::Action::Hop) return "hop";
    if (currentAction == pet::Action::Dance) return "dance";
    return "idle";
}
struct EmbeddedPackAction {
    const char *id;
    unsigned startCell;
    unsigned count;
    unsigned frameMs;
    bool loop;
};
inline const EmbeddedPackAction *FindEmbeddedAction(pet::Character character, const char *clipId) {
    static constexpr EmbeddedPackAction whaleActions[] = {
        {"idle", 0, 4, 250, true}, {"wave", 4, 4, 170, false}, {"walk", 8, 4, 220, true},
        {"sleep", 12, 4, 450, true}, {"listen", 16, 4, 230, true}, {"think", 20, 4, 260, true},
        {"work", 24, 4, 160, true}, {"reply", 28, 4, 220, true}, {"cheer", 32, 4, 150, false},
        {"concern", 36, 4, 220, false}, {"settle", 40, 4, 190, false}, {"hop", 44, 4, 160, false},
        {"dance", 48, 4, 190, false}, {"stretch", 52, 4, 230, false},
    };
    static constexpr EmbeddedPackAction luluActions[] = {
        {"idle", 0, 4, 270, true}, {"wave", 4, 4, 150, false}, {"walk", 8, 4, 240, true},
        {"listen", 12, 4, 220, true}, {"think", 16, 4, 260, true}, {"work", 20, 4, 160, true},
        {"reply", 24, 4, 220, true}, {"cheer", 28, 4, 150, false}, {"concern", 32, 4, 240, false},
        {"settle", 36, 4, 190, false}, {"sleep", 40, 4, 460, true}, {"treat", 44, 4, 220, false},
    };
    static constexpr EmbeddedPackAction kittyActions[] = {
        {"idle", 0, 4, 270, true}, {"greet", 4, 4, 220, false}, {"walk", 8, 4, 240, true},
        {"sleep", 12, 4, 460, true}, {"listen", 16, 4, 230, true}, {"think", 20, 4, 260, true},
        {"work", 24, 4, 160, true}, {"reply", 28, 4, 220, true}, {"cheer", 32, 4, 160, false},
        {"concern", 36, 4, 240, false}, {"settle", 40, 4, 190, false}, {"apple", 44, 4, 220, false},
    };
    static constexpr EmbeddedPackAction redCatActions[] = {
        {"idle", 0, 4, 240, true}, {"walk", 4, 4, 240, true}, {"sleep", 8, 4, 440, true},
        {"listen", 12, 4, 240, true}, {"think", 16, 4, 240, true}, {"work", 20, 4, 160, true},
        {"reply", 24, 4, 240, true}, {"concern", 28, 4, 240, false}, {"gift", 32, 8, 160, false},
    };
    const EmbeddedPackAction *list = nullptr;
    size_t count = 0;
    if (character == pet::Character::Whale) { list = whaleActions; count = std::size(whaleActions); }
    else if (character == pet::Character::Lulu) { list = luluActions; count = std::size(luluActions); }
    else if (character == pet::Character::HelloKitty) { list = kittyActions; count = std::size(kittyActions); }
    else if (character == pet::Character::RedScarfCat) { list = redCatActions; count = std::size(redCatActions); }
    if (!list || count == 0) return nullptr;
    for (size_t i = 0; i < count; ++i)
        if (std::strcmp(list[i].id, clipId) == 0) return &list[i];
    return &list[0];
}
}

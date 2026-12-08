// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include <cameraunlock/re_engine/tdb.h>

#include "gate.h"
#include "player.h"
#include "pose_applier.h"
#include "profile.h"
#include "rt/rt.h"

// Aiming down the sights: the game's own sights-up flag on the player
// component, and the rig the lean across the view goes onto while they are up.
// The rig is the player root, which carries the camera, the arms, the weapon
// and the shot's start point, so the eye stays on the sight line wherever the
// head leans. It is moved before LateUpdateBehavior, when the game places the
// camera from it, and moved back after EndRendering, so the game's own update
// never sees it. After resident-evil-requiem-headtracking
// src/camera/player_rig.cpp and cameraunlock-core reframework/camera_pipeline.cpp.
namespace uht::re {

class Sights {
public:
    // Finds the flag and the transform methods and hooks the two stages; turns
    // the applier's rig on. Throws naming what is missing.
    Sights(const profile::Ads& ads, Player& player, view::PoseApplier& applier);

    // Whether the sights are up. Game thread.
    bool Up(void* ctx);

private:
    static void BeforeLateUpdate();
    static void AfterRendering();
    void Carry(void* ctx);
    void PutBack(void* ctx);
    bool Move(void* ctx, void* root, const float by[3]) const;

    using PositionGetter = void* (*)(void* out, void* ctx, void* self);
    using PositionSetter = void (*)(void* ctx, void* self, const float* value);

    std::string field_;
    Player* player_;
    view::PoseApplier* applier_;
    int offset_ = -1;
    // The getter chain that says the sights are up, when the profile names one.
    std::optional<Gate> check_;
    const rt::Type* transformType_ = nullptr;
    PositionGetter getPosition_ = nullptr;
    PositionSetter setPosition_ = nullptr;

    // What the root carries now, engine metres, and which root.
    void* carrier_ = nullptr;
    float carried_[3] = {};
    bool saidCarrying_ = false;
    bool saidLost_ = false;
    // The sights go up and down all through play; each flip is said this many
    // times at most, so the log is not written on every one.
    int carryLogsLeft_ = 16;
    // A root the lean could not be taken back off: it is not moved again.
    void* stuck_ = nullptr;
    bool saidUnreadable_ = false;
};

}  // namespace uht::re

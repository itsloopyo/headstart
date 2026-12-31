// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "profile_shared.h"
#include "session.h"
#include "vr/glass_profile.h"

// A Respawn game's profile. A path names a networked variable of the local
// player the crosshair is drawn for, "player.m_bZooming"; the Path kept is the
// variable's name. [session] says which levels track; [gates] has no keys of
// its own, and a [[gate]] is refused, since the session gate is the one that
// keeps multiplayer out.
namespace uht::respawn::profile {

struct Vr : uht::profile::BasicGlass<std::string> {
    // How far above the game's camera the player's eyes are on foot with the head at the centre, in metres. The aim stays the
    // camera's.
    double eyeUpM = 0;
};

struct Profile : uht::profile::Shared<std::string> {
    SessionRules session;
    // Module file names that, loaded in the game, hold the pose off for good
    // (a community multiplayer client running on the retail client.dll).
    std::vector<std::string> refuseModules;
    uht::profile::ReticleShared reticle;
    // [vr] glass: the variable of [ads] aiming, the one that says the sights are up.
    Vr vr;
    // [ads] forward_stop_m: how far forward of the game's eye a lean may take
    // the eye while the sights are up, where it was measured; 0 when not.
    double forwardStopM = 0;
    // [absent]: what the game does not have, by feature line name.
    std::string headAbsent, lightAbsent, firstPersonAbsent;
};

Profile Load(const std::wstring& dir, const std::wstring& exeName);
Profile Parse(const std::string& text, const std::string& source);

}  // namespace uht::respawn::profile

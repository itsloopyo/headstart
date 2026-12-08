// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A CATHODE game's profile. The backend finds the camera, the pause, the
// raycast and the HUD in the game's code (discover.h), so a profile names
// nothing by path: it gives the game's defaults, which collision layer each
// trace runs on, and which HUD overlays carry the crosshair.
namespace uht::cathode::profile {

// The overlays drawn round the crosshair, moved as a whole onto where the
// clean aim lands. An overlay is a Scaleform movie, whose viewport the backend
// finds in the code (discover.h Hud) and checks every frame for a plausible
// size before anything is written.
struct Hud {
    std::vector<std::string> overlays;
    // Overlays that follow the aim only while the sights are up ([modifier]
    // aiming): one whose crosshair is drawn only then, and whose other
    // panels would wander with the head the rest of the time.
    std::vector<std::string> whileAiming;
};

// What the player camera's follow modifier (the FOLLOW_CAMERA_MODIFIERS state
// the game asks of it: walking, aiming, the motion tracker held up...) means.
// Where it is kept is found in the game's code (found::Modifier). Values in
// `gate` hold the pose off; values in `aiming` are the sights up.
struct Modifier {
    std::vector<std::uint32_t> gate;
    std::vector<std::uint32_t> aiming;
};

struct Profile : uht::profile::Shared<uht::profile::NoPath> {
    uht::profile::CollisionShared collision;
    // [collision] layer: the collision layer (a COL_ name) the lean's ray runs on.
    std::string collisionLayer = "COL_CAMERA";
    uht::profile::ReticleShared reticle;
    // [reticle] layer: the layer the aim's ray runs on; empty draws no crosshair.
    std::string reticleLayer;
    Hud hud;
    std::optional<Modifier> modifier;
};

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::cathode::profile

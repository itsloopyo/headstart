// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "id_path.h"
#include "profile_shared.h"

// A game's profile for the id Tech 5 backend: the sections every backend
// shares (profile_shared.h), with paths written in id Tech's terms (id_path.h),
// plus what only this engine has. The engine gives the view, the level state
// and the pause itself; a profile adds the game's aim state, its trace mask
// and any game state that should hold the head pose off.
namespace uht::idt::profile {

inline constexpr char kEngine[] = "idtech5";

// The lean is kept out of walls by the engine's own traced translation. The
// contents mask is the game's, so the trace runs only where a profile names
// one. The default radius is the Wolfenstein mod's 5 inch margin, past its
// 3 inch near plane (wolfenstein-the-new-order-headtracking's notes
// "Canonical config audit").
struct Collision : uht::profile::CollisionShared {
    Collision() { radiusCm = 12.7; }
    std::optional<std::uint32_t> mask;
};

// The game's crosshair, drawn where the clean aim lands in the tracked view.
// Either a SWF sprite drawn at the middle of the screen, where the offset it
// is moved by moves the `follow` sprites too (prompts drawn around it), or a
// HUD element class (Void's Scaleform crosshair) whose update centres it,
// drawn instead over the point the aim hits.
struct Reticle : uht::profile::ReticleShared {
    Path sprite;               // the crosshair's idSWFSpriteInstance
    std::vector<Path> follow;  // more idSWFSpriteInstances moved with it
    Path view;                 // the renderView_t the game aims from
    std::string element;       // or the HUD element class, aimed from the view Setup draws
    std::uint32_t mask = 0;    // the contents mask the aim is traced with
};

// While the sights are up, the lean across the view moves the first-person
// origin the eye and the weapon are both built from, so the eye stays on the
// sights. The function that builds it is found by a string only it names.
struct Rig {
    Path origin;               // the idVec3 the first-person view is built from
    std::string function;      // a string only the function that writes it names
    // The rig works only while this reads `onlyWhileEquals` (on foot, not
    // mounted on a gun or a vehicle); none means always.
    std::optional<Path> onlyWhile;
    double onlyWhileEquals = 0;
};

struct Profile : uht::profile::Shared<Path> {
    bool levelGate = true;   // [gates] level: hold off outside a level being played
    bool pausedGate = true;  // [gates] paused: hold off while idGameLocal says paused
    Collision collision;
    std::optional<Reticle> reticle;
    std::optional<Rig> rig;
    // [lacks] light and head: what the game itself lacks, for a feature it
    // cannot have whatever the backend does (no torch, only hands drawn). The
    // feature log gives this as the reason in place of the backend's own.
    std::optional<std::string> lacksLight;
    std::optional<std::string> lacksHead;
    // id Tech 5 measures in inches; Void (Dishonored 2) in metres.
    double unitsPerMetre = 39.3701;
};

// Throws std::runtime_error on a file that does not parse, names a key, kind
// or path root it does not know, or asks for something this backend cannot do.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or
// also_exe names `exeName`, else the engine defaults. Profiles for other
// engines in the same folder are passed over.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::idt::profile

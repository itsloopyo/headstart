// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "creation_discovery.h"

// Starfield's held weapon, arms and laser sight are drawn in a pass of their
// own through a narrower projection than the world's. Drawn through the head's
// view, they swing further than the world does and leave the clean aim, so the
// barrel and the laser point away from the crosshair. The weapon pass is handed
// a camera of its own: the stock weapon as the clean camera would draw it, with
// the head's turn laid on through the world's projection
// (starfield-headtracking src/hooks/weapon_hook.cpp, weapon_pass.h).
namespace uht::creation::weapon {

// Addresses in the running module (creation_code.h FindWeaponPass).
struct Code {
    // void(bool previous, bool reset, const float* camera, const float
    // frustum[6], const bool* ortho, u64 jitter, u8 pass, void* out)
    std::uintptr_t build = 0;
    // u64(NiCamera*, void*): the NiCamera's world composed and its render
    // camera built from it
    std::uintptr_t submit = 0;
    // Where the builder reads the camera's eye and view, and how many bytes
    // of it it reads.
    std::int64_t eyeAt = 0;
    std::int64_t viewAt = 0;
    std::int64_t extent = 0;
};

// Throws when a detour does not go in, after taking out any that did.
void Install(const Layout& layout, Orientation orientation, const Code& code);

// A laser sight's beam is drawn with the world, from the head's eye, and
// starts where the game puts the laser module as the weapon pass would draw
// it about the clean camera, so under a head turn or lean it parts from the
// weapon as drawn. After the game places it, its start is moved to where the
// world pass shows the module as the compensated weapon pass draws it, its far
// end kept (starfield-headtracking src/game/laser_beam.cpp). Addresses in the
// running module and offsets as creation_code.h FindLaserBeam reads them.
struct Beam {
    std::uintptr_t update = 0;  // bool(entry*)
    std::int64_t firstPersonAt = 0;
    int nodeUpdateSlot = 0;
    std::uintptr_t updateFlags = 0;
    std::int64_t flagsAt = 0;
    std::int64_t beamAt = 0;    // the entry's beam node
    std::int64_t moduleAt = 0;  // the entry's laser module node
};

// Needs Install first. Throws when the detour does not go in.
void InstallBeam(const Beam& beam);

}  // namespace uht::creation::weapon

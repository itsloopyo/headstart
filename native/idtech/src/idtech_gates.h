// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "id_frame.h"
#include "idtech_discovery.h"
#include "idtech_profile.h"
#include <cameraunlock/memory/memory_view.h>

// What the profile has the backend read from the running game to decide a
// frame: what holds the pose off ([gates] menu_eyes and the [[gate]]s, which
// read a console variable in 32-bit id Tech 4 or a field of a live object in
// id Tech 6 and later; a path rooted at <gameFrameParms_t> reads the engine's
// frame parameters, found in the image as idtech_discovery.h FrameParms says),
// when the sights are up ([ads] aiming) and where the game's own aim trace
// ends ([reticle] aim_point).
namespace uht::idtech::gates {

// Binds the profile's object paths against the game's type tables and starts
// the searches for the objects and cvars they read. Throws, naming it, on a
// path this build of the engine cannot read.
void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, const profile::Profile& p, double cmPerUnit);

// Why the pose is held off on a view from `eye` looking along `axis`; empty
// when nothing holds it off.
std::string HeldBy(const idt::Vec3& eye, const idt::Mat3& axis);

// Whether the profile says when the sights are up, and whether they are.
bool ReadsAiming();
bool Aiming();

// How far ahead of the clean eye, along its forward, the game's aim trace
// ([reticle] aim_point) ends; infinite where the profile names none or the
// point does not read.
float AimDepth(const idt::Vec3& eye, const idt::Mat3& axis);
// The aim point's path as the profile gives it; empty when it names none.
const std::string& AimText();

}  // namespace uht::idtech::gates

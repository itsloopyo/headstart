// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "path.h"
#include "profile.h"
#include "reflection.h"

// What every part of the view hook works from: the game's reflection, its
// profile, and the player the frame being drawn is for, with the objects a
// profile path starts from. Written by player_view as each frame is posed, on
// the game's thread; Failed and GameProfile are read from any thread.
namespace uht::ue2::session {

// Once, before a detour is in. `processEventSlot` is ProcessEvent's byte
// offset in the vtable (discovery.h).
void Start(const Reflection& refl, Profile profile, std::uint32_t processEventSlot);

const Reflection& Refl();
const Profile& GameProfile();

// Runs a script function on `object` through its own ProcessEvent; `params`
// is the function's ParmsBlock.
void Invoke(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params);
// The ProcessEvent in `object`'s vtable.
std::uintptr_t ProcessEventOf(std::uintptr_t object);

// An exception thrown into the game's render would end the game, so a detour
// that catches one logs it as "<part>: <why>" and turns the pose off for the
// session: the followed rotators are let go and a crosshair clip goes back
// where its movie places it. Every detour then hands the game its own arguments.
void Fail(const char* part, const char* why);
bool Failed();

// What an object property of `obj` holds; 0 for no object or no property.
std::uintptr_t ObjectAt(std::uintptr_t obj, const std::optional<Property>& p);

// BioShock 2 draws the view for the controller in its menus and for the
// player's pawn in play; a pawn's view is posed for its controller. An
// Unreal Engine 1 pawn has no Controller and is posed for itself.
std::uintptr_t ControllerOf(std::uintptr_t actor);

// The controller this frame is drawn for. False when it is no player's, and
// the pose stays off it. `forgot` is set when it is of another class than the
// last, so every class read before has been dropped.
bool TakeController(std::uintptr_t controller, bool& forgot);
// Reads the controller's level. True when it is another than the last
// frame's: its classes may be gone, so every class read before is dropped.
bool TakeLevel();

std::uintptr_t Controller();
std::uintptr_t Level();
// The controller's Level property, the same in every actor.
const std::optional<Property>& LevelProperty();
std::uintptr_t LevelOf(std::uintptr_t controller);
// Unreal Engine 1's PlayerPawn is its own controller and has no Pawn.
std::uintptr_t PawnOf(std::uintptr_t controller);
// Who paused the level; 0 while it runs, or when its LevelInfo declares no Pauser.
std::uintptr_t Pauser();

// The object a profile path's root names now (path.h, kRoots).
std::uintptr_t Root(const std::string& root);
// The value at the end of `path`. Nothing, with `why`, when a link is None or
// a name does not resolve; `missing`, when given, says it was a name.
std::optional<Value> Read(const Path& path, std::string& why, bool* missing = nullptr);
// The object at the end of `path`; 0 with `why` when it does not read or is
// None. Throws, opening with `what` ("[reticle]"), when it ends in something
// that is no object.
std::uintptr_t ReadObject(const Path& path, const char* what, std::string& why);
bool AnyTruthy(const std::vector<Path>& paths);
// Whether any of the profile's [ads] aiming paths says the sights are up; one that does not read says no.
bool SightsUp(const Profile& profile);

}  // namespace uht::ue2::session

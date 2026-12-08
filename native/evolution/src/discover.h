// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "code.h"

// Every address the backend uses, read from the running game's own code when
// the backend starts. The Evolution engine registers each of its types by
// name ("Camera" under "/EE/Types/Engine/"), and a type's first virtual makes
// an instance of it, so the camera's class is found from its name.
namespace uht::evolution::found {

namespace code = ::uht::lionhead::code;

// The engine's camera, an entity: where it is and how it is turned (an
// affine world matrix whose rows are its right, up and forward axes and its
// place), and what the camera's matrix update derives from them for the
// renderer: the view (the world matrix's inverse), the view times the
// projection, the frustum, the axes and the eye. Every field is read off the
// camera's transform handler and update (Core).
struct Core {
    // The Camera class's vtable.
    std::uintptr_t cameraVtable = 0;
    // Its per-frame update (thiscall, one float: the frame's time): it keeps
    // last frame's view, takes the FOV from the camera's animation and
    // rebuilds the projection and the matrices that follow.
    std::uintptr_t update = 0;
    // Its transform handler (thiscall, no arguments): run when the entity
    // moves, it rebuilds the view from the world matrix, the axes, and then
    // the matrices that follow.
    std::uintptr_t transformed = 0;
    // The matrix update (thiscall, no arguments): the transform handler's
    // first call after it stores the axes, which the update calls too. It
    // derives the view times the projection, the frustum and the eye from the
    // view and the projection.
    std::uintptr_t viewProjection = 0;
    // The view (a 4x4 matrix the transform handler copies from the world
    // matrix's inverse) and the axes (forward, up and right rows, copied
    // from the world matrix).
    std::int32_t cameraView = 0;
    std::int32_t cameraAxes = 0;
    // The entity's place, which the transform handler moves into the view's
    // last row, and its world matrix, whose right, up and forward rows the
    // transform handler copies into the axes.
    std::int32_t entityPosition = 0;
    std::int32_t entityWorld = 0;
    // The FOV high, in degrees, that the update stores from the "fov"
    // channel, and the aspect: the first and second arguments the update's
    // projection builder hands the perspective matrix.
    std::int32_t cameraFov = 0;
    std::int32_t cameraAspect = 0;
};

// The Darkness II's player avatar, a D2Avatar made by the type "Jackie" under
// "/D2/Types/Game/" (the exe's own registered type names).
struct Player {
    // The class's vtable.
    std::uintptr_t avatarVtable = 0;
    // The byte the scripts' D2Avatar ReticuleIsVisible returns.
    std::int32_t reticleShown = 0;
    // The dword the scripts' BaseAvatar GetPostureModifiers returns. Its
    // lowest bit is the weapon zoomed.
    std::int32_t posture = 0;
    // The dword the avatar's GetHealth returns; 0 or below is dead.
    std::int32_t health = 0;
    // The handle the scripts' avatar GetPlayer returns, to the player that
    // controls the avatar. The handle of a Jackie no player controls leads
    // to nothing.
    std::int32_t playerHandle = 0;
    // The posture bit of PM_AIM, the scripts' posture modifier the HUD
    // script reads as zoomed; 0 when it is not found, with the reason in
    // Found::zoomMissing.
    std::uint32_t zoomBit = 0;
    // The vtable of the class the type "HumanPlayer" under
    // "/EE/Types/Engine/" makes, and the byte its IsLocal (the scripts'
    // HumanPlayer IsLocal) returns: the player at this machine. 0 when not
    // found, with the reason in Found::localMissing; then only a lone avatar
    // with a player is taken.
    std::uintptr_t humanPlayerVtable = 0;
    std::int32_t isLocal = 0;
    // The image's .rdata, where every class's vtable is.
    code::Range vtables;
};

// The game's Flash player (FlashInstanceImpl, "/EE/Types/UISys/"), one per
// movie. The HUD movie's reticle clips, "Reticule" and its siblings, sit on
// its stage where the movie put them and the game never moves them, so where
// a clip is drawn is set through the movie's own SetVariable.
struct Hud {
    std::uintptr_t flashVtable = 0;
    // thiscall (const char* path, double value), and thiscall (const char*
    // path) returning the value as text.
    std::uintptr_t setNumber = 0;
    std::uintptr_t getVariable = 0;
    // The movie's player the two hand on to, and its vtable offsets they
    // call.
    std::int32_t player = 0;
    std::int32_t playerSetNumber = 0;
    std::int32_t playerGetVariable = 0;
    // The stage scale (floats) and the screen size (ints) the instance's
    // ProjectPosition maps the picture onto the stage by: linearly, with
    // stage y growing down.
    std::int32_t scaleX = 0, scaleY = 0, width = 0, height = 0;
    // The image's code and .rdata, which a live instance's player's vtable
    // and its entries lie in.
    code::Range text, rdata;
};

struct Found {
    Core core;
    Player player;
    // Absent when the HUD's Flash instance is not found as the backend reads
    // it, with the reason in hudMissing; the reticle then stays the game's.
    std::optional<Hud> hud;
    std::string hudMissing;
    std::string zoomMissing;
    std::string localMissing;
};

// Everything, from the game's code. Throws when any part but the HUD, the
// zoom bit and the local human player is not found.
Found Discover(const code::Code& code);

const Found& Get();
void Install(Found found);

}  // namespace uht::evolution::found

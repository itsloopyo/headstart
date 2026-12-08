// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../../hpl3/src/frame.h"
#include "discover.h"

// The running game's objects, through what discovery found. The chain of
// pointers to them is read guarded: the objects come and go with maps and
// menus, and a read that meets nothing says so instead of taking the game
// down. The camera at the end of it is read and written directly, on the
// game's own thread, inside the draw that uses it.
namespace uht::hpl::game {

using CameraPose = ::uht::hpl3::CameraPose;

// The scene the HPL1 hooks were called on, which the player's camera and the
// physics world are read off; HPL2 reads both off the global object.
void SetScene(std::uintptr_t scene);

// The player's camera, 0 while there is none (and in HPL1, while the scene
// draws through another camera).
std::uintptr_t PlayerCamera();

struct Camera {
    CameraPose pose;
    double fov = 0;       // vertical, radians
    double aspect = 0;    // width over height
    double nearClip = 0;  // metres
    bool euler = true;    // the rotate mode builds the view from the angles
};
Camera ReadCamera(std::uintptr_t camera);
// The members of `drawn` that the camera still holds go back to `clean`'s; a
// member the game set while the pose was on keeps what it set. Either way the
// bytes are raised that have the view, frustum and move matrix built again.
void Restore(std::uintptr_t camera, const CameraPose& drawn, const CameraPose& clean);
// The pose onto the camera's members, with those bytes raised.
void WritePose(std::uintptr_t camera, const CameraPose& pose);
// Whether the two poses are the same once stored as the camera's floats.
bool SameOnCamera(const CameraPose& a, const CameraPose& b);

// Why the game itself says the head pose stays off now, or "" when it may go
// on: no player yet, a menu, the inventory, the journal or a load screen
// (HPL2's input state off play), a menu, the intro or the map loading text
// (HPL1's button handler off play) or one of the panels that take the input
// from the player (HPL1's death menu, notebook, inventory, numerical panel, or
// the player dying), or a script holding the player while `cutscenesTracked`
// is false.
std::string EngineHolds(bool cutscenesTracked);

// A registered script function the profile reads, called with no arguments.
double Call(const found::ScriptFunction& f);

// What a trace through the current map's physics world met.
struct Trace {
    enum class Result { Hit, Miss, Failed };
    Result result = Result::Failed;
    double distance = 0;  // metres, for a hit
    double normal[3] = {0, 0, 0};
    std::string why;  // for a failed trace
};
// The nearest body on the segment from `origin` along the unit `direction`
// for `reach` metres, leaving out characters (the player's own body among
// them) and bodies that do not collide, as the game's own attack ray does.
// Failed when there is no map, or the cast cannot be made.
Trace ClosestBody(const double origin[3], const double direction[3], double reach);

// HPL1: the player's cursor, in the GUI's virtual screen; false when there
// is no player.
bool ReadCursor(float out[2]);

// A model the player holds: the mesh entity a [[follow]] turns or [held]
// carried takes with the eye, and the name
// the game gives what is held (Penumbra's "Flashlight", Amnesia's "lantern").
struct HeldModel {
    std::uintptr_t entity = 0;
    std::string name;
};
// What the hands hold now, into `out`; empty when there are no hands, or the
// hands object is not the one discovery found (HPL2's, by its vtable). `out`
// keeps its storage from call to call.
void HeldModels(std::vector<HeldModel>& out);
// The entity's local matrix (16 floats at `offset`); false when it cannot be read.
bool ReadMatrix(std::uintptr_t entity, std::int32_t offset, float out[16]);

// [base] + offset, read as two floats (the HUD set's virtual size).
bool ReadBaseFloats(std::int32_t offset, float out[2]);
// [base] + offset, read as a pointer (the game HUD set).
std::uintptr_t ReadBasePointer(std::int32_t offset);

}  // namespace uht::hpl::game

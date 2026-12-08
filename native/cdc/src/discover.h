// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "code.h"

// Every address, member offset and vtable slot the backend uses in
// the cdc engine of Deus Ex: Human Revolution and its Director's Cut,
// read from the running game's own code when the backend starts: nothing is
// pinned to a build. The anchors are the engine's RTTI (CameraManager,
// PlayerCamera, NsReticleMovieController, ScaleformMovieInstance), its input
// binding names ("ironsightleave") and
// Scaleform's own error text; from each anchor the code is followed by its
// shape. A part whose search finds nothing, or more than one answer, is left
// out and says why, and only the features that need it go without.
namespace uht::cdc::found {

namespace code = ::uht::obscure::code;

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

// The camera manager and the camera it updates.
struct Camera {
    // CameraManager::Update (thiscall, no arguments): it updates the active
    // camera, copies its matrices and stores tan(vertical FOV / 2) on itself.
    std::uintptr_t update = 0;
    // The manager's active camera pointer, and where Update stores the tangent.
    std::uint32_t active = 0, tanHalfFov = 0;
    // The camera's own vtable slots: its vertical FOV in radians (thiscall,
    // returns on the x87 stack) and its camera-to-world transform (thiscall,
    // returns a pointer to 16 floats: rows right, down, forward, position).
    std::uint32_t fovSlot = 0, worldSlot = 0;
    // The member the player camera's world slot returns.
    std::uint32_t worldMember = 0;
    // The manager's slot that hands the active camera's world slot on.
    std::uint32_t managerWorldSlot = 0;
    // The player camera's class vtable: every other camera (cutscenes,
    // scripted shots) is left as the game draws it.
    std::uintptr_t playerCamera = 0;
    // The return addresses of the world reads that build the drawn view: the
    // render camera's matrices, the world-to-screen projection and the
    // cursor's pick ray. Every other read is aim and gameplay.
    std::set<std::uintptr_t> renderReads;
};

// The globals the frame is drawn with.
struct Frame {
    // The aspect the engine projects through (float: tan of half the
    // horizontal FOV over tan of half the vertical), and the near clip plane
    // in world units (float).
    std::uintptr_t aspect = 0, nearPlane = 0;
};

// The world trace the weapon's aim cast runs, and the world's scale.
struct Trace {
    // The aim cast (thiscall on the reticle controller, returns metres on the
    // x87 stack): how far the clean aim reaches.
    std::uintptr_t aimCast = 0;
    // The collision world global, its trace's vtable slot and the query kind
    // the aim cast passes it.
    std::uintptr_t world = 0;
    std::uint32_t traceSlot = 0, kind = 0;
    // World units per metre (the aim cast's metres are units times 1/this).
    double unitsPerMetre = 0;
};

// The most room a trace's hit record is taken to need; a wider record found
// is refused as a misreading of the aim cast's stack.
inline constexpr std::uint32_t kMaxHitBytes = 0x100;

// The record the trace fills, by the aim cast's own stack: the room it leaves
// the record below the next argument it passes, and the row (four floats) the
// start is subtracted from to measure the hit, the point the trace stopped at.
struct Hit {
    std::uint32_t size = 0, point = 0;
    // The surface normal: the row of the record a caller of the same trace
    // scales by a number. Nothing, with `normalWhy`, when the callers do not
    // agree on one; the lean then measures the surface with rays of its own.
    std::optional<std::uint32_t> normal;
    std::string normalWhy;
};

// The player entity: getter(*context) + member, as the camera manager reads it.
struct Player {
    // The context global; its getter answers [context + index * 4] for the
    // index at [context + slot], and the entity is at that record + member.
    std::uintptr_t context = 0;
    std::uint32_t slot = 0, member = 0;
};

// The crosshair's Flash movie, moved as a whole onto the clean aim.
// The bytes the reticle builds a GFx value in.
inline constexpr std::uint32_t kGfxValueBytes = 64;

struct Reticle {
    // NsReticleMovieController::Update (thiscall, float dt).
    std::uintptr_t update = 0;
    // The controller's movie, the movie's visible rect slot and its stage size
    // (thiscall, both fill 4 floats).
    std::uint32_t movie = 0, visibleRectSlot = 0;
    std::uintptr_t stageSize = 0;
    // ScaleformMovieInstance's vtable, and its members at the SetVariable and
    // visible rect slots.
    std::uintptr_t movieVtable = 0, setVariable = 0, visibleRect = 0;
    // The movie's SetVariable (thiscall: path, GFx value), and the GFx
    // movie it forwards to with its own SetVariable at `gfxSetVariable`.
    std::uint32_t setVariableSlot = 0, gfxMovie = 0, gfxSlot = 0;
    std::uintptr_t gfxSetVariable = 0;
    // The GFx value SetVariable takes, which the reticle builds in
    // kGfxValueBytes: its type at +gfxType, which is
    // gfxNumberType for a number, and the number, a double, at +gfxNumber.
    std::uint32_t gfxType = 0, gfxNumberType = 0, gfxNumber = 0;
    // A child movie (the crosshair is one) keeps the same two slots and hands
    // both on to its parent movie at `parent`.
    std::uintptr_t childVtable = 0, childSetVariable = 0, childVisibleRect = 0;
    std::uint32_t parent = 0;
};

// The sights: the player controller's IsInState (thiscall, state id) asked for
// the state the game's own "ironsightleave" binding tests. The controller is
// the pawn's, at `controller`.
struct Sights {
    // The player's pawn from its instance (cdecl, the instance; null when it has none).
    std::uintptr_t pawnOf = 0;
    std::uintptr_t isInState = 0;
    std::uint32_t controller = 0, state = 0;
    // The player controller's class vtable, which the controller is checked against.
    std::uintptr_t controllerVtable = 0;
};

struct Found {
    Camera camera;
    Part<Frame> frame;
    Trace trace;
    Part<Hit> hit;
    Part<Player> player;
    Part<Reticle> reticle;
    Part<Sights> sights;
};

// Reads the image's code. Throws when the aim cast, whose trace this is, or the
// camera is not found; any other part that is not found has its `why`.
Found Discover(const code::Code& code);

}  // namespace uht::cdc::found

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// Everything the backend uses, read from the running game's own code when it
// starts: Frictional Games' HPL1 (the Penumbra games) and HPL2 (Amnesia: The
// Dark Descent), both 32-bit. Functions are found through the strings the
// engine logs and the declarations it registers its script functions under,
// struct members out of the code that reads them, and Amnesia's own classes
// through their RTTI (HPL1 builds carry none). A part whose search finds
// nothing, or more than one answer, is left out and says why; the core throws.
namespace uht::hpl::found {

namespace code = ::uht::lionhead::code;

// Which engine the game is built on, told apart by its main loop: HPL1 asks
// the scene to cull (UpdateRenderList) and then to draw (Render), HPL2 makes
// the one call that does both.
enum class Generation { Hpl1, Hpl2 };

// The camera, as the code that builds its view reads it. Both generations
// keep a position in metres, then pitch, yaw and roll in radians, and build
// the view as Rz(-roll) * Rx(-pitch) * Ry(-yaw) * T(-position) from them
// while the rotate mode is Euler (0); the FOV is vertical, in radians.
struct CameraLayout {
    std::int32_t position = 0;
    std::int32_t pitch = 0, yaw = 0, roll = 0;
    std::int32_t fov = 0, aspect = 0, nearClip = 0;
    std::int32_t rotateMode = 0;
    // The bytes the setters raise so the view, the frustum and the move
    // matrix are built again from the members.
    std::vector<std::int32_t> dirty;
};

// A script function the game registers, by the name in its declaration
// ("float GetPlayerHealth()"): the function the script engine calls and what
// it returns ('b' bool, 'i' int, 'f' float, 's' a string, 'v' nothing).
struct ScriptFunction {
    std::uintptr_t function = 0;
    char returns = 'v';
    std::string declaration;
    // The function's first return pops nothing, as a __stdcall function
    // with no arguments returns.
    bool popsNothing = false;
};

// The player's own "is active" byte, which the game clears while a script
// holds the player (SetPlayerActive(false)).
struct PlayerActive {
    std::int32_t offset = 0;
};

// Amnesia's input state: the object whose vtable is `vtable` that the global
// object holds (found at run time among its members), and the int at `state`
// in it, `game` (the state its constructor starts it in)
// in play and another value for every menu, the inventory, the journal and the
// load screen.
struct InputState {
    std::uintptr_t vtable = 0;
    std::int32_t state = 0;
    std::int32_t game = 0;
};

// One test HPL1's button handler makes in play before it hands the input to
// the player, each for something that takes the input instead (the death
// menu, the player dying, the numerical panel, the notebook, the inventory):
// a byte of, or a bool getter (thiscall, a leaf) on, the object at
// [[handler + path[0]] + path[1]] ... The input goes to the player only when
// every one is false.
struct Panel {
    std::vector<std::int32_t> path;
    std::int32_t byte = -1;
    std::uintptr_t getter = 0;
};

// Penumbra's cButtonHandler: found at run time among the global object's
// members as the object whose vtable holds `update`; the int at `state` in it
// is `game` in play and another value for the menus, the intro, the credits
// and the map loading text.
struct ButtonHandler {
    std::uintptr_t update = 0;
    std::int32_t state = 0;
    std::int32_t game = 0;
    std::vector<Panel> panels;
};

struct Core {
    Generation generation = Generation::Hpl2;
    // cScene::Render: the frame's world draw, called from the engine's main
    // loop. HPL2's builds the frustum it culls with from the camera; HPL1
    // culls before it, in cScene::UpdateRenderList (0 for HPL2), and both
    // read the camera at the scene's `sceneCamera`.
    std::uintptr_t render = 0;
    std::uintptr_t updateRenderList = 0;
    std::int32_t sceneCamera = 0;
    // HPL1: the scene's current world, whose members hold the physics world.
    std::int32_t sceneWorld = 0;
    CameraLayout camera;
    // The game's one global object (gpBase, Penumbra's gpInit), its player,
    // and the player's camera: [[base] + player] + playerCamera. HPL1's
    // player camera is found at run time, as the member of the player that
    // holds the scene's camera (0 here).
    std::uintptr_t base = 0;
    std::int32_t player = 0;
    std::int32_t playerCamera = 0;
    PlayerActive active;
    InputState input;        // HPL2
    ButtonHandler buttons;   // HPL1
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
};

// The current map's physics world and how to cast a ray through it, and the
// two bytes of a physics body a trace leaves out by: a body that is a
// character, or does not collide, is passed through. HPL2 reaches the world
// at [[[base] + chain[0]] + chain[1]] ... and calls CastRay through the slot
// of its vtable; HPL1 calls `castRay` itself, on the member of the scene's
// current world whose vtable holds it.
struct Physics {
    std::vector<std::int32_t> chain;
    std::uintptr_t worldVtable = 0;  // cPhysicsWorldNewton's
    std::int32_t castRaySlot = 0;
    std::uintptr_t castRay = 0;
    std::int32_t bodyIsCharacter = 0;
    std::int32_t bodyCollides = 0;
};

// Amnesia's crosshair: cLuxPlayer::DrawHud draws it through
// cGuiSet::DrawGfx on the game HUD set, [base] + hudSet, from the call that
// returns to `drawnFrom`, centred in the HUD's centre area. The set spans
// the two floats at [base] + virtualSize across the whole screen (the
// member cLuxBase::InitGame hands the set's SetVirtualSize).
struct Crosshair {
    std::uintptr_t drawHud = 0;
    std::uintptr_t drawGfx = 0;
    std::uintptr_t drawnFrom = 0;
    std::int32_t hudSet = 0;
    std::int32_t virtualSize = 0;
};

// Penumbra's crosshair: cPlayer::OnDraw draws it through the gfx drawer's
// two DrawGfxObject overloads, (gfx, position) and (gfx, position, size,
// colour, flip h, flip v, angle), from the calls that return to `drawnFrom`,
// at the player's cursor
// (two floats at `cursor` in the player) less half its image. The cursor
// rests at `centre`, the middle of the GUI's virtual screen, which is twice it.
struct Cursor {
    std::uintptr_t onDraw = 0;
    std::uintptr_t draw = 0;       // (gfx, position)
    std::uintptr_t drawSized = 0;  // (gfx, position, size, colour, flip h, flip v, angle)
    std::vector<std::uintptr_t> drawnFrom;
    std::int32_t cursor = 0;
    float centre[2] = {0, 0};
};

// Where a std::string keeps its characters (inline while its capacity is
// under 16, else a pointer to them there), its length and its capacity. HPL1
// and HPL2 were built with different compilers, which lay it out differently.
struct StringLayout {
    std::int32_t text = 0, size = 0, capacity = 0;
};

// What the player holds up in front of the camera, which a [[follow]] turns
// with the head and [held] carried takes through a lean. The hands object is at [[base] + chain[0]] + chain[1] ...;
// each of its members at `held` points at a held object (0 when nothing is
// held there) named by the std::string at `name` in it. The mesh entity that
// is moved is the held object's member at `entity`, or with `entityOfHands`
// the hands' own (HPL2's arms, with the held object hung on a bone of theirs).
// Penumbra's cPlayerHands holds two hud models, the flashlight, the glowstick
// or the flare in the first and the item in use (thrown or swung) in the
// second;
// Amnesia's cLuxPlayerHands holds the arms and its current hand object, the lantern.
struct Hands {
    std::vector<std::int32_t> chain;
    std::vector<std::int32_t> held;
    std::int32_t name = 0;
    StringLayout text;
    std::int32_t entity = 0;
    bool entityOfHands = false;
    // iEntity3D::SetMatrix(const cMatrixf&), thiscall: copies the matrix into
    // the entity's local matrix at `localMatrix` and has its children, lights
    // among them, follow. A held model has no parent, so its local matrix is
    // where it is in the world.
    std::uintptr_t setMatrix = 0;
    std::int32_t localMatrix = 0;
    // HPL2: cLuxPlayerHands' vtable, which the hands object must hold. 0 for
    // HPL1, whose builds carry no RTTI.
    std::uintptr_t vtable = 0;
};

struct Found {
    Core core;
    std::map<std::string, ScriptFunction> scripts;
    Part<Physics> physics;
    Part<Crosshair> crosshair;  // HPL2
    Part<Cursor> cursor;        // HPL1
    Part<Hands> hands;
};

// Everything, from the game's code. Throws when the core is not found.
Found Discover(const code::Code& code);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::hpl::found

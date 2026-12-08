// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// Every address the backend uses, read from the running game's own code when
// the backend starts. Each part is found on its own; a part whose search finds
// nothing, or more than one answer, is left out and says why, and only the
// features that need it go without.
namespace uht::lionhead::found {

// The camera: the two builders that make it from an eye and a target, the
// matrices they write and the screen-to-world ray every pick goes through.
struct Core {
    // The builders: (from, to) for the game's cameras, and (from, to, rotation)
    // for the scripted ones. Both __fastcall.
    std::uintptr_t build = 0, buildScripted = 0;
    // The clean view (4x3, row vectors: rows 0-2 the basis, row 3 the
    // translation), the eye it was built from, the render's copy scaled by the
    // projection and its byte copy, and the inverse of the scaled one.
    std::uintptr_t view = 0, eye = 0, scaled = 0, mirror = 0, inverse = 0;
    // The two projection scales the builders multiply the view's x and y by.
    std::uintptr_t scaleX = 0, scaleY = 0;
    // void __fastcall(float* out, float* in): out = inverse(in).
    std::uintptr_t invert = 0;
    // Screen point to world ray, __fastcall(int* point, float* out, float depth).
    std::uintptr_t screenToWorld = 0;
    // What it reads: the screen's half size in pixels, the near plane's half
    // size and the near plane.
    std::uintptr_t halfX = 0, halfY = 0, nearHalfX = 0, nearHalfY = 0, nearPlane = 0;
    // The frame's world draw, __thiscall.
    std::uintptr_t worldDraw = 0;
    // The return addresses of the builder calls that make the 3D HUD's own
    // camera, which carries no head.
    std::vector<std::uintptr_t> hudBuilds;
};

// What is under the cursor: the per-frame pick (__thiscall), the cursor it
// reads, the copy of it every object pick compares against and where the
// pick's own ray through the cursor returns to. The object pick,
// __cdecl(int, float*, float), projects a thing through the scaled view and
// compares it with that copy.
struct Pick {
    std::uintptr_t pick = 0, cursor = 0, snapshot = 0, rayReturn = 0;
    std::uintptr_t objectPick = 0;
};

// The box drawn behind a name the hand is over: its setup unprojects the
// box's corners from the screen, as the name is drawn there, and the calls it
// makes to the screen-to-world ray return to `rayReturns`.
struct NameBox {
    std::uintptr_t setup = 0;
    std::vector<std::uintptr_t> rayReturns;
};

// The points the game projects to the screen and casts back into the world:
// the marker drawn by the hand while the camera is moved, and the logo's
// letters. `project` is world point to screen through the scaled view,
// __fastcall(const float* world, int* x, int* y, float* depth); the calls to it
// whose pixel is then cast back return to `returns`.
struct CastBack {
    std::uintptr_t project = 0;
    std::vector<std::uintptr_t> returns;
    // The marker's help label is drawn beside its pixel on the screen: the
    // label's draw, __cdecl with eleven arguments, the fifth and sixth the
    // pixel, and where the marker's ray and its call to that draw return to.
    std::uintptr_t label = 0, markerRayReturn = 0, labelReturn = 0;
};

// The glow and the trail round a miracle's gesture, which the 3D HUD's own
// camera draws at a place on the screen: the function that casts that place
// into the world for them, and what its calls to the ray return to.
struct GestureGlow {
    std::uintptr_t place = 0;
    std::vector<std::uintptr_t> rayReturns;
};

// The sea's draw, __thiscall.
struct Sea {
    std::uintptr_t draw = 0;
};

// The land and the camera volumes the game's own camera stays out of.
struct Land {
    // float __fastcall(const int32_t* mapXZ): the land's height at a map
    // position, 16.16 fixed point in 10-unit cells; sea level off the map.
    std::uintptr_t height = 0;
    // bool __cdecl(float x, float y, float z): inside a registered camera
    // volume, each widened by the camera's radius, which is read from there.
    std::uintptr_t inVolume = 0, cameraRadius = 0;
};

// What says the player is not at play. The frontend's active panel, a pointer
// that is set while one of its panels (the main menu over the paused land,
// options, saves) is up and null in play.
struct Menu {
    std::uintptr_t activePanel = 0;
};

// The camera's current mode, which a script's camera is one of: the game is
// the pointer at `game`, its camera the pointer at game + `camera`, and the
// mode the pointer at camera + `modes` + 4 * the int at camera + `modeIndex`
// (none when that is negative). The script's mode is the class whose
// complete-object vtable is one of `scriptVtables`.
struct ScriptCamera {
    std::uintptr_t game = 0;
    std::int32_t camera = 0, modeIndex = 0, modes = 0;
    std::vector<std::uintptr_t> scriptVtables;
};

// Whether the game is a multiplayer one, as the game itself asks: the game's
// session (the pointer at game + `session`) answers IsSinglePlayer, a
// __thiscall export of LHMultiplayerR.dll whose address the loader puts at
// `isSinglePlayer`. No session is a single player game. A session the exe
// builds has the exe's own copy of LHSession's vtable, one of `sessionVtables`.
struct Multiplayer {
    std::uintptr_t game = 0;
    std::int32_t session = 0;
    std::uintptr_t isSinglePlayer = 0;
    std::vector<std::uintptr_t> sessionVtables;
};

// The game's screen and what is laid out by its size. All of it or none: a
// screen made wider with one of these missing is a broken one.
struct Display {
    // The screen object and its fields: the size (two words), the colour depth
    // (a byte), the IDirectDraw7 and whether the game is in a window.
    std::uintptr_t screen = 0;
    static constexpr int kWidth = 0x8, kHeight = 0xA, kDepth = 0x14, kDirectDraw = 0x2C, kWindowed = 0x64;
    // The mode switch, __thiscall(width, height, depth), and the flip, __thiscall(int).
    std::uintptr_t setMode = 0, flip = 0;
    // What the game's switch between a window and the full screen calls round
    // setMode: before it, void(), and after it, __cdecl(int) under the lock and
    // then __thiscall on the screen.
    std::uintptr_t dropSprites = 0, remakeSprites = 0, spriteLock = 0, placeScreen = 0;
    // The projection's screen size, __fastcall(width, height), and the
    // horizontal FOV in radians, __stdcall(float), which it also sets.
    std::uintptr_t setSize = 0, setFov = 0;
    // The constant a cinematic's bars are sized by, and the operands of the
    // instructions that read it for that.
    std::uintptr_t barConstant = 0;
    std::vector<std::uintptr_t> barOperands;
    // The sea's strip has a pair of vertices for every two rows of the screen:
    // its freeing, void(), and its making, __fastcall(height).
    std::uintptr_t seaFree = 0, seaMake = 0;
    // The 800 that dragging the camera divides by the screen's width, and the
    // operand of the instruction that reads it for that.
    std::uintptr_t dragConstant = 0, dragOperand = 0;
    // Whether models are kept in vertex buffers made for the Direct3D device
    // (an int); the mode switch replaces the device and not them.
    std::uintptr_t hardwareTnl = 0;
    // The rectangle of a cinematic's text, __thiscall(int rect[4]), and where
    // its call returns to each time the text is updated. The text is a pointer
    // in the same object, and keeps the height it was made for in two floats.
    std::uintptr_t textRect = 0, textRectReturn = 0;
    static constexpr int kText = 0x14, kTextHeight = 0x9C, kTextFullHeight = 0xA0;
    // The draw of a picture or a video frame, __thiscall(colour, x, y, width,
    // height, int, int), the picture's own size its first two words.
    std::uintptr_t picture = 0;
    // A miracle gesture's place on the screen, __cdecl(which, from, to).
    std::uintptr_t gestureRect = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
};

struct Found {
    Core core;
    Part<Pick> pick;
    Part<NameBox> nameBox;
    Part<CastBack> castBack;
    Part<GestureGlow> gestureGlow;
    Part<Sea> sea;
    Part<Land> land;
    Part<Menu> menu;
    Part<ScriptCamera> scriptCamera;
    Part<Multiplayer> multiplayer;
    Part<Display> display;
};

// Everything, from the game's code. Throws when the core is not found; any
// other part that is not found has its `why`.
Found Discover(const code::Code& code);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::lionhead::found

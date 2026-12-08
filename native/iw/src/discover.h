// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#ifdef _WIN64
#include "code64.h"
#else
#include "code.h"
#endif

// Every address and member offset the backend uses in an IW engine game,
// read from the running game's own code when the backend starts: nothing is
// pinned to a build. The anchors are the names its console variables are
// registered under ("cl_paused", "cg_fov", "cg_crosshairDynamic", and in
// the 32-bit build "cg_drawCrosshair"), the names of its script functions
// ("playerads", "isalive", "bullettrace", and in the 32-bit build
// "physicstrace") and, in the 32-bit build, the renderer's own error text
// ("R_RenderScene: NULL worldmodel"); from each
// anchor the code is followed by its shape. The game's code is read as it
// runs. A part whose search finds nothing, or more than one answer, is left
// out and says why, and only the features that need it go without.
//
// The 32-bit build reads Call of Duty 4 (discover.cpp); the 64-bit one reads
// the 64-bit Modern Warfare 2 single player (discover64.cpp), the same
// engine's next generation compiled for x64, where every function the backend
// hooks or calls takes its arguments by the Microsoft x64 convention.
namespace uht::iw::found {

#ifdef _WIN64
namespace code = ::uht::iw::x64;
#else
namespace code = ::uht::obscure::code;
#endif

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

// The scene the client game hands the renderer once a frame.
struct Scene {
    // What the refdef is handed to: in the 32-bit build R_RenderScene, which
    // takes it in eax; in the 64-bit one the client game's call into the
    // renderer, which takes it in rcx.
    std::uintptr_t renderScene = 0;
    // The client game's draw of the 3D view, which ends by handing the
    // renderer the refdef: `mov eax, refdef ... jmp R_RenderScene` (cdecl, no
    // arguments) in the 32-bit build, `lea rcx, refdef ... jmp` in the
    // 64-bit one (the local client's number in ecx).
    std::uintptr_t drawActive = 0;
    // The refdef global, and where in it the view origin is (three floats),
    // the view's axes (forward, left and up, nine floats) and the tangents of
    // half the FOV, horizontal then vertical. The origin is where the
    // renderer's call first reads the refdef it is handed; the tangents are
    // the two floats the code that reads cg_fov writes into the refdef; the
    // axes are what the game hands on beside the origin.
    std::uintptr_t refdef = 0;
    std::uint32_t origin = 0, axes = 0, tanX = 0, tanY = 0;
};

// Console variables the game registers: the global that holds each one's
// dvar_t, and where in a dvar_t its current value is.
struct Dvar {
    std::uintptr_t global = 0;
    std::uint32_t current = 0;
};

// Where the crosshair goes: the client game's projection of the aim (with
// its recoil) through the refdef, as an offset from the screen's centre in
// the 640 by 480 virtual screen the HUD is drawn on. In the 32-bit build it
// takes the client game's state in edx and writes x to the [edi] and y to the
// [esi] it is handed, with no stack arguments; in the 64-bit one it takes the
// client game's state, then where x goes, then where y goes.
struct Crosshair {
    std::uintptr_t calc = 0;
    // The two scales it multiplies by: -320 for x and -240 for y.
    double scaleX = 0, scaleY = 0;
    // The crosshair's draw (one argument), which calls `calc` and then
    // draws at what it placed only while cg_crosshairDynamic is on: off (the
    // default) it draws at the centre.
    std::uintptr_t draw = 0;
    Dvar dynamic;
};

// The player's sights: the client game's predicted player state, and its
// fraction of the way the weapon has come up to the sights (0 at the hip, 1
// with the sights up), the one the "playerads" script function answers.
// "playerads" reads it through the server's client, so the offset holds for
// the predicted player state only because a client starts with its player
// state; the rig read it rising and falling with the sights (run v3).
//
// The 64-bit build is handed no predicted player state as an address, so it
// reads the fraction where "playerads" does: through the player's entity
// (entity 0 of `entities`) and its client, whose player state starts at the
// client.
struct Sights {
#ifdef _WIN64
    std::uintptr_t entities = 0;
    std::uint32_t client = 0;
#else
    std::uintptr_t playerState = 0;
#endif
    std::uint32_t adsFraction = 0;
};

// The player's entity: the game's entity array, the size of one entity, and
// the health "isalive" tests above 0. The player is entity 0, whose client
// pointer (at `client`) is not null while a level is up.
struct Life {
    std::uintptr_t entities = 0;
    std::uint32_t size = 0, client = 0, health = 0;
};

// How many bytes the backend keeps for the trace's results.
inline constexpr std::uint32_t kTraceResultsRoom = 0x100;

#ifdef _WIN64
// The trace "bullettrace" runs: results, start, end, the entity to skip, the
// contents mask, and a pointer "bullettrace" passes as null. It builds the
// skip record from the entity itself and traces a line. In the results, the
// fraction of the way the line went is the float "bullettrace" reads first,
// and the hit's normal (three floats) is the one place further in that it
// hands on by its address.
struct Trace {
    std::uintptr_t trace = 0;
    // The contents mask "bullettrace" passes when it is asked to hit
    // characters: what a bullet hits.
    std::uint32_t mask = 0;
    std::uint32_t fraction = 0, normal = 0;
};
#else
// The game's world trace, the one the "bullettrace" and "physicstrace"
// script functions both run (found as the one call they share): results in edi, the box's mins in eax, then on the
// stack start, maxs, end, the entity to skip, the contents mask and three
// flags (cdecl). The skip is built by `skip` (the entity number in edx, the
// record in ecx). A line trace passes the origin vector as both mins and maxs.
// In the results, the fraction of the way the line went is the float both
// handlers read first, and the hit's normal (three floats) is the one place
// further in that "bullettrace" hands on by its address.
struct Trace {
    std::uintptr_t trace = 0, skip = 0, zero = 0;
    std::uint32_t fraction = 0, normal = 0;
    // The contents mask and flags "bullettrace" passes: what a bullet hits,
    // characters included. The rig showed it stopping at walls (run v3);
    // "physicstrace"'s mask let a lean through one (run v4).
    std::uint32_t mask = 0;
    std::uint32_t flags[3] = {};
};
#endif

// The client game's projection of a point onto the HUD's 640 by 480 screen
// for what it pins to the world, apart from the crosshair. Its one stack
// argument is the point less the refdef's origin; it writes x to [edi] and y
// to [edi+4] (y = -240 * up / (forward * tan of half the vertical FOV), x
// likewise with -0.5 times `aspect`'s float times 480 across) and returns in
// al whether the point is in front. It builds the axes from the view's
// angles, not the refdef's axes. It sets no edi of its own: the [edi] it
// writes is the caller's.
//
// In the 64-bit build it takes the local client's number, the screen
// placement, the point less the refdef's origin and where x and y go, and
// returns in al whether the point is in front (otherwise it puts the point at
// the screen's edge). It reads the refdef's axes and tangents itself and
// places the point in the placement's real pixels, x = width / 2 * (1 - left
// / (forward * tan of half the horizontal FOV)) and y likewise, the width and
// height being the two floats at `size` in the placement.
struct HudProjection {
#ifdef _WIN64
    std::uintptr_t project = 0;
    std::uint32_t size = 0;
#else
    std::uintptr_t project = 0, aspect = 0;
#endif
};

#ifndef _WIN64
// The name of the character under the crosshair, drawn as text a fixed
// distance below the screen's centre: the draw that reads the
// "friendlyNameFontSize" dvar, called from the HUD's draw with the local
// client's number in eax and no stack arguments (ret), and the text draw it
// calls, whose callers pop 0x2c bytes: the screen placement, the text, the
// font, then x and y as offsets from the centre in the HUD's 640 by 480
// units, with the two alignments in eax and ecx.
struct NamePopup {
    std::uintptr_t draw = 0, text = 0;
};
#endif

struct Found {
    code::Image image;
    Scene scene;
    Part<Dvar> paused;
    Part<Dvar> fov;
    Part<Crosshair> crosshair;
    Part<Sights> sights;
    Part<Life> life;
    Part<Trace> trace;
    Part<HudProjection> hud;
#ifndef _WIN64
    // The client game's draw of the HUD, the function the crosshair's draw is
    // called from, when the frame calls it straight before the 3D view's
    // draw (Call of Duty 4 does, from one place). The crosshair is placed in
    // it, so the frame's pose has to be worked out before it runs.
    Part<std::uintptr_t> hudDraw;
    Part<NamePopup> namePopup;
#endif
};

// Reads the image's code. Throws only when there is no scene to pose.
Found Discover(const code::Code& code);

}  // namespace uht::iw::found

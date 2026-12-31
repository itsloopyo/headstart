// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "image.h"

// What the Respawn backend finds in Titanfall 2's client.dll and engine.dll,
// read from the code itself: the class names in their RTTI, the shapes of the
// calls between them, and the names the client hands its own networking. No
// address or offset is carried from one build to the next.
// After titanfall-2-headtracking src/build_profile.cpp, whose pinned build
// (client.dll TimeDateStamp 0x5A271254) the tests check these against.
namespace uht::respawn {

using source::Image;
using source::Va;

// "RVA 0x..." for an address in `image`, as log lines and errors name one.
std::string Rva(const Image& image, Va va);

// The frame's camera. CViewRender::Render preps three render views (main,
// world, skybox) and asks an updater to build the main one from a CViewSetup
// through BuildRenderView(setup, out); the world view is then copied from the
// main one, and the frustum built from it. A pose put into the setup's origin
// and angles for that one call reaches the world, the culling and the weapon.
struct RenderFound {
    Va vtable = 0;            // CViewRender's complete-object vtable
    Va render = 0;            // CViewRender::Render
    Va renderView = 0;        // CViewRender::RenderView, the slot Render calls with the main view
    Va updater = 0;           // Render's callee that builds the main view
    Va buildRenderView = 0;   // BuildRenderView(setup, out)
    // Where BuildRenderView returns to in the updater: the one call that
    // builds the main view, so a detour tells it from shadow and other views.
    Va mainBuildReturn = 0;
    std::uint32_t mainView = 0;  // the main render view, from CViewRender's `this`
    // In the CViewSetup BuildRenderView reads.
    std::uint32_t origin = 0;  // Vector, inches
    std::uint32_t angles = 0;  // QAngle, degrees
    std::uint32_t tanFov = 0;  // tan of half the horizontal FOV
    std::uint32_t nearPlane = 0;  // inches
};

// Throws with what was not found.
RenderFound FindRender(const Image& client);

// The crosshair. RenderView calls a submitter with the local player; it
// allocates one transform block for the whole crosshair, hands it to every
// element's RUI instance, and calls a filler with each instance. The block's
// first record holds the crosshair's offset from the centre of the frame, in
// the instance's pixels.
struct CrosshairFound {
    Va submitter = 0;                // Submit(C_Player*)
    Va filler = 0;                   // Fill(instance, ...)
    std::uint32_t transform = 0;     // instance: the block
    std::uint32_t size = 0;          // instance: the frame's width and height, floats
    std::uint32_t blockOrigin = 0;   // block: x and y from the centre, pixels, y down
};

CrosshairFound FindCrosshair(const Image& client, Va renderView);

// Where the CViewSetup keeps the Titan cockpit's placement. The cockpit is a
// viewmodel: C_Titan_Cockpit places it from the player's clean view, turned by
// a fraction of the pitch and by the cockpit's own sway, into an origin and
// angles of the setup. BuildRenderView copies them into the main render view,
// and RenderView draws the cockpit with its CAMERA_BASE attachment at that
// place in the world, seen through the main view. Found from there: the pair of
// the main view's fields RenderView makes a matrix of for the callee that asks
// the cockpit for CAMERA_BASE, taken back through BuildRenderView's copy. On
// foot the two follow the eye, and nothing draws from them.
struct CockpitFound {
    std::uint32_t origin = 0;  // Vector, inches
    std::uint32_t angles = 0;  // QAngle, degrees
};

CockpitFound FindCockpit(const Image& client, const RenderFound& render);

// The client's world-to-screen, WorldToScreen(int* x, int* y, const Vector&
// world, int width, int height, int offsetX, int offsetY), through which every
// world-pinned HUD mark is placed (titanfall-2-headtracking
// src/world_marker_hook.h). Found by its shape: it fetches the main view's
// world-to-screen matrix through CViewRender's getter slot (the method that
// returns one of a pointer array indexed by its byte argument) with index 0,
// hands that matrix and the world point to a direct call, and stores the two
// pixel results through its first two arguments.
struct WorldToScreenFound {
    Va function = 0;
    std::uint32_t getterSlot = 0;  // byte offset of the getter in CViewRender's vtable
};

WorldToScreenFound FindWorldToScreen(const Image& client, Va viewRenderVtable);

// The client's ray trace: Trace(const Vector* start, const Vector* end,
// const Vector* mins, const Vector* maxs, unsigned mask, trace_t* out), the
// wrapper that builds a Ray_t on its stack and calls TraceRay on the
// EngineTraceClient004 interface the client stores at load. It is the one
// such wrapper a TraceLine helper calls (TraceLine(start, end, hit) ->
// fraction); the helper hands it a box, so it is not called itself, but it
// gives the mask and where the trace_t keeps the hit point and the fraction
// (titanfall-2-headtracking src/aim_trace.cpp calls the same wrapper with a
// zero hull, mask 0x1400B, endpos +0x10, fraction +0x30).
struct AimTraceFound {
    Va engineTrace = 0;  // the global the interface pointer is kept in
    Va wrapper = 0;
    Va traceLine = 0;
    std::uint32_t mask = 0;
    std::uint32_t endpos = 0;    // trace_t: Vector where the trace stopped
    std::uint32_t fraction = 0;  // trace_t: float, 1 when it hit nothing
};

AimTraceFound FindAimTrace(const Image& client);

// The client's trace with a mask of the caller's and an entity left out, and the mask of what a shot stops on:
// Trace(start, end, mins, maxs, bool bigHull, unsigned mask, const void* leftOut, int group, trace_t* out). It is the one function
// that builds a Ray_t for the interface the way AimTraceFound's wrapper does and hands it a CTraceFilterSimple of its arguments.
// The mask is the one the game registers for its scripts as TRACE_MASK_SHOT.
struct ShotTraceFound {
    Va function = 0;
    std::uint32_t mask = 0;
};
ShotTraceFound FindShotTrace(const Image& client, const AimTraceFound& aim);

// C_Player* GetLocalViewPlayer(int): null when the player is gone, as it goes by an entity handle. The first call of the function
// the game registers for its scripts as ScriptGetLocalViewPlayer.
Va FindViewPlayer(const Image& client);

// The slot of a player's vtable with its bool IsTitan(this), as a byte offset. The client's sound code asks the player for it and
// then sets the sound controllers "IsTitan" and "LowHealth" by the answer: the first virtual call of the one function that names both.
std::uint32_t FindIsTitan(const Image& client);

// The field the client registers a networked variable of `name` at: the one
// offset every `lea rdx, name` followed by `mov r8d, offset` names (the RecvProp
// table's registration call).
std::uint32_t FindNetvar(const Image& client, const char* name);

// IVEngineClient's methods, from its vtable in engine.dll.
struct EngineFound {
    Va getLevelName = 0;  // const char* GetLevelName(this): the method that names "Dedicated Server"
    // bool IsPaused(this): the method that hands the client state on to a
    // method opening on a byte flag test, as stock Source's IsPaused does.
    Va isPaused = 0;
};

EngineFound FindEngine(const Image& engine, Va engineClientVtable);

}  // namespace uht::respawn

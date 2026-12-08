// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/memory_view.h>

// Every address the backend uses, read from the running game's own code when
// the backend starts: System Shock 2: 25th Anniversary Remaster runs the Dark
// Engine's own code, built for x64 under Nightdive's KEX engine, so the same
// things are found as in the original (the player camera, the render client's
// world render, the crosshair overlay, the frob pick's screen point, the
// "toggle_mouse" command), by the shapes their x64 code takes. Each part is
// found on its own; a part whose search finds nothing, or more than one
// answer, is left out and says why, and only the features that need it go
// without. Addresses are in the memory discovery read: the game's own in the
// game, a mapped copy's in the offline scan.
namespace uht::kexdark::found {

// The zoom the player's camera's 3D view is drawn at: the code that makes the
// camera writes its 1.0 here (discover.cpp PlayerCamera).
inline constexpr std::int32_t kCameraZoom = 0x04;

// The rest of the engine's camera, as the world render reads it through the
// player's camera (discover.cpp CameraLayout): the mode (0 while it rides the
// object it is attached to, first person), the eye, the angles (bank, pitch,
// heading, 16 bits each), the object it is attached to, and the eye the render
// draws from in place of `eye` while the frame is interpolated between
// simulation steps (rig run ss2r-r1 drew the turn and not a lean written to
// `eye` alone).
struct CameraLayout {
    std::int32_t mode = 0, eye = 0, angles = 0, object = 0, interpolatedEye = 0;
};

// The player's camera and the frame's world render.
struct Core {
    // The global that holds the player's camera, and the global beside it
    // (8 bytes before) that holds the player's object, which the render reads
    // first.
    std::uintptr_t playerCamera = 0, playerObject = 0;
    // The render client's per-frame world render: it takes no arguments, reads
    // the player's camera and draws the world from it, handing the camera's eye
    // and angles to the view setup (View::setup) that the cull and everything
    // drawn take the view from.
    std::uintptr_t renderFrame = 0;
    // The float the render multiplies the camera's zoom by (the "set_fov"
    // command's 1 / tan(fov / 2)).
    std::uintptr_t zoomScale = 0;
    CameraLayout camera;
};

// The 3D library's view: its view setup (r_set_view_position, taking the eye
// and the angles), the global holding its context, and in the context the
// zoom the view is drawn at and the ratio its frustum's height takes from the
// screen's. The frustum the view setup builds (the function its tail call
// reaches first) is 1 / zoom wide either side and height * ratio / (width *
// zoom) high, so a point on screen follows from those two and the screen's
// centre. KEX's own projection of the world takes the same two (Steam build
// 0x32B920, from the zoom and ratio 0x32BBC0 is handed at 0x45C674). The
// world render sets up more views than the player's (the interface's queued
// object views among them), each with its own zoom.
//
// The view setup does not set the zoom. The world render sets the player's
// view up and then its zoom with `zoomSet` (Steam build 0x8DBA80, taking the
// zoom in xmm0 and storing it at `zoom`, widened for the screen where the
// display mode asks for that): in the portal render at 0x45C627 and 0x45C62F,
// which hands the context's zoom and ratio to KEX straight after (0x45C657),
// and once after a level loads at 0x29261E and 0x292626. Until then the
// context holds the zoom of whichever view was set last, often an interface
// view's 1.0.
struct View {
    std::uintptr_t setup = 0, context = 0, zoomSet = 0;
    std::int32_t zoom = 0, ratio = 0;
};

// The engine's architecture raycast, as the "PortalRaycast" script binding
// calls it: the service object the global holds, through its vtable slot,
// as bool (service, const from*, const to*, hit*).
struct Raycast {
    std::uintptr_t service = 0;
    std::int32_t slot = 0;
};

// The player's mode: the int at +`offset` of the object the global `holder`
// points to. The "toggle_mouse" command refuses while it is `dead`.
struct PlayerMode {
    std::uintptr_t holder = 0;
    std::int32_t offset = 0;
    std::int32_t dead = 0;
};

// The interface cursor: the byte the "toggle_mouse" command flips. It is
// nonzero while the cursor is free over the interface panels.
struct CursorMode {
    std::uintptr_t flag = 0;
};

// The crosshair: an overlay whose setup loads "crosshai" into `bitmap` and
// keeps the screen's centre as two 16-bit numbers (x, then y) at `centre`,
// which `draw` reads to draw the bitmap round.
struct Crosshair {
    std::uintptr_t draw = 0, bitmap = 0, centre = 0;
};

// Where the frob pick looks on the screen: two 16.16 fixed-point pixel
// coordinates, the screen's centre unless the interface cursor is up. The
// pick is scored inside the world render, from where each drawn object lands
// on the screen against this point; the scorer reads the "PickBias" property
// and then these two globals, y first.
struct PickCentre {
    std::uintptr_t x = 0, y = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
    bool lacks = false;  // the game has none of its own, so nothing is missing
};

struct Found {
    Core core;
    Part<View> view;
    Part<Raycast> raycast;
    Part<PlayerMode> mode;
    Part<CursorMode> cursor;
    Part<Crosshair> crosshair;
    Part<PickCentre> pick;
};

// Everything, from the code of the module loaded at `base` (`codeMap` its
// unwind table, `map` its sections). Throws when the core is not found; any
// other part that is not found has its `why`.
Found Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::kexdark::found

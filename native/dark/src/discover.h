// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "code.h"

// Every address the backend uses, read from the running game's own code when
// the backend starts, the same way in the original Dark Engine (Thief Gold,
// Thief II) and in NewDark (System Shock 2 2.48). Each part is found on its
// own; a part whose search finds nothing, or more than one answer, is left
// out and says why, and only the features that need it go without.
namespace uht::dark::found {

namespace code = ::uht::lionhead::code;

// The engine's camera, as the constructor that reads "user_camera_offset"
// lays it out (discover.cpp CameraLayout): the mode, which is `attached`
// while it rides the object it is attached to (first person), the zoom its 3D
// view is drawn at, the eye, the angles (bank, pitch, heading, 16 bits each)
// and the object it is attached to.
struct CameraLayout {
    std::int32_t mode = 0, zoom = 0, eye = 0, angles = 0, object = 0;
    std::int32_t attached = 0;
};

// The player's camera and the frame's world render.
struct Core {
    // The global that holds the player's camera (the one place the
    // camera's constructor stores what it made), and the global that holds the
    // player's object, which the render reads beside it.
    std::uintptr_t playerCamera = 0, playerObject = 0;
    // The render client's per-frame world render: it takes no arguments, reads
    // the player's camera and draws the world from it. Everything it draws, and
    // the cull that decides what is drawn, reads the camera inside this call.
    std::uintptr_t renderFrame = 0;
    // The float the render multiplies the camera's zoom by (NewDark's FOV
    // setting); 0 where the render has none.
    std::uintptr_t zoomScale = 0;
    CameraLayout camera;
};

// The engine's cell lookup: the world is the air its cells hold, and a point
// in no cell is inside solid. It takes a location (a point of three floats,
// and the cell and the cell to try first as 16-bit numbers), fills its cell
// and returns it, -1 for none. Where the location keeps each is read off the
// lookup's own code (discover.cpp FindCell).
struct CellLookup {
    std::uintptr_t function = 0;
    // The original engine passes the location on the stack (cdecl); NewDark's
    // build passes it in EAX.
    bool inEax = false;
    std::int32_t point = 0, cell = 0, hint = 0;
};
// The bytes of a location the backend hands the lookup. A lookup that reads
// or writes its location past them, or whose point, cell or cell to try first
// lies past them, is refused (ReadLocation).
inline constexpr std::int32_t kLocationBytes = 0x40;

// The player's mode: the int at +`offset` of the object the global `holder`
// points to, read by the game's player-mode getter. `dead` is the one mode
// the mode's setter singles out once it has stored the new one (it goes on
// to the death's handling), and the game's code checks it more than any
// other (System Shock 2's "toggle_mouse" command refuses while it holds).
struct PlayerMode {
    std::uintptr_t holder = 0;
    std::int32_t offset = 0;
    std::int32_t dead = 0;
};

// System Shock 2's interface cursor: the byte the "toggle_mouse" command
// flips. Setting it opens the game's interface panels and setting it back
// closes every one of them and puts the mouse back to turning the view, so it
// is nonzero while the cursor is free over the interface.
struct CursorMode {
    std::uintptr_t flag = 0;
};

// System Shock 2's crosshair: an overlay whose setup loads "iface\crosshai"
// into `bitmap` and keeps the screen's centre as two 16-bit numbers (x, then
// y) at `centre`, which `draw` reads as one 32-bit point to draw the bitmap
// round.
struct Crosshair {
    std::uintptr_t draw = 0, bitmap = 0, centre = 0;
};

// Where the frob pick looks on the screen: two 16.16 fixed-point pixel
// coordinates, the screen's centre unless System Shock 2's interface cursor
// is up. The pick is scored inside the world render, from where each drawn
// object lands on the screen against this point, so it picks what is drawn
// there. The scorer is the one function that reads the "PickBias" property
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
    Part<CellLookup> cell;
    Part<PlayerMode> mode;
    Part<CursorMode> cursor;
    // The game has the "toggle_mouse" command, and so an interface cursor.
    bool hasCursorCommand = false;
    Part<Crosshair> crosshair;
    Part<PickCentre> pick;
};

// Everything, from the game's code. Throws when the core is not found; any
// other part that is not found has its `why`.
Found Discover(const code::Code& code);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::dark::found

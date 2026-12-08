// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// Every address the backend uses, read from the running arx.exe's own code
// when the backend starts. Each part is found on its own; a part whose search
// finds nothing, or more than one answer, is left out and says why, and only
// the features that need it go without.
namespace uht::arx::found {

namespace code = ::uht::lionhead::code;

// Where the engine's camera record keeps what the backend reads. The game's
// camera setup writes 900 and 4340 to the eye's x and z, 3 and 268 to the
// pitch and yaw and 320 and 240 to the screen centre of the camera it then
// makes active, and its copy of that camera (a rep movsd of the camera, its
// dword count in ECX) gives the camera's size, which every field is inside.
// The depth setter stores its argument, the far plane, through the active
// camera. The camera's preparation, which makes every camera ready to draw
// with, scales the focal by the screen's width before it turns the angles
// (each times one degrees-to-radians constant) into sines and cosines.
struct CameraLayout {
    std::int32_t eye = 0;     // x, y, z floats
    std::int32_t focal = 0;   // float
    std::int32_t angles = 0;  // pitch, yaw, roll floats, degrees
    std::int32_t centre = 0;  // x, y longs, the screen's centre in pixels
    std::int32_t depth = 0;   // float, the far plane
    bool operator==(const CameraLayout&) const = default;
};

// The player's camera and the frame it is drawn in.
struct Core {
    // The player's camera, and the player's own pitch, yaw and roll, which
    // the game copies into it every frame the player looks through it.
    std::uintptr_t camera = 0, playerAngles = 0;
    // The active camera's setter, cdecl with the camera as its one argument:
    // makes a camera the one the camera's preparation, the culls and every
    // projection read. The frame's render calls it with the player's camera
    // once it has filled it, and before anything is drawn.
    std::uintptr_t activate = 0;
    // The global the setter keeps its camera in.
    std::uintptr_t activeCamera = 0;
    // The frame's render, a member of the game's DANAE class (the exe's RTTI
    // name): everything a frame draws happens inside it.
    std::uintptr_t render = 0;
    // The other view flag: nonzero while the view is not the player's eye
    // (the death camera, a scripted or a conversation camera).
    std::uintptr_t otherView = 0;
    CameraLayout layout;
};

// The game's hold on the player: the flag the "SETPLAYERCONTROLS" script
// command sets while the game has taken the player's controls (it does for
// its scripted scenes and when the player dies), and the player's interface
// flags, which say which of the book, the inventory, a note or a stealing
// window is open. `panels` is those four flags, each read off the code that
// opens it: the book's open and close (the function that sends "BOOK_OPEN"),
// the note's open (the caller of that function that first closes an open
// note, then sets its flag), the "STEALNPC" command, and the whole inventory,
// the second of the two inventory flags the cinematic bars' function clears
// (the small inventory bar first, which is play and not a panel;
// arx-fatalis-headtracking src/arx_game.h:32-39).
struct Controls {
    std::uintptr_t blocked = 0, interface = 0;
    std::uint16_t panels = 0;
};

// The cinematic flag: nonzero while a cinematic's black bars are up, set by
// `bars`, the function the "CINEMASCOPE" script command calls.
struct Cinemascope {
    std::uintptr_t flag = 0, bars = 0;
};

// The crosshair: the engine's bitmap draw, and where the cursor's draw calls
// it for the crosshair (the one call that draws the crosshair texture, loaded
// from "graph\interface\cursors\cruz.bmp", or the round target in its
// place), as the address that call returns to.
struct Crosshair {
    std::uintptr_t drawBitmap = 0, returnsTo = 0;
};

// The mouse look pick: the object pick (cdecl, a screen point of two shorts
// and a flag), and the one call that asks it what is under the screen's
// centre, which the game makes after it has put the mouse position global
// there, as the address that call returns to.
struct Pick {
    std::uintptr_t pickAt = 0, returnsTo = 0, mouse = 0;
};

// The loaded level's polygons: the global that points at the active level,
// found where the engine's own line walk reads it. The line walk is the one
// function that reads its step limit, the float 20000 / 1.5.
// A polygon's type (a long at `type`) and the flags of it the backend reads:
// the quad flag (the fourth corner is used, and the polygon is drawn as the
// triangles (0, 1, 2) and (1, 3, 2); arx-fatalis-headtracking
// src/arx_game.h:264 and src/lean_trace.cpp, which sweeps the level that way),
// the see-through flag the line walk passes, and every flag the player's
// sphere collision passes (see-through, water and no collision;
// arx-fatalis-headtracking src/arx_game.h:266-268).
// `size` is how far apart a cell's polygons are, as the walk steps through
// them and as the polygon test it calls copies one (a rep movsd of size / 4
// dwords). The corners, `cornerSize` apart and x y z first in each, are where
// the function that test calls reads each one to take the camera's position
// off it.
struct Polygons {
    std::int32_t type = 0;
    std::uint32_t quad = 0, seeThrough = 0, passable = 0;
    std::int32_t size = 0, corners = 0, cornerSize = 0;
    bool operator==(const Polygons&) const = default;
};

// The level's grid as the line walk reads it: the cells
// along x and z (shorts; `width` is the one a cell's row is multiplied by, and
// each is the bound the cell made from its scale is held under), the cells per
// unit along x and z (floats, multiplied by the point and cut to a whole
// cell), and the cells, x fastest, `cellSize` apart (the cell's number times
// 5, then read at scale 8), each with its polygon count (a short the walk compares)
// and its polygons (the pointer it adds a polygon's offset to).
struct Grid {
    std::int32_t width = 0, depth = 0, xScale = 0, zScale = 0, cells = 0;
    std::int32_t cellSize = 0, cellPolyCount = 0, cellPolys = 0;
    bool operator==(const Grid&) const = default;
};

// `polygons` as the line walk reads a polygon's type (a byte test of it for
// the see-through flag), the corner reader its polygon test calls (a byte
// test for the quad flag) and the sphere collision, a reader of the level's
// global (the type loaded, tested for the passable flags, then for the quad
// flag).
struct Level {
    std::uintptr_t walk = 0, background = 0;
    Polygons polygons;
    Grid grid;
};

// The objects near the player (doors, chests, characters, items): the list
// the engine keeps of the ones it treats this frame and its length (the
// global after it), found where its sphere collision (one of the level's
// readers) walks them, reading each one's bounds and mesh.
// One entry of that list, an object, its mesh, a face and a vertex, as far as
// the backend reads them, each read off that walk:
// - an entry: `entrySize` apart (the step made just before the compare with
//   the length), its object (loaded from [list + i + entryObject]), whether
//   it was in the scene as the list was made ([list + i + entryShown]
//   compared with 1) and its
//   number (0 is the player; the walk compares it with the object it is asked
//   to leave out);
// - an object: its mesh (the pointer its faces and vertices are read
//   through), its flags, and its bounds, the floats the walk takes
//   the sphere's radius off (`boundsMin`, x y z) and adds it to (`boundsMax`);
// - a mesh: its face count (compared with the face reached, just after a step
//   of `faceSize`), its faces (where a face's corners are read through) and
//   its vertices;
// - a face: its type and its three corners, unsigned shorts, vertex numbers;
// - a vertex: `vertexSize` apart ((id << 4) + id, read at scale 4) and its
//   position this frame (x y z floats at `vertexWorld`).
// And the flags the walk tests, each off an object's flags as it loads them:
// the character flag (masked in EAX and branched on) and the no-collision
// flag (tested right after it), the fixed flag (masked by the walk's own
// flags argument, then tested in AL) and a face's hidden flag (tested in the
// face's type just before its first corner is read).
// The bounds are what the game made of the object the last time it drew it.
// The game remakes the list every third frame unless the camera moved more
// than 100 units, so an item just picked up is in it, and in the scene, for
// up to two frames more.
struct ObjectLayout {
    std::int32_t entrySize = 0, entryObject = 0, entryShown = 0, number = 0;
    std::int32_t mesh = 0, flags = 0, boundsMin = 0, boundsMax = 0;
    std::int32_t faceCount = 0, faces = 0, vertices = 0;
    std::int32_t faceSize = 0, faceType = 0, faceCorners = 0;
    std::int32_t vertexSize = 0, vertexWorld = 0;
    std::uint32_t character = 0, fixed = 0, noCollisions = 0, hidden = 0;
    bool operator==(const ObjectLayout&) const = default;
};

struct Objects {
    std::uintptr_t list = 0, count = 0;
    ObjectLayout layout;
};

// The head's roll, put on what the engine draws. The engine's older
// projections turn by the camera's roll (the roll's cosine and sine, which
// the camera's preparation makes from the roll angle), but the main
// projection and its copies (the animated objects, and the level's polygons
// outside the portal renderer), the object draw's own projection and the
// portal test's own have no roll term, so the screen positions those make are
// turned about the screen's centre after they are made. The level's rooms, in
// a level with portals, are drawn by Direct3D through the view matrix the
// screen frustum's build makes and gives the device, which is built with no
// roll either; turning that matrix turns the rooms and the frustum the culls
// use alike.
// arx-fatalis-headtracking's notes, "Steam port conflict and roll
// implementation" found these sites in the Steam arx.exe; Discover finds them
// by what they do.
struct Roll {
    // The projections with no roll: cdecl (a point of three floats in, a
    // D3DTLVERTEX out), out's screen x and y first.
    std::vector<std::uintptr_t> projections;
    // Where the portal test has projected a portal's corners, the polygon in
    // ESI, its screen corners `portalCornerSize` apart from `portalCorners`
    // (where it keeps each corner once it has taken the camera's position off
    // it), screen x and y first in each.
    std::vector<std::uintptr_t> portals;
    // Where the object draw has projected one vertex, at ESI + ECX: its screen
    // x and y first, and its view x and y at `vertexView` (the floats it
    // scales by the projection matrix's _11 and _22), which the near-plane
    // clip projects again.
    std::uintptr_t object = 0;
    // The view matrix build, and the call the screen frustum's build makes
    // to it, as the address that call returns to.
    std::uintptr_t viewMatrix = 0, viewReturnsTo = 0;
    // A portal's type and its quad flag, as the portal test reads them to
    // project three corners or four (a byte test of the type off ESI).
    std::int32_t portalType = 0;
    std::uint32_t portalQuad = 0;
    std::int32_t portalCorners = 0, portalCornerSize = 0, vertexView = 0;
    // Where the active camera keeps the screen's centre as the projections add
    // it, x and y floats in pixels: of the fields the camera's preparation
    // keeps the centre in, the one they read.
    std::int32_t projectedCentre = 0;
};

// How many projections and portal sites the backend has detours for.
inline constexpr std::size_t kMostRollSites = 4;

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
};

struct Found {
    Core core;
    Part<Controls> controls;
    Part<Cinemascope> cinemascope;
    Part<Crosshair> crosshair;
    Part<Pick> pick;
    Part<Level> level;
    Part<Objects> objects;
    Part<Roll> roll;
};

// Everything, from the game's code. Throws when the core is not found; any
// other part that is not found has its `why`.
Found Discover(const code::Code& code);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::arx::found

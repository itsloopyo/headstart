// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "arx_math.h"
#include "discover.h"

// The loaded level's polygons, read straight from the game's grid of cells
// (discover.h, Level), and the faces of the objects near the player (doors,
// chests, characters, items; discover.h, Objects), met by a line exactly. It
// reads the loaded level and this frame's objects, so it is called on the game
// thread, inside the frame's render.
namespace uht::arx::world {

// Which polygons stop a line. The engine's own line walk passes only the
// see-through ones; the player's collision also passes water and the polygons
// marked as no collision (discover.h, Polygons).
// For objects, sight is stopped by any object in the scene and the body by
// the ones the player's walk is stopped by: characters and fixed objects such
// as doors and chests, unless marked as no collision (discover.h,
// ObjectLayout). The walk lets a dead character through; this stops the body
// at one, since a character's life is not read. Both pass an object's hidden
// faces, the one face flag the game's own object collision tests.
enum class Stops { Sight, Body };

// What a line is traced through: the level's address (what the global
// discover.h names holds, 0 for none) and how its grid and polygons are read,
// and the objects' list and its length (0 and 0 for none) and how they are
// read.
struct Scene {
    std::uintptr_t background = 0;
    found::Grid grid;
    found::Polygons polygons;
    std::uintptr_t objects = 0;
    int objectCount = 0;
    found::ObjectLayout layout;
};

struct Trace {
    // False when there is no level to ask, and `why` says why.
    bool level = false;
    std::string why;
    // How far along the line the first polygon or face is met; nothing when
    // the whole length is clear.
    std::optional<double> hit;
    // The hit is an object's face, not the level's.
    bool object = false;
};

// The scene now: the level the global `level` names holds, and the objects'
// list and length, when `objects` was found.
Scene SceneNow(const found::Level& level, const found::Objects* objects);

// The first polygon or face the line from `from` along the unit `direction`
// meets within `length` (finite, else this throws).
Trace Distance(const Scene& scene, const V3& from, const V3& direction, double length, Stops stops);

// Where the line from `origin` along `direction` meets the triangle a, b, c,
// in units of `direction`, if it does at 0 or beyond.
std::optional<double> MeetsTriangle(const V3& origin, const V3& direction, const V3& a, const V3& b, const V3& c);

}  // namespace uht::arx::world

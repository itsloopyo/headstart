// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/pe_image.h>

// What the backend needs from Assassin's Creed Unity's own code, found in the
// running image by the shape of the code that uses it, so nothing is pinned to
// an address. The exe on disk is packed and the game's own classes carry no
// run-time type information, so discovery reads the image the game has
// unpacked into memory and starts from code, not names. Offsets are bytes into
// an object, addresses are RVAs.
namespace uht::anvil::found {

// The camera manager and the cameras it holds. The global `manager` holds the
// manager, whose array of camera pointers is at `cameras` with its count, a
// 16-bit word, at `count`. Each frame the game finds the camera of one entity
// (the camera's `entity` field) and hands it to `publish`, which copies the
// camera's position (four floats, metres), rotation (a quaternion x, y, z, w)
// and field of view (a float, radians) to its stack, calls the camera's
// virtual function at vtable offset `fx` on the copies, and gives the result
// to every render view. The camera's own fields are not written back, so
// whatever the game reads from the camera stays as the game made it.
struct Camera {
    std::uint32_t manager = 0, cameras = 0, count = 0;
    std::uint32_t entity = 0;
    std::uint32_t publish = 0, fx = 0;
    std::uint32_t position = 0, rotation = 0, fov = 0;
};

// A test of the menu manager's state the game compiles into `sites` of its
// functions: the global `manager` holds the manager, its field `stack` an
// object, and the test passes only while the five 16-bit counts at `counts`
// and the byte at `flag` into that object are all 0. The first count is the
// one assassins-creed-unity-headtracking read as the number of menu pages open
// (src/hooks/camera_hook.cpp, its menu gate); what the others count was not
// worked out, and that the whole test means "no menu is up" is read from that
// one count and from the test's shape, not seen in the game. Discovery refuses
// an image where the sites do not all read the same fields.
struct Menu {
    std::uint32_t manager = 0, stack = 0;
    std::uint32_t counts[5] = {};
    std::uint32_t flag = 0;
    std::uint32_t sites = 0;
};

// The frustum builder: it writes six planes of four floats, 16 bytes apart,
// then derives more from them in a loop over the six. `afterPlanes` is the instruction after the sixth plane's store and
// before that derivation; the register rcx there is `planesBelowRcx` bytes
// past the first plane.
struct Frustum {
    std::uint32_t afterPlanes = 0, planesBelowRcx = 0;
};

// The game's ray cast, as its firearm uses it for a shot: a query object built
// by `construct` on the caller's stack, its collision flags at `flags` set to
// `shotFlags`, then `cast`(query, world, origin, direction, length, 1, 0),
// with the world read at `world` from the entity the firearm's component keeps
// at `entity`, the offset a camera keeps its own at. The hits are an array at
// `results` into the query (a pointer, then its count as a 16-bit word at
// `resultCount` past the pointer), `resultStride` bytes each, freed by
// `destroy`(query + results).
struct Ray {
    std::uint32_t construct = 0, cast = 0, destroy = 0;
    std::uint32_t flags = 0, results = 0, resultCount = 0, resultStride = 0;
    std::uint32_t entity = 0, world = 0;
    std::uint64_t shotFlags = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Menu menu;
    Part<Frustum> frustum;
    Part<Ray> ray;
};

// Throws, saying what was not found, when the camera or the menu test is not
// found; the frustum builder and the ray cast say why they are missing in
// their `why`.
Found Discover(const cameraunlock::memory::pe::Image& image);

}  // namespace uht::anvil::found

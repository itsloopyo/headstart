// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/pe_image.h>

// What the backend needs from Just Cause's own code, found in the running
// image by the shape of the code that uses it, so nothing is pinned
// to an address. The game was built without run-time type information for
// its own classes, so there are no class names to start from. Offsets are
// bytes into an object, addresses are RVAs.
namespace uht::avalanche1::found {

// The engine's camera. Its vtable slot `slot` holds `update`, which builds
// the view matrix as the inverse of the camera's transform, rebuilds the
// projection when the byte at `rebuild` is set, multiplies the two into the
// view-projection, then calls a function on the camera that builds the
// frustum's planes (read from the code, not seen). Discovery refuses an image
// that calls it directly, so the game calls it only through the vtable.
struct Camera {
    std::uint32_t vtable = 0, slot = 0, update = 0;
    // Four rows of four floats: right, up, back, position (D3DX's right-handed
    // convention; the game's frustum test negates the third row to look along
    // it).
    std::uint32_t transform = 0;
    std::uint32_t view = 0, viewProj = 0, rebuild = 0;
    // What the projection is built from (D3DXMatrixPerspectiveFovRH's
    // arguments): the FOV high in radians, the near plane, and the aspect,
    // width / height (two ints) times a scale. An orthographic camera has the
    // byte at `ortho` set.
    std::uint32_t fov = 0, nearPlane = 0, width = 0, height = 0, aspectScale = 0, ortho = 0;
};

// The camera manager: one object behind the global `instance`. It holds the
// main camera at `main` (built with it, and given its near plane of 0.5 and
// far plane of 30000 at startup) and a pointer to the camera the game draws the
// world from at `current`.
struct Manager {
    std::uint32_t instance = 0, current = 0, main = 0;
};

// The player's character, as the game's own test of whether a character is
// the player reads it: the global `game` holds an object whose field `player`
// holds the player, whose field `character` holds the character.
struct Player {
    std::uint32_t game = 0, player = 0, character = 0;
};

// The character's head, as the character's own head position reads it: its
// animated model at `model` into the character, the model's pointer at `head`
// to the head bone's model-space matrix (the one the model's bone lookup
// gives for the name "head"), and the character's world matrix at `world`
// (rows right, up, forward, position), which the head's position is carried
// into the world by. The model keeps every bone's model-space matrix, 64
// bytes a bone, in a vector whose first element is at `matrices` and whose
// end is 4 bytes after it.
struct Head {
    std::uint32_t model = 0, world = 0, head = 0, matrices = 0;
};

// The skinning palette the model builds from its bones at the end of its
// update: `build`, thiscall(skeleton, palette, matrices vector) popping both,
// writes each bone's inverse bind matrix times its model-space matrix. The
// model hands it its skeleton at `skeleton`, its palette at `palette` and the
// vector at `vector`. The skeleton's definition at `definition` holds the
// bones, `stride` bytes each, from its +4 to its +8, each with its parent's
// index at `parent`; parents come before their children.
struct Skin {
    std::uint32_t build = 0, skeleton = 0, palette = 0, vector = 0, definition = 0, stride = 0, parent = 0;
};

// The player's camera system: the global `system` holds it, and its field
// `mode` is the camera it draws with, `onFoot` while the camera that follows
// the player's character on foot is in use (the character's update asks the
// system for that camera by the same number and tests the mode against it).
struct Follow {
    std::uint32_t system = 0, mode = 0, onFoot = 0;
};

// The character's health, at or below 0 once the game's death test passes.
struct Health {
    std::uint32_t health = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

struct Found {
    Camera camera;
    Manager manager;
    Part<Player> player;
    Part<Head> head;
    Part<Skin> skin;
    Part<Follow> follow;
    Part<Health> health;
};

// Throws, saying what was not found, when the camera or its manager is not
// found; every other part says why it is missing in its `why`.
Found Discover(const cameraunlock::memory::pe::Image& image);

}  // namespace uht::avalanche1::found

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/memory_view.h>

// Every address the backend uses, read from the running game's own code when
// the backend starts. The Witness runs on Thekla's own engine, which keeps no
// RTTI worth reading (its 59 type descriptors are the STL's and a bundled mesh
// library's: the-witness-headtracking's notes, "Dead ends"), so each
// part is found by the shape of the code that uses it, starting from names
// the game's own data holds: the HUD's "UI_Objects_reticle" and
// "UI_Objects_cursor" textures and the "user_fov_vertical" setting it
// registers by name. Each part is found on its own; a part whose search finds
// nothing, or more than one answer, is left out and says why, and only the
// features that need it go without. Addresses are in the memory discovery
// read: the game's own in the game, a mapped copy's in the offline scan.
namespace uht::thekla::found {

// The frame's camera, and the three calls of the main loop that move it on.
struct Core {
    // The camera the simulation moves: its eye (3 floats, metres, z up) and
    // its orientation (a quaternion, x y z w; its own axes are x forward, y
    // left, z up). The camera setup's first instructions copy both out.
    std::uintptr_t eye = 0, orientation = 0;
    // The main loop runs the simulation, then the camera setup that pushes
    // the camera into the render cameras and the frame's camera state, then
    // the refresh of the render camera the global `renderCamera` holds, which
    // builds its screen-ray basis and then picks and traces puzzles through it.
    std::uintptr_t simulate = 0, setup = 0, refresh = 0, renderCamera = 0;
    // UV to world direction through the render camera's basis: (out, uv),
    // normalize(corner + 2*scale*u*axisU + 2*scale*v*axisV - origin), u from
    // the left edge, v from the bottom.
    std::uintptr_t unproject = 0;
};

// Where the render camera keeps its screen-ray basis, as the unproject reads it.
struct Basis {
    std::int32_t scale = 0, origin = 0, corner = 0, axisU = 0, axisV = 0;
};

// The field of view. `projection` is what the refresh asks for the vertical
// FOV it projects with, in radians (the live FOV, or the tuning table's while
// the live one is still unset). The FOV setting is `setting`, or `altSetting`
// while `altActive` is positive (the getter the game asks reads them so).
struct Fov {
    std::uintptr_t projection = 0, setting = 0, altActive = 0, altSetting = 0;
};

// The HUD's sprite draw (texture, uv*, width, height, ...) and circle draw
// (centre*, colour, radius, segments), both shared by the whole HUD, and the
// return addresses of the calls that draw the reticle, the 2D cursor and the
// focus circle round the cursor, each with its clean screen UV.
struct Hud {
    std::uintptr_t drawSprite = 0, drawCircle = 0;
    std::uintptr_t reticleReturn = 0, cursorReturn = 0, circleReturn = 0;
};

// The most of a hit record and of a gathered array the backend sets up on
// its stack.
constexpr std::uint32_t kHitBufferBytes = 0x100;
constexpr std::uint32_t kGatheredBufferBytes = 0x40;

// The engine's own "what does this ray hit": gather the entities whose
// bounds meet the segment, reset a hit record, cast against them, free the
// gathered array. The masks are the ones the engine's ray helper passes;
// `globals` holds the pointer it passes the gather first. The helper zeroes
// the array's `gatheredBytes` before the gather and frees the block at
// `gatheredData` in it; the init resets `hitRecordBytes` of the record.
struct Ray {
    std::uintptr_t globals = 0, gather = 0, init = 0, cast = 0, free = 0;
    std::uint32_t gatherMask = 0, include = 0, exclude = 0;
    std::int32_t hitFlag = 0, hitDistance = 0;
    std::uint32_t hitRecordBytes = 0, gatheredBytes = 0, gatheredData = 0;
};

// NVIDIA Ansel's photo mode: the byte the game sets when Ansel asks to start
// a session and clears when it stops one, through the session callbacks the
// game hands Ansel's setConfiguration.
struct PhotoMode {
    std::uintptr_t session = 0;
};

// The camera's mode: a 32-bit global that holds `flythrough` while the
// game's flythrough camera flies the view, read where the camera code tests
// it before it takes the flythrough's free look tuning.
struct CameraMode {
    std::uintptr_t mode = 0;
    std::int32_t flythrough = 0;
};

// The player's body ("carl").
// Its update turns the model's head toward the camera from the camera's two
// angles, read through a getter as the turn (about up) and the pitch, and
// writes the head's turn as one of its bone overrides, the one it turned on
// for the head bone when it made the layer: a 4x4 matrix at
// [[body + layer] + matrices] + override.
struct Head {
    std::uintptr_t update = 0, turn = 0, pitch = 0;
    std::int32_t layer = 0, matrices = 0, override = 0;
};

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;  // why it was not found
};

struct Found {
    Core core;
    Basis basis;
    Part<Fov> fov;
    Part<Hud> hud;
    Part<Ray> ray;
    Part<PhotoMode> photo;
    Part<CameraMode> camera;
    Part<Head> head;
};

// Everything, from the code of the module loaded at `base` (`codeMap` its
// unwind table, `map` its sections). Throws when the core or the basis is not
// found; any other part that is not found has its `why`.
Found Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& codeMap);

// What the backend found, once Install has kept it.
const Found& Get();
void Install(Found found);

}  // namespace uht::thekla::found

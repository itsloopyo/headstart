// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "code.h"

// Every address and member offset the backend uses in CATHODE (Alien:
// Isolation), read from the running game's own code when the backend starts:
// nothing is pinned to a build. Anchors are the engine's own names: its frame
// is a graph of named tasks, registered as push(task) push("NAME") call, and
// Havok's timers, the collision layers and the HUD's overlays are named too.
// From each anchor the code is followed by its shape. Each part is found on
// its own; a part whose search finds nothing, or more than one answer, is left
// out and says why, and only the features that need it go without.
namespace uht::cathode::found {

namespace code = ::uht::obscure::code;

template <class T>
struct Part {
    std::optional<T> value;
    std::string why;
};

// The frame tasks by name: CAMERA_UPDATE, the gameplay tasks that read the
// camera and the render jobs that read its cached eye and forward (view.cpp).
struct Tasks {
    std::map<std::string, std::uintptr_t> byName;
};

// The camera publish, which CAMERA_UPDATE calls on the camera manager: it
// picks the camera entity, reads its orientation and eye, builds the render
// camera's matrices from them and derives the cached eye and forward.
struct Publish {
    std::uintptr_t function = 0;
    // The manager (the publish's `this`): its primary camera and that one's
    // enabled and suppressed bytes, the byte that says the secondary camera
    // is live and the secondary, and the two cameras whose field of view the
    // publish divides by the manager's zoom (the player's own).
    std::uintptr_t primary = 0, primaryEnabled = 0, primarySuppressed = 0, secondaryLive = 0, secondary = 0;
    std::uintptr_t playerCameras[2] = {0, 0};
    // The camera entity: its orientation (x, y, z, w) and eye (x, y, z).
    std::uintptr_t orientation = 0, position = 0;
    // The global the publish stores the drawn field of view in, degrees.
    std::uintptr_t fov = 0;
    // The derive (thiscall, the render camera in ECX): from the view matrix
    // it caches the eye and the forward on the render camera, which gameplay
    // aims with.
    std::uintptr_t derive = 0, derivedEye = 0, derivedForward = 0;
};

// The engine's own pause: CAMERA_UPDATE stops the clock while the dword at
// `field` of the singleton at `holder` has any of `mask` set.
struct Pause {
    std::uintptr_t holder = 0, field = 0;
    std::uint32_t mask = 0;
};

// The world raycast: bool __cdecl(const float from[4], const float to[4],
// float* fraction, float normal[4], uint32 layer), on the Havok world held at
// `world`; it casts nothing while that is null. from, to and normal are read
// with aligned moves, so 16-byte aligned. Metres.
struct Raycast {
    std::uintptr_t function = 0, world = 0;
    // The collision layers' names, by layer number.
    std::vector<std::string> layers;
};

// The HUD: the UI manager singleton and its find-overlay-by-name, thiscall
// (manager, const char* name), returning the overlay record or null. An
// overlay record holds its Scaleform movie at `player`, and the movie its GFx
// viewport (buffer width and height, then left, top, width and height, ints)
// at `viewport`.
struct Hud {
    std::uintptr_t manager = 0, find = 0;
    std::uintptr_t player = 0, viewport = 0;
};

// The player camera's follow modifier (the FOLLOW_CAMERA_MODIFIERS state the
// camera is asked for: standing, crouched, aiming, the motion tracker up) is
// kept by the camera's follow behavior, which the game looks up by its type
// and name wherever it reads or sets the modifier:
//   push "Follow"; push "FollowBehavior"; mov ecx, camera; call find
// `find` is that lookup (thiscall: camera, type, name; the behavior, or
// null), `type` and `name` the game's own two strings, and `requested` where
// the behavior keeps the modifier asked of it: the one field that the
// functions called on a found behavior store their first argument in (AI.exe
// 0x42B160, `mov [esi+0x1EC], ebx`; a hardware write watch on it caught that
// setter writing as the player aimed, 2026-11-25).
struct Modifier {
    std::uintptr_t find = 0, type = 0, name = 0;
    std::uintptr_t requested = 0;
};

struct Found {
    code::Image image;
    Part<Tasks> tasks;
    Publish publish;
    Part<Pause> pause;
    Part<Raycast> raycast;
    Part<Hud> hud;
    Part<Modifier> modifier;
};

// Reads the image's code. Throws only when there is no camera to drive:
// CAMERA_UPDATE or the publish not found.
Found Discover(const code::Code& code);

// The layer numbered by `name` in r.layers; throws naming the ones there are.
std::uint32_t Layer(const Raycast& r, const std::string& name);

// The tasks the backend needs: CAMERA_UPDATE, the gameplay tasks and the
// render jobs.
extern const char* const kCameraTask;
extern const char* const kGameplayTasks[];
extern const std::size_t kGameplayTaskCount;
// The gameplay task that places what hangs off the camera (the space suit's
// helmet) and so runs with the head on it.
extern const char* const kCarriesHeadTask;
// The render jobs that read the render camera's cached eye and forward.
extern const char* const kRenderTasks[];
extern const std::size_t kRenderTaskCount;

}  // namespace uht::cathode::found

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>

#include "discover.h"
#include "odyssey_math.h"

// The running game, read through what discovery found. Reads are guarded: an
// object the game is letting go of may already be freed, and that must not
// take the game down.
namespace uht::aurora::game {

using odyssey::Quat;
using odyssey::V3;

// The exe's code, the only place a virtual read off a live object may be called.
void Init(const found::code::Range& text);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// Where a path ends: each offset but the last a pointer followed. 0 when a
// pointer on the way is 0 or does not read.
std::uintptr_t Follow(std::uintptr_t from, const found::Path& path);

// What the client says about play this frame.
struct Play {
    bool client = false;        // the client app reads
    std::uintptr_t module = 0;  // the module being played, 0 in the main menu
    std::uintptr_t camera = 0;  // the module's camera, as the module holds it
    std::uint8_t pause = 0;     // the pause flags
    bool fullScreenPanel = false;
    bool deathMenu = false;
    int cutscene = 0;  // the module's cut scene type; found::Client::cutsceneNone without a module
};
Play ReadPlay(const found::Client& c);

// A camera's pose and lens as it keeps them.
struct CameraFields {
    V3 position;
    Quat orientation;
    double fov = 0, nearPlane = 0, aspect = 0;
};
std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera);
// Writes the position and the orientation back.
void WritePose(const found::Camera& c, std::uintptr_t camera, const V3& position, const Quat& orientation);
void WriteLens(const found::Camera& c, std::uintptr_t camera, double fov, double nearPlane);

// Where the segment from `a` to `b` first meets the scene, through the
// scene's own hit check. `answered` is false when the check does not read or
// does not land in the exe's code (a scene being let go).
struct RayResult {
    bool answered = false;
    std::optional<V3> hit;
    bool geometry = false;  // the level's geometry met, not an object
};
RayResult Ray(const found::Camera& c, std::uintptr_t scene, const V3& a, const V3& b);

// Where the player's eyes are in the world, the way the game's own dialogue
// camera aims at a head: halfway between the model's "lefteye"
// and "righteye" parts, else its "head_g" part. Nothing while there is no
// player, the model has none of them, or a member does not land in the exe's
// code. `part` names what was read, `why` what was missing when nothing was.
std::optional<V3> PlayerEyes(const found::Player& p, const found::Client& c, const char*& part, const char*& why);

// Where a part of the player's body model is in the world; nothing, with
// `why` set, when it does not read.
std::optional<V3> PlayerPart(const found::Player& p, const found::Client& c, const char* part, const char*& why);

// Scales the player model's `part`, and the parts under it, by `scale`
// through the model's own SetPartScale, which must have been found. False,
// with `why`, when there is no player model, the member does not land in the
// exe's code or the call answers 0.
bool ScalePlayerPart(const found::Player& p, const found::Client& c, const char* part, float scale, const char*& why);

// The player's body model's orientation, through its own GetOrientation, and
// a new one through its SetOrientation; both must have been found. Nothing or
// false, with `why`, when there is no body model or a member does not read.
std::optional<Quat> PlayerOrientation(const found::Player& p, const found::Client& c, const char*& why);
bool SetPlayerOrientation(const found::Player& p, const found::Client& c, const Quat& orientation, const char*& why);

// The camera mode the player has picked; nothing when it does not read.
std::optional<int> CameraMode(const found::CameraMode& m);
// Switches the camera mode through the game's own SwitchCameraMode, without
// the tutorial panel the camera keys can bring up. False, with `why`, when
// there is no client app.
bool SwitchCameraMode(const found::CameraMode& m, const found::Client& c, int mode, const char*& why);

}  // namespace uht::aurora::game

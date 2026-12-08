// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camera_matrix.h"
#include "iv_discovery.h"
#include "iv_profile.h"
#include "native_read.h"
#include "swoop.h"

// First person (the profile's [first_person]): the view drawn from the
// player's head, looking where the game's camera looks, so the mouse, the
// movement and the aim all stay the game's own. The eye sits ahead of the head
// bone, level with the game camera's heading, so the face sits behind the near
// plane while shadows and reflections keep the whole body. Where the world is
// closer than that, the eye is pulled back toward the head. The camera swoops
// between the game's camera and the eye when the player switches
// (flight::Flight). The game's own cameras that are not the player's (a scope,
// a cutscene, a scripted shot) take the view back at once while the game draws
// one.
namespace uht::rage::iv::first_person {

// The eye in the game's world, metres: `offsetM` (right, up, ahead) from
// `head`, with right and ahead level along `camera`'s heading (rows right, up,
// back, position) and up the world's Z, so the eye does not swing with the
// camera's pitch.
void EyeAt(const float camera[kMatrixFloats], const float head[3], const double offsetM[3], float out[3]);

// Moves `point` with an entity whose world matrix (rows right, forward, up,
// position) went from `was` to `now`: the point keeps its place in the
// entity's own frame.
void CarryAlong(const float was[kMatrixFloats], const float now[kMatrixFloats], float point[3]);

// `camera`'s heading as the game keeps a ped's: radians, 0 looking along +Y,
// growing as the look turns counter-clockwise seen from above.
float HeadingOf(const float camera[kMatrixFloats]);

// What the backend found in the game.
struct Game {
    std::uintptr_t playerPed = 0;   // iv_discovery.h FindPlayerPed
    std::uintptr_t boneMatrix = 0;  // iv_discovery.h FindBoneMatrix
    std::uintptr_t cameraRoot = 0;  // iv_discovery.h FindCameraTree, or 0 where the profile gives yield_while
    std::uintptr_t cameraFind = 0;
    // How the tree hands up the frame it draws (FindCameraLinks); read with cameraRoot.
    CameraLinks links;
    // The yield_while natives by name, with their handlers, and how to run one.
    std::vector<std::pair<std::string, std::uintptr_t>> yieldWhile;
    NativeReader read = nullptr;
    // iv_lean.h Trace, or null where the profile turns collision off and the
    // eye is not kept out of the world.
    bool (*trace)(const float from[3], const float to[3], float& distanceM) = nullptr;
    // iv_lean.h Carrier and where an entity keeps its matrix (FindEntityMatrix),
    // or null where either is not found and the eye stays on the head as the
    // skeleton was last built.
    void* (*carrier)() = nullptr;
    std::uint32_t entityMatrix = 0;
};

class Switch {
public:
    Switch(const profile::FirstPerson& section, const Game& game);

    // Any thread.
    void Flip();

    // Where this frame is drawn from before the head pose, in the shared
    // frame: the eye while first person is on and the player's camera is up,
    // the camera flying between the game's camera and the eye for a while
    // after the player switches, else the game's camera (`clean`), which a
    // gate (`held`), a camera of the game's own or a head that cannot be read
    // cuts back to at once. `fovDeg` is the game camera's FOV, which first
    // person keeps. True when the view was moved off the game's camera.
    bool Frame(const float clean[kMatrixFloats], const std::string& held, double fovDeg, SharedView& view);

    // The near plane the game viewport takes while the view is at the eye or
    // flying to or from it, in metres; 0 otherwise. Any thread.
    float NearClip() const { return nearClip_.load(); }

    // A frame the backend does not draw from (a multiplayer game): first
    // person starts again from the game's camera.
    void Reset();

    // The heading the player's body faces (HeadingOf the game's camera, not
    // the head's) while the eye is drawn or the camera flies in to it, and
    // nothing once a frame has gone by without that. Any thread.
    std::optional<float> BodyHeading() const;

private:
    // Why first person cannot draw the eye now into `why`, or empty with `head` set.
    void Blocked(float head[3], std::string& why) const;
    void Note(std::string_view why);
    // Pulls `eye` back toward `head` until the near plane ahead of it, along
    // `ahead`, is clear of the world.
    void KeepOut(const float head[3], const float ahead[3], float eye[3]) const;
    // The entity the player rides and its matrix now, or null when there is
    // none or it has no matrix.
    void* Carried(float matrix[kMatrixFloats]) const;
    // Logs once, on a fast frame, where the head bone read sits in the ride's
    // frame of the last frame and of this one.
    void NoteCarry(const float now[kMatrixFloats], const float bone[3]);

    profile::FirstPerson section_;
    Game game_;
    std::atomic<bool> on_;
    std::atomic<float> nearClip_{0.0f};
    std::atomic<float> heading_{0.0f};
    // When the eye was last drawn (NowMs), 0 while it is not.
    std::atomic<double> drawnAtMs_{0.0};
    flight::Flight flight_;
    // The entity the player rode at the last frame and its matrix then. The game
    // builds its skeletons after the camera is set (the follow camera's head
    // look is asked for in the camera's update and applied with the skeleton),
    // so the head bone read in a frame is where the last frame left it, and the
    // ride has moved on since: half a metre in a car at 30 m/s and 60 frames a
    // second.
    void* carrier_ = nullptr;
    float carrierAt_[kMatrixFloats] = {};
    bool carryLogged_ = false;
    std::string lastWhy_ = "not drawn yet";
    // Blocked's reason, kept so a frame's reason reuses the last one's buffer.
    std::string blocked_;
};

}  // namespace uht::rage::iv::first_person

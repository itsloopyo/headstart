// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/memory/safe_memory.h>
#include <string>

#include "discover.h"
#include "titanium_math.h"

// The running game, read through what discovery found. Reads are guarded: an
// object the game is letting go of may already be freed, and that must not
// take the game down.
namespace uht::titanium::game {

// The engine module's load address, for the RVAs discovery found.
void Init(std::uintptr_t moduleBase);
std::uintptr_t At(std::uint32_t rva);

template <class T>
std::optional<T> Read(std::uintptr_t from) {
    T v{};
    if (!from || !cameraunlock::memory::SafeRead(from, v)) return std::nullopt;
    return v;
}

// A render camera as the hand-over sees it: its frame and lens.
struct CameraFields {
    Frame frame;
    double hfovDeg = 0, nearM = 0;
    bool ortho = false;
    // The width over the height, and the tangents of half the view across and
    // down that the projection divides by.
    double aspect = 0, tanAcross = 0, tanDown = 0;
};
// Nothing when `camera` is not a pure3d::Camera (by its vtable), does not
// read, or holds a frame that is not a rotation and a point.
std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera);

// The world matrix and the view, as the camera keeps them, together.
struct Matrices {
    float view[16];
    float world[16];
};
bool ReadMatrices(const found::Camera& c, std::uintptr_t camera, Matrices& out);
void WriteMatrices(const found::Camera& c, std::uintptr_t camera, const Matrices& m);
// Puts `f` in as the world matrix and its inverse as the view.
void WriteFrame(const found::Camera& c, std::uintptr_t camera, const Frame& f);

// Puts `metres` in as the camera's near plane.
void WriteNear(const found::Camera& c, std::uintptr_t camera, float metres);

// Everything the camera's SetFOV sets, as bytes, so it goes back exactly.
struct Lens {
    std::uint8_t bytes[found::kMostLens];
};
bool ReadLens(const found::Camera& c, std::uintptr_t camera, Lens& out);
void WriteLens(const found::Camera& c, std::uintptr_t camera, const Lens& lens);
// The camera drawn `hfovDeg` across, through the game's own SetFOV.
void SetFov(const found::Camera& c, std::uintptr_t camera, double hfovDeg);

// The local player as the game's script functions see it: whether there is
// one, whether it is in a vehicle or dead, and where its skeleton's `joint`
// is in the world. go_GetJointPosition answers a name the skeleton does not
// have with the character's own position (an unknown name goes on as joint
// 0xFFFF), so the joint is nothing when it comes back where a name no
// skeleton has does, or not as a point.
struct Player {
    bool exists = false, inVehicle = false, dead = false;
    std::optional<V3> joint;
};
Player LocalPlayer(const found::Player& p, const char* joint);
// Whether the local player is dead; false when there is none.
bool LocalPlayerDead(const found::Player& p);

// The camera manager's bits, one per kind of camera that is active; nothing
// while the manager is not up or does not read.
std::optional<std::uint32_t> CameraFlags(const found::CameraManager& m);

// The running game states, bottom first, and the vtable of the one on top;
// nothing when the state machine is not up or does not read.
struct Running {
    // The game has some twenty states; a longer list is not the one we know.
    static constexpr std::size_t kMost = 64;
    std::uint32_t ids[kMost];
    std::size_t count = 0;
    std::uintptr_t topVtable = 0;
};
std::optional<Running> RunningStates(const found::GameStates& s);

// The class an object's vtable belongs to, by its RTTI name (".?AVPauseState@engine@@"),
// or "?" when it does not read.
std::string ClassOf(std::uintptr_t vtable);

}  // namespace uht::titanium::game

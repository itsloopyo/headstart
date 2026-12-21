// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "discovery.h"
#include "frame.h"
#include "game_fov.h"
#include "pose_applier.h"
#include "profile.h"
#include "values.h"
#include "view_hook.h"

// What the two camera paths share (view_hook.h): Metro Exodus's view builder
// (block_view.cpp) and the Redux games' render camera update
// (render_camera_view.cpp) put the same head pose on, behind the same gates,
// with GameFov on the same block projection.
namespace uht::four_a::view {

// A gate and where its value is read; no chain when discovery did not find the
// value on this build, which reads as unreadable.
struct GateRead {
    profile::Gate gate;
    std::optional<values::Chain> chain;
};

// Fixed once Install returns; the hooks only read it.
struct Context {
    std::uintptr_t base = 0;
    std::uintptr_t block = 0;
    std::uint32_t projectionM11 = 0;  // 0 when the block's FOV goes unread
    std::vector<GateRead> gates;
    std::vector<values::Chain> aiming;
    uht::view::PoseApplier* applier = nullptr;
    // GameFov on the camera block's projection.
    uht::view::FovOverride* fov = nullptr;
};
extern Context g_context;

// GameFov on the camera block's projection: its m00 and m11 are scaled before
// (Metro Exodus) or after (Redux) the engine builds from it, and left so, since
// the renderer draws with the block's projection as well as the view-projection
// and frustum made from it. What the game had is kept, so a frame the game has
// not written the projection again is read as the game's and not scaled twice.
// Only the thread that builds the view touches it.
struct Projection {
    float own00 = 0, own11 = 0;
    float left00 = 0, left11 = 0;

    // The game's own m00 and m11, given what the block holds now.
    void GameOwn(float& m00, float& m11) const {
        if (left11 != 0 && m00 == left00 && m11 == left11) {
            m00 = own00;
            m11 = own11;
        }
    }
};
extern Projection g_projection;
// Where m11 sits in a float 4x4 as an array.
constexpr std::size_t kM11Index = kM11FromM00 / sizeof(float);

// A gate's verdict, read once a frame, for the pose and for GameFov's reference.
class Held {
public:
    const std::string& operator()();

private:
    std::optional<std::string> by_;
};

// Whether any of the profile's aiming values reads true.
bool Aiming();

// Puts the head pose on `v`, which starts as `start`, the clean camera, with the
// game's own vertical FOV for zoom compensation, and says whether it moved the view.
bool PoseView(const SharedView& start, double gameFov, SharedView& v, Held& held);

// GameFov: what the projection's m00 and m11 are scaled by to draw it. The
// projection is vertical (m11 = 1 / tan(v/2)), and the applier was given the
// game's own FOV, so zoom compensation is the same at any GameFov.
float FovScale(double gameFov, Held& held);

// Says once that the head pose reached the view.
void LogReaching();

// Whether `clean` is a camera's basis; says once when it is not.
bool BasisHolds(const Camera& clean);

void Rows(const Camera& c, float (&out)[3][4]);
// How far `drawn`'s basis is turned from `clean`'s, in degrees.
double TurnDegrees(const Camera& drawn, const Camera& clean);

inline void Copy3(float* to, const float* from) { std::memcpy(to, from, 3 * sizeof(float)); }
inline bool Same3(const float* a, const float* b) { return std::memcmp(a, b, 3 * sizeof(float)) == 0; }

// Makes the hook of `target` with `detour`, off until EnableHooks; throws naming `what` if it cannot be made.
void Hook(std::uintptr_t target, void* detour, void** original, const char* what);
// Turns on every hook Hook made, in the order they were made; throws naming the one that fails.
void EnableHooks();

// Metro Exodus: hooks the view builder, then the matrix narrowing and the
// transform row writer for the profile's [[follow]] (where
// discovery found it), then the attached items' placement. Says whether a
// carried object follows the head.
bool InstallBlock(const Resolved& resolved, std::uintptr_t moduleBase, const profile::Profile& prof, double lightMultiplier);

// The Redux games: hooks the player's eye, the hud manager and its items'
// placement, and the crosshair's ticks (where discovery found them), then the
// render camera's update.
void InstallRenderCamera(const Resolved& resolved, std::uintptr_t moduleBase);
// What is said on or off once the block's layout is checked on the first
// projection the update writes, and again whenever the check changes its answer.
// A part whose `Declared` is set is one the profile's [game] weapon or crosshair
// names the backend's correction for, and is reported out of place while it is off.
struct LayoutFeatures {
    bool zoom = false;
    bool weaponView = false, weaponDeclared = false;
    bool crosshair = false, crosshairDeclared = false;
    bool prompt = false;
    // Whether the look ray was found: without it a lean puts the crosshair and
    // the gun off a near target, and neither is said to be on.
    bool depth = false;
};
void SayOnLayoutCheck(const LayoutFeatures& features);

// What the player gets on this build, said once the hooks are in.
void SayFeatures(const Resolved& resolved, const profile::Profile& prof, bool follows);

}  // namespace uht::four_a::view

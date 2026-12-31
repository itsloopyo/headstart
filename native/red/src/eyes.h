// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "image.h"
#include "pose_applier.h"
#include "view_types.h"

// The game in 3D and in a VR headset. It has a way of its own to draw both eyes from one frame, side by side in one
// picture, for 3D screens that come with software of their own. While 3D or VR is on it is not asked whether that software
// runs, and the eyes' places are ours. The HUD is drawn once, into a picture of its own.
namespace uht::red::eyes {

// `raiseCm` is the profile's [vr] eye_raise_m. Finds what it takes. Hooks nothing until the player has 3D on. A game it is not found in stays flat, and the log says why.
void Install(std::uintptr_t base, const image::Image& image, HMODULE self, const uht::view::LeanQuery& restQuery, double raiseCm);

// The frame tick, on the main thread, before the view's: what this frame is drawn as.
void Tick();

// Where a player who stands inside the game has their head: how far from the game's own eye in shared cm, and which way
// it faces.
struct Standing {
    cameraunlock::unreal::FVector lean{};
    cameraunlock::unreal::FQuat4d turn{0, 0, 0, 1};
    int slot = 0;
};
// The view's tick: the frame for one, from the game's own eye and the way it faces, or nothing for any other frame.
// `plays` is that no menu or scene has the camera.
std::optional<Standing> Stand(const Vec3& eye, const Rot& facing, bool plays, uht::view::PoseApplier& applier, const uht::view::LeanQuery& lean);
// Why the head's pose is off while a headset is up and nobody stands inside, and `held` where that is said already.
std::string HeldBy(std::string held);
// The thread that publishes the camera: it is at `fixed` and `q`, as the engine has them, in the frame `slot`.
void Placed(const std::int32_t fixed[3], const float q[4], int slot);
// A camera that the game looks for what is in view through, placed where the head of the frame `slot` is: gives it a lens
// that sees what both eyes do.
void See(std::uint8_t* camera, int slot);
// After the view's tick: puts our aim mark where the shot lands. Main thread.
void Aim();
// Whether this frame is one for a player who stands inside, who has our mark and not the game's crosshair. Main thread.
bool Inside();
// Whether this frame is one in 3D, whose crosshair is to be as far off as what it is on. Main thread.
bool InDepth();
// That: it is at `x` and `y` of the picture, 0 to 1 from the top left, on something so many metres away. Main thread.
void CrosshairAt(float x, float y, double metres);
// After the crosshair is placed: the frame goes on with its depth. Main thread.
void Settle();

}  // namespace uht::red::eyes

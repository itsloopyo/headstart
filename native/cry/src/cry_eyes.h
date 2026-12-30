// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <string>

#include "cry_code.h"
#include "cry_discovery.h"
#include "cry_lens.h"
#include "cry_profile.h"
#include "pose_applier.h"

// 3D and VR in Kingdom Come: Deliverance II, both eyes drawn in the one frame.
//
// CSystem::Render has the 3D engine draw the world once, through a pass with a view, a pipeline and an output. The left eye
// is that drawing, into a picture of ours in place of the screen. Right after it the engine is asked for the world again, from
// a pass of ours: the right eye's camera, a pipeline of our own, so that its history (TAA, DLSS, exposure, bounced light) is
// that eye's alone, and a second picture. Both are one step of the renderer's frame counter. The HUD is drawn on the screen as
// ever, where SplitD3D12 has it start at nothing and takes it.
//
// Everything but the presenting is on the thread that runs CSystem::Render.
namespace uht::cryeyes {

// Finds what it takes. Hooks nothing until the player has 3D or VR on. A game it is not found in stays flat, and the log says why.
void Install(const cry::Module& module, const cry::Discovery& discovery, HMODULE self);

// As a frame begins, before its camera is worked out; again in the same frame it does nothing.
void Begin(void* system);
// After CSystem::Render.
void End();

// What the game is drawn for in this frame, once it has begun.
cry::profile::Eyes Drawing();
// Whether a headset is up, and the game is to be drawn for it.
bool HeadsetUp();
// Why the head pose is off while a headset is up and nobody stands inside, and `held` where that is said already.
std::string HeldBy(std::string held);

// A frame for a player who stands inside the game with a headset on, or false for any other. `camera` is the game's own, whose
// lens reads at `lens`, and `plays` that no menu or scene has it. `head` is where the player's head is.
bool Stand(const float* camera, const cry::lens::Layout* lens, bool plays, view::PoseApplier& applier, const view::LeanQuery& lean, float head[12]);
// Whether this frame is one of those.
bool Inside();
// It is not, or not any more: the camera is asked about again.
void Outside();
// The left eye into the camera that the frame is drawn through, while Inside; and the game's own lens back.
void PutLeft(float* camera);
void GiveBack(float* camera);
// For the camera that the world is culled by before the left eye is drawn, while Inside: there, with a lens that has all of it.
void PutCulling(float* camera);
// Which pipeline's last picture that culling goes by, where the engine has the game's own, `key`. That one draws no picture of the
// world while Inside, and a door in its last one would hide what is seen now that it is open.
const int* CullsBy(const int* key);

// Any other frame, once it is known what it is drawn through: how deep it is, with the aim along `clean`.
void Depth(const float clean[12], const float drawn[12], float fov, float ratio);

// Where the HUD, which hangs on a panel in the room, has the aim of the last frame of a player inside, 0 to 1 from the top left.
// False when there was none lately, or where the aim is not in front of the panel.
bool AimOnPanel(float& x, float& y);
// The same for a place in the world: a point that the game's own `camera` has where the panel has `point`.
bool ThroughPanel(const float* camera, const float point[3], float out[3]);

}  // namespace uht::cryeyes

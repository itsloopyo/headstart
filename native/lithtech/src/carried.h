// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine.h"
#include "image.h"
#include "pose.h"
#include "profile.h"

// What the head carries, for the length of one frame's draw: the player's
// carried light turns further than the head by the player's LightMultiplier and
// moves with the eye, and the character's own neck and head turn with it. The
// game aims and animates them before the frame is drawn and nothing it does
// reads them back, so the turn is seen by the renderer alone and each goes
// back after the draw (in F.E.A.R. 2, after the scene is rendered, where its
// lights are read). F.E.A.R. 2 evaluates the body's nodes outside the draw, so
// there the head's turn stays on between draws but for the game's own reads of
// the eye socket, and comes off once no pose goes on. Game thread only, but
// for Install, the node controls and the detours on ILTModel's socket reads.
namespace uht::lithtech::carried {

// Reads the profile's carried light's layout off the game code, then starts
// looking for the light off the render thread; in F.E.A.R. 2 detours the
// game's update of its carried lights, which hands the player's over each
// frame. A layout or update the game code does not show turns the light off.
void Install(const Engine& engine, const Profile& profile, const std::vector<Module>& gameModules, double lightMultiplier);
// After Install: why the profile's carried light was turned off, when its
// layout could not be read off the game code.
const std::optional<std::string>& LightRefused();

// Before the draw. `camera` is the player's camera object (none in F.E.A.R. 2,
// which draws from a view it hands over), `clean` where the game placed it,
// `drawn` the view the frame is drawn through, and `head` the pose
// PoseApplier last applied (absent while it applies none).
void Apply(lt::Object camera, const lt::RigidTransform& clean, const lt::RigidTransform& drawn,
           const std::optional<pose::HeadPose>& head);
// After the draw; in F.E.A.R. 2, after the scene set up by the draw is
// rendered.
void Restore();
// When no head pose goes on the frame (the pose stood down): F.E.A.R. 2's
// head, which stays turned between draws, comes back.
void StandDown();

}  // namespace uht::lithtech::carried

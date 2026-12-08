// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "profile.h"
#include "re_frame.h"
#include "rt/rt.h"

// What the HUD pins to the world, placed through the drawn view. A game places
// such an icon by projecting its world point from its own camera in its update,
// before the view is posed, so each method the profile names is hooked and
// handed the point moved by the pose last Set. While camera.cpp's EarlyPose
// runs, that is the pose the frame is drawn with, set before the update, and
// the game's camera then sees the point where the drawn view shows it. Only the named methods are touched, so picking
// and aim keep the clean view.
namespace uht::re::pinned {

// Hooks each `Type.method` in `through`, every overload whose first parameter
// is a via.vec3 and which takes no float (Resident Evil 4's
// chainsaw.GuiUtil.transformWorldToScreen also takes a via.Size and a camera
// role); other overloads of the name are left alone. Throws, hooking none,
// naming a method the type database lacks, one that returns a float or one
// with more arguments than the hook passes on.
void Install(const std::vector<std::string>& through);

// The camera the methods Install hooked project from, where it is not the one
// the view is drawn from: the via.mat4 field `matrix` of what the getter chain
// `camera` answers, read at each Set and each projection. Resident Evil 3
// projects its float icons from a camera status the game makes each frame,
// at the player's head joint, while first person draws from the eye above and
// ahead of it. Throws naming what the game does not have, or a singleton found
// in the scene, which the threads that project cannot share.
void ProjectFrom(const profile::GateCheck& camera, const std::string& matrix, rt::Scene& scene);

// Hooks the code behind via.Camera.get_ViewMatrix, which compiled scripts call
// themselves, so that a method of a type named in `types`, or of a type inside
// one ("snow.gui" takes snow.gui.GuiCommonHeadMessage), that reads the game
// camera's view matrix gets the view the picture is drawn from. A HUD that
// projects its markers by the camera's matrices itself then puts them where the
// drawn view shows their points. Throws, hooking nothing, when the getter's code
// or a type's methods are not found. With `getter`, a Type.method of the type
// ProjectFrom's camera is, answering its view-projection matrix (Resident Evil
// 4's chainsaw.CameraStatus.get_ViewProjMatrix, which its float icons project
// by), that getter is hooked in place of via.Camera's, and hands the methods
// of `types` that camera's view-projection with the head pose laid on it in its
// own frame, through its own lens. Throws when ProjectFrom named no camera of the getter's type.
void InstallViews(const std::vector<std::string>& types, const std::string& getter);

// The game's camera `clean` and the view drawn from it, for the projections
// made until the next Set. `camera`, where the game camera's world matrix
// lives, is read at each projection: a camera the game has moved since `clean`
// gets the same head pose laid on it in its own frame. Null projects from
// `clean`, for a Set made while the camera holds the posed view. With a camera
// from ProjectFrom, that camera stands for `clean` and `camera` both, read now
// and at each projection, and the drawn view keeps its place from it. Called
// on a thread with a VM context.
void Set(const Mat4& clean, const Mat4& drawn, const Mat4* camera);

// No pose this frame: projections are left as the game makes them.
void Clear();

#ifdef UHT_DEV_INPUT
// Counts of each hooked method's calls and the ones moved, and its callers, to
// the log; and turning the moving off and on, for before and after captures.
void Report();
void Enable(bool on);
#endif

}  // namespace uht::re::pinned

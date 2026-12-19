// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "camera_setter.h"
#include "drawn_frame.h"
#include "pose_applier.h"

// The head pose on the game's viewport. The camera setter is detoured: the
// game viewport gets this frame's camera with the head pose on it and, as its
// previous camera, the one it drew last frame, so the motion the renderer sees
// is the head's. The game's own camera (the final frame scripts read) is never
// written. Viewports the game builds on the stack for one pass (two callers in
// RDR2) are left alone.
namespace uht::rage::view {

struct ViewportLayout {
    std::uint32_t projection = 0;  // the 4x4 projection (camera_matrix.h ProjectionScale)
};

// Detours `setter.withPrevious`. `heldBy` answers why the pose is held off, or
// nothing when it applies; `online` why the game is in an online session, or
// empty, and while it is not empty the game's own camera is handed on untouched
// and LastFrame has nothing; `aiming` whether the sights are up (empty for a game
// with no aiming test); `lean` keeps a lean out of walls (empty leaves it as
// asked); `firstPerson` whether the game draws its first-person camera, which
// is then drawn `stepBackCm` further back (empty leaves it where it is). All run
// on the thread that sets the camera. `zoomCompensation` is the
// profile's [zoom] enabled.
void Install(const CameraSetter& setter, const ViewportLayout& layout, uht::view::Session& session,
             std::function<std::string()> heldBy, std::function<std::string()> online, std::function<bool()> aiming,
             uht::view::LeanQuery lean, bool zoomCompensation, std::function<bool()> firstPerson, double stepBackCm);

// The first game viewport's last frame. Nothing before the first frame or in
// an online session. Safe from any thread.
std::optional<Frame> LastFrame();

}  // namespace uht::rage::view

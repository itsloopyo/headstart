// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "drawn_frame.h"
#include "iv_first_person.h"
#include "pose_applier.h"

// The head pose on GTA IV's game viewport. The render viewport's camera setter is
// detoured: when the viewport it is handed belongs to the game's CViewport
// (its owner's vtable), it is given the camera with the head pose on it,
// copied, never the caller's matrix. The camera the game keeps (CCamFinal's
// frame, which aiming and scripts read) is never written. Every other
// viewport (reflections, shadows, the phone, menus) is left alone.
namespace uht::rage::iv::view {

struct Layout {
    std::uintptr_t viewportVtable = 0;  // the game CViewport's vtable
    std::uint32_t renderViewport = 0;   // where the CViewport keeps its render viewport
    std::uint32_t projection = 0;       // the render viewport's 4x4 projection (camera_matrix.h ProjectionScale)
};

// What the view adds to the head pose where the profile asks for it.
struct Extras {
    // Keeps the lean out of walls; none leaves it as the tracker asked.
    uht::view::LeanQuery lean;
    // First person, or null. With it, the render viewport's perspective setter (perspective)
    // is hooked too, so the game viewport takes first person's near plane.
    first_person::Switch* firstPerson = nullptr;
    std::uintptr_t perspective = 0;
    // Whether the sights are up, asked on the game's thread each posed frame;
    // none for a profile with no [ads].
    std::function<bool()> aiming;
    // Called once for each camera the game viewport is given, before it is
    // posed; none for a profile whose first person does not hold the body.
    std::function<void()> frame;
};

// online: why the game is in a multiplayer session, or empty. While it is not
// empty the game's own matrix goes through untouched, with no easing out.
void Install(std::uintptr_t setter, const Layout& layout, uht::view::Session& session,
             std::function<std::string()> heldBy, std::function<std::string()> online, bool zoomCompensation,
             const Extras& extras);

// The game viewport's last frame; its clean and drawn cameras are the same
// bytes when no pose is on it and the view is not in first person. Nothing
// before the first frame or in a multiplayer game. Safe from any thread.
std::optional<Frame> LastFrame();

}  // namespace uht::rage::iv::view

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <functional>
#include <string>

#include "eyes_discovery.h"
#include "image.h"
#include "late_hooks.h"
#include "two_eyes.h"

// What the game does wrong in a frame that is drawn once for each eye, put right in detours of its own functions. One
// TwoEyes for the process.
namespace uht::source {

// The renderer's list of what the world draws, and its own Push3DView with nothing of ours on it.
struct ListCalls {
    WorldLists lists;
    Va push3d = 0;
    int pushedView = 0;  // which of its arguments is the view
};

// Why nobody can stand inside a game without that, before what is the matter.
inline constexpr const char* kPartsMissing = "rooms seen through a doorway would have parts missing: ";
LateHook WorldListsHook(TwoEyes& eyes, const ListCalls& calls, std::function<void(const std::string&)> without);

// The view the client last blurred by is the other eye's.
LateHook NoBlurHook(TwoEyes& eyes, Va blur, std::function<void(const std::string&)> without);

// What the player sees without that, before why.
inline constexpr const char* kGlowFilled = "whoever glows behind a wall is a filled shape to the right eye: ";
// A mark is written once a frame, and each view of the world starts without any. While `again` says that a view was drawn in
// this frame before, the two functions of FindDrawnThisFrame answer no, and the game writes every mark anew.
std::array<LateHook, 2> GlowMarkHooks(const std::array<Va, 2>& drawnThisFrame, std::function<bool()> again, const std::function<void(const std::string&)>& without);

}  // namespace uht::source

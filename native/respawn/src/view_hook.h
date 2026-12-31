// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include "discovery.h"
#include "eyes_discovery.h"
#include "eyes_math.h"
#include "pose_applier.h"
#include "profile.h"

// The head pose goes into the CViewSetup's origin and angles for the span of
// the BuildRenderView call that builds the frame's main view, and comes
// straight back out. Everything the frame draws and culls is built from that
// view; aim, projectiles and traces read the setup outside that span and stay
// on the clean view. The Titan cockpit's placement in the same setup is turned
// with the view and left turned for the frame (cockpit.h), so the player looks
// out of the cockpit wherever the head points instead of round the inside of
// it. The crosshair's transform block is then moved onto where the clean aim
// lands in the posed picture. After titanfall-2-headtracking
// src/view_angles_hook.cpp, src/cockpit_hook.cpp and src/crosshair_hook.cpp.
namespace uht::respawn::view {

using GetLevelNameFn = const char*(__fastcall*)(void*);
using ViewPlayerFn = void*(__fastcall*)(int);
using IsPausedFn = bool(__fastcall*)(void*);

struct Setup {
    RenderFound render;
    std::optional<CockpitFound> cockpit;
    std::optional<CrosshairFound> crosshair;
    std::optional<std::uint32_t> aimingField;  // C_Player: non-zero while the sights are up
    std::optional<std::uint32_t> weaponDisabledField, observerModeField;  // C_Player, both or neither
    std::optional<std::uint32_t> viewEntityField;  // C_Player: the handle of what a scripted scene has the player look from, or -1
    std::optional<std::uint32_t> duckStateField;  // C_Player: 0 while they stand
    std::optional<std::uint32_t> isTitanSlot;  // the player's vtable: bool IsTitan(this)
    ViewPlayerFn viewPlayer = nullptr;
    std::optional<AimTraceFound> aimTrace;
    std::optional<ShotTraceFound> shotTrace;
    std::optional<WorldToScreenFound> worldToScreen;
    std::optional<EyesFound> eyes;  // where the setup has its lenses
    void* engineClient = nullptr;
    GetLevelNameFn getLevelName = nullptr;
    IsPausedFn isPaused = nullptr;
};

// Detours BuildRenderView, the crosshair submitter and filler, and
// WorldToScreen, each when it was found. Throws when a detour cannot be made.
void Install(const Setup& setup, const profile::Profile& profile, uht::view::Session& session);

// Builds the frame's main view once more from its setup, for `pass`.
void BuildAgain(const eyes::Pass& pass);

}  // namespace uht::respawn::view

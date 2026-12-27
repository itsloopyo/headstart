// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "config.h"
#include "pose_applier.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "trackers.h"
#include "ue3_discovery.h"
#include "ue3_reflection.h"

// UE3: CalcSceneView and GetPlayerViewPoint are detoured, and the pose goes
// only into the view point CalcSceneView asks for while it builds the frame on
// screen. Every other caller (aim, traces, script, Project and DeProject) keeps
// the clean view. The HUD's canvas draws through the frame's own FSceneView, so
// Canvas.Project puts world points on the drawn view; with [reticle] canvas,
// Canvas.DeProject, whose ray script aims along, is carried back onto the
// clean view. The profile's gates are read by reflected name from the
// roots controller, pawn, camera_manager (PlayerController.PlayerCamera),
// world_info, game_mode (WorldInfo.Game) and game_state (WorldInfo.GRI).
namespace uht::ue3view {

// [reticle] canvas: what moves a crosshair the game's script draws on the
// HUD's canvas. The canvas's DeProject (carried onto the clean view) and its
// DrawMaterialTile native, the script function whose tiles are moved and the
// Vector property of its object that holds the world point they mark, and
// where a Canvas keeps CurX, CurY, ClipX, ClipY and SceneView.
struct CanvasCrosshair {
    ue3::CanvasDeproject deproject;
    ue3::ScriptNative drawTile;
    std::uintptr_t function = 0;
    std::string functionName;
    std::int32_t point = 0;
    std::int32_t curX = 0, curY = 0, clipX = 0, clipY = 0, sceneView = 0;
};

// `discovery`, `code`, `trackers` and `refl` must outlive the hook, and the
// profile must have passed ue3::CheckProfile. A line check keeps the lean out
// of walls, with the profile's [collision] radius as the stand-off, and
// finds how far the aim reaches for the crosshair. `gfx` moves the crosshair
// the profile's [reticle] names. Throws when a detour cannot be made.
void Install(const ue3::Discovery& discovery, const cameraunlock::memory::LoadedModule& code, view::Trackers& trackers, const Config& config,
             const ue3::Reflection& refl, std::optional<std::uint32_t> processEventSlot,
             std::optional<ue3::LineCheck> lineCheck, const std::string& noLineCheck, std::optional<ue3::GfxFunctions> gfx,
             std::optional<CanvasCrosshair> canvas, profile::Profile profile);

#if !defined(_WIN64)
// The game's Scaleform value layout, read at startup (ue3::FindGfxValue), for
// the [reticle] invoke crosshair and the dev Flash trace. Given before Install.
void UseGfxValue(ue3::GfxValueResult found);
#endif

// Switches [first_person] on or off; any thread.
void ToggleFirstPerson();

#ifdef UHT_DEV_INPUT
// Dev builds: the folder CameraUnlockWatch.txt and CameraUnlockConsole.txt are read from.
// Called before Install, whose detours read it.
void DevWatchFrom(const std::wstring& dir);
#endif

}  // namespace uht::ue3view

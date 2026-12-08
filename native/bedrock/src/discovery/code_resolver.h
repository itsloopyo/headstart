// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "entity_access.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {

// The camera code addresses, recovered from the running image at load time.
//
// They are found by what they ARE - the name Bedrock bakes into its own assert
// strings, and the ECS type hash the camera functions carry - so a patch that
// only moves code needs nothing new.
struct ResolvedCode {
    // InGamePlayScreen::_renderLevelPrep. The anchor: found by name, and the
    // other two are found relative to it or by the same type hash it leads to.
    std::uint32_t RenderLevelPrep = 0;

    // LevelRendererPlayer::setupCamera - the hook target.
    std::uint32_t CameraSetup = 0;

    // IClientInstance* -> MinecraftCamera::CameraComponent*, or null.
    std::uint32_t GetRenderCameraComponent = 0;

    // The registry walk and CameraComponent's size as setupCamera's own lookup
    // of the component reads them, and the size as the lea and shl it is built
    // with, which the render-camera accessor is matched by.
    EntityLayout Registry;
    std::uint32_t CameraBytes = 0;
    LeaShift Camera;

    // HudCursorRenderer::render, and the UI blit it draws the crosshair
    // through. Found together, by the hardcoded 16x16 the renderer packs into
    // the rect and by that rect being the blit's fourth argument.
    std::uint32_t HudCursorRender = 0;
    std::uint32_t UiBlit = 0;

    // UIControl::mSize within the control the renderer is handed as its fourth
    // argument: the two floats it centres the crosshair with, read off its own
    // code. Zero when that read was not found.
    std::uint32_t CursorControlSize = 0;

    // The two the camera path cannot work without. RenderLevelPrep is only a
    // stepping stone, and the crosshair pair is best-effort: without it the
    // crosshair stays centred, which is a cosmetic loss rather than a reason to
    // refuse to track.
    bool Complete() const { return CameraSetup != 0 && GetRenderCameraComponent != 0; }
};

// Recover the camera addresses from the running image, logging each step and
// what it found. False means something was missing or ambiguous, which leaves
// the game unmodified rather than hooking an address that merely looked
// plausible.
bool ResolveCode(const ModuleImage& image, ResolvedCode& out);

}  // namespace uht::bedrock::discovery

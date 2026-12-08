// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discovery/code_resolver.h"
#include "matrix4.h"

namespace uht::bedrock::crosshair {

// What the camera hook hands the crosshair, once per frame. The two hooks run
// at different points in the frame, so this is the only channel between them.
struct AimFrame {
    // The clean-to-tracked transform the camera was given this frame. The
    // crosshair projects through this exact matrix rather than recomputing it
    // from angles, which is what keeps it on the aim point under any
    // composition.
    float headMatrix[math::kMatrixFloats] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    // How far along the clean aim the crosshair is projected. Projecting a
    // point rather than a direction is what makes the 6DOF offset reach the
    // crosshair at all.
    float aimMetres = 100.0f;
    // CameraComponent's vertical field of view is in RADIANS, not degrees.
    float fovRadians = 1.15f;
    float aspect = 16.0f / 9.0f;
};

// Hooks HudCursorRenderer::render and the UI blit it draws the crosshair
// through, so the crosshair is drawn where `frame`'s clean aim lands in the
// tracked view. Best-effort: when the pair was not found or cannot be hooked,
// the crosshair stays centred, which is a cosmetic loss and not a reason to
// leave the camera unhooked. MinHook must be initialised.
void Install(unsigned char* base, const discovery::ResolvedCode& code, const AimFrame& frame);

}  // namespace uht::bedrock::crosshair

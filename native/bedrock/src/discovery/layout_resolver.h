// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "image_scan.h"

namespace uht::bedrock::discovery {

// The camera's struct layout, recovered from setupCamera's own code at load
// time.
//
// setupCamera is the one function that reads every field the mod touches: it
// loads the client instance out of the renderer, walks the ECS registry to the
// component, reads the orientation quaternion and the two projection inputs,
// and takes the address of the post-view transform. Every offset below is the
// displacement the game itself uses, so the mod reads the same bytes the
// renderer does by construction.
//
// What is NOT here is the session gate's layout. It is reached through virtual
// dispatch and member walks that setupCamera never performs; session_access
// reads it off the getters that do.
struct ResolvedLayout {
    // Within LevelRendererPlayer: the IClientInstance the component getter
    // takes.
    std::uint32_t ClientInstance = 0;

    // Within MinecraftCamera::CameraComponent.
    std::uint32_t Orientation = 0;        // the camera pose quaternion
    std::uint32_t AspectRatio = 0;        // both are read fresh each frame to
    std::uint32_t FieldOfView = 0;        // build the projection
    std::uint32_t PostViewTransform = 0;  // the render-only slot tracking writes

    bool Complete() const {
        return ClientInstance != 0 && Orientation != 0 && AspectRatio != 0 &&
               FieldOfView != 0 && PostViewTransform != 0;
    }
};

// Recover the layout from the setupCamera the code resolver found, logging
// each offset and what evidence carried it. `componentBytes` is
// CameraComponent's size, which every field must fit in, or 0 when it was not
// read. False means a field was missing
// or its evidence was ambiguous, which leaves the game unmodified rather than
// writing a head transform into a field that merely looked like the right one.
bool ResolveLayout(const ModuleImage& image, std::uint32_t cameraSetupRva, std::uint32_t componentBytes,
                   ResolvedLayout& out);

}  // namespace uht::bedrock::discovery

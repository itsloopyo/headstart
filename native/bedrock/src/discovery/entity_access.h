// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "component_hashes.h"
#include "image_scan.h"
#include "lookup_decoder.h"

namespace uht::bedrock::discovery {

// What the head turn and the lean read through the registry. Each component
// size is the scale the game's own lookups put on the packed index.
struct EntityAccess {
    // The head yaw getter's walk, once it agrees with the camera's.
    std::optional<EntityLayout> Walk;
    // ActorRotationComponent and where its aim yaw sits, from the aim yaw getter.
    std::uint32_t RotationBytes = 0;
    std::uint32_t AimYawAt = 0;
    // ActorHeadRotationComponent, from the head yaw getter.
    std::uint32_t HeadRotationBytes = 0;
    // ActorOwnerComponent and BlockSourceComponent, from every inline lookup.
    std::uint32_t OwnerBytes = 0;
    std::uint32_t BlockSourceBytes = 0;

    bool HeadTurn() const { return Walk && RotationBytes != 0 && HeadRotationBytes != 0 && OwnerBytes != 0; }
};

// CameraComponent's walk and size, read off the inline lookups of it in the
// function at RVA `function` (setupCamera): every entry compare against its
// hash there must read as one, and all must agree.
bool ReadCameraLookup(const ModuleImage& image, std::uint32_t function, LookupRead& out);

// Fills in what it finds and logs what it does not; HeadTurn() and
// BlockSourceBytes say what is usable. `camera` is what
// setupCamera's own lookup reads: the component sizes are decoded with its walk,
// and the head yaw getter's must agree with it. Without it nothing is found.
void ResolveEntityAccess(const ModuleImage& image, const std::optional<LookupRead>& camera, EntityAccess& out);

}  // namespace uht::bedrock::discovery

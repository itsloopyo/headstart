// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "addresses.h"
#include "image.h"
#include "kind_switch.h"

// Everything the backend uses in the game's code, as RVAs, each found by its
// name in the game's address file and checked against the shape of the code
// it must have. A part that is not found carries why, and the feature that
// needs it logs that and stays off.
namespace uht::red::discover {

struct Part {
    std::uint32_t rva = 0;
    std::string why;
    explicit operator bool() const { return rva != 0; }
};

struct Found {
    // The reflection (rtti.h) and the frame tick: without them nothing runs.
    std::uint32_t getRtti = 0, stackVtbl = 0, executeScripted = 0, executeNative = 0, gameEngine = 0, findProperty = 0, valuePtr = 0,
                  decWeakRef = 0;
    std::uint32_t tick = 0;
    // Read off rtti::IType::GetERTTITypeString, which names each kind.
    TypeKinds kinds;
    // Where a call's stack keeps the object it is made on.
    std::uint32_t stackContext = 0;
    // The camera: what the camera publish builds the frame's camera from.
    std::uint32_t publish = 0, publishParams = 0;
    // Where the camera keeps its own pose (fixed-point position, then the
    // orientation quaternion), which the publish builds from and the camera's
    // transform getter answers with; poseQuat is the quaternion's offset in it.
    std::uint32_t poseOffset = 0, poseQuat = 0;

    // The aim (aim.h): the calls the shot's direction is made through.
    Part normalize;         // Vector4 normalise, which the two below call
    Part fireDirection;     // the call to it in the weapon fire routine: dir = Normalize(target - muzzle)
    Part hitscanDirection;  // the call to it in the physical ray's execute: each hitscan round's direction
};

// Throws when the reflection, the tick or the camera is not found: the
// backend cannot run without them. The aim parts carry their own reasons.
Found Discover(const image::Image& image, const addresses::File& file);

}  // namespace uht::red::discover

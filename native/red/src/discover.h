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
                  freeRefCount = 0;
    std::uint32_t tick = 0;
    // Read off rtti::IType::GetERTTITypeString, which names each kind.
    TypeKinds kinds;
    // Where a call's stack keeps the object it is made on.
    std::uint32_t stackContext = 0;
    // The camera publish's params builder, which builds the frame's camera
    // from the camera's own pose, and where the publish's call to it returns.
    std::uint32_t publishParams = 0, publishReturn = 0;
    // Where the camera keeps its own pose (fixed-point position, then the
    // orientation quaternion), which the params builder reads and the camera's
    // transform getter answers with; poseQuat is the quaternion's offset in it.
    std::uint32_t poseOffset = 0, poseQuat = 0;

    // The aim (aim.h): where a shot's direction has just been normalised, at
    // the instruction the normalise's two paths (a zero length and the rest)
    // meet, with the direction in register xmm there.
    struct Direction : Part {
        int xmm = -1;
    };
    Direction fireDirection;     // the weapon fire routine: dir = normalise(target - muzzle)
    Direction hitscanDirection;  // the physical ray's execute: each hitscan round's direction
};

// Throws when the reflection, the tick or the camera is not found: the
// backend cannot run without them. The aim parts carry their own reasons.
Found Discover(const image::Image& image, const addresses::File& file);

// The pieces Discover reads the code with, each by what the code does.

// Where the function at `fn` normalises a vector inline; `what` names it in
// the reason when it does not.
Found::Direction Normalised(const image::Image& image, const Part& fn, const char* what);
// Throws unless the function at `rva` does what the property value pointer does.
void CheckValuePtr(const image::Image& image, std::uint32_t rva);
// The function the game's inlined weak reference releases call to free a count block.
std::uint32_t RefCountFree(const image::Image& image);
// Where in a stack the native call (`native`) and the script call (`scripted`) read its context.
std::uint32_t StackContext(const image::Image& image, std::uint32_t native, std::uint32_t scripted);
// Where the camera publish's one call to `params` returns.
std::uint32_t PublishReturn(const image::Image& image, std::uint32_t params);

}  // namespace uht::red::discover

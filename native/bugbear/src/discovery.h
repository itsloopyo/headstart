// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/x64_analysis.h>

#include "profile.h"

// Finds everything the view hook reads from the image's own structure.
namespace uht::bugbear {

using cameraunlock::diagnostics::Fail;
using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Section;
using cameraunlock::memory::x64::Analysis;
using cameraunlock::memory::x64::Chunk;
using cameraunlock::memory::x64::FindVtable;
using cameraunlock::memory::x64::Insns;
using cameraunlock::memory::x64::MangledClass;
using cameraunlock::memory::x64::Ref;
namespace insn = cameraunlock::memory::x64::insn;

// Where a driver rig keeps what the head turn needs, in one build.
struct DriverRig {
    std::uint32_t driverUpdate = 0;          // RVA: the driver's per-frame update
    std::vector<std::uint32_t> skinBuilds;   // RVAs: rig, out[, offset] -> one skinning matrix per bone
    std::uint32_t rig = 0;                   // driver -> rig pointer
    std::uint32_t node = 0;                  // driver -> scene node pointer
    std::uint32_t nodeMatrix = 0;            // node -> world matrix, row-major, position in row 3
    std::uint32_t bones = 0;                 // rig -> bone array pointer
    std::uint32_t boneStride = 0;
    std::uint32_t boneModel = 0;             // bone -> model-space matrix, row-major, position in row 3
    std::uint32_t boneCount = 0;             // rig -> int32
    std::uint32_t neck = 0, head = 0;        // rig -> int32 bone index

    bool operator==(const DriverRig&) const = default;
};

struct Resolved {
    profile::Pipeline pipeline;
    // Camera controller class -> vtable RVA, for every class the profile names.
    std::map<std::string, std::uint32_t> vtables;
    // Every value a gate reads. "paused" is absent when the profile's pause
    // gate is on but the value could not be found; the gate then stands aside.
    std::map<std::string, profile::Chain> values;
    // The profile's [head], when this build's rig was found.
    std::optional<DriverRig> driverRig;
    // What the log should say about how it got here: what each step found,
    // and a value that was not found while its gate stands aside.
    std::vector<std::string> notes;
};

struct Resolution {
    std::optional<Resolved> found;
    std::string why;  // when nothing was found
};

// The camera pipeline: the camera constructor by its near, far and field of
// view seeds, then the view manager constructor that builds four of them in
// place (Wreckfest 2) or, with `heldCameras`, stores four or more it built by
// pointer (Wreckfest); the view manager's update and the view matrix
// derivation it hands the render camera to; and the field the view manager
// points at the active controller. `controllers` are the vtable RVAs of the
// camera controller classes.
bool DiscoverPipeline(const Image& img, const Analysis& an, const std::vector<std::uint32_t>& controllers, bool heldCameras,
                      profile::Pipeline& out, Fail& fail);

// The rig of the class `head.driver` names: the skin builds by their loop
// (model matrix times bind matrix for each bone, into a packed array), reached
// from one slot of the class's vtable directly or through one call; the rig
// pointer each call site loads into rcx; the scene node and its world matrix
// that slot reads; and the bone index fields the rig setup stores after
// comparing the neck and head names.
bool DiscoverDriverRig(const Image& img, const Analysis& an, const profile::Head& head, DriverRig& out, Fail& fail);

bool RunRecipe(const Image& img, const Analysis& an, const profile::Recipe& recipe, profile::Chain& out, Fail& fail);

// Everything for `prof` in `img`, or why not.
Resolution Resolve(const Image& img, const profile::Profile& prof);

}  // namespace uht::bugbear

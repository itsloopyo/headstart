// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "component_hashes.h"
#include "hit_layout.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {

// The game functions the lean's block query calls, as RVAs.
struct BlockAccess {
    // BlockSource::getBlock(BlockPos const&) -> Block const&: the block in the
    // main layer, not the extra (water-logging) layer, whose getter is the same
    // code reading the next field.
    std::uint32_t GetBlock = 0;
    // BlockLegacy's own getCollisionShape, the one every plain cube keeps:
    // AABB (Block const&, IConstBlockSource const&, BlockPos const&,
    // optional_ref<GetCollisionShapeInterface const>) const, returned through a
    // hidden pointer, in world space. A block with nothing to collide with
    // (air, plants, crops) overrides it with one that returns the empty AABB.
    std::uint32_t BaseCollisionShape = 0;
    // Where a Block keeps its BlockLegacy, as FindBlockLegacy reads it.
    std::uint32_t BlockLegacy = 0;

    bool Complete() const { return GetBlock != 0 && BaseCollisionShape != 0 && BlockLegacy != 0; }
};

// The read of a Block's BlockLegacy that follows a call ending at `at`, as
// `disp`, when the `available` bytes of `code` there are one: an optional nop,
// then mov r64, [rax + disp8].
bool DecodeBlockRead(const unsigned char* code, std::size_t available, std::size_t at, std::uint32_t& disp);

// What the callers of getBlock (at RVA `getBlock`) read first from the Block
// it returns, mov r64, [rax + disp8] straight after the call, when they all
// agree and so do the lookups of a HitResult's block in `hits` through a
// getter whose callers also clear the kind. 0 otherwise, or with no lookup.
std::uint32_t FindBlockLegacy(const ModuleImage& image, std::uint32_t getBlock, const HitEvidence& hits);

// False when anything is missing or matched more than once.
bool ResolveBlockAccess(const ModuleImage& image, const HitEvidence& hits, BlockAccess& out);

}  // namespace uht::bedrock::discovery

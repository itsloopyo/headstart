// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "entity_access.h"

#include <array>
#include <optional>

#include "cameraunlock/logging/file_log.h"
#include "code_bytes.h"
#include "code_contract.h"
#include "image_scan.h"

namespace uht::bedrock::discovery {
namespace {

namespace log = cameraunlock::logging;

// Each getter is anchored by its component's hash immediate and matched whole,
// so a match is that component's getter and nothing else's. The call into the
// registry's pool lookup is masked, and so is every member offset, mask, shift
// and scale the getter carries, which are read back out of the match.

// Masked in the aim yaw getter: the registry and the entity, the call into the
// pool lookup, the sparse page's mask and shift, the sparse and the packed
// pages, the sparse index mask, the packed page's mask and shift, the packed
// index mask, the component's size as a shift, and the yaw.
const AnchoredContract kAimYaw{"aim yaw getter", &kActorRotationComponentHash, sizeof(std::uint32_t), 0x10,
                     {0x5A, 0x4fb4b027e7d73ebbULL,
                      {{0x08, 1}, {0x0B, 1}, {0x15, 4}, {0x1D, 4}, {0x23, 1}, {0x27, 1}, {0x2B, 1},
                       {0x32, 4}, {0x3D, 4}, {0x43, 1}, {0x4A, 1}, {0x4D, 1}, {0x53, 1}}}};
// The registry walk EntityLayout spells out, inline. Masked: the component's
// hash, every field ReadWalk reads back, and the scale of both reads of the
// component.
const AnchoredContract kHeadYaw{"head yaw getter", &kActorHeadRotationComponentHash, sizeof(std::uint32_t), 0x39,
                      {0xFE, 0x315e5a621d519fcaULL,
                       {{0x20, 1}, {0x23, 1}, {0x27, 1}, {0x2B, 1}, {0x39, 4}, {0x44, 1}, {0x60, 1},
                        {0x69, 1}, {0x6A, 4}, {0x7D, 1}, {0x87, 1}, {0x91, 4}, {0x9B, 1}, {0x9F, 1},
                        {0xA3, 1}, {0xBB, 4}, {0xC0, 4}, {0xCB, 4}, {0xD4, 1}, {0xD9, 1}, {0xDC, 4},
                        {0xEB, 4}, {0xF1, 1}, {0xF6, 1}, {0xFC, 1}}}};

// The getter's code, or null when it is not found exactly once.
const unsigned char* Find(const ModuleImage& image, const AnchoredContract& getter) {
    const std::optional<std::uint32_t> rva = FindUnique(image, getter);
    return rva ? image.Base + *rva : nullptr;
}

std::optional<EntityLayout> ReadWalk(const unsigned char* head, std::uint32_t& headBytes) {
    EntityLayout walk;
    walk.Registry = head[0x20];
    walk.Entity = head[0x23];
    walk.Buckets = head[0x27];
    walk.BucketsEnd = head[0x2B];
    walk.Pools = head[0x44];
    walk.EntryShift = head[0x60];
    walk.EntryHash = head[0x69];
    walk.PoolsEnd = head[0x7D];
    walk.EntryPool = head[0x87];
    walk.EntityMask = Read32(head + 0x91);
    walk.SparseShift = head[0x9B];
    walk.Sparse = head[0x9F];
    walk.SparseEnd = head[0xA3];
    walk.SparseMask = Read32(head + 0xBB);
    walk.VersionMask = Read32(head + 0xC0);
    walk.LiveLimit = Read32(head + 0xCB);
    walk.Packed = head[0xD4];
    walk.PackedShift = head[0xD9];
    walk.PackedPages = Read32(head + 0xDC);
    walk.PackedMask = head[0xF1];
    // Only the scale of [rax + rdx*scale] is left open by the contract, and
    // both reads of the component must scale alike.
    if ((head[0xF6] & 0x3F) != 0x10 || head[0xFC] != head[0xF6]) {
        log::Line("  head yaw getter reads its component through SIBs 0x%02X and 0x%02X, not [rax + rdx*scale] "
                  "twice; not guessing.",
                  head[0xF6], head[0xFC]);
        return std::nullopt;
    }
    // The packed index is masked to the entity's bits twice; both must say the same.
    if (Read32(head + 0xEB) != walk.EntityMask) {
        log::Line("  head yaw getter masks the packed index by 0x%X and the entity by 0x%X; not guessing.",
                  Read32(head + 0xEB), walk.EntityMask);
        return std::nullopt;
    }
    headBytes = 1u << (head[0xF6] >> 6);
    return walk;
}

// The aim getter walks the same pools its own way; where it reads the same
// thing it must read the same value, or one of the two was misread.
bool ReadAim(const unsigned char* aim, const EntityLayout& walk, std::uint32_t& rotationBytes,
             std::uint32_t& yawAt) {
    const bool agrees = aim[0x08] == walk.Registry && aim[0x0B] == walk.Entity && aim[0x27] == walk.Sparse &&
                        aim[0x2B] == walk.Packed && Read32(aim + 0x32) == walk.SparseMask &&
                        aim[0x23] + 3u == walk.SparseShift &&
                        (Read32(aim + 0x1D) >> aim[0x23]) == ((walk.EntityMask >> walk.SparseShift) << 3) &&
                        aim[0x43] == walk.PackedShift && (Read32(aim + 0x3D) >> aim[0x43]) == walk.PackedPages &&
                        aim[0x4A] == walk.PackedMask;
    if (!agrees) {
        log::Line("  aim yaw getter walks the registry differently from the head yaw getter; not guessing.");
        return false;
    }
    rotationBytes = 1u << aim[0x4D];
    yawAt = aim[0x53];
    if (yawAt + sizeof(float) > rotationBytes) {
        log::Line("  aim yaw getter reads the yaw at +0x%X of a %u-byte component; not guessing.", yawAt,
                  rotationBytes);
        return false;
    }
    return true;
}

struct ComponentSize {
    const char* Name;
    std::uint32_t Hash;
    std::uint32_t Bytes = 0;
    std::uint32_t Other = 0;
    std::size_t Sites = 0;
};

// Every inline lookup of each component in a function .pdata bounds, each
// decoded on its own. All of a component's that decode must agree, and at
// least one must, or its Bytes is left 0.
void ComponentSizes(const ModuleImage& image, const EntityLayout& walk, std::array<ComponentSize, 2>& sizes) {
    const unsigned char* const text = image.Base + image.TextRva;
    for (ComponentSize& size : sizes) {
        // Keyed on the hash's top byte, which sits 3 bytes into the immediate.
        constexpr std::size_t kTopByteAt = 3;
        ForEachByte(text, kTopByteAt, image.TextSize, 1, static_cast<unsigned char>(size.Hash >> 24),
                    [&](std::size_t top) {
            const auto i = static_cast<std::uint32_t>(top - kTopByteAt);
            FunctionBounds bounds;
            if (Read32(text + i) != size.Hash || !FunctionContaining(image, image.TextRva + i, bounds) ||
                bounds.End < image.TextRva + i + 4) {
                return;
            }
            const std::uint32_t stride = DecodeComponentStride(image.Base + bounds.Begin, bounds.End - bounds.Begin,
                                                               image.TextRva + i - bounds.Begin, walk);
            if (stride == 0) {
                return;
            }
            if (size.Bytes == 0) {
                size.Bytes = stride;
            } else if (stride != size.Bytes) {
                size.Other = stride;
            }
            ++size.Sites;
        });
    }
    for (ComponentSize& size : sizes) {
        if (size.Other != 0) {
            log::Line("  %s lookups scale by both %u and %u; not guessing.", size.Name, size.Bytes, size.Other);
            size.Bytes = 0;
        } else if (size.Bytes == 0) {
            log::Line("  %s: no inline lookup of it reads as one.", size.Name);
        } else {
            log::Line("  %s is %u bytes, by %zu lookups.", size.Name, size.Bytes, size.Sites);
        }
    }
}

}  // namespace

bool ReadCameraLookup(const ModuleImage& image, std::uint32_t function, LookupRead& out) {
    FunctionBounds bounds;
    if (!FunctionContaining(image, function, bounds)) {
        log::Line("  setupCamera at RVA 0x%X has no .pdata entry.", function);
        return false;
    }
    const unsigned char* const code = image.Base + bounds.Begin;
    const std::size_t size = bounds.End - bounds.Begin;
    std::optional<LookupRead> found;
    const char* failed = nullptr;
    for (std::size_t i = 0; i + 4 <= size; ++i) {
        if (Read32(code + i) != kCameraComponentHash) continue;
        const char* why = nullptr;
        const auto read = DecodeLookupWalk(code, size, i, why);
        if (!read) {
            if (why != nullptr) failed = why;
            continue;
        }
        if (found && !(found->Walk == read->Walk && found->Bytes == read->Bytes)) {
            log::Line("  setupCamera looks CameraComponent up two ways; not guessing.");
            return false;
        }
        found = read;
    }
    if (failed != nullptr) {
        log::Line("  setupCamera's CameraComponent lookup does not read as a registry walk: %s.", failed);
        return false;
    }
    if (!found) {
        log::Line("  setupCamera compares no pool entry against CameraComponent's hash.");
        return false;
    }
    const EntityLayout& walk = found->Walk;
    log::Line("  setupCamera's CameraComponent lookup: pools by hash at +0x%X, %u-byte entries at +0x%X; sparse "
              "pages at pool +0x%X by id >> %u, packed pages at pool +0x%X; CameraComponent is %u bytes.",
              walk.Buckets, 1u << walk.EntryShift, walk.Pools, walk.Sparse, walk.SparseShift, walk.Packed,
              found->Bytes);
    out = *found;
    return true;
}

void ResolveEntityAccess(const ModuleImage& image, const std::optional<LookupRead>& lookup, EntityAccess& out) {
    if (!lookup) {
        return;
    }
    const EntityLayout& camera = lookup->Walk;
    log::Line("Reading component sizes and the head yaw getter's registry walk...");
    std::array<ComponentSize, 2> sizes{{{"ActorOwnerComponent", kActorOwnerComponentHash},
                                        {"BlockSourceComponent", kBlockSourceComponentHash}}};
    ComponentSizes(image, camera, sizes);
    out.OwnerBytes = sizes[0].Bytes;
    out.BlockSourceBytes = sizes[1].Bytes;
    const unsigned char* const head = Find(image, kHeadYaw);
    if (head == nullptr) {
        return;
    }
    std::uint32_t headBytes = 0;
    const auto walk = ReadWalk(head, headBytes);
    if (!walk) {
        return;
    }
    if (const auto difference = RegistryDifference(*walk, camera)) {
        log::Line("  the head yaw getter reads the registry's %s as 0x%X, setupCamera's lookup as 0x%X; the head "
                  "turn and keeping the lean out of blocks are off, the camera is unaffected.",
                  difference->Field, difference->A, difference->B);
        return;
    }
    out.Walk = walk;
    out.HeadRotationBytes = headBytes;
    log::Line("  actor registry +0x%X, entity +0x%X, and the rest as setupCamera's lookup reads it.", walk->Registry,
              walk->Entity);
    log::Line("  ActorHeadRotationComponent is %u bytes.", out.HeadRotationBytes);
    const unsigned char* const aim = Find(image, kAimYaw);
    if (aim != nullptr && ReadAim(aim, *walk, out.RotationBytes, out.AimYawAt)) {
        log::Line("  ActorRotationComponent is %u bytes, the aim yaw at +0x%X.", out.RotationBytes, out.AimYawAt);
    }
}

}  // namespace uht::bedrock::discovery

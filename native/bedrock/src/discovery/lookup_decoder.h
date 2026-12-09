// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

// Reading an inline EnTT registry lookup off the game's code: the walk it
// does and the size it scales the component index by. Pure decoding of the
// bytes it is handed.
namespace uht::bedrock::discovery {

// The registry walk an inline component lookup does, each field read off the
// instruction that uses it. Registry and Entity are where an actor keeps its
// registry and its entity id, which only the actor getters read:
//
//   registry = actor[Registry], entity = actor[Entity]
//   entry    = registry[Pools] + (registry[Buckets][hash & (count - 1)] << EntryShift),
//              following entry[0] until entry[EntryHash] == hash, below registry[PoolsEnd]
//   pool     = entry[EntryPool]
//   id       = entity & EntityMask
//   slot     = pool[Sparse][id >> SparseShift][id & SparseMask], with fewer than
//              (pool[SparseEnd] - pool[Sparse]) / 8 sparse pages
//   live while ((entity & VersionMask) ^ slot) <= LiveLimit
//   page     = pool[Packed] + ((slot >> PackedShift) & PackedPages), in bytes
//   element  = *page + (slot & EntityMask & PackedMask) * the component's size
struct EntityLayout {
    std::uint32_t Registry = 0;
    std::uint32_t Entity = 0;
    std::uint32_t Buckets = 0;
    std::uint32_t BucketsEnd = 0;
    std::uint32_t Pools = 0;
    std::uint32_t PoolsEnd = 0;
    std::uint32_t EntryShift = 0;
    std::uint32_t EntryHash = 0;
    std::uint32_t EntryPool = 0;
    std::uint32_t EntityMask = 0;
    std::uint32_t VersionMask = 0;
    std::uint32_t LiveLimit = 0;
    std::uint32_t Sparse = 0;
    std::uint32_t SparseEnd = 0;
    std::uint32_t SparseShift = 0;
    std::uint32_t SparseMask = 0;
    std::uint32_t Packed = 0;
    std::uint32_t PackedShift = 0;
    std::uint32_t PackedPages = 0;
    std::uint32_t PackedMask = 0;

    bool operator==(const EntityLayout&) const = default;
};

// The first field two walks read differently, with each one's value, or
// nothing when they agree. Registry and Entity are not compared, and the
// registry's own offsets are compared from its bucket array, since a lookup
// may hold the registry through an object that keeps it further in.
struct WalkDifference {
    const char* Field;
    std::uint32_t A;
    std::uint32_t B;
};
std::optional<WalkDifference> RegistryDifference(const EntityLayout& a, const EntityLayout& b);

// The element size an inline pool lookup scales the packed index by, read off
// the `available` bytes of one function's `code`, where the four bytes at
// `hashAt` are a component's hash as the immediate of the pool entry compare,
// cmp dword [entry + EntryHash], hash, and the lookup follows it:
//
//   mov  page, slot                       mov  page, slot
//   shr  page, PackedShift          or    and  page, PackedPages << PackedShift
//   and  page, PackedPages                ... shr page, PackedShift
//   ...
//   and  slot, PackedMask
//   shl  slot, log2(size)  or  imul r, slot, size  or  op [base + slot*size]
//   or  lea r, [slot + slot*s] / shl r, n
//
// 0 when the bytes at `hashAt` are not that compare's immediate, when the
// first packed page mask after it is not that shape, or when a call or an
// entry compare against another hash comes before the slot mask: the lookup of
// another component.
std::uint32_t DecodeComponentStride(const unsigned char* code, std::size_t available, std::size_t hashAt,
                                    const EntityLayout& walk);

// Whether the four bytes at `hashAt` are the immediate of an inline lookup's
// entry compare and the lookup goes on to an element: an and r32, imm8 by a low
// mask, the packed index's, comes after it. Code that only finds the component's
// pool has none. Says nothing of the element's size or the walk's offsets.
bool LooksUpElement(const unsigned char* code, std::size_t available, std::size_t hashAt);

// The walk an inline lookup reads, and the size it scales the packed index by,
// where the four bytes at `hashAt` in the `available` bytes of `code` are the
// immediate of its entry compare, cmp dword [pools + entry + EntryHash], hash.
// Before it, the registry's bucket vector (Buckets to BucketsEnd) is masked by
// the hash and the pools (Pools) loaded, the entry index shifted by
// EntryShift; after it, the entry is checked against PoolsEnd and its pool
// loaded (EntryPool), then the pool's sparse pages (Sparse to SparseEnd) and
// its packed pages (Packed). Between the entry's pool and the packed index
// mask come the masks, shifts and the live compare and its jump, told apart by
// how EnTT relates them:
// VersionMask is ~EntityMask, SparseMask is (1 << SparseShift) - 1, and the
// packed page index is the entity's bits above PackedMask shifted down by
// PackedShift. Registry and Entity are left 0.
// Nothing when any of it does not read, or reads two ways, with the step in
// `why`; `why` is null when the bytes at `hashAt` are not an entry compare.
struct LookupRead {
    EntityLayout Walk;
    std::uint32_t Bytes = 0;
};
std::optional<LookupRead> DecodeLookupWalk(const unsigned char* code, std::size_t available, std::size_t hashAt,
                                           const char*& why);

}  // namespace uht::bedrock::discovery
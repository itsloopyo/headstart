// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "entity_walk.h"

#include <windows.h>

#include "cameraunlock/memory/safe_memory.h"

namespace uht::bedrock::ecs {
namespace {

constexpr std::uint64_t kNoEntry = ~0ULL;

template <typename T>
T At(const unsigned char* p, std::size_t offset) {
    return *reinterpret_cast<const T*>(p + offset);
}

void* Walk(const discovery::EntityLayout& walk, const unsigned char* actor, std::uint32_t hash,
           std::size_t elementBytes) {
    const auto registry = At<const unsigned char*>(actor, walk.Registry);
    const std::uint32_t entity = At<std::uint32_t>(actor, walk.Entity);

    const auto buckets = At<const std::uint64_t*>(registry, walk.Buckets);
    const auto bucketsEnd = At<const std::uint64_t*>(registry, walk.BucketsEnd);
    const auto pools = At<const unsigned char*>(registry, walk.Pools);
    const auto poolsEnd = At<const unsigned char*>(registry, walk.PoolsEnd);
    const auto bucketCount = static_cast<std::uint32_t>(bucketsEnd - buckets);
    if (bucketCount == 0) {
        return nullptr;
    }
    const unsigned char* pool = nullptr;
    for (std::uint64_t index = buckets[hash & (bucketCount - 1)]; index != kNoEntry;) {
        const unsigned char* const entry = pools + (index << walk.EntryShift);
        if (entry >= poolsEnd) {
            return nullptr;
        }
        if (At<std::uint32_t>(entry, walk.EntryHash) == hash) {
            pool = At<const unsigned char*>(entry, walk.EntryPool);
            break;
        }
        index = At<std::uint64_t>(entry, 0);
    }
    if (pool == nullptr) {
        return nullptr;
    }

    const std::uint32_t id = entity & walk.EntityMask;
    const auto sparse = At<const std::uint32_t* const*>(pool, walk.Sparse);
    const auto sparseEnd = At<const std::uint32_t* const*>(pool, walk.SparseEnd);
    const std::uint32_t page = id >> walk.SparseShift;
    if (page >= static_cast<std::uint64_t>(sparseEnd - sparse) || sparse[page] == nullptr) {
        return nullptr;
    }
    const std::uint32_t slot = sparse[page][id & walk.SparseMask];
    if (((entity & walk.VersionMask) ^ slot) > walk.LiveLimit) {
        return nullptr;
    }
    const auto pages = At<const unsigned char*>(pool, walk.Packed);
    unsigned char* const elements = At<unsigned char*>(pages, (slot >> walk.PackedShift) & walk.PackedPages);
    return elements == nullptr ? nullptr : elements + (slot & walk.EntityMask & walk.PackedMask) * elementBytes;
}

}  // namespace

void* Component(const discovery::EntityLayout& walk, void* actor, std::uint32_t hash, std::size_t elementBytes) {
    if (actor == nullptr) {
        return nullptr;
    }
    __try {
        return Walk(walk, static_cast<const unsigned char*>(actor), hash, elementBytes);
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return nullptr;
    }
}

}  // namespace uht::bedrock::ecs

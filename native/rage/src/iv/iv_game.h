// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

#include "iv_discovery.h"

// Calls into GTA IV's and Max Payne 3's own code, at addresses iv_discovery.h finds.
namespace uht::rage::iv {

// The local player's ped (FindPlayerPed), or null.
inline void* PlayerPed(std::uintptr_t getter) { return reinterpret_cast<void*(__cdecl*)()>(getter)(); }

// The root camera kept at `rootAt` (CameraTree::root), or null before the game has one.
inline void* CameraRoot(std::uintptr_t rootAt) {
    void* root;
    std::memcpy(&root, reinterpret_cast<const void*>(rootAt), sizeof(root));
    return root;
}

// Whether a camera of `type` (the camera type getter) is at or below `root`, through the
// tree's search (CameraTree::find), CCam* __thiscall(CCam* from, int type, int skip).
inline bool HasCamera(std::uintptr_t find, void* root, std::uint32_t type) {
    using Find = void*(__fastcall*)(void* from, void* edx, int type, int skip);
    return reinterpret_cast<Find>(find)(root, nullptr, static_cast<int>(type), 0) != nullptr;
}

// CameraLinks' flags: the camera is updated, its frame goes up to its parent,
// and the bit that keeps it from doing so.
inline constexpr std::uint8_t kCameraUpdated = 0x4;
inline constexpr std::uint8_t kCameraHandsUp = 0x8;
inline constexpr std::uint8_t kCameraHeldBack = 0x2;

template <typename T>
T CameraField(const void* cam, std::uint32_t offset) {
    T v;
    std::memcpy(&v, static_cast<const std::uint8_t*>(cam) + offset, sizeof(v));
    return v;
}

// The camera type of `cam`, from its type getter.
inline std::uint32_t CameraType(const CameraLinks& links, void* cam) {
    using GetType = int(__fastcall*)(void* cam, void* edx);
    const auto vtable = CameraField<const std::uint8_t*>(cam, 0);
    GetType get;
    std::memcpy(&get, vtable + links.typeSlot, sizeof(get));
    return static_cast<std::uint32_t>(get(cam, nullptr));
}

// The child whose frame `cam` takes (CameraLinks), or null when it takes none.
inline void* DrawnChild(const CameraLinks& links, void* cam) {
    void* child = CameraField<void*>(cam, links.firstChild);
    if (!child) return nullptr;
    for (void* next; (next = CameraField<void*>(child, links.nextSibling));) child = next;
    for (; child; child = CameraField<void*>(child, links.previousSibling)) {
        const auto flags = CameraField<std::uint8_t>(child, links.flags);
        if ((flags & kCameraUpdated) && (flags & kCameraHandsUp) && !(flags & kCameraHeldBack)) return child;
    }
    return nullptr;
}

// The world's line test as called. GTA IV's (FindLineTest) takes the entity to
// skip and writes its hits, laid out as FindLineTestHits reads them. Max Payne
// 3's (FindProbe) is the core under its line-of-sight tests, handed Params and
// writing hits laid out as FindProbe and FindProbeHitPosition read them.
struct Test {
    std::uintptr_t fn = 0;
    HitLayout result;            // GTA IV's
    std::optional<Probe> probe;  // set for Max Payne 3's probe
};
namespace line_test {
using Fn = int(__cdecl*)(const float* start, const float* end, void* ignore, void* results, std::uint32_t flags, int most);

namespace probe {
using Core = int(__cdecl*)(void* params);

// The physics instance the probe skips for `entity`, chosen by its kind as
// the line-of-sight test chooses it.
inline void* Instance(const Probe& p, void* entity) {
    const auto* e = static_cast<const std::uint8_t*>(entity);
    std::uint32_t word;
    std::memcpy(&word, e + p.kind, 4);
    const std::uint32_t kind = (word >> p.kindShift) & p.kindMask;
    void* inst;
    if (kind == p.pedKind) {
        std::memcpy(&inst, e + p.pedInst, sizeof(inst));
    } else if (kind == p.vehicleKind) {
        std::uintptr_t vtable, getter;
        std::memcpy(&vtable, e, sizeof(vtable));
        std::memcpy(&getter, reinterpret_cast<const void*>(vtable + p.vehicleInst), sizeof(getter));
        inst = reinterpret_cast<void*(__fastcall*)(void*, void*)>(getter)(entity, nullptr);
    } else {
        std::memcpy(&inst, e + p.entityInst, sizeof(inst));
    }
    return inst;
}

inline bool Hit(const Probe& p, const float a[3], const float b[3], void* ignore, std::uint32_t flags, float at[3]) {
    const ProbeParams& q = p.params;
    alignas(16) std::uint8_t params[ProbeParams::kRoom] = {};
    alignas(16) std::uint8_t hits[HitLayout::kMostSize * Probe::kMostHits] = {};
    for (int i = 0; i < p.most; ++i) {
        const std::uint16_t empty = 0xFFFF;
        std::memcpy(hits + i * p.hit.size + p.hitLevelIndex, &empty, 2);
    }
    const auto put = [&](std::size_t at, const void* v, std::size_t n) { std::memcpy(params + at, v, n); };
    void* results = hits;
    put(q.results, &results, sizeof(results));
    std::int32_t skips = 0;
    if (ignore) {
        if (void* inst = Instance(p, ignore)) {
            put(q.skips, &inst, sizeof(inst));
            skips = 1;
        }
    }
    put(q.skipCount, &skips, 4);
    put(q.flags, &flags, 4);
    const std::int32_t all = -1, most = p.most;
    put(q.types, &all, 4);
    params[q.seven] = 7;
    put(q.most, &most, 4);
    put(q.start, a, 3 * sizeof(float));
    put(q.end, b, 3 * sizeof(float));
    params[q.one] = 1;
    const int n = reinterpret_cast<Core>(p.core)(params);
    float best = -1.0f;
    for (int i = 0; i < n && i < p.most; ++i) {
        const std::uint8_t* h = hits + i * p.hit.size;
        std::uint32_t instance;
        std::memcpy(&instance, h + p.hit.instance, 4);
        if (!instance) continue;
        float pos[3];
        std::memcpy(pos, h + p.hit.position, sizeof(pos));
        const float d = (pos[0] - a[0]) * (pos[0] - a[0]) + (pos[1] - a[1]) * (pos[1] - a[1]) + (pos[2] - a[2]) * (pos[2] - a[2]);
        if (best < 0.0f || d < best) {
            best = d;
            std::memcpy(at, pos, sizeof(pos));
        }
    }
    return best >= 0.0f;
}
}  // namespace probe

// The test from `a` to `b` (the game's world, metres), skipping `ignore`; true
// with `at` set to where it met something (the nearest hit for Max Payne 3's).
inline bool Hit(const Test& t, const float a[3], const float b[3], void* ignore, std::uint32_t flags, float at[3]) {
    if (t.probe) return probe::Hit(*t.probe, a, b, ignore, flags, at);
    alignas(16) std::uint8_t result[HitLayout::kMostSize] = {};
    if (!reinterpret_cast<Fn>(t.fn)(a, b, ignore, result, flags, 1)) return false;
    std::uint32_t instance;
    std::memcpy(&instance, result + t.result.instance, 4);
    if (!instance) return false;
    std::memcpy(at, result + t.result.position, 3 * sizeof(float));
    return true;
}
}  // namespace line_test

}  // namespace uht::rage::iv

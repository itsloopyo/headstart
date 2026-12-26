// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_lean.h"

#include <cmath>
#include <cstring>
#include <vector>

#include <cameraunlock/logging/file_log.h>

namespace uht::ue3lean {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::camera::LeanObstruction;
using cameraunlock::math::Vec3;

#if defined(_WIN64)
// (world, FCheckResult*, source, &End, &Start, flags, then up to four more as
// execTrace passes them). An x64 callee that takes fewer never reads the rest.
using LineCheckFn = std::uint32_t(__fastcall*)(std::uintptr_t world, void* hit, std::uintptr_t source, const float* end,
                                               const float* start, std::uint64_t flags, std::uint64_t a7,
                                               std::uint64_t a8, std::uint64_t a9, std::uint64_t a10);
#else
// The same call in thiscall, the world in ecx (edx unused). The callee pops
// its stack arguments, so it is called with exactly as many as execTrace passes.
template <class... Tail>
std::uint32_t CallLineCheck(std::uintptr_t fn, std::uintptr_t world, void* hit, std::uintptr_t source, const float* end,
                            const float* start, std::uint32_t flags, Tail... tail) {
    using Fn = std::uint32_t(__fastcall*)(std::uintptr_t, void*, void*, std::uintptr_t, const float*, const float*,
                                          std::uint32_t, Tail...);
    return reinterpret_cast<Fn>(fn)(world, nullptr, hit, source, end, start, flags, tail...);
}

// BioShock Infinite's, which names the actor it leaves out in its Params
// block {kind, actor, filter}. The fleet mod passes kind 0 and no actor
// (bioshock-infinite-headtracking src/lean_trace.cpp:84-87), as is done here.
template <class... Tail>
std::uint32_t CallParamsLineCheck(std::uintptr_t fn, std::uintptr_t world, void* hit, const float* end,
                                  const float* start, const float* extent, std::uint32_t filter, std::uint32_t flags,
                                  Tail... tail) {
    const std::uint32_t params[3] = {0, 0, filter};
    using Fn = std::uint32_t(__fastcall*)(std::uintptr_t, void*, void*, const float*, const float*, const float*,
                                          const std::uint32_t*, std::uint32_t, Tail...);
    return reinterpret_cast<Fn>(fn)(world, nullptr, hit, end, start, extent, params, flags, tail...);
}
#endif

}  // namespace

LeanObstruction Trace::Query(void* self, const Vec3& start, const Vec3& direction, float maxDistance) {
    auto* t = static_cast<Trace*>(self);
    const float off = t->standoff_ + t->further_;
    LeanObstruction o;
    const Cast c = t->Line(start, direction, TraceLength(maxDistance, off));
    o.queried = c.queried;
    if (!c.hit) return o;
    const float approach = -(direction.x * c.normal[0] + direction.y * c.normal[1] + direction.z * c.normal[2]);
    o.blocked = true;
    o.distance = ContactDistance(c.along < 0 ? 0 : c.along, approach, off);
    return o;
}

Trace::Cast Trace::Line(const Vec3& start, const Vec3& direction, float length) {
    Trace* t = this;
    Cast o;
    const auto world = *reinterpret_cast<const std::uintptr_t*>(t->check_.gWorld);
    if (!world || !t->source_) return o;

    const float from[3] = {start.x, start.y, start.z};
    const float to[3] = {start.x + direction.x * length, start.y + direction.y * length, start.z + direction.z * length};
    static const float kZeroExtent[3] = {};
    // A Buffer argument is scratch the line check fills. execTrace zeroes its
    // count and each record's header before the call; all of it is zeroed here,
    // for every call.
    thread_local std::vector<std::uint8_t> buffers[4];
    std::uintptr_t tail[4] = {};
    for (std::size_t i = 0; i < t->check_.tail.size(); ++i) {
        const ue3::LineCheck::Arg& a = t->check_.tail[i];
        switch (a.kind) {
            case ue3::LineCheck::Arg::Kind::Extent: tail[i] = reinterpret_cast<std::uintptr_t>(kZeroExtent); break;
            case ue3::LineCheck::Arg::Kind::Buffer:
                buffers[i].assign(static_cast<std::size_t>(a.value), 0);
                tail[i] = reinterpret_cast<std::uintptr_t>(buffers[i].data());
                break;
            case ue3::LineCheck::Arg::Kind::Value: tail[i] = static_cast<std::uintptr_t>(a.value); break;
        }
    }
    alignas(16) std::uint8_t hit[ue3::kSeedBytes] = {};
    for (const auto& [offset, value] : t->check_.seed) std::memcpy(hit + offset, &value, sizeof(value));

#if defined(_WIN64)
    const auto check = reinterpret_cast<LineCheckFn>(t->check_.fn);
    const bool clear = check(world, hit, t->source_, to, from, t->flags_, tail[0], tail[1], tail[2], tail[3]) != 0;
#else
    const std::uintptr_t fn = t->check_.fn;
    std::uint32_t result = 0;
    if (t->check_.params) {
        result = CallParamsLineCheck(fn, world, hit, to, from, kZeroExtent, t->filter_, t->flags_,
                                     static_cast<std::uint32_t>(tail[0]));
    } else {
        switch (t->check_.tail.size()) {
            case 0: result = CallLineCheck(fn, world, hit, t->source_, to, from, t->flags_); break;
            case 1: result = CallLineCheck(fn, world, hit, t->source_, to, from, t->flags_, tail[0]); break;
            case 2: result = CallLineCheck(fn, world, hit, t->source_, to, from, t->flags_, tail[0], tail[1]); break;
            case 3: result = CallLineCheck(fn, world, hit, t->source_, to, from, t->flags_, tail[0], tail[1], tail[2]); break;
            default:
                result = CallLineCheck(fn, world, hit, t->source_, to, from, t->flags_, tail[0], tail[1], tail[2], tail[3]);
                break;
        }
    }
    const bool clear = result != 0;
#endif
    o.queried = true;
    if (clear) return o;

    float at[3], normal[3];
    std::memcpy(at, hit + t->check_.location, sizeof(at));
    std::memcpy(normal, hit + t->check_.normal, sizeof(normal));
    const float along = (at[0] - from[0]) * direction.x + (at[1] - from[1]) * direction.y + (at[2] - from[2]) * direction.z;
    if (!std::isfinite(along) || along < -0.01f || along > length + 0.01f) {
        if (!t->invalidLogged_) {
            log::Line("lean: the line check reported a hit %.2f along a line of %.2f, which is off the line, so that "
                      "frame's lean is not clamped and its crosshair is not placed", along, length);
            t->invalidLogged_ = true;
        }
        o.queried = false;
        return o;
    }
    o.hit = true;
    o.along = along;
    std::memcpy(o.normal, normal, sizeof(normal));
    return o;
}

}  // namespace uht::ue3lean

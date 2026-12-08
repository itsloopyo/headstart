// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "sweep.h"

#include <cstring>

#include <cameraunlock/logging/file_log.h>

#include "layout.h"

// Found and measured by la-noire-headtracking (src/camera_hook.cpp:83-92,
// src/lean_trace.cpp), whose lean stopped at walls in game with this cast.
namespace uht::bondi::sweep {
namespace {

namespace log = ::cameraunlock::logging;
namespace math = ::cameraunlock::math;
namespace cam = ::cameraunlock::camera;

// The cast takes the start in edx and its result in esi, then on the stack the
// end, the sphere radius, the collision filter and a flag; cdecl, returning
// the hit byte. Both points are 16-byte aligned xyzw. The filter, the flag and
// the result's layout are the game camera's, read off its call (layout.cpp FindSweep).
layout::Sweep g_sweep;

// A thin sphere, so the sweep reads as a line and the standoff is taken off
// the distance it reports.
constexpr double kLineRadius = 0.02;

__declspec(naked) bool __cdecl CallCast(const float* /*from*/, const float* /*to*/, float /*radius*/, int /*filter*/, int /*flag*/,
                                        void* /*result*/) {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        push ebx
        push edi
        mov esi, [ebp + 28]
        mov edx, [ebp + 8]
        push dword ptr [ebp + 24]
        push dword ptr [ebp + 20]
        push dword ptr [ebp + 16]
        push dword ptr [ebp + 12]
        call dword ptr [g_sweep.cast]
        add esp, 16
        pop edi
        pop ebx
        pop esi
        pop ebp
        ret
    }
}

double g_standoffM = 0;

cam::LeanObstruction Query(void*, const math::Vec3& start, const math::Vec3& direction, float maxDistanceCm) {
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = FromSharedDirection({direction.x, direction.y, direction.z});
    const double reach = maxDistanceCm / kCmPerMetre + g_standoffM;
    V3 contact;
    cam::LeanObstruction out;
    out.queried = true;
    if (Cast(from, Add(from, Scale(dir, reach)), kLineRadius, &contact) == Result::Hit) {
        out.blocked = true;
        const double d = Dot(Sub(contact, from), dir) - g_standoffM;
        out.distance = static_cast<float>((d > 0 ? d : 0) * kCmPerMetre);
    }
    return out;
}

}  // namespace

void Find(const scan::Image& image) {
    g_sweep = layout::FindSweep(image);
    log::Line("sweep: found the camera sweep at +%zx, filter 0x%x flag %d; its result's contact at +0x%x, hit at +0x%x, unset at +0x%x and +0x%x",
              static_cast<std::size_t>(reinterpret_cast<std::uintptr_t>(g_sweep.cast) - image.base), g_sweep.filter, g_sweep.flag, g_sweep.contact,
              g_sweep.hit, g_sweep.unset[0], g_sweep.unset[1]);
}

Result Cast(const V3& from, const V3& to, double radius, V3* contact) {
    alignas(16) float a[4] = {float(from.x), float(from.y), float(from.z), 1.0f};
    alignas(16) float b[4] = {float(to.x), float(to.y), float(to.z), 1.0f};
    alignas(16) std::uint8_t result[layout::kSweepResultCapacity] = {};
    const std::int32_t unset = -1;
    for (std::uint32_t at : g_sweep.unset) std::memcpy(result + at, &unset, 4);
    CallCast(a, b, static_cast<float>(radius), g_sweep.filter, g_sweep.flag, result);
    if (!result[g_sweep.hit]) return Result::Clear;
    float p[3];
    std::memcpy(p, result + g_sweep.contact, sizeof p);
    *contact = {p[0], p[1], p[2]};
    return Result::Hit;
}

uht::view::LeanQuery LeanQuery(double standoffCm) {
    g_standoffM = standoffCm / kCmPerMetre;
    return {&Query, nullptr};
}

}  // namespace uht::bondi::sweep

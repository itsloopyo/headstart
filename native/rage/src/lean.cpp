// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <algorithm>
#include <cstring>

#include <cameraunlock/camera/lean_line_sweep.h>
#include <cameraunlock/logging/file_log.h>

#include "camera_matrix.h"
#include "natives.h"

namespace uht::rage::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

// A script Vector3: three floats, each in an 8-byte slot.
struct ScriptVector {
    std::uint64_t slot[3] = {};
    float At(int i) const {
        float f;
        std::memcpy(&f, &slot[i], 4);
        return f;
    }
};

constexpr int kReady = 2;  // SHAPETEST_STATUS_RESULTS_READY

Probe g_probe;
cam::LineSweep g_sweep;

cam::LineHit Cast(void*, const math::Vec3& start, const math::Vec3& direction, float length) {
    const cu::FVector from = ToShared(start.x / 100.0, start.y / 100.0, start.z / 100.0);
    const cu::FVector dir = ToShared(direction.x, direction.y, direction.z);
    const double reach = length / 100.0;
    const std::uint64_t ped = CallNoArgs(g_probe.player);
    const std::uint64_t handle = Call(g_probe.start, {
        FloatArg(static_cast<float>(from.X)), FloatArg(static_cast<float>(from.Y)), FloatArg(static_cast<float>(from.Z)),
        FloatArg(static_cast<float>(from.X + dir.X * reach)), FloatArg(static_cast<float>(from.Y + dir.Y * reach)),
        FloatArg(static_cast<float>(from.Z + dir.Z * reach)), IntArg(g_probe.flags), ped, IntArg(g_probe.options)});
    std::uint64_t hit = 0, entity = 0;
    ScriptVector end, normal;
    const auto status = static_cast<std::int32_t>(Call(g_probe.result, {handle, reinterpret_cast<std::uint64_t>(&hit),
        reinterpret_cast<std::uint64_t>(end.slot), reinterpret_cast<std::uint64_t>(normal.slot),
        reinterpret_cast<std::uint64_t>(&entity)}));
    cam::LineHit out;
    if (status != kReady) {
        static bool told = false;
        if (!told) log::Line("lean: the line probe answered status %d, not ready (2); the lean is left as asked", status);
        told = true;
        return out;
    }
    out.queried = true;
    out.hit = static_cast<std::uint32_t>(hit) != 0;
    if (!out.hit) return out;
    const double along = (end.At(0) - from.X) * dir.X + (end.At(1) - from.Y) * dir.Y + (end.At(2) - from.Z) * dir.Z;
    out.distance = static_cast<float>(std::max(0.0, along) * 100.0);
    const cu::FVector n = ToShared(normal.At(0), normal.At(1), normal.At(2));
    out.normal = {static_cast<float>(n.X), static_cast<float>(n.Y), static_cast<float>(n.Z)};
    return out;
}

}  // namespace

uht::view::LeanQuery Query(const Probe& probe) {
    g_probe = probe;
    g_sweep.cast = &Cast;
    g_sweep.settings.radius = static_cast<float>(probe.radiusCm);
    return {&cam::LineSweepTravelQuery, &g_sweep};
}

}  // namespace uht::rage::lean

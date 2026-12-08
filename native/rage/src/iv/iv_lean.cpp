// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_lean.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cameraunlock/camera/lean_line_sweep.h>

#include "camera_matrix.h"
#include "iv_game.h"

namespace uht::rage::iv::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;

Probe g_probe;
cam::LineSweep g_sweep;

void* g_skip = nullptr;

bool LineHit(const float a[3], const float b[3], void* skip, float at[3]) {
    return line_test::Hit(g_probe.lineTest, a, b, skip, g_probe.flags, at);
}

// The shared frame is the game's world in centimetres with Y mirrored (camera_matrix.h).
cam::LineHit Cast(void*, const math::Vec3& start, const math::Vec3& direction, float length) {
    const cu::FVector from = ToShared(start.x / 100.0, start.y / 100.0, start.z / 100.0);
    const cu::FVector dir = ToShared(direction.x, direction.y, direction.z);
    const double reach = length / 100.0;
    const float a[3] = {static_cast<float>(from.X), static_cast<float>(from.Y), static_cast<float>(from.Z)};
    const float b[3] = {static_cast<float>(from.X + dir.X * reach), static_cast<float>(from.Y + dir.Y * reach),
                        static_cast<float>(from.Z + dir.Z * reach)};
    cam::LineHit out;
    out.queried = true;
    float at[3];
    out.hit = LineHit(a, b, g_skip, at);
    if (!out.hit) return out;
    const double along = (at[0] - from.X) * dir.X + (at[1] - from.Y) * dir.Y + (at[2] - from.Z) * dir.Z;
    out.distance = static_cast<float>(std::max(0.0, along) * 100.0);
    // No normal is read: the sweep measures the surface's angle with casts of its own.
    return out;
}

cam::LeanObstruction Sweep(void*, const math::Vec3& start, const math::Vec3& direction, float maxDistance) {
    g_skip = Carrier();
    return cam::LineSweepTravelQuery(&g_sweep, start, direction, maxDistance);
}

}  // namespace

void* Carrier() {
    auto* ped = static_cast<std::uint8_t*>(PlayerPed(g_probe.playerPed));
    if (!ped) return nullptr;
    if (ped[g_probe.inVehicle.flags] & g_probe.inVehicle.mask) {
        void* vehicle;
        std::memcpy(&vehicle, ped + g_probe.inVehicle.vehicle, sizeof(vehicle));
        if (vehicle) return vehicle;
    }
    return ped;
}

uht::view::LeanQuery Query(const Probe& probe) {
    g_probe = probe;
    g_sweep.cast = &Cast;
    g_sweep.settings.radius = static_cast<float>(probe.radiusCm);
    return {&Sweep, nullptr};
}

bool Trace(const float from[3], const float to[3], float& distanceM) {
    float at[3];
    if (!LineHit(from, to, Carrier(), at)) return false;
    const float d[3] = {at[0] - from[0], at[1] - from[1], at[2] - from[2]};
    distanceM = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    return true;
}

}  // namespace uht::rage::iv::lean

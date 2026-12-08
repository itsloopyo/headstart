// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <cameraunlock/logging/file_log.h>

#include "discover.h"
#include "lh_math.h"
#include "view.h"

namespace uht::lionhead::lean {
namespace {

namespace cam = ::cameraunlock::camera;
namespace math = ::cameraunlock::math;
namespace log = ::cameraunlock::logging;

using HeightFn = float(__fastcall*)(const std::int32_t* mapXZ);
using InVolumeFn = bool(__cdecl*)(float x, float y, float z);

// The land is flat between the corners of its 10-unit cells, so a step of a
// unit sees every change of slope a lean crosses.
constexpr float kStep = 1.0f;
constexpr int kMaxSteps = 64;
constexpr int kBisections = 10;
// Slack on the height comparison, so a lean across flat ground that starts
// on it does not trip over the lookup's rounding.
constexpr float kHeightSlack = 1e-3f;
// A map position is 16.16 fixed point in 10-unit cells (black-and-white-headtracking src/engine_addresses.h:80).
constexpr double kMapFixedPerUnit = 0.1 * 65536.0;

const found::Land& L() { return *found::Get().land.value; }
const found::Core& C() { return found::Get().core; }
float F(std::uintptr_t at) { return *reinterpret_cast<const float*>(at); }

// Off the map, where a position no longer fits the fixed point, the game's answer is sea level.
bool ToMap(double world, std::int32_t& out) {
    const double fixed = world * kMapFixedPerUnit;
    if (!(fixed > INT32_MIN && fixed < INT32_MAX)) return false;
    out = static_cast<std::int32_t>(fixed);
    return true;
}

float LandHeight(double x, double z) {
    std::int32_t map[2];
    if (!ToMap(x, map[0]) || !ToMap(z, map[1])) return 0.0f;
    return reinterpret_cast<HeightFn>(L().height)(map);
}

float Above(const V3& p) { return static_cast<float>(p.y) - LandHeight(p.x, p.z); }

bool InVolume(const V3& p) {
    return reinterpret_cast<InVolumeFn>(L().inVolume)(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z));
}

float NearReach() {
    const float n = F(C().nearPlane), w = F(C().nearHalfX), h = F(C().nearHalfY);
    return std::sqrt(n * n + w * w + h * h);
}

cam::LeanObstruction Sweep(void*, const math::Vec3& start, const math::Vec3& direction, float maxCm) {
    const double unitsPerCm = view::UnitsPerCm();
    const V3 eye = FromSharedDir({start.x, start.y, start.z}) * (1.0 / kCmPerUnit);
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    const double reach = maxCm * unitsPerCm;
    const float clearance = std::max(F(L().cameraRadius), NearReach());
    // The game's camera can sit nearer the land than the clearance (its own
    // test is a ring round the eye), and holding the full clearance there
    // would refuse every lean, even one away from the land.
    const float floor = std::min(clearance, Above(eye)) - kHeightSlack;
    // Inside a volume a point test cannot tell which way is out, so only the land counts.
    const bool inside = InVolume(eye);
    const auto blocked = [&](double t) {
        const V3 p = eye + dir * t;
        return Above(p) < floor || (!inside && InVolume(p));
    };
    cam::LeanObstruction out;
    out.queried = true;
    const int steps = std::clamp(static_cast<int>(std::ceil(reach / kStep)), 1, kMaxSteps);
    double free = 0;
    for (int i = 1; i <= steps; ++i) {
        const double t = reach * i / steps;
        if (!blocked(t)) {
            free = t;
            continue;
        }
        double hit = t;
        for (int b = 0; b < kBisections; ++b) {
            const double mid = 0.5 * (free + hit);
            (blocked(mid) ? hit : free) = mid;
        }
        out.blocked = true;
        out.distance = static_cast<float>(free / unitsPerCm);
        return out;
    }
    return out;
}

}  // namespace

uht::view::LeanQuery Query() {
    log::Line("lean: kept off the land (%p) and out of the camera volumes (%p), %.1f units clear or the near plane's reach",
              reinterpret_cast<void*>(L().height), reinterpret_cast<void*>(L().inVolume), F(L().cameraRadius));
    return {&Sweep, nullptr};
}

}  // namespace uht::lionhead::lean

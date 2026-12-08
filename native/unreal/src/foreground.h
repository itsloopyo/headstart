// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <optional>

#include <cameraunlock/unreal/ue_math.h>

// A weapon drawn through its own projection (FMinimalViewInfo::ForegroundFOV in
// Gearbox's engine, Tiny Tina's Wonderlands) is narrower than the world's, so
// with the head turned the gun, which hangs on the clean aim, lands somewhere
// else on screen than the world point it aims at: yaw 9 down an SMG's sights put
// the sight at x=447 against the aim at 512 of 1280
// (tiny-tinas-wonderlands-headtracking's notes:835-856). A view-space turn
// put in front of the weapon's projection brings the clean aim axis to where the
// world's projection puts it, so the sights sit on the shot again.
namespace uht::foreground {

namespace cu = ::cameraunlock::unreal;

// A projection-space direction: x right, y up, z forward (Unreal's view space
// after the view rotation matrix's axis swap).
struct Dir {
    double x, y, z;
};

// The four terms of a perspective projection that place a view-space direction
// on screen: x = m00 * x / z + m20, y = m11 * y / z + m21.
struct Lens {
    double m00, m11, m20, m21;
};

// Row-vector 3x3 rotation: v' = v * q.
struct Turn {
    double q[3][3];
};

// A 4x4 row-major matrix shaped as Unreal builds a perspective one
// (FPerspectiveMatrix / FReversedZPerspectiveMatrix): w = z, nothing else in
// the fourth column, x and y only on their own axis and the off-centre terms.
template <class T>
bool IsPerspective(const T* m) {
    auto at = [&](int r, int c) { return static_cast<double>(m[r * 4 + c]); };
    for (double v : {at(0, 0), at(1, 1)})
        if (!std::isfinite(v) || v < 0.05 || v > 50) return false;
    if (at(2, 3) != 1 || at(0, 3) != 0 || at(1, 3) != 0 || at(3, 3) != 0) return false;
    if (at(0, 1) != 0 || at(0, 2) != 0 || at(1, 0) != 0 || at(1, 2) != 0 || at(3, 0) != 0 || at(3, 1) != 0) return false;
    return std::isfinite(at(2, 0)) && std::isfinite(at(2, 1)) && std::abs(at(2, 0)) < 1 && std::abs(at(2, 1)) < 1;
}

template <class T>
Lens LensOf(const T* m) {
    return {static_cast<double>(m[0]), static_cast<double>(m[5]), static_cast<double>(m[8]), static_cast<double>(m[9])};
}

// The weapon's projection beside the world's: the same aspect, and as much
// narrower as ForegroundFOV is against the FOV (both horizontal, in degrees).
inline bool IsForegroundOf(const Lens& world, const Lens& weapon, double fovDeg, double foregroundDeg) {
    constexpr double kHalfRad = 3.14159265358979323846 / 360.0;
    if (!(fovDeg > 1 && fovDeg < 179 && foregroundDeg > 1 && foregroundDeg < 179)) return false;
    const double want = std::tan(fovDeg * kHalfRad) / std::tan(foregroundDeg * kHalfRad);
    const double got = weapon.m00 / world.m00;
    const double aspectWorld = world.m11 / world.m00, aspectWeapon = weapon.m11 / weapon.m00;
    return std::abs(got / want - 1) < 0.01 && std::abs(aspectWeapon / aspectWorld - 1) < 0.01;
}

// The clean aim's direction in the drawn (tracked) view, in projection space.
inline Dir CleanAimInView(const cu::FRotator& clean, const cu::FRotator& tracked) {
    const cu::FVector ahead = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll), {1, 0, 0});
    const cu::FVector local =
        cu::QuatRotateVec(cu::QuatInv(cu::QuatFromEulerDeg(tracked.Pitch, tracked.Yaw, tracked.Roll)), ahead);
    return {local.Y, local.Z, local.X};
}

// The turn that takes `aim` to the direction the weapon's projection must see
// for the aim to land where the world's projection puts it: the shortest arc,
// so the gun rolls no more than it must. Nothing when the aim is not in front.
inline std::optional<Turn> Correction(const Dir& aim, const Lens& world, const Lens& weapon) {
    if (!(aim.z > 0.05)) return std::nullopt;
    const double sx = world.m00 * aim.x / aim.z + world.m20, sy = world.m11 * aim.y / aim.z + world.m21;
    const Dir to{(sx - weapon.m20) / weapon.m00, (sy - weapon.m21) / weapon.m11, 1};
    const double fromLen = std::sqrt(aim.x * aim.x + aim.y * aim.y + aim.z * aim.z);
    const double toLen = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
    const Dir a{aim.x / fromLen, aim.y / fromLen, aim.z / fromLen};
    const Dir b{to.x / toLen, to.y / toLen, to.z / toLen};
    const Dir v{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    const double c = a.x * b.x + a.y * b.y + a.z * b.z;
    // Column form R = I + [v]x + [v]x^2 / (1 + c), so that b = R a.
    const double k = 1 / (1 + c);
    const double vx[3][3] = {{0, -v.z, v.y}, {v.z, 0, -v.x}, {-v.y, v.x, 0}};
    double r[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double sq = 0;
            for (int n = 0; n < 3; ++n) sq += vx[i][n] * vx[n][j];
            r[i][j] = (i == j ? 1 : 0) + vx[i][j] + sq * k;
        }
    // Row-vector form is the transpose.
    Turn t{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) t.q[i][j] = r[j][i];
    return t;
}

inline Dir Apply(const Turn& t, const Dir& d) {
    return {d.x * t.q[0][0] + d.y * t.q[1][0] + d.z * t.q[2][0], d.x * t.q[0][1] + d.y * t.q[1][1] + d.z * t.q[2][1],
            d.x * t.q[0][2] + d.y * t.q[1][2] + d.z * t.q[2][2]};
}

// m = [q 0; 0 1] * m, the turn put in front of the projection.
template <class T>
void Prepend(const Turn& t, T* m) {
    T out[3][4];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0;
            for (int n = 0; n < 3; ++n) s += t.q[i][n] * static_cast<double>(m[n * 4 + j]);
            out[i][j] = static_cast<T>(s);
        }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) m[i * 4 + j] = out[i][j];
}

}  // namespace uht::foreground

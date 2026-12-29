// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>

#include <cameraunlock/ads/ads_fade.h>
#include <cameraunlock/ads/lean_handover.h>
#include <cameraunlock/math/vec3.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "view_types.h"

// The arithmetic of the Gamebryo view, with no game in it.
//
// A Gamebryo NiAVObject world transform is a row-major NiMatrix33 with world =
// M * local, then the translate: the camera's columns are its forward, up and
// right axes in a right-handed, Z-up world, in game units, 70 to the metre
// (fallout-new-vegas-headtracking src/d3d9_culling.cpp, src/rig_lean.h). The
// shared frame is Unreal's (view_types.h): negating world Y takes one to the
// other and keeps right as right on screen.
namespace uht::gamebryo {

namespace cu = ::cameraunlock::unreal;

inline constexpr double kUnitsPerMetre = 70.0;
inline constexpr double kCmPerUnit = 100.0 / kUnitsPerMetre;

// Camera axis `axis` (0 forward, 1 up, 2 right) of a matrix, in world.
inline cameraunlock::math::Vec3 Axis(const float m[9], int axis) { return {m[axis], m[3 + axis], m[6 + axis]}; }

// A camera's world rotation and translate as the shared frame.
inline void ToShared(const float m[9], const float pos[3], Vec3& eye, Rot& view) {
    const cu::FVector f{m[0], -static_cast<double>(m[3]), m[6]};
    const cu::FVector u{m[1], -static_cast<double>(m[4]), m[7]};
    const cu::FVector r{m[2], -static_cast<double>(m[5]), m[8]};
    const cu::FRotator v = cu::QuatToRotator(cu::QuatFromAxes(f, r, u));
    view = {v.Pitch, v.Yaw, v.Roll};
    eye = {pos[0] * kCmPerUnit, -pos[1] * kCmPerUnit, pos[2] * kCmPerUnit};
}

// The way back.
inline void FromShared(const Vec3& eye, const Rot& view, float m[9], float pos[3]) {
    const cu::FQuat4d q = cu::QuatFromEulerDeg(view.pitch, view.yaw, view.roll);
    const cu::FVector f = cu::QuatRotateVec(q, {1, 0, 0});
    const cu::FVector r = cu::QuatRotateVec(q, {0, 1, 0});
    const cu::FVector u = cu::QuatRotateVec(q, {0, 0, 1});
    const cu::FVector columns[3] = {f, u, r};
    for (int c = 0; c < 3; ++c) {
        m[c] = static_cast<float>(columns[c].X);
        m[3 + c] = static_cast<float>(-columns[c].Y);
        m[6 + c] = static_cast<float>(columns[c].Z);
    }
    pos[0] = static_cast<float>(eye.x / kCmPerUnit);
    pos[1] = static_cast<float>(-eye.y / kCmPerUnit);
    pos[2] = static_cast<float>(eye.z / kCmPerUnit);
}

// The first-person weapon is drawn by its own camera with its own lens. This
// turns that camera by the head's turn relative to the clean view, matched
// across the two lenses, so the weapon stays on the aim while the view turns
// off it. Outside the free look modes the weapon camera moves with the lean as
// well, so the weapon keeps its place in the frame while the world parallaxes
// past it; in free look it stays at the clean eye and the eye moves round it.
// fallout-new-vegas-headtracking src/weapon_view.h, unchanged.
struct WeaponView {
    bool valid = false;
    float rotation[9]{};
    float translation[3]{};
    float tanX = 0;
    float tanY = 0;
    // How far right of the camera the eye being drawn is, in units at the world's lens.
    float aside = 0;

    // The weapon seen by an eye of a headset, through the lens that the world is seen through: as the world is, from where the
    // eye is.
    void Inside(const float* clean, const float* cleanEye, const float* eye, const float* at) {
        for (int row = 0; row < 3; ++row) {
            translation[row] = 0;
            for (int col = 0; col < 3; ++col) {
                rotation[row * 3 + col] = 0;
                for (int k = 0; k < 3; ++k) rotation[row * 3 + col] += clean[k * 3 + row] * eye[k * 3 + col];
                translation[row] += clean[col * 3 + row] * (at[col] - cleanEye[col]);
            }
        }
        tanX = tanY = 0;
        aside = 0;
        valid = true;
    }

    void Capture(const float* clean, const float* tracked, const float* lean, bool trueFreeLook,
                 unsigned long long nowMs, float worldTanX, float worldTanY) {
        const float freeLook = 1.0f - m_freeLook.Update(trueFreeLook, nowMs);
        for (int row = 0; row < 3; ++row) {
            translation[row] = 0;
            for (int col = 0; col < 3; ++col) {
                rotation[row * 3 + col] = 0;
                for (int k = 0; k < 3; ++k) rotation[row * 3 + col] += clean[k * 3 + row] * tracked[k * 3 + col];
                translation[row] += clean[col * 3 + row] * lean[col] * freeLook;
            }
        }
        tanX = worldTanX;
        tanY = worldTanY;
        aside = 0;
        valid = true;
    }

    // `transform` is the weapon camera's 3x3 rotation and translate (12 floats).
    void Apply(float* transform, float weaponTanX, float weaponTanY) const {
        // Inside, the one lens is the other's.
        const float across = tanX > 0 ? weaponTanX / tanX : 1, up = tanY > 0 ? weaponTanY / tanY : 1;
        float relative[9];
        for (int row = 0; row < 3; ++row) {
            relative[row * 3] = rotation[row * 3];
            relative[row * 3 + 1] = rotation[row * 3 + 1] * up;
            relative[row * 3 + 2] = rotation[row * 3 + 2] * across;
        }
        // Match the projected aim direction across the two lenses, then rebuild
        // an orthonormal camera basis so the weapon keeps its shape.
        const auto normalize = [](float* v) {
            const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            for (int k = 0; k < 3; ++k) v[k] /= length;
        };
        normalize(relative);
        const float dot = relative[0] * relative[3] + relative[1] * relative[4] + relative[2] * relative[5];
        for (int k = 0; k < 3; ++k) relative[3 + k] -= dot * relative[k];
        normalize(relative + 3);
        relative[6] = relative[1] * relative[5] - relative[2] * relative[4];
        relative[7] = relative[2] * relative[3] - relative[0] * relative[5];
        relative[8] = relative[0] * relative[4] - relative[1] * relative[3];

        float result[12];
        for (int row = 0; row < 3; ++row) {
            result[9 + row] = transform[9 + row];
            for (int col = 0; col < 3; ++col) {
                result[row * 3 + col] = 0;
                for (int k = 0; k < 3; ++k) result[row * 3 + col] += transform[row * 3 + k] * relative[k * 3 + col];
                result[9 + row] += transform[row * 3 + col] * translation[col];
            }
            // What is drawn at the narrower lens stands as far off as the world shows it.
            result[9 + row] += result[row * 3 + 2] * aside * across;
        }
        for (int i = 0; i < 12; ++i) transform[i] = result[i];
    }

private:
    cameraunlock::ads::AdsFade m_freeLook;
};

// A bone the head turns in place, as a row-major world rotation (world = M *
// local): the turn that took the clean camera to the posed one, laid on the
// bone's world rotation about its own origin, and the local rotation under
// `parent` that gives it.
inline void TurnInPlace(const float clean[9], const float posed[9], const float node[9], float out[9]) {
    float turn[9];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            turn[r * 3 + c] = 0;
            for (int k = 0; k < 3; ++k) turn[r * 3 + c] += posed[r * 3 + k] * clean[c * 3 + k];
        }
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            out[r * 3 + c] = 0;
            for (int k = 0; k < 3; ++k) out[r * 3 + c] += turn[r * 3 + k] * node[k * 3 + c];
        }
}

inline void LocalRotationUnder(const float parent[9], const float world[9], float out[9]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            out[r * 3 + c] = 0;
            for (int k = 0; k < 3; ++k) out[r * 3 + c] += parent[k * 3 + r] * world[k * 3 + c];
        }
}

// A child's world transform (rotation, translate, scale: 13 floats) from its
// parent's world and its own local.
inline void ComposeWorld(const float parent[13], const float local[13], float out[13]) {
    for (int r = 0; r < 3; ++r) {
        out[9 + r] = parent[9 + r];
        for (int c = 0; c < 3; ++c) {
            out[r * 3 + c] = 0;
            for (int k = 0; k < 3; ++k) out[r * 3 + c] += parent[r * 3 + k] * local[k * 3 + c];
            out[9 + r] += parent[r * 3 + c] * local[9 + c] * parent[12];
        }
    }
    out[12] = parent[12] * local[12];
}

// The game's world FOV setting is horizontal at a 4:3 aspect; the frustum's
// top is the vertical half tangent (src/d3d9_culling.cpp). The FOV a frustum
// is drawn at, in the setting's terms, so the two compare.
inline double SettingFovOfFrustum(float tanHalfVertical) {
    return 2.0 * std::atan(static_cast<double>(tanHalfVertical) / 0.75) * 180.0 / kPi;
}

// How far a culling process's side planes lie from those of a view: the
// largest angle between a plane and a corner ray of the view's edge it should
// hold, and the largest distance of the eye from a plane. NiFrustumPlanes
// keeps near, far, left, right, top and bottom as NiPlane (normal, constant
// with n.p = constant on the plane), so `sides` is its 16 floats from
// Layout::sidePlanes. `lens` is the NiFrustum's left, right, top and bottom
// half tangents. A plane with no normal comes out at an infinite distance.

struct PlaneFit {
    double degrees = 0;
    double units = 0;
};

inline PlaneFit SidePlanesFit(const float sides[16], const float m[9], const float eye[3], const float lens[4]) {
    using V = cameraunlock::math::Vec3;
    const V forward = Axis(m, 0), up = Axis(m, 1), right = Axis(m, 2);
    const auto corner = [&](float x, float y) { return (forward + right * x + up * y).Normalized(); };
    const float l = lens[0], r = lens[1], t = lens[2], b = lens[3];
    const V edges[4][2] = {{corner(l, t), corner(l, b)}, {corner(r, t), corner(r, b)},
                           {corner(l, t), corner(r, t)}, {corner(l, b), corner(r, b)}};
    PlaneFit fit;
    for (int p = 0; p < 4; ++p) {
        const float* plane = sides + 4 * p;
        const V raw{plane[0], plane[1], plane[2]};
        const double length = std::sqrt(static_cast<double>(V::Dot(raw, raw)));
        const V n = raw * static_cast<float>(1.0 / length);
        for (const V& ray : edges[p]) {
            const double sine = std::fabs(static_cast<double>(V::Dot(n, ray)));
            const double degrees = std::asin(std::fmin(sine, 1.0)) * 180.0 / kPi;
            if (!(degrees <= fit.degrees)) fit.degrees = degrees;
        }
        const double distance =
            (static_cast<double>(plane[0]) * eye[0] + static_cast<double>(plane[1]) * eye[1] +
             static_cast<double>(plane[2]) * eye[2] - plane[3]) / length;
        if (!(std::fabs(distance) <= fit.units)) fit.units = std::fabs(distance);
    }
    return fit;
}

// Where a point in a camera's axes (forward, up, right) lands on screen
// through the lens with half tangents `tanX` and `tanY`, from -1 to 1 across
// (right positive) and down (down positive). False for a point not in front
// of the eye or off the lens.
inline bool AimOnScreen(const float inCamera[3], float tanX, float tanY, float& nx, float& ny) {
    const float depth = inCamera[0], up = inCamera[1], right = inCamera[2];
    if (!std::isfinite(depth) || depth <= 0.0f) return false;
    nx = right / (depth * tanX);
    ny = -up / (depth * tanY);
    return std::isfinite(nx) && std::isfinite(ny) && std::fabs(nx) <= 1.0f && std::fabs(ny) <= 1.0f;
}

// An overlay draw list colour (0xAABBGGRR) as a D3DCOLOR (0xAARRGGBB).
inline std::uint32_t D3dColorOfOverlay(std::uint32_t color) {
    return (color & 0xFF00FF00u) | ((color & 0xFFu) << 16) | ((color >> 16) & 0xFFu);
}

}  // namespace uht::gamebryo

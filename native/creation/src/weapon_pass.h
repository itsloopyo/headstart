// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstring>

#include "node_math.h"

// Starfield draws the held weapon in a pass of its own, through the camera the
// world is drawn through but with a narrower projection, so a head turn on that
// camera swings the weapon further than the world and off the clean aim. The
// weapon pass is handed a camera of its own: the stock weapon's size and shape
// as the clean camera would draw it, with the head's turn and lean laid on
// through the world's projection, so the weapon stays where the clean aim
// lands on the drawn view (starfield-headtracking src/game/weapon_projection.h,
// src/game/camera_frame.h, src/hooks/weapon_hook.cpp).
namespace uht::creation::weapon {

// A camera's axes and eye, in world: forward, up, right, eye.
struct Basis {
    float f[3];
    float u[3];
    float r[3];
    float e[3];
};

// The camera the renderer draws a pass through, as the pass builder is handed
// it, in floats: the eye's three at `eye`, the rotation as a 4x4 whose
// columns are right, up and forward at `view`, and the `floats` the builder
// reads, read off the builder at load (creation_code.h FindWeaponPass;
// starfield-headtracking notes of 2026-09-07, "Input camera").
struct RenderLayout {
    std::size_t eye;
    std::size_t view;
    std::size_t floats;
};
// The most floats of a camera the weapon pass rewrites a copy of.
constexpr std::size_t kRenderFloatsMax = 64;

inline Basis RenderBasis(const float* camera, const RenderLayout& at) {
    Basis b{};
    for (int i = 0; i < 3; ++i) {
        const std::size_t row = at.view + static_cast<std::size_t>(i) * 4;
        b.e[i] = camera[at.eye + static_cast<std::size_t>(i)];
        b.r[i] = camera[row];
        b.u[i] = camera[row + 1];
        b.f[i] = camera[row + 2];
    }
    return b;
}

inline Basis BasisOf(const Transform& t, Orientation o) {
    double f[3], u[3], r[3];
    Axis(t.rot, o, 0, f);
    Axis(t.rot, o, 1, u);
    Axis(t.rot, o, 2, r);
    Basis b{};
    for (int i = 0; i < 3; ++i) {
        b.f[i] = static_cast<float>(f[i]);
        b.u[i] = static_cast<float>(u[i]);
        b.r[i] = static_cast<float>(r[i]);
        b.e[i] = static_cast<float>(t.t[i]);
    }
    return b;
}

inline float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// A drawn camera beside the clean one it was turned from.
struct Frame {
    Basis clean;
    Basis drawn;
};

// The frame `reference` carried onto `drawn`, which the renderer holds for the
// same camera: whatever took reference.drawn to `drawn` (a parent that moved,
// another coordinate origin) takes the clean camera and the lean along with
// it (starfield-headtracking src/game/camera_frame.h RebaseCameraFrame).
inline Frame Rebase(const Frame& reference, const Basis& drawn) {
    // M: rows f, u, r. delta = M_old^T * M_new, applied to row vectors.
    float delta[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            delta[i][j] = reference.drawn.f[i] * drawn.f[j] + reference.drawn.u[i] * drawn.u[j] + reference.drawn.r[i] * drawn.r[j];
    const auto carry = [&](const float v[3], float out[3]) {
        for (int j = 0; j < 3; ++j) out[j] = v[0] * delta[0][j] + v[1] * delta[1][j] + v[2] * delta[2][j];
    };
    Frame out{reference.clean, drawn};
    carry(reference.clean.f, out.clean.f);
    carry(reference.clean.u, out.clean.u);
    carry(reference.clean.r, out.clean.r);
    float lean[3], moved[3];
    for (int i = 0; i < 3; ++i) lean[i] = reference.drawn.e[i] - reference.clean.e[i];
    carry(lean, moved);
    for (int i = 0; i < 3; ++i) out.clean.e[i] = drawn.e[i] - moved[i];
    return out;
}

// Squared differences of two bases' eyes and of their axes (a squared
// Frobenius norm, 8 sin^2(angle/2) for a turn).
inline void Difference(const Basis& a, const Basis& b, float& eyeSq, float& axesSq) {
    eyeSq = axesSq = 0;
    for (int i = 0; i < 3; ++i) {
        const float e = a.e[i] - b.e[i], f = a.f[i] - b.f[i], u = a.u[i] - b.u[i], r = a.r[i] - b.r[i];
        eyeSq += e * e;
        axesSq += f * f + u * u + r * r;
    }
}

// Where the weapon pass draws from. In sights locked (cleanEyeShare 1) it is
// the clean eye, so a lean leaves the weapon where it is in the frame instead
// of throwing it across with the honest parallax of something a third of a
// metre away; in the free look modes (0) it is the drawn eye, so the head
// moves round the weapon.
inline void PassEye(const Frame& frame, float cleanEyeShare, float eye[3]) {
    for (int i = 0; i < 3; ++i) eye[i] = frame.drawn.e[i] - (frame.drawn.e[i] - frame.clean.e[i]) * cleanEyeShare;
}

// The weapon pass's camera (`camera`, laid out as `at` says, its eye and view
// rewritten in place): the stock weapon as the clean camera would draw it,
// and the head's turn through the world's projection. scaleX and scaleY are
// the world frustum's extents over the weapon pass's (above 1: the weapon's
// projection is narrower).
inline void Compensate(const Frame& frame, float scaleX, float scaleY, float cleanEyeShare, const RenderLayout& at, float* camera) {
    const Basis& c = frame.clean;
    const Basis& d = frame.drawn;
    // stretch scales what lies along the clean camera's right and up by the
    // world's extent over the weapon's; drawnView's columns are the drawn
    // right, up and forward.
    float stretch[3][3], drawnView[3][3];
    for (int i = 0; i < 3; ++i) {
        drawnView[i][0] = d.r[i];
        drawnView[i][1] = d.u[i];
        drawnView[i][2] = d.f[i];
        for (int j = 0; j < 3; ++j) {
            const float identity = i == j ? 1.0f : 0.0f;
            stretch[i][j] = identity + (scaleX - 1.0f) * c.r[i] * c.r[j] + (scaleY - 1.0f) * c.u[i] * c.u[j];
        }
    }
    float view[4][4] = {};
    const float scale[3] = {scaleX, scaleY, 1.0f};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            float adjusted = 0;
            for (int k = 0; k < 3; ++k) adjusted += stretch[i][k] * drawnView[k][j];
            view[i][j] = adjusted / scale[j];
        }
    view[3][3] = 1.0f;
    PassEye(frame, cleanEyeShare, camera + at.eye);
    std::memcpy(camera + at.view, view, sizeof(view));
}


// The world point the world pass draws on the pixel where the weapon pass
// draws `point` (starfield-headtracking src/game/weapon_projection.h
// WeaponPointInWorldPass, with no shift: the crosshair shows the aim's
// direction).
inline void PointInWorldPass(const Frame& frame, float scaleX, float scaleY, float cleanEyeShare, const float point[3], float out[3]) {
    float eye[3], fromEye[3];
    PassEye(frame, cleanEyeShare, eye);
    for (int i = 0; i < 3; ++i) fromEye[i] = point[i] - eye[i];
    const float right = (scaleX - 1.0f) * Dot(fromEye, frame.clean.r);
    const float up = (scaleY - 1.0f) * Dot(fromEye, frame.clean.u);
    for (int i = 0; i < 3; ++i) out[i] = frame.drawn.e[i] + fromEye[i] + right * frame.clean.r[i] + up * frame.clean.u[i];
}

// A laser sight's beam mesh runs this far along its node's local y, which the
// game scales to set the beam's length (starfield-headtracking
// src/game/laser_beam.h kLaserBeamLength).
constexpr float kBeamLength = 10.0f;

// The beam's local rows and translation with its start moved to `start` and
// its far end left where it is; the side rows turn with the run by the
// shortest arc (starfield-headtracking src/game/laser_beam.h BeamFromStart).
inline void BeamFromStart(float rows[3][3], float at[3], const float start[3]) {
    float oldRun[3], newRun[3];
    for (int i = 0; i < 3; ++i) {
        oldRun[i] = rows[1][i];
        newRun[i] = oldRun[i] + (at[i] - start[i]) / kBeamLength;
    }
    for (int i = 0; i < 3; ++i) {
        rows[1][i] = newRun[i];
        at[i] = start[i];
    }
    float axis[3] = {oldRun[1] * newRun[2] - oldRun[2] * newRun[1], oldRun[2] * newRun[0] - oldRun[0] * newRun[2],
                     oldRun[0] * newRun[1] - oldRun[1] * newRun[0]};
    const float sine = std::sqrt(Dot(axis, axis));
    if (sine < 1e-9f * std::sqrt(Dot(oldRun, oldRun) * Dot(newRun, newRun))) return;
    for (int i = 0; i < 3; ++i) axis[i] /= sine;
    const float angle = std::atan2(sine, Dot(oldRun, newRun));
    const float c = std::cos(angle), s = std::sin(angle);
    for (const int row : {0, 2}) {
        float* v = rows[row];
        const float k = Dot(axis, v);
        const float cross[3] = {axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2], axis[0] * v[1] - axis[1] * v[0]};
        for (int i = 0; i < 3; ++i) v[i] = v[i] * c + cross[i] * s + axis[i] * k * (1.0f - c);
    }
}

}  // namespace uht::creation::weapon

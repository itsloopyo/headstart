// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include <cameraunlock/camera/viewmodel_fov.h>

#include "id_discovery.h"
#include "id_frame.h"

// The held gun under a tracked view. id Tech 5 draws a model whose
// idRenderModelParms.fovScale is not 1 through a projection of its own: the
// model MVP builder (Discovery::modelMvp) makes it with a vertical FOV of the
// view's fov_y times fovScale, and the viewport's shape across, unless the
// view sets inhibitModelFovScale. Wolfenstein: The New Order gives the hands
// and what they hold such a scale: the held item's handsFovScale, scaled by
// 80 over g_fov at the hip (Steam RVA 0x8FBDA0, written to the items'
// idRenderModelParms at 0x99EFDB). That picture is the world's projection
// scaled about the middle of the screen, right while the view looks down the
// aim and wrong once the head turns it off: the gun then lands further from
// the middle than the aim does, and stops pointing at the crosshair. Before
// the builder multiplies its model matrix, the model is turned about the
// drawn eye by core viewmodel::WeaponTurn and moved by WeaponLeanShift, so it
// lands on the clean aim as the world's projection draws it.
namespace uht::idt::weapon {

namespace cu = ::cameraunlock::unreal;

// How many times as wide, in half-angle tangent, a model drawn at `fovScale`
// is as the world drawn at the vertical `fovY` (degrees, or radians where the
// build keeps fov_y_RADIANS). The width across is the viewport's shape times
// the height in both, so one ratio serves both axes.
inline double FovRatio(double fovY, double fovScale, bool radians) {
    const double half = 0.5 * fovY * (radians ? 1.0 : kRadPerDeg);
    return std::tan(half * fovScale) / std::tan(half);
}

// An id Tech world move: p' = r p + t, in game units, r row-major.
struct Move {
    double r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    double t[3] = {0, 0, 0};
};

// The view's turn in the shared frame.
inline cu::FQuat4d ViewQuat(const Mat3& a) {
    const cu::FVector f{a.Row(0)[0], -static_cast<double>(a.Row(0)[1]), a.Row(0)[2]};
    const cu::FVector r{-static_cast<double>(a.Row(1)[0]), a.Row(1)[1], -static_cast<double>(a.Row(1)[2])};
    const cu::FVector u{a.Row(2)[0], -static_cast<double>(a.Row(2)[1]), a.Row(2)[2]};
    return cu::QuatFromAxes(f, r, u);
}

// The move that puts a model placed for the clean view, drawn from the drawn
// view through a projection `ratio` times as wide as the world's, where the
// world's projection would show it: turned about the drawn eye, then moved by
// the lean's parallax. Nothing when the clean aim is not ahead of the drawn
// view.
inline std::optional<Move> GunMove(const Vec3& cleanOrg, const Mat3& cleanAxis, const Vec3& drawnOrg, const Mat3& drawnAxis, double ratio,
                                   double cmPerUnit) {
    namespace vm = ::cameraunlock::camera::viewmodel;
    const cu::FQuat4d drawn = ViewQuat(drawnAxis);
    const std::optional<cu::FQuat4d> turn = vm::WeaponTurn(drawn, ViewQuat(cleanAxis), ratio);
    if (!turn) return std::nullopt;
    const uht::Vec3 cleanEye = ToShared(cleanOrg, cmPerUnit), drawnEye = ToShared(drawnOrg, cmPerUnit);
    const cu::FVector shift = vm::WeaponLeanShift(drawn, *turn, {cleanEye.x, cleanEye.y, cleanEye.z}, {drawnEye.x, drawnEye.y, drawnEye.z}, ratio);
    // The shared frame mirrors id Tech's Y: a turn there is S R S here, S = diag(1, -1, 1).
    constexpr double kMirror[3] = {1, -1, 1};
    const cu::FVector columns[3] = {cu::QuatRotateVec(*turn, {1, 0, 0}), cu::QuatRotateVec(*turn, {0, 1, 0}), cu::QuatRotateVec(*turn, {0, 0, 1})};
    Move m;
    for (int j = 0; j < 3; ++j) {
        const double c[3] = {columns[j].X, columns[j].Y, columns[j].Z};
        for (int i = 0; i < 3; ++i) m.r[i * 3 + j] = kMirror[i] * c[i] * kMirror[j];
    }
    const double eye[3] = {drawnOrg.x, drawnOrg.y, drawnOrg.z};
    const double by[3] = {shift.X / cmPerUnit, -shift.Y / cmPerUnit, shift.Z / cmPerUnit};
    for (int i = 0; i < 3; ++i) m.t[i] = eye[i] + by[i] - (m.r[i * 3] * eye[0] + m.r[i * 3 + 1] * eye[1] + m.r[i * 3 + 2] * eye[2]);
    return m;
}

// `model` (row-major, column vectors: a point is model * p) after `m`.
inline void MoveModel(const Move& m, const float model[16], float out[16]) {
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 3; ++i)
            out[i * 4 + j] = static_cast<float>(m.r[i * 3] * model[j] + m.r[i * 3 + 1] * model[4 + j] + m.r[i * 3 + 2] * model[8 + j] +
                                                m.t[i] * model[12 + j]);
        out[12 + j] = model[12 + j];
    }
}

// Hooks the model MVP builder d found; logs why not when the build has no
// per-model FOV or the builder was not found. Throws when the hook cannot be
// made. Before idRenderView::Setup is hooked.
void Install(const Discovery& d, const cameraunlock::memory::ModuleMap& map, double cmPerUnit);

// What a Setup call of the idRenderView at `view` drew: the game's own view,
// or the tracked one in place of the clean one. Any thread.
void NoteUnposed(std::uintptr_t view);
void NotePosed(std::uintptr_t view, const Vec3& cleanOrg, const Mat3& cleanAxis, const Vec3& drawnOrg, const Mat3& drawnAxis);

}  // namespace uht::idt::weapon

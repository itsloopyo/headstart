// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame.h"

#include <cmath>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/rendering/weapon_pass_axes.h>

#include "game_math.h"

namespace uht::ue2 {
namespace {

constexpr double kDegreesPerRadian = 57.29577951308232;
constexpr double kUnitsPerTurn = 65536.0;

std::int32_t Near(double degrees, std::int32_t clean) {
    const double units = degrees * kUnitsPerDegree;
    const double turns = std::round((clean - units) / kUnitsPerTurn);
    return static_cast<std::int32_t>(std::lround(units + turns * kUnitsPerTurn));
}

}  // namespace

Vec3 ToShared(const FVector& v, double cmPerUnit) { return {v.x * cmPerUnit, v.y * cmPerUnit, v.z * cmPerUnit}; }

FVector FromShared(const Vec3& v, double cmPerUnit) {
    return {static_cast<float>(v.x / cmPerUnit), static_cast<float>(v.y / cmPerUnit), static_cast<float>(v.z / cmPerUnit)};
}

Rot ToShared(const FRotator& r) { return {r.pitch / kUnitsPerDegree, r.yaw / kUnitsPerDegree, r.roll / kUnitsPerDegree}; }

FRotator FromShared(const Rot& r, const FRotator& clean) {
    return {Near(r.pitch, clean.pitch), Near(r.yaw, clean.yaw), Near(r.roll, clean.roll)};
}

void Axes(const FRotator& r, float (*out)[4]) {
    constexpr double k = 2 * kPi / kUnitsPerTurn;
    const double sp = std::sin(r.pitch * k), cp = std::cos(r.pitch * k);
    const double sy = std::sin(r.yaw * k), cy = std::cos(r.yaw * k);
    const double sr = std::sin(r.roll * k), cr = std::cos(r.roll * k);
    const double rows[3][3] = {{cp * cy, cp * sy, sp},
                               {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
                               {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) out[i][j] = static_cast<float>(rows[i][j]);
        out[i][3] = 0;
    }
}

FRotator FromAxes(const float (*axes)[4], const FRotator& near) {
    const double pitch = std::atan2(axes[0][2], std::sqrt(double(axes[0][0]) * axes[0][0] + double(axes[0][1]) * axes[0][1])) * kDegreesPerRadian;
    const double yaw = std::atan2(axes[0][1], axes[0][0]) * kDegreesPerRadian;
    const double roll = std::atan2(-axes[1][2], axes[2][2]) * kDegreesPerRadian;
    return {Near(pitch, near.pitch), Near(yaw, near.yaw), Near(roll, near.roll)};
}

std::optional<ScreenPoint> Project(const FVector& point, const FVector& eye, const FRotator& view, double hfovDeg, double aspect) {
    float axes[3][4];
    Axes(view, axes);
    const double d[3] = {double(point.x) - eye.x, double(point.y) - eye.y, double(point.z) - eye.z};
    const auto along = [&](int i) { return d[0] * axes[i][0] + d[1] * axes[i][1] + d[2] * axes[i][2]; };
    const double forward = along(0), right = along(1), up = along(2);
    if (forward <= 0) return std::nullopt;
    const double halfWidth = std::tan(hfovDeg * kPi / 360.0);
    const double halfHeight = halfWidth / aspect;
    return ScreenPoint{0.5 + 0.5 * right / (forward * halfWidth), 0.5 - 0.5 * up / (forward * halfHeight)};
}

FVector AimPoint(const FVector& eye, const FRotator& aim, double reach) {
    float axes[3][4];
    Axes(aim, axes);
    return {static_cast<float>(eye.x + axes[0][0] * reach), static_cast<float>(eye.y + axes[0][1] * reach),
            static_cast<float>(eye.z + axes[0][2] * reach)};
}

std::optional<ScreenPoint> AimOnScreen(const PosedView& view, double reach, double aspect) {
    return Project(AimPoint(view.cleanEye, view.clean, reach), view.eye, view.drawn, view.fov, aspect);
}

FRotator OnAxes(const FRotator& turn, const int axes[3]) {
    const std::int32_t from[3] = {turn.pitch, turn.yaw, turn.roll};
    std::int32_t out[3];
    for (int i = 0; i < 3; ++i) out[i] = axes[i] > 0 ? from[axes[i] - 1] : -from[-axes[i] - 1];
    return {out[0], out[1], out[2]};
}

FRotator Carry(const FRotator& rotator, const FRotator& clean, const FRotator& drawn, double multiplier) {
    float carried[3][4], c[3][4], d[3][4];
    Axes(rotator, carried);
    Axes(clean, c);
    Axes(drawn, d);
    ::cameraunlock::effects::CarryTurn(carried, c, d, multiplier);
    return FromAxes(carried, rotator);
}

FRotator WeaponPass(const FRotator& clean, const FRotator& drawn, double tanRatio) {
    float c[3][4], d[3][4], out[3][4];
    Axes(clean, c);
    Axes(drawn, d);
    ::cameraunlock::rendering::WeaponPassAxes(c, d, tanRatio, out);
    return FromAxes(out, drawn);
}

Placement Wear(const FVector& location, const FRotator& rotation, const FVector& cleanEye, const FRotator& clean, const FVector& eye,
               const FRotator& drawn) {
    float c[3][4], d[3][4];
    Axes(clean, c);
    Axes(drawn, d);
    const double rel[3] = {double(location.x) - cleanEye.x, double(location.y) - cleanEye.y, double(location.z) - cleanEye.z};
    double out[3] = {eye.x, eye.y, eye.z};
    for (int i = 0; i < 3; ++i) {
        const double along = rel[0] * c[i][0] + rel[1] * c[i][1] + rel[2] * c[i][2];
        for (int k = 0; k < 3; ++k) out[k] += along * d[i][k];
    }
    return {{static_cast<float>(out[0]), static_cast<float>(out[1]), static_cast<float>(out[2])}, Carry(rotation, clean, drawn, 1.0)};
}

}  // namespace uht::ue2

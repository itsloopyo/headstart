// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "view_types.h"

// Unreal Engine 1 and 2 keep a location as three floats in Unreal units and a
// rotator as three int32 in 65536ths of a turn (pitch, yaw, roll), on the same
// axes as the shared frame (X forward, Y right, Z up). Only the units change at
// this boundary: a profile says how many centimetres one Unreal unit is.
namespace uht::ue2 {

struct FVector {
    float x = 0, y = 0, z = 0;
    friend bool operator==(const FVector&, const FVector&) = default;
};

struct FRotator {
    std::int32_t pitch = 0, yaw = 0, roll = 0;
    friend bool operator==(const FRotator&, const FRotator&) = default;
};

constexpr double kUnitsPerDegree = 65536.0 / 360.0;

// An angle, or the difference of two, brought to within half a turn of zero.
inline std::int32_t Wrapped(std::int32_t units) { return static_cast<std::int16_t>(static_cast<std::uint16_t>(units)); }

// How far `drawn` is turned off `clean`, each angle on its own and within half a turn.
inline FRotator TurnFrom(const FRotator& clean, const FRotator& drawn) {
    return {Wrapped(drawn.pitch - clean.pitch), Wrapped(drawn.yaw - clean.yaw), Wrapped(drawn.roll - clean.roll)};
}

// `turn` as something else's own pitch, yaw and roll (a profile's [head] axes):
// each of `axes` is 1 for the turn's pitch, 2 its yaw or 3 its roll, negative
// for that angle the other way.
FRotator OnAxes(const FRotator& turn, const int axes[3]);

Vec3 ToShared(const FVector& v, double cmPerUnit);
FVector FromShared(const Vec3& v, double cmPerUnit);
Rot ToShared(const FRotator& r);
// Each angle is written back a whole number of turns from the game's own
// value, so a rotator the game winds past 65536 is not unwound by the pose.
FRotator FromShared(const Rot& r, const FRotator& clean);

// A rotator's forward, right and up axes as rows (FRotationMatrix), the
// fourth float of each row zero.
void Axes(const FRotator& r, float (*out)[4]);
// The rotator of those axes, each angle written a whole number of turns from `near`'s.
FRotator FromAxes(const float (*axes)[4], const FRotator& near);
// `rotator` turned by `multiplier` times the turn from `clean` to `drawn` (core effects::CarryTurn).
FRotator Carry(const FRotator& rotator, const FRotator& clean, const FRotator& drawn, double multiplier);
// The rotation to draw a held weapon's own pass from (core rendering::WeaponPassAxes):
// `drawn` turned so the weapon, which points along `clean`, lands where the
// world's projection puts the aim. `tanRatio` = tan(world FOV / 2) /
// tan(weapon FOV / 2).
FRotator WeaponPass(const FRotator& clean, const FRotator& drawn, double tanRatio);

// Where something placed from the clean view (`cleanEye` looking along
// `clean`) at `location` and `rotation` goes for it to keep its place in the
// drawn view (`eye` along `drawn`): moved and turned with the head.
struct Placement {
    FVector location;
    FRotator rotation;
};
Placement Wear(const FVector& location, const FRotator& rotation, const FVector& cleanEye, const FRotator& clean, const FVector& eye,
               const FRotator& drawn);

// One frame's view as the game made it (`cleanEye` looking along `clean`) and
// as it is drawn with the head pose (`eye` along `drawn`), at a horizontal
// field of view of `fov` degrees.
struct PosedView {
    FVector cleanEye, eye;
    FRotator clean, drawn;
    float fov = 0;
};

// Where `point` lands in a view from `eye` along `view`, drawn with a
// horizontal field of view of `hfovDeg` at width / height `aspect`: 0 at the
// left and top edges, 1 at the right and bottom. Nothing when the point is
// level with the eye or behind it.
struct ScreenPoint {
    double x = 0, y = 0;
};
std::optional<ScreenPoint> Project(const FVector& point, const FVector& eye, const FRotator& view, double hfovDeg, double aspect);

// The point `reach` units from `eye` along `aim`.
FVector AimPoint(const FVector& eye, const FRotator& aim, double reach);
// Where the clean aim, `reach` units out, lands in the drawn view: where the
// game's crosshair belongs.
std::optional<ScreenPoint> AimOnScreen(const PosedView& view, double reach, double aspect);

}  // namespace uht::ue2

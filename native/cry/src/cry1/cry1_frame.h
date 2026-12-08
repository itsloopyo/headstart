// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// CryEngine 1's camera and the shared view frame (view_types.h).
//
// A CryEngine 1 CCamera holds its place and its facing as numbers, not as a
// matrix: position (metres, a right-handed world with Z up) and Euler angles
// in degrees (x pitch, y roll, z yaw), the field of view in radians, each where
// discovery read it (cry1_discovery.h CameraLayout, NearPass). The matrix and
// frustum are rebuilt from those by
// CCamera::Update every time the camera is handed to the 3D engine
// (Cry3DEngine's C3DEngine::SetCamera copies it into the system's view camera
// and updates it before the renderer takes it), so writing position and
// angles is all a pose needs. Facing at yaw 0 is -Y, yaw turns to the left
// (counter-clockwise seen from above) and a positive pitch looks down: the
// game's own Scripts/common.lua turns angles into a direction as
// ConvertToRadAngles (zero angles give (0, -1, 0), and the height of the
// direction is -sin(x)) and back as ConvertVectorToCameraAngles (x is the
// elevation negated, z is atan2(y, x) + 90). Right is then -X, so the shared
// frame (X forward, Y right, Z up, centimetres) has X along -Y and Y along
// -X: a Cry vector maps by swapping X and Y and negating both. In that frame
// the shared yaw (right-handed about down) is Cry's yaw negated and so is the
// shared pitch. The scripts never use a roll; a positive Cry roll was seen in
// game to tip the view the other way to a positive shared roll.
namespace uht::cry1::frame {

struct CryVec {
    float x = 0, y = 0, z = 0;
};

// A Cry direction as a shared one, unscaled.
inline Vec3 DirToShared(const CryVec& d) { return {-d.y, -d.x, d.z}; }
inline Vec3 PosToShared(const CryVec& p) {
    const Vec3 d = DirToShared(p);
    return {d.x * 100.0, d.y * 100.0, d.z * 100.0};
}
// A shared direction as a Cry one, unscaled.
inline CryVec DirFromShared(const Vec3& v) { return {static_cast<float>(-v.y), static_cast<float>(-v.x), static_cast<float>(v.z)}; }
inline CryVec PosFromShared(const Vec3& v) { return DirFromShared(Vec3{v.x / 100.0, v.y / 100.0, v.z / 100.0}); }

// Angles (x pitch down, y roll, z yaw left), degrees. The engine turns a
// camera by its yaw, then its roll about the turned forward, then its pitch
// about the turned right: the view matrix it built in Far Cry's Training level
// for Cry angles (-9.395, 0.891, 72.07) matched that order to 1e-4, and the
// shared order (yaw, pitch, then roll) only to 2.4e-3. The two agree while the
// roll or the pitch is zero.
inline Rot AngToShared(const CryVec& a) {
    // QuatToRotator pins a pitch within 0.08 degrees of vertical to the pole;
    // with no roll the conversion is exact as it stands.
    if (a.y == 0.0f) return {-a.x, -a.z, 0.0};
    namespace cu = ::cameraunlock::unreal;
    const cu::FRotator rest = cu::QuatToRotator(cu::QuatMul(cu::QuatFromEulerDeg(0, 0, -a.y), cu::QuatFromEulerDeg(-a.x, 0, 0)));
    return {rest.Pitch, -double(a.z) + rest.Yaw, rest.Roll};
}
inline CryVec AngFromShared(const Rot& r, const CryVec& ref) {
    namespace cu = ::cameraunlock::unreal;
    constexpr double kDeg = 180.0 / 3.14159265358979323846;
    // The shared pitch and roll as a turn about the up axis, a roll and a
    // pitch: the roll leaves the right axis (0, cos, -sin) and the turn swings
    // it about up, so the right axis gives both; what is left is the pitch.
    const cu::FQuat4d tilt = cu::QuatFromEulerDeg(r.pitch, 0, r.roll);
    const cu::FVector right = cu::QuatRotateVec(tilt, {0, 1, 0});
    const double roll = -std::asin(std::fmax(-1.0, std::fmin(1.0, right.Z))) * kDeg;
    const double turn = std::atan2(-right.X, right.Y) * kDeg;
    const cu::FQuat4d pitchOnly =
        cu::QuatMul(cu::QuatInv(cu::QuatMul(cu::QuatFromEulerDeg(0, turn, 0), cu::QuatFromEulerDeg(0, 0, roll))), tilt);
    const cu::FVector forward = cu::QuatRotateVec(pitchOnly, {1, 0, 0});
    const double pitch = std::atan2(forward.Z, forward.X) * kDeg;
    // Keep the game's own winding of the yaw, so a write and the game's next
    // read of it are the same number give or take the head's turn.
    double yaw = -(r.yaw + turn);
    while (yaw - ref.z > 180.0) yaw -= 360.0;
    while (yaw - ref.z < -180.0) yaw += 360.0;
    return {static_cast<float>(-pitch), static_cast<float>(-roll), static_cast<float>(yaw)};
}

}  // namespace uht::cry1::frame

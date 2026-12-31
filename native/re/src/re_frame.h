// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// Where an RE Engine camera's world matrix meets the shared view frame
// (view_types.h). The engine stores a transform's world matrix row by row: the
// basis axes in rows 0 to 2 and the position, in metres, in row 3. Y is up and a
// camera looks down its negative row 2 (cameraunlock-core re_math.h
// CameraForward, measured in Resident Evil 2 and Requiem). The shared frame is
// centimetres with X forward, Y right and Z up, a mirror image of the engine's,
// so a world vector v goes across as (-v.z, v.x, v.y).
namespace uht::re {

struct Mat4 {
    float m[4][4];
};

struct CameraView {
    Vec3 location;
    Rot rotation;
    // Row 0 is the view's right times this: +1 or -1, as the engine built it.
    float rowZeroSign = 1.f;
    // The length of each basis row, kept so a write leaves any scale as it was.
    float rowLength[3] = {1.f, 1.f, 1.f};
};

CameraView ToNeutral(const Mat4& world);

// `clean`'s matrix with its rotation and position replaced by the posed view's.
Mat4 ToEngine(const Vec3& location, const Rot& rotation, const CameraView& clean, const Mat4& cleanWorld);

using Quat = ::cameraunlock::unreal::FQuat4d;

inline constexpr double kRadToDeg = 57.29577951308232;
inline constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

// A via.Quaternion as the engine's methods hand it out and take it.
struct alignas(16) EngineQuat {
    float x, y, z, w;
};
inline Quat FromEngine(const EngineQuat& q) { return {q.x, q.y, q.z, q.w}; }
inline EngineQuat ToEngine(const Quat& q) {
    return {static_cast<float>(q.X), static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.W)};
}

// The world matrix of a transform at `position` (metres) turned by `rotation`,
// laid out as the engine stores one: the turned X, Y and Z axes in rows 0 to 2
// and the position in row 3.
Mat4 TransformMatrix(const float position[3], const EngineQuat& rotation);

// How far a shot's start (`shot`'s row 3) is from the line through `eye` along
// the way it goes (row 2), along its rows 0 and 1, in the engine's metres.
struct Aside {
    float across = 0.f, up = 0.f;
};
Aside AsideOf(const Mat4& shot, const Mat4& eye);
// `shot` with its start moved back by `aside`: on the line through the eye it
// was measured from, as far along it as before and going the same way.
void MoveBack(Mat4& shot, const Aside& aside);

// A turn in the shared frame, as the same turn in the engine's. The frames are
// mirror images, so the axis comes across negated: (-y, -z, x).
Quat EngineTurn(const Quat& shared);

// The shared-frame yaw, in degrees, of a body whose world rotation is `body` and
// whose face is its +Z.
double FacingYaw(const Quat& body);

// A camera's world rotation as the engine keeps it (via.Transform
// get_Rotation, a controller's via.Quaternion) as the view's rotation in the
// shared frame, and back. An unturned engine camera looks down -Z with Y up,
// which is the shared frame's unturned view.
Rot CameraRotation(const Quat& engine);
Quat CameraQuat(const Rot& rotation);

// A neck joint and the head joint below it, each with its parent's world
// rotation and its own local rotation, as the engine composes them (world =
// parent * local).
struct NeckAndHead {
    Quat neckParent, neckLocal, headParent, headLocal;
};

// The local rotations that turn the neck by `neckShare` of the world turn `turn`
// and the head by the rest, each about its own joint, the head carried by the
// neck first. `turn` is in the engine's frame.
void TurnNeckAndHead(const NeckAndHead& before, const Quat& turn, double neckShare, Quat& neckLocal, Quat& headLocal);

// Turns a chain of joints, each the child of the one before (with other joints
// between allowed), so the last ends turned by the whole world turn `turn` and
// each takes its share of it on the way: `shares` add up to 1, one per joint,
// first to last. `parents` holds each joint's parent's world rotation and
// `locals` its local rotation as read before any turn; `out` gets the new local
// rotations. `turn` is in the engine's frame.
void TurnChain(const std::vector<Quat>& parents, const std::vector<Quat>& locals, const std::vector<double>& shares, const Quat& turn,
               std::vector<Quat>& out);

// The engine-frame world turn that took the camera's axes from `clean` to
// `drawn`, scaled by `multiplier` about the same axis: the turn a carried light
// takes (core effects::CarryTurn) as a rotation.
Quat ViewTurn(const Mat4& clean, const Mat4& drawn, double multiplier);

// The world matrix that takes a point to where the game's camera `clean` sees it
// as the drawn camera `drawn` sees the point: drawn^-1 * clean. A HUD that places
// a marker by projecting a world point from the game's camera puts it where the
// drawn view shows the point when handed the point times this, made from the
// same frame's cameras.
Mat4 Repin(const Mat4& clean, const Mat4& drawn);

// Repin for a HUD that projects from `camera`, which may have moved on since
// `clean` and `drawn` were taken: the turn and shift from `clean` to `drawn`
// are laid on `camera` in its own frame, camera^-1 * clean * drawn^-1 *
// camera, so the point goes where `camera` with the same head pose on it shows
// it. With `camera` `clean` it is Repin(clean, drawn).
Mat4 RepinAt(const Mat4& camera, const Mat4& clean, const Mat4& drawn);

// The view matrix `view` (world to view, the inverse of a camera's world
// matrix) with the turn and shift that took the game's camera `clean` to the
// drawn one `drawn` laid on it in the camera's own frame: view * clean *
// drawn^-1. Handed `clean`'s view it is the drawn view; handed the view of a
// camera that has moved on since `clean` and `drawn` were taken, it is that
// camera with the same head pose on it. A HUD handed it places its markers
// where the drawn view shows them.
Mat4 RepinView(const Mat4& view, const Mat4& clean, const Mat4& drawn);

// The view-projection matrix `viewProj` of the camera `camera` places, with the
// turn and shift from `clean` to `drawn` laid on that camera in its own frame:
// RepinAt(camera, clean, drawn) * viewProj. A HUD that projects by it puts each
// point where `camera` with the head pose on it shows the point.
Mat4 RepinViewProj(const Mat4& viewProj, const Mat4& camera, const Mat4& clean, const Mat4& drawn);

// Whether `view` is the view matrix of a camera near the one `world` places:
// world * view is the identity to within `turn` in each entry of its rotation
// and within `metres` in its position.
bool ViewOf(const Mat4& world, const Mat4& view, float turn, float metres);

// How far a camera can go in a frame and still be the same shot: a turn of
// about 20 degrees (0.35 in each entry of its rotation) and a 3 m move.
inline constexpr float kFrameTurn = 0.35f, kFrameMove = 3.f;

// Whether `b` places a camera within one frame's move of `a` (kFrameTurn, kFrameMove).
bool WithinAFrame(const Mat4& a, const Mat4& b);

// `point` (x, y, z) times `m`, as a position.
void MovePoint(const Mat4& m, const float point[3], float out[3]);

// Whether `a` and `b` place a camera within 0.1 mm and turn it alike to 1e-5.
bool SameCamera(const Mat4& a, const Mat4& b);

}  // namespace uht::re

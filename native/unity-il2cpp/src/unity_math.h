// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "unity_frame.h"
#include "view_types.h"

// Unity's value types as the engine lays them out (Vector3, Quaternion and the
// shared frame's conversions are in native/common's unity_frame.h, which the
// Mono backend uses too).
namespace uht::unity {

// Column-major, as UnityEngine.Matrix4x4 stores it: m[column * 4 + row].
struct Matrix4x4 {
    float m[16];
    float& At(int row, int column) { return m[column * 4 + row]; }
    float At(int row, int column) const { return m[column * 4 + row]; }
};

Vector3 Rotate(const Quaternion& q, const Vector3& v);
Quaternion Mul(const Quaternion& a, const Quaternion& b);
Quaternion Inverse(const Quaternion& q);
// The turn about +Y (Unity's up) by `degrees`, positive to the right.
Quaternion Yaw(float degrees);
// The yaw, in degrees, of the way `q` faces laid on the horizon. Facing straight
// up or down (a body lying on its back or front), the way its top points.
float FacingYaw(const Quaternion& q);
// `q`'s turn scaled by `multiplier` about the same axis, the shorter way round
// (HeadFollowLightSettings.ScaleRotation in cameraunlock-core).
Quaternion ScaleTurn(const Quaternion& q, float multiplier);

// A head pose in the camera's own frame: the eye's offset and the turn from the
// camera as the game left it. Put on a camera the game has moved since, it turns
// and moves the view the same way relative to where the camera is now; a pose
// held as a move in the world would swing the camera's own travel through the
// head's turn.
struct LocalPose {
    Vector3 offset{0, 0, 0};
    Quaternion turn{0, 0, 0, 1};
};
LocalPose ToLocal(const Vector3& cameraPosition, const Quaternion& cameraRotation, const Vector3& eye, const Quaternion& tracked);
void FromLocal(const LocalPose& pose, const Vector3& position, const Quaternion& rotation, Vector3& eye, Quaternion& tracked);
// The pose of an eye that is `right` to the right of this one and looks the same way.
LocalPose ToTheRight(const LocalPose& pose, float right);
// The camera FromLocal was given, from the eye and turn it gave.
void BackFromLocal(const LocalPose& pose, const Vector3& eye, const Quaternion& tracked, Vector3& position, Quaternion& rotation);

Matrix4x4 Trs(const Vector3& position, const Quaternion& rotation);
Matrix4x4 Mul(const Matrix4x4& a, const Matrix4x4& b);
// The inverse of a rotation and translation, without scale.
Matrix4x4 RigidInverse(const Matrix4x4& m);
Vector3 MultiplyPoint(const Matrix4x4& m, const Vector3& p);
// What Camera.worldToCameraMatrix is for a camera at this pose: the inverse of
// its world matrix with the third row negated (OpenGL's camera looks down -Z).
Matrix4x4 WorldToCamera(const Vector3& position, const Quaternion& rotation);

// `view`, a worldToCameraMatrix, from `by` further along in the world.
Matrix4x4 ViewFrom(const Matrix4x4& view, const Vector3& by);
// Whether a camera's view is a matrix of its own, set by the game or by us: it stands still while the camera's
// transform goes `by`, from `was` to `now`.
bool ViewStands(const Matrix4x4& was, const Matrix4x4& now, const Vector3& by);

// The view for a camera that draws the held weapon at a projection of its own, so the
// clean aim lands on the weapon where the world's projection puts it on the drawn view.
// Drawn through the world's view, a narrower weapon projection swings the weapon further
// than the world by the ratio of the two half-angle tangents. `drawnView` (a
// worldToCameraMatrix, looking down -Z) is turned by the shortest arc that takes `aim` (a
// world direction) as it sees it to the same direction with its right and up parts scaled
// by `scaleX` and `scaleY`: the world projection's m00 and m11 over the weapon's. The eye
// stays where it is. `drawnView` comes back as it is when the aim is not ahead of the eye.
Matrix4x4 WeaponView(const Matrix4x4& drawnView, const Vector3& aim, float scaleX, float scaleY);

// The projection for a pass that draws what the player holds from a fixed view, where a point's
// place is its place from the camera as the game left it, through a projection of its own (`own`).
// With it a held thing slides as a thing of the world would that looks the same with the head
// straight: it is widened across the view until `world` (the projection the world is drawn
// through) shows it where `own` did, then seen from the head's pose `head`.
Matrix4x4 HeldProjection(const Matrix4x4& own, const Matrix4x4& world, const LocalPose& head);

// That projection for one of the player's eyes in a VR headset: `lens` is what the eye sees the world through and `eye`
// is where it is from the camera as the game left it. The held thing is as large as it is, and where it is, in the world.
Matrix4x4 HeldFromEye(const Matrix4x4& own, const Matrix4x4& lens, const LocalPose& eye);

// An offset in a canvas's units, `x` and `y`, into the units of an element's parent
// (anchoredPosition's), from the two transforms' lossy scales. False when the parent is
// scaled to nothing across or up.
bool CanvasOffsetInParent(const Vector3& canvasScale, const Vector3& parentScale, float& x, float& y);

// The point on a plane that a camera draws at an NDC point (+-1 at the view's edges): the line
// through that point from the near plane (clip z -1) to the far one (z 1), met with the plane
// through `planePoint` facing `planeNormal`. `viewProjection` is projection * worldToCamera.
// False when the line runs (nearly) along the plane, meets it nearer than the near plane, or the
// matrix has no inverse. A crosshair on a world-space canvas moves between two such points
// (WorldCanvasTests in the Mono host's tests hold the same arithmetic).
bool PointOnPlane(const Matrix4x4& viewProjection, float ndcX, float ndcY, const Vector3& planePoint, const Vector3& planeNormal,
                  Vector3& hit);

// A crosshair on a world-space canvas: the point on its plane that the view the game lays it out
// for (`laidOut`, projection * worldToCamera) shows at the centre, `from`, and the point the drawn
// view shows at the aim's NDC point, `to`. Moved by `to` - `from`, a crosshair the game put at the
// centre is drawn on the aim. False where either point cannot be had (PointOnPlane).
bool CanvasMove(const Matrix4x4& laidOut, const Matrix4x4& drawn, float ndcX, float ndcY, const Vector3& planePoint,
                const Vector3& planeNormal, Vector3& from, Vector3& to);

// Whether a camera draws the whole screen: into the window, not a texture, at the screen's own
// size. Only then is the picture under bars the game draws itself the camera's, so that turning
// them off shows more of it; over a camera held to a part of the screen they hide what it leaves.
bool DrawsWholeScreen(int screenW, int screenH, int cameraW, int cameraH, bool texture);

// Where a pointer goes in screen pixels from the bottom left, for a camera that draws the
// width x height part of the screen whose bottom left corner is at left, bottom (its
// pixelRect: a game that holds its picture to one aspect may draw a part of a wider screen):
// on the projected point (NDC, y up) when it is in front of the eye, else at the edge on
// the side `inView` (its direction in the view, Z forward) points; kept `margin` inside
// that part. False for a part no bigger than twice the margin.
bool PointerPixels(bool inFront, float ndcX, float ndcY, const Vector3& inView, float left, float bottom, float width, float height,
                   float margin, float& x, float& y);

}  // namespace uht::unity

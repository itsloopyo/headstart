// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include <cameraunlock/camera/head_bones.h>

// The arithmetic of a character holding its gun the way a first-person shooter
// does: where the gun goes ahead of the eye, and an arm bent so its hand
// reaches a grip. UE's frame (X forward, Y right, Z up).
namespace uht::gun {

namespace cu = ::cameraunlock::unreal;
namespace head_bones = ::cameraunlock::camera::head_bones;
using head_bones::Xf;

// Where the gun is held at the hip, from the eye along the view, in cm: ahead,
// to the right and down. The gun points from there at what the shot is aimed at.
constexpr double kHipAheadCm = 36.0;
constexpr double kHipRightCm = 15.0;
constexpr double kHipDownCm = 19.0;
// With the sights up: the grip a forearm ahead of the eye, and the bore below
// the line out of the eye by the height of the sights over the barrel.
constexpr double kGripAheadOfEyeCm = 32.0;
constexpr double kSightsAboveBoreCm = 6.0;

inline cu::FVector Add(const cu::FVector& a, const cu::FVector& b) { return {a.X + b.X, a.Y + b.Y, a.Z + b.Z}; }
inline cu::FVector Sub(const cu::FVector& a, const cu::FVector& b) { return {a.X - b.X, a.Y - b.Y, a.Z - b.Z}; }
inline cu::FVector Mul(const cu::FVector& a, double s) { return {a.X * s, a.Y * s, a.Z * s}; }
inline double Dot(const cu::FVector& a, const cu::FVector& b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }
inline double Length(const cu::FVector& a) { return std::sqrt(Dot(a, a)); }

inline bool Unit(const cu::FVector& v, cu::FVector& out) {
    const double length = Length(v);
    if (!(length > 1e-9)) return false;
    out = Mul(v, 1.0 / length);
    return true;
}

inline Xf Blend(const Xf& a, const Xf& b, double t) {
    return {cu::QuatSlerp(a.q, b.q, t), Add(a.t, Mul(Sub(b.t, a.t), t))};
}

// Where the gun's root goes in the world: at the hip ahead of the eye and down
// to the right, its fire point's X axis on the aim point; with the sights up
// (`sightsUp` 1) on the line out of the eye, upright along the view.
// `fireInRoot` is the fire point's pose in the gun root's frame.
inline Xf HeldGun(const cu::FVector& eye, const cu::FRotator& aim, const cu::FVector& aimPoint, const Xf& fireInRoot,
                  double sightsUp) {
    const cu::FQuat4d aimQ = cu::QuatFromEulerDeg(aim.Pitch, aim.Yaw, 0.0);
    const cu::FVector along = cu::QuatRotateVec(aimQ, {1.0, 0.0, 0.0});
    const cu::FVector right = cu::QuatRotateVec(aimQ, {0.0, 1.0, 0.0});
    const cu::FVector up = cu::QuatRotateVec(aimQ, {0.0, 0.0, 1.0});
    const cu::FQuat4d fireToRoot = cu::QuatInv(fireInRoot.q);

    // At the hip the barrel turns towards the aim point from where it is held,
    // looked at again from where the muzzle lands.
    Xf hip;
    hip.t = Add(eye, Add(Mul(along, kHipAheadCm), Sub(Mul(right, kHipRightCm), Mul(up, kHipDownCm))));
    cu::FVector barrel = Sub(aimPoint, hip.t);
    for (int pass = 0; pass < 2; ++pass) {
        hip.q = cu::QuatMul(cu::QuatFromForwardUp(barrel, up), fireToRoot);
        barrel = Sub(aimPoint, Add(hip.t, cu::QuatRotateVec(hip.q, fireInRoot.t)));
    }

    Xf sights;
    sights.q = cu::QuatMul(aimQ, fireToRoot);
    const cu::FVector muzzleFromRoot = cu::QuatRotateVec(sights.q, fireInRoot.t);
    const double ahead = kGripAheadOfEyeCm + Dot(along, muzzleFromRoot);
    const cu::FVector muzzle = Add(eye, Sub(Mul(along, ahead), Mul(up, kSightsAboveBoreCm)));
    sights.t = Sub(muzzle, muzzleFromRoot);
    return Blend(hip, sights, std::clamp(sightsUp, 0.0, 1.0));
}

struct Arm {
    int upper = -1, lower = -1, hand = -1;
};

// Bends `arm` so its hand reaches `hand` (component space): the shoulder stays
// where it is, the elbow stays in the plane it bent in, and the hand takes
// `hand`'s rotation. A target out of reach is met as near as the arm goes.
// Writes the three bones into `pose` and carries every bone below them along;
// marks them in `moved`. False, with nothing moved, when the arm has no length
// or the target or the elbow's bend has no direction.
inline bool Reach(std::vector<Xf>& pose, const std::vector<int>& parent, const Arm& arm, const Xf& hand,
                  std::vector<bool>& moved) {
    const cu::FVector shoulder = pose[static_cast<std::size_t>(arm.upper)].t;
    const cu::FVector elbow = pose[static_cast<std::size_t>(arm.lower)].t;
    const cu::FVector wrist = pose[static_cast<std::size_t>(arm.hand)].t;
    const double upper = Length(Sub(elbow, shoulder));
    const double lower = Length(Sub(wrist, elbow));
    if (upper < 0.02 || lower < 0.02) return false;
    cu::FVector toward{};
    if (!Unit(Sub(hand.t, shoulder), toward)) return false;
    const double reach = std::clamp(Length(Sub(hand.t, shoulder)), std::fabs(upper - lower) + 0.01, upper + lower - 0.01);
    cu::FVector bend{};
    const cu::FVector out = Sub(elbow, shoulder);
    if (!Unit(Sub(out, Mul(toward, Dot(out, toward))), bend)) return false;
    const double cosA = std::clamp((upper * upper + reach * reach - lower * lower) / (2.0 * upper * reach), -1.0, 1.0);
    const double sinA = std::sqrt(1.0 - cosA * cosA);
    const cu::FVector newElbow = Add(shoulder, Add(Mul(toward, upper * cosA), Mul(bend, upper * sinA)));
    const cu::FVector newWrist = Add(shoulder, Mul(toward, reach));

    cu::FVector from{}, to{};
    if (!Unit(out, from) || !Unit(Sub(newElbow, shoulder), to)) return false;
    const cu::FQuat4d upperTurn = cu::QuatShortestArc(from, to);
    if (!Unit(cu::QuatRotateVec(upperTurn, Sub(wrist, elbow)), from) || !Unit(Sub(newWrist, newElbow), to)) return false;
    const cu::FQuat4d lowerTurn = cu::QuatShortestArc(from, to);

    const Xf& up = pose[static_cast<std::size_t>(arm.upper)];
    const Xf upperTarget{cu::QuatNormalized(cu::QuatMul(upperTurn, up.q)), up.t};
    const Xf lowerTarget{
        cu::QuatNormalized(cu::QuatMul(lowerTurn, cu::QuatMul(upperTurn, pose[static_cast<std::size_t>(arm.lower)].q))), newElbow};
    const Xf handTarget{hand.q, newWrist};
    // Carried down the skeleton: a bone set here moves its children with it.
    // Kept between calls so a frame does not allocate; move[i] is read only where carried[i] is set.
    static thread_local std::vector<Xf> move;
    static thread_local std::vector<char> carried;
    move.resize(pose.size());
    carried.assign(pose.size(), 0);
    for (std::size_t i = 0; i < pose.size(); ++i) {
        const int p = parent[i];
        const Xf* target = i == static_cast<std::size_t>(arm.hand)    ? &handTarget
                           : i == static_cast<std::size_t>(arm.lower) ? &lowerTarget
                           : i == static_cast<std::size_t>(arm.upper) ? &upperTarget
                                                                      : nullptr;
        if (target) {
            move[i] = head_bones::Compose(*target, head_bones::Inverse(pose[i]));
        } else if (p >= 0 && carried[static_cast<std::size_t>(p)]) {
            move[i] = move[static_cast<std::size_t>(p)];
        } else {
            continue;
        }
        carried[i] = true;
        pose[i] = head_bones::Compose(move[i], pose[i]);
        moved[i] = true;
    }
    return true;
}

}  // namespace uht::gun

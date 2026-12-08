// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include <cameraunlock/unreal/ue_math.h>
#include "zoe.h"

// The camera's way between the game's own camera and a player's eyes, after
// project-zomboid-headtracking's Flight: the toggle sets off a move that takes
// kSeconds, slow at both ends, and toggling again part way turns it round from
// where it is. Along the way the eye, the facing and the part of the window the
// view takes in each go evenly from the one camera to the other.
namespace uht::obscure::flight {

constexpr double kSeconds = 0.6;
// The frame a mode is first drawn in can be many times as long as the rest;
// taken whole it would be half the way gone.
constexpr double kLongestStep = 0.05;

class Flight {
public:
    // Towards the eyes when `in`, else back to the game's camera, by a frame `seconds` long.
    void Advance(bool in, double seconds) {
        const double step = (std::min)(seconds, kLongestStep) / kSeconds;
        at_ = in ? (std::min)(at_ + step, 1.0) : (std::max)(at_ - step, 0.0);
    }
    // 0 at the game's camera, 1 at the eyes, eased.
    double Share() const { return at_ * at_ * (3.0 - 2.0 * at_); }
    bool Home() const { return at_ == 0.0; }

private:
    double at_ = 0;
};

// The part of the window's width a view takes in, as tangents of the angle
// from the camera's forward axis: -left is how far it reaches to the left.
struct Window {
    double left = 0, right = 0;
};

inline Window Between(const Window& a, const Window& b, double s) {
    return {a.left + (b.left - a.left) * s, a.right + (b.right - a.right) * s};
}

namespace detail {
namespace cu = ::cameraunlock::unreal;

inline cu::FQuat4d Facing(const CameraAxes& c) {
    return cu::QuatFromAxes(ToSharedDir(c.forward), ToSharedDir(c.right), ToSharedDir(c.up));
}

inline V3 Axis(const cu::FQuat4d& q, double x, double y, double z) { return FromSharedDir(cu::QuatRotateVec(q, {x, y, z})); }
}  // namespace detail

// `s` of the way from camera `a` to camera `b`: the eye along the straight
// line, the facing turned the shorter way round.
inline CameraAxes Between(const CameraAxes& a, const CameraAxes& b, double s) {
    namespace cu = ::cameraunlock::unreal;
    const cu::FQuat4d qa = detail::Facing(a);
    const cu::FQuat4d q = cu::QuatNormalized(cu::QuatMul(qa, cu::QuatScaleTurn(cu::QuatMul(cu::QuatInv(qa), detail::Facing(b)), s)));
    CameraAxes c;
    c.eye = {a.eye.x + (b.eye.x - a.eye.x) * s, a.eye.y + (b.eye.y - a.eye.y) * s, a.eye.z + (b.eye.z - a.eye.z) * s};
    c.forward = detail::Axis(q, 1, 0, 0);
    c.right = detail::Axis(q, 0, 1, 0);
    c.up = detail::Axis(q, 0, 0, 1);
    return c;
}

}  // namespace uht::obscure::flight

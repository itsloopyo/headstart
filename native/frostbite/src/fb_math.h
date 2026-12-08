// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include "nd_math.h"

// The arithmetic of a Frostbite camera block, with no game in it.
//
// A block holds camera-to-world transforms, 16 floats each, row-major for row
// vectors: rows right, up, back and eye, each row's fourth float not part of
// the transform. The world is in metres, Y up and right-handed, the camera
// looking down -Z (dead-space-headtracking src/view_pose.h:29-45, measured in
// game). That is the Naughty Dog engine's world exactly: left x up = the
// direction looked, so the conversion to the shared frame is its (nd_math.h).
namespace uht::frostbite {

using nd::Camera;
using nd::V3;

inline Camera ReadTransform(const float* m) {
    return {{-m[0], -m[1], -m[2]}, {m[4], m[5], m[6]}, {-m[8], -m[9], -m[10]}, {m[12], m[13], m[14]}};
}

inline void WriteTransform(const Camera& c, float* m) {
    const auto put = [&](int at, const V3& v) {
        m[at] = static_cast<float>(v.x);
        m[at + 1] = static_cast<float>(v.y);
        m[at + 2] = static_cast<float>(v.z);
    };
    put(0, -c.left);
    put(4, c.up);
    put(8, -c.dir);
    put(12, c.pos);
}

// `c` carried along with the move from `clean` to `drawn`: held where it sits
// relative to `clean`, now relative to `drawn`.
inline Camera Carry(const Camera& c, const Camera& clean, const Camera& drawn) {
    const auto local = [&](const V3& v) { return V3{nd::Dot(v, clean.left), nd::Dot(v, clean.up), nd::Dot(v, clean.dir)}; };
    const auto world = [&](const V3& l) { return drawn.left * l.x + drawn.up * l.y + drawn.dir * l.z; };
    return {world(local(c.left)), world(local(c.up)), world(local(c.dir)), drawn.pos + world(local(c.pos - clean.pos))};
}

// A point followed through readings that are each of one frame or of the frame after it, as a place and a velocity
// (an alpha-beta tracker, beta from alpha after Benedict and Bordner): a reading one frame ahead every other frame
// is smoothed to an even walk, and a steady walk is followed with no lag.
struct Followed {
    V3 at{}, velocity{};  // metres, metres a millisecond
};

// `f` carried on `dtMs` and moved toward `reading`, with `tauMs` the time constant of the place's pull toward the
// readings. A step of no time leaves it as it was.
inline Followed Follow(const Followed& f, const V3& reading, double dtMs, double tauMs) {
    if (dtMs <= 0) return f;
    const double alpha = 1.0 - std::exp(-dtMs / tauMs);
    const double beta = alpha * alpha / (2.0 - alpha);
    const V3 predicted = f.at + f.velocity * dtMs;
    const V3 miss = reading - predicted;
    return {predicted + miss * alpha, f.velocity + miss * (beta / dtMs)};
}

// The time from one head reading to the next, smoothed. The readings come one a frame from whichever of the game's
// job threads runs the view setup, so the clock between two of them jitters by the scheduler's milliseconds while the
// head has moved by one of the game's frames; a reading followed over its own gap would step the eye on by that
// jitter's share of the walk, against the body and gun drawn. A gap is kept within half and twice the smoothed time
// before it is averaged in, so a hitch moves it little. With nothing smoothed yet, the gap is taken as it is, kept
// between kFirstFrameMs (250 frames a second) and kLastFrameMs (20).
inline constexpr double kFrameSmoothing = 0.1;
inline constexpr double kFirstFrameMs = 4, kLastFrameMs = 50;
inline double NextFrameMs(double smoothedMs, double gapMs) {
    if (smoothedMs <= 0) return std::clamp(gapMs, kFirstFrameMs, kLastFrameMs);
    return smoothedMs + (std::clamp(gapMs, smoothedMs * 0.5, smoothedMs * 2.0) - smoothedMs) * kFrameSmoothing;
}

// How long the eye steps for a reading `gapMs` after the last: the whole number of smoothed frames nearest the gap. A
// gap within a scheduler's jitter of one frame steps one frame; a hitch steps the frames the game took, so the walk
// over them is followed in full; a second reading in the same frame steps none.
inline double StepMs(double smoothedMs, double gapMs) { return std::floor(gapMs / smoothedMs + 0.5) * smoothedMs; }

// The `lean` with `share` (0 to 1) of its part back along the unit `ahead` taken off; a lean ahead or across is left
// as it is.
inline V3 NoLeanBack(const V3& lean, const V3& ahead, double share) {
    const double back = nd::Dot(lean, ahead);
    return back < 0 ? lean - ahead * (back * share) : lean;
}

}  // namespace uht::frostbite

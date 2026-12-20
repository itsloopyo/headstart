// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

#include "anvil_math.h"

// The arithmetic that moves one of the game's culling frustums from the view
// the game plays by to the view that is drawn, with no game in it.
//
// The game gives the posed camera to its render views only (view.h). With
// the head turned, assassins-creed-unity-headtracking saw characters missing
// from the edge of the picture the turn brought into view, and found the
// game's frustum builder reached with frustums at the eye (its
// .lab/NOTES.md, "NPC culling at off-center head angles"; the planes' layout:
// src/hooks/camera_hook.cpp:655-760). The builder's six planes are four floats
// each (a normal and a distance, the plane being normal . x + distance = 0),
// 16 bytes apart. A frustum whose apex is the eye has a near and a far plane
// facing opposite ways and four side planes through the eye. Such a frustum
// built from the clean view is moved, whole, by the turn and the shift that
// take the clean view to the drawn one: nothing is widened and no culling is
// turned off. A frustum that is already the drawn view's, a shadow's or a
// reflection's is left as it is.
//
// Not seen in the game: which of the builder's frustums are the clean view's,
// what each is used for, and whether moving them brings the missing characters
// back. The views the builder is judged against are the last publish's, so
// while the game's camera turns faster per frame than the head is turned, a
// clean frustum can be taken for the drawn view's and left; and a lean with no
// turn shifts nothing, since the two views then differ in place only.
namespace uht::anvil::cull {

constexpr int kPlanes = 6;
// Two planes whose unit normals have a dot below this face opposite ways.
constexpr double kOpposed = -0.95;
// A side plane passes through the eye when the eye is this near it, in metres.
// A lean moves the drawn eye up to 0.4 m from the clean one.
constexpr double kThroughEye = 2.0;
constexpr int kSidesThroughEye = 3;

struct Frustum {
    int nearPlane = 0, farPlane = 0;
    // How far the eye is from the near plane, in metres.
    double nearClip = 0;
    // The tangents of the largest and the smallest half-angle the side planes
    // bound: across and up the picture, whichever of the two is wider.
    double tanWide = 0, tanNarrow = 0;
};

inline V3 Normal(const float* planes, int i) { return {planes[i * 4], planes[i * 4 + 1], planes[i * 4 + 2]}; }

// What the six planes are when their apex is `eye`, or nothing for any other
// frustum and for planes that are not finite or have no length.
inline std::optional<Frustum> AtEye(const float* planes, const V3& eye) {
    V3 unit[kPlanes];
    double fromEye[kPlanes];
    for (int i = 0; i < kPlanes; ++i) {
        const V3 n = Normal(planes, i);
        const double length = Length(n), d = planes[i * 4 + 3];
        if (!(length > 1e-3) || !std::isfinite(length) || !std::isfinite(d)) return std::nullopt;
        unit[i] = Scale(n, 1.0 / length);
        fromEye[i] = (Dot(n, eye) + d) / length;
    }
    Frustum f;
    f.nearPlane = -1;
    // Two side planes of a narrow view face opposite ways too, both through the eye; the near and far pair is the
    // one with a plane furthest from it.
    double furthest = 0;
    for (int i = 0; i < kPlanes; ++i) {
        for (int j = i + 1; j < kPlanes; ++j) {
            if (Dot(unit[i], unit[j]) >= kOpposed) continue;
            const double reach = std::fmax(std::fabs(fromEye[i]), std::fabs(fromEye[j]));
            if (f.nearPlane >= 0 && reach <= furthest) continue;
            furthest = reach;
            const bool iNearer = std::fabs(fromEye[i]) < std::fabs(fromEye[j]);
            f.nearPlane = iNearer ? i : j;
            f.farPlane = iNearer ? j : i;
        }
    }
    if (f.nearPlane < 0) return std::nullopt;
    int through = 0;
    for (int i = 0; i < kPlanes; ++i)
        if (i != f.nearPlane && i != f.farPlane && std::fabs(fromEye[i]) < kThroughEye) ++through;
    if (through < kSidesThroughEye) return std::nullopt;
    f.nearClip = std::fabs(fromEye[f.nearPlane]);
    // A side plane that bounds a half-angle from the view's axis (the near
    // plane's normal) has a normal whose dot with that axis is the half-angle's
    // sine.
    for (int i = 0; i < kPlanes; ++i) {
        if (i == f.nearPlane || i == f.farPlane) continue;
        const double sine = std::fabs(Dot(unit[i], unit[f.nearPlane]));
        if (!(sine < 0.9999)) return std::nullopt;
        const double tangent = sine / std::sqrt(1.0 - sine * sine);
        if (tangent > f.tanWide) f.tanWide = tangent;
        if (f.tanNarrow == 0 || tangent < f.tanNarrow) f.tanNarrow = tangent;
    }
    return f;
}

// How far the frustum is from being `view`'s: 0 when its near plane faces along
// the view and each side plane's normal lies across or up the view with no part
// along the other, as a frustum built from that view has them.
inline double Misfit(const float* planes, const Frustum& f, const View& view) {
    double misfit = 0;
    for (int i = 0; i < kPlanes; ++i) {
        const V3 n = Normal(planes, i);
        const V3 unit = Scale(n, 1.0 / Length(n));
        if (i == f.nearPlane || i == f.farPlane) misfit += 1.0 - std::fabs(Dot(unit, view.forward));
        else misfit += std::fmin(std::fabs(Dot(unit, view.right)), std::fabs(Dot(unit, view.up)));
    }
    return misfit;
}

// Whether the frustum was built from `clean` and not from `drawn`.
inline bool BuiltFromClean(const float* planes, const Frustum& f, const View& clean, const View& drawn) {
    // Below this the two views are one, and there is nothing to move.
    constexpr double kTold = 1e-4;
    return Misfit(planes, f, clean) + kTold < Misfit(planes, f, drawn);
}

// Moves every plane by the turn and the shift that take `clean` to `drawn`: a
// point x on a plane goes to R (x - clean.eye) + drawn.eye, R turning clean's
// axes onto drawn's.
inline void Move(float* planes, const View& clean, const View& drawn) {
    for (int i = 0; i < kPlanes; ++i) {
        const V3 n = Normal(planes, i);
        const V3 turned = Scale(drawn.right, Dot(n, clean.right)) + Scale(drawn.forward, Dot(n, clean.forward)) + Scale(drawn.up, Dot(n, clean.up));
        const double d = planes[i * 4 + 3] + Dot(n, clean.eye) - Dot(turned, drawn.eye);
        planes[i * 4] = static_cast<float>(turned.x);
        planes[i * 4 + 1] = static_cast<float>(turned.y);
        planes[i * 4 + 2] = static_cast<float>(turned.z);
        planes[i * 4 + 3] = static_cast<float>(d);
    }
}

}  // namespace uht::anvil::cull

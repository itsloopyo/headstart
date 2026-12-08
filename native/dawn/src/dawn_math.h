// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include <cameraunlock/rendering/aim_ndc_projection.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_math.h"
#include "vec3.h"
#include "view_types.h"

// The arithmetic of the Dawn Engine's camera, with no game in it.
//
// The render graph's camera node keeps the camera's world transform as twelve
// floats: its X, Y and Z axes, then its position, in metres (discover.h
// CameraNode). The camera looks down its -Z axis with +Y up and +X right, in a
// right-handed world with +Z up. The shared frame (view_types.h: X forward, Y
// right, Z up) is left-handed, so it is the world with Y mirrored.
namespace uht::dawn {

constexpr double kDeg = kPi / 180.0;

using namespace ::uht::vec;

inline V3 Mirror(const V3& v) { return {v.x, -v.y, v.z}; }

// A camera's world transform: unit axes (right, up, and back, the camera
// looking down -back), the length each row had, and the position in metres.
struct Transform {
    V3 right, up, back, position;
    double scale[3] = {1, 1, 1};

    V3 Forward() const { return Scale(back, -1); }
};

inline V3 Row(const float* m, int r) { return {m[r * 3], m[r * 3 + 1], m[r * 3 + 2]}; }

// The transform in the twelve floats at `m`, or nothing when they are not
// three near-unit, near-orthogonal axes and a finite position.
inline std::optional<Transform> ReadTransform(const float* m) {
    Transform t;
    V3* axes[3] = {&t.right, &t.up, &t.back};
    for (int r = 0; r < 3; ++r) {
        const V3 v = Row(m, r);
        const double n = Length(v);
        if (!std::isfinite(n) || n < 0.5 || n > 2.0) return std::nullopt;
        *axes[r] = Scale(v, 1.0 / n);
        t.scale[r] = n;
    }
    t.position = Row(m, 3);
    if (!std::isfinite(t.position.x) || !std::isfinite(t.position.y) || !std::isfinite(t.position.z)) return std::nullopt;
    constexpr double kMaxDot = 0.05;
    if (std::fabs(Dot(t.right, t.up)) > kMaxDot || std::fabs(Dot(t.right, t.back)) > kMaxDot || std::fabs(Dot(t.up, t.back)) > kMaxDot)
        return std::nullopt;
    return t;
}

inline void WriteTransform(const Transform& t, float* m) {
    const V3* axes[4] = {&t.right, &t.up, &t.back, &t.position};
    for (int r = 0; r < 4; ++r) {
        const double s = r < 3 ? t.scale[r] : 1.0;
        m[r * 3] = static_cast<float>(axes[r]->x * s);
        m[r * 3 + 1] = static_cast<float>(axes[r]->y * s);
        m[r * 3 + 2] = static_cast<float>(axes[r]->z * s);
    }
}

inline void ToShared(const Transform& t, Vec3& eye, Rot& view) {
    const V3 f = Mirror(t.Forward()), r = Mirror(t.right), u = Mirror(t.up);
    const ::cameraunlock::unreal::FRotator turned =
        ::cameraunlock::unreal::RotatorFromAxes({f.x, f.y, f.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z});
    view = {turned.Pitch, turned.Yaw, turned.Roll};
    const V3 p = Scale(Mirror(t.position), kCmPerMetre);
    eye = {p.x, p.y, p.z};
}

// `t` turned and moved to the shared frame's eye and view; its row lengths kept.
inline Transform FromShared(const Transform& t, const Vec3& eye, const Rot& view) {
    ::cameraunlock::unreal::FVector forward, right, up;
    ::cameraunlock::unreal::AxesFromRotator({view.pitch, view.yaw, view.roll}, forward, right, up);
    const V3 f{forward.X, forward.Y, forward.Z}, r{right.X, right.Y, right.Z}, u{up.X, up.Y, up.Z};
    Transform out = t;
    out.back = Scale(Mirror(f), -1);
    out.right = Mirror(r);
    out.up = Mirror(u);
    out.position = Scale(Mirror({eye.x, eye.y, eye.z}), 1.0 / kCmPerMetre);
    return out;
}

// A point on the screen: right and up of its centre, in halves of its height.
struct ScreenPoint {
    double right = 0, up = 0;
};

// Where the clean aim shows in the view drawn from `drawn` through a
// projection whose [1][1] is `m11`: the point `distance` metres along
// `clean`'s line of sight from its eye, or with no distance (nothing met) the
// line taken as far away. A point behind the drawn view, or too near its side
// to project, is put on the edge of the picture's middle square (one half
// height from the centre) on its side; one at the drawn eye itself, at the
// centre.
// The least depth, as a share of its distance, at which the aim projects.
constexpr double kMinAimDepth = 0.01;

inline V3 AimFromDrawnEye(const Transform& clean, const Transform& drawn, std::optional<double> distance) {
    return distance ? Sub(Add(clean.position, Scale(clean.Forward(), *distance)), drawn.position) : clean.Forward();
}

// Whether AimOnScreen projects the aim rather than putting it on an edge.
inline bool AimProjects(const Transform& clean, const Transform& drawn, std::optional<double> distance) {
    const V3 v = AimFromDrawnEye(clean, drawn, distance);
    const double length = Length(v);
    return length > 0 && Dot(v, drawn.Forward()) >= kMinAimDepth * length;
}

inline ScreenPoint AimOnScreen(const Transform& clean, const Transform& drawn, double m11, std::optional<double> distance) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](V3 v) { return ::cameraunlock::unreal::FVector{v.x, v.y, v.z}; };
    const std::optional<rendering::NdcPoint> p = rendering::ProjectOffsetToNdcEdgePinned(
        vec(AimFromDrawnEye(clean, drawn, distance)), {vec(drawn.Forward()), vec(drawn.right), vec(drawn.up)}, 1 / m11, 1 / m11,
        {{0, kMinAimDepth}, rendering::EdgeDirection::ViewUnits, false, 0});
    if (!p) return {};
    return {p->x, p->y};
}

// The terms of the first-person pass's projection (a row-vector 4x4, x in
// NDC = view right / depth * [0] - [8]) that keep the player's own weapon on
// the crosshair while the head turns and leans. That pass draws through a
// narrower projection than the world, so turned with the head the weapon
// sweeps across the picture further than the world under it (1.48x in a rig
// run, dxmd-r6). [8] and [9] put the clean camera's forward, the weapon's
// axis, at `aim` (the crosshair, in NDC); [12], [13] and [15] pre-multiply
// the translation that draws the pass from the clean eye, so the weapon a few
// centimetres in front of it is not swung by the lean (its depth term, [14],
// left as the game set it, which is right while [10] is near 0, as the game
// builds it).
// `m00` and `m11` are that projection's own; `aim` is in NDC, not
// AimOnScreen's half heights. None when the clean
// forward is level with the drawn view or behind it, where there is no place
// on the picture to hold it.
struct FirstPersonTerms {
    double m8 = 0, m9 = 0, m12 = 0, m13 = 0, m15 = 0;
};
inline std::optional<FirstPersonTerms> FitFirstPerson(const Transform& clean, const Transform& drawn, double m00, double m11, ScreenPoint aim) {
    const V3 forward = clean.Forward();
    const double depth = Dot(forward, drawn.Forward());
    if (!(depth >= kMinAimDepth)) return std::nullopt;
    FirstPersonTerms t;
    t.m8 = Dot(forward, drawn.right) / depth * m00 - aim.right;
    t.m9 = Dot(forward, drawn.up) / depth * m11 - aim.up;
    const V3 lean = Sub(drawn.position, clean.position);
    const double back = Dot(lean, drawn.back);
    t.m12 = Dot(lean, drawn.right) * m00 + back * t.m8;
    t.m13 = Dot(lean, drawn.up) * m11 + back * t.m9;
    t.m15 = -back;
    return t;
}

// A point or a step on the HUD's stage (Flash's pixels, +y down), or in the
// space of the clip that holds the crosshair's clip.
struct StagePoint {
    double x = 0, y = 0;
};

// How the HUD movie lies on the picture, as the game set it up: Scaleform
// draws the movie into a target `bufferWidth` pixels wide, which the game
// lays over the rectangle it draws the world into, through a viewport
// `viewportWidth` pixels wide inside it that shows `visibleWidth` of the
// stage across. One unit of the crosshair clip's parent, along its x and its
// y, is `parentX` and `parentY` on the stage.
struct HudView {
    double bufferWidth = 0;
    double viewportWidth = 0;
    double visibleWidth = 0;
    StagePoint parentX, parentY;
};

inline bool Sized(double v) { return std::isfinite(v) && v > 0; }

// How far to move the crosshair's clip, in its parent's units, from where the
// game puts it (where the clean aim shows with no head pose) to `at`, drawn
// through a projection `projectionAspect` ([1][1] over [0][0]) times as wide
// as high, taking the HUD's stage as square to the projection across the
// target's width. Where the picture fills the target that is the same as
// using its height. Where the game letterboxes, it is inferred, not seen: rig
// runs g3 to g5 (2026-11-12, a 1280x516 strip
// for a 1.25 projection): a clip moved 150 units across its parent showed 132
// pixels across, as localToGlobal says, but one moved 60 units down showed 27
// pixels, not 52, about the 1.25 x 516 / 1280 the strip squeezes the
// projection by; the crosshair under this rule was not found on screen in a
// letterbox (g11, hidden by the squeezed HUD). Rig run g7 (a 1280x720 target the projection fills): a 10
// degree turn and an 8 degree pitch moved the crosshair as far as the world
// behind it, 92 and 75 pixels. Nothing when the HUD's target, viewport or
// stage or the clip's parent has no size.
inline std::optional<StagePoint> CrosshairShift(ScreenPoint at, double projectionAspect, const HudView& hud) {
    if (!Sized(projectionAspect) || !Sized(hud.bufferWidth) || !Sized(hud.viewportWidth) || !Sized(hud.visibleWidth)) return std::nullopt;
    // `at` is in halves of the projection's height, and the projection's half
    // width is `projectionAspect` of those: stage units per half height.
    const double unit = hud.bufferWidth / 2 / projectionAspect * hud.visibleWidth / hud.viewportWidth;
    const double sx = at.right * unit;
    const double sy = -at.up * unit;
    // Solve parentX * u + parentY * v = (sx, sy).
    const double det = hud.parentX.x * hud.parentY.y - hud.parentY.x * hud.parentX.y;
    if (!(std::isfinite(det) && std::fabs(det) > 1e-9)) return std::nullopt;
    return StagePoint{(sx * hud.parentY.y - sy * hud.parentY.x) / det, (hud.parentX.x * sy - hud.parentX.y * sx) / det};
}

// The crosshair's clip as the backend follows it from update to update: the
// clip (`clip`, its GFx data), where the game put it (`base`, in its parent's
// units), and whether the backend's place is on it (`moved`) and what that
// place read back as (`wrote`).
struct ClipTrack {
    std::uintptr_t clip = 0;
    StagePoint base;
    bool moved = false;
    StagePoint wrote;
};

// A place read back within this of the backend's own is the backend's.
constexpr double kOwnPlaceTolerance = 1e-6;

// Takes the place `at` read off `clip` this update: anything but the place
// the backend last left on it is the game's own, and becomes the base.
// Returns whether the base changed.
inline bool ReadPlace(ClipTrack& t, std::uintptr_t clip, StagePoint at) {
    const bool ours = clip == t.clip && t.moved && std::fabs(at.x - t.wrote.x) <= kOwnPlaceTolerance &&
                      std::fabs(at.y - t.wrote.y) <= kOwnPlaceTolerance;
    if (ours) return false;
    const bool changed = clip != t.clip || at.x != t.base.x || at.y != t.base.y;
    t.clip = clip;
    t.base = at;
    t.moved = false;
    return changed;
}

// Where to put the clip this update for `shift` (nothing: no head pose), or
// nothing to leave it where it is.
inline std::optional<StagePoint> PlaceFor(const ClipTrack& t, std::optional<StagePoint> shift) {
    if (shift) return StagePoint{t.base.x + shift->x, t.base.y + shift->y};
    if (t.moved) return t.base;
    return std::nullopt;
}

// Notes a place written for `shift`, as it read back.
inline void Wrote(ClipTrack& t, bool shifted, StagePoint readBack) {
    t.moved = shifted;
    t.wrote = readBack;
}

}  // namespace uht::dawn

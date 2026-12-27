// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/unreal/ue_math.h>

#include "foreground.h"
#include "pose.h"
#include "vr/vr_glass.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_view.h"

// Where a player who stands inside an Unreal game has each eye, and what the engine is to draw it with.
// OpenXR has x to the right, y up and z back, in metres; Unreal x ahead, y to the right and z up, in cm.
namespace uht::headset {

namespace cu = ::cameraunlock::unreal;

// How far an eye is from the middle of the head, for what is kept that much further off the walls.
inline constexpr double kEyeAsideCm = 3.6;

struct Place {
    cu::FVector at{};
    cu::FQuat4d turn{0, 0, 0, 1};
};

inline cu::FVector Plus(const cu::FVector& a, const cu::FVector& b) { return {a.X + b.X, a.Y + b.Y, a.Z + b.Z}; }

inline cu::FVector Offset(const float (&metres)[3], double cmPerMetre) {
    return {-metres[2] * cmPerMetre, metres[0] * cmPerMetre, metres[1] * cmPerMetre};
}

// The one frame is the other's mirror image, so a turn goes the other way round about the axis it is taken to.
inline cu::FQuat4d Turn(const float (&q)[4]) { return cu::QuatNormalized({q[2], -q[0], -q[1], q[3]}); }

inline cu::FQuat4d Base(const cu::FRotator& clean, vr::AimLimits limits = {}, const std::optional<cu::FQuat4d>& previous = {}) {
    const cu::FVector body = previous ? cu::QuatRotateVec(*previous, {1, 0, 0}) : cu::FVector{};
    const cu::FQuat4d q = cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll);
    const vr::Quat level = vr::Level({static_cast<float>(q.X), static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.W)}, 2, limits,
                                     {static_cast<float>(body.X), static_cast<float>(body.Y), 0});
    return cu::QuatNormalized({level[0], level[1], level[2], level[3]});
}

// How far the head has gone from the clean eye.
inline cu::FVector Lean(const vr::View& view, const cu::FQuat4d& base, double cmPerMetre) {
    return cu::QuatRotateVec(base, Offset(view.head.at, cmPerMetre));
}

inline Place Head(const vr::View& view, const cu::FQuat4d& base, const cu::FVector& cleanEye, const cu::FVector& lean) {
    return {Plus(cleanEye, lean), cu::QuatMul(base, Turn(view.head.turn))};
}

inline Place EyeOf(const vr::View& view, std::size_t eye, const Place& head, double cmPerMetre) {
    const vr::Pose& from = view.eyes[eye].fromHead;
    return {Plus(head.at, cu::QuatRotateVec(head.turn, Offset(from.at, cmPerMetre))), cu::QuatMul(head.turn, Turn(from.turn))};
}

// How far the head is turned from the way the clean camera faces, as the head pose that would turn it there.
inline pose::HeadPose HeadOff(const cu::FRotator& turned, const cu::FRotator& clean) {
    pose::HeadPose p{};
    p.yaw = static_cast<float>(std::remainder(turned.Yaw - clean.Yaw, 360));
    p.pitch = static_cast<float>(std::remainder(turned.Pitch - clean.Pitch, 360));
    p.roll = static_cast<float>(-std::remainder(turned.Roll - clean.Roll, 360));
    return p;
}

// The view by which the engine puts a point of the world where the player sees it through the HUD's panel, which stands
// where a View has it however the head turns.
struct HudSight {
    Place from;
    double across = 0;               // half the panel's width one unit ahead of the eye
    std::array<double, 2> aside{};   // how far its middle is to the right of and above that view's axis, in halves of its size
};

// `panel` is the View's that has it, `head` where the head is in the world, out of its walls, and `aspect` the shape of
// the game's picture.
inline HudSight SightOfHud(const vr::View& view, const float (&panel)[4], const cu::FQuat4d& base, const cu::FVector& head, double aspect) {
    const vr::Vec off = vr::Turned(vr::Quat{-panel[0], -panel[1], -panel[2], panel[3]}, vr::Vec{view.head.at[0], view.head.at[1], view.head.at[2]});
    const vr::Edges e = vr::EdgesOfHud({off[0], off[1], -off[2]}, static_cast<float>(aspect));
    const double left = e.left, right = e.right, up = e.up, down = e.down;
    return {{head, cu::QuatMul(base, Turn(panel))}, (right - left) / 2, {(right + left) / (right - left), (up + down) / (up - down)}};
}

// Where `from` is once the clean eye has gone from `was` to `now`, each with the Base there.
inline Place Carried(const Place& from, const Place& was, const Place& now) {
    const cu::FQuat4d turned = cu::QuatMul(now.turn, cu::QuatInv(was.turn));
    const cu::FVector off{from.at.X - was.at.X, from.at.Y - was.at.Y, from.at.Z - was.at.Z};
    return {Plus(now.at, cu::QuatRotateVec(turned, off)), cu::QuatMul(turned, from.turn)};
}

// Counts frames by the clock of the world, where the engine has no frame count to ask for. Another level starts its own
// from zero.
class WorldClock {
public:
    // Whether it reads what it did. `frame` goes on by one where it does not.
    bool Stands(float now, std::int64_t& frame) {
        if (now == last_) return true;
        last_ = now;
        ++frame;
        return false;
    }

private:
    float last_ = 0;
};

// By what view the game's widgets lay out what they pin to the world.
struct HudSights {
    // In the frame it was made for, once that is drawn.
    HudSight sight;
    // In the next, before that is drawn: the panel is by then where this frame's own View has it.
    HudSight next;
    // The clean eye it was made for, with its Base.
    Place clean;
    std::int64_t frame = 0;

    // For a mark that is laid out in `now`, that frame or the next, with the clean eye at `eye` by then. One that is
    // `late` is seen from the frame after on.
    HudSight In(std::int64_t now, const Place& eye, bool late = false) const {
        if (now == frame) return late ? next : sight;
        HudSight gone = next;
        gone.from = Carried(next.from, clean, eye);
        return gone;
    }
};

inline vr::Edges EdgesOf(const vr::Fov& f) { return vr::EdgesOf(f.left, f.right, f.up, f.down); }

// The terms of the engine's projection that say where an eye's picture ends.
inline foreground::Lens LensOf(const vr::Fov& fov) {
    const vr::Edges e = EdgesOf(fov);
    const double left = e.left, right = e.right, up = e.up, down = e.down;
    return {2 / (right - left), 2 / (up - down), -(right + left) / (right - left), -(up + down) / (up - down)};
}

// The horizontal field of view, in degrees, of a picture centred on where the eye looks that holds all of
// both eyes' on the wider of its two sides: for whatever in the engine goes by the number and not by the matrix.
inline double HoldingFovDeg(const vr::View& view) {
    double most = 0;
    for (const vr::Eye& eye : view.eyes) {
        const vr::Edges e = EdgesOf(eye.fov);
        for (const float edge : {e.left, e.right, e.up, e.down}) most = std::max(most, std::fabs(static_cast<double>(edge)));
    }
    return 2 * std::atan(most) * ::cameraunlock::math::kRadToDeg;
}

// Half the width of an eye's picture one unit ahead: the FOV a weapon's material is to undo.
inline double HalfWidth(const vr::Fov& fov) {
    const vr::Edges e = EdgesOf(fov);
    return (static_cast<double>(e.right) - e.left) / 2;
}

// Gives every perspective projection in `bytes`, looked for every 16 of them, the eye's edges. Its near plane
// and which way its depth goes stay as the engine has them. T is the engine's real. Answers how many there were.
template <class T>
int SetLens(std::span<std::uint8_t> bytes, const foreground::Lens& lens) {
    int found = 0;
    for (std::size_t at = 0; at + 16 * sizeof(T) <= bytes.size(); at += 16) {
        std::array<T, 16> m;
        std::memcpy(m.data(), bytes.data() + at, sizeof m);
        if (!foreground::IsPerspective(m.data())) continue;
        m[0] = static_cast<T>(lens.m00), m[5] = static_cast<T>(lens.m11);
        m[8] = static_cast<T>(lens.m20), m[9] = static_cast<T>(lens.m21);
        std::memcpy(bytes.data() + at, m.data(), sizeof m);
        ++found;
    }
    return found;
}

// Where an eye sees `point`.
inline vr::Mark MarkAt(const Place& eye, const cu::FVector& point) {
    const cu::FVector at = cu::QuatRotateVec(cu::QuatInv(eye.turn), {point.X - eye.at.X, point.Y - eye.at.Y, point.Z - eye.at.Z});
    // Nearer than a centimetre in front of the eye, or behind it.
    if (!(at.X > 1)) return {};
    return {true, static_cast<float>(at.Y / at.X), static_cast<float>(at.Z / at.X)};
}

inline std::array<vr::Mark, 2> AimMarks(const std::array<Place, 2>& eyes, const cu::FVector& from, const cu::FVector& direction,
                                        double cmPerMetre, double along, vr::AimDepth& depth, double nowMs, float ring = 0) {
    const double distance = depth.Update(static_cast<float>(along / cmPerMetre), nowMs) * cmPerMetre;
    const cu::FVector at{from.X + direction.X * distance, from.Y + direction.Y * distance, from.Z + direction.Z * distance};
    const auto& a = eyes[0].at;
    const auto& b = eyes[1].at;
    const double nearHead = std::hypot(at.X - (a.X + b.X) / 2, at.Y - (a.Y + b.Y) / 2, at.Z - (a.Z + b.Z) / 2);
    const float opacity = vr::AimOpacity(std::min({along, distance, nearHead}) / cmPerMetre);
    if (opacity <= 0) return {};
    std::array marks{MarkAt(eyes[0], at), MarkAt(eyes[1], at)};
    for (auto& mark : marks) mark.opacity = opacity, mark.ring = ring;
    return marks;
}

// The glass before the aim, as each eye has it. `head` is where the head is, `aimed` a point the shot goes to and `clean` the
// way the clean camera is turned, by which the picture in the glass is upright.
inline std::array<vr::Glass, 2> GlassAt(const std::array<Place, 2>& eyes, const cu::FVector& head, const cu::FVector& aimed, const cu::FQuat4d& clean,
                                        double cmPerMetre) {
    const cu::FVector to{aimed.X - head.X, aimed.Y - head.Y, aimed.Z - head.Z};
    const double away = std::hypot(to.X, to.Y, to.Z);
    if (!(away > 1)) return {};
    std::array<vr::Glass, 2> glass;
    for (std::size_t i = 0; i < 2; ++i) {
        const cu::FQuat4d back = cu::QuatInv(eyes[i].turn);
        const auto seen = [&](const cu::FVector& v, double by) {
            const cu::FVector t = cu::QuatRotateVec(back, v);
            return vr::Vec{static_cast<float>(t.Y / by), static_cast<float>(t.Z / by), static_cast<float>(-t.X / by)};
        };
        const cu::FVector& at = eyes[i].at;
        glass[i] = vr::GlassAt(seen({at.X - head.X, at.Y - head.Y, at.Z - head.Z}, cmPerMetre), seen(to, away), seen(cu::QuatRotateVec(clean, {0, 1, 0}), 1),
                               seen(cu::QuatRotateVec(clean, {0, 0, 1}), 1));
    }
    return glass;
}

// The way that looks along `ahead`, a unit vector, and is tipped to the side as `clean` is.
inline cu::FRotator Along(const cu::FVector& ahead, const cu::FRotator& clean) {
    return {std::asin(std::clamp(ahead.Z, -1.0, 1.0)) * ::cameraunlock::math::kRadToDeg, std::atan2(ahead.Y, ahead.X) * ::cameraunlock::math::kRadToDeg, clean.Roll};
}

// A value put into the settings a view is made from, `at` bytes into them.
struct Planted {
    std::size_t at = 0;
    float value = 0;
};

// How many of `planted` have to be where they belong. The engine's own console holds some of them down.
inline constexpr std::ptrdiff_t kPlantedLeast = 3;

// Where in `view` the settings begin that `planted` came out in: the first place, since what lies past the end of a
// view may be one that was thrown away.
inline std::optional<std::size_t> FindSettings(std::span<const std::uint8_t> view, std::span<const Planted> planted) {
    std::size_t last = 0;
    for (const Planted& p : planted) last = std::max(last, p.at);
    for (std::size_t at = 0; at + last + sizeof(float) <= view.size(); at += 4) {
        const auto there = std::ranges::count_if(planted, [&](const Planted& p) {
            float has;
            std::memcpy(&has, view.data() + at + p.at, sizeof has);
            return std::fabs(has - p.value) <= p.value * 1e-4f;
        });
        if (there >= kPlantedLeast) return at;
    }
    return std::nullopt;
}

// Whether the picture has been flat for long enough to say so. A menu that closes, and a target that is made,
// leave a frame or a few between the last flat picture and the first that is drawn for the eyes.
class FlatFor {
public:
    bool Tell(bool flat, std::uint64_t nowMs) {
        if (!flat) since_.reset();
        else if (!since_) since_ = nowMs;
        return since_ && nowMs - *since_ >= kMs;
    }

private:
    static constexpr std::uint64_t kMs = 1000;
    std::optional<std::uint64_t> since_;
};

}  // namespace uht::headset

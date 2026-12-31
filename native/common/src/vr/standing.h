// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/unreal/ue_math.h>

#include "pose.h"
#include "vr/vr_glass.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_view.h"

// Where a player who stands inside a game has each eye, in the frame of view_types.h, which is Unreal's: x ahead, y to
// the right and z up, in cm. OpenXR has x to the right, y up and z back, in metres.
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

// How far the head has gone from where the player's eyes are with no lean: the clean eye, or as far above it as Rise.
inline cu::FVector Lean(const vr::View& view, const cu::FQuat4d& base, double cmPerMetre) {
    return cu::QuatRotateVec(base, Offset({view.head.at[0], view.head.at[1] - view.raise, view.head.at[2]}, cmPerMetre));
}

// How much higher than the clean eye the player has their eyes set.
inline cu::FVector Rise(const vr::View& view, const cu::FQuat4d& base, double cmPerMetre) {
    return cu::QuatRotateVec(base, {0, 0, view.raise * cmPerMetre});
}

// How far over the clean eye the player's are in a game whose camera is under the character's own eyes, in cm.
class Raised {
public:
    // `games` is how far that is, for a character who `stands`: in any other pose the camera is left where the game has it. It
    // comes and goes about as fast as a crouch does. `players` is what the player has set, and goes only while they aim down
    // the sights, which are lined up with the clean eye.
    double Next(double games, bool stands, double players, bool aims, double seconds) {
        constexpr double kGamesCmPerS = 40, kPlayersCmPerS = 90, kMostS = 0.1;
        const double own = stands && !aims ? games : 0, off = aims ? players : 0;
        if (!last_) {
            own_ = own;
            off_ = off;
        } else {
            const double dt = std::clamp(seconds - *last_, 0.0, kMostS);
            own_ += std::clamp(own - own_, -kGamesCmPerS * dt, kGamesCmPerS * dt);
            off_ += std::clamp(off - off_, -kPlayersCmPerS * dt, kPlayersCmPerS * dt);
        }
        last_ = seconds;
        return own_ + std::max(0.0, players - off_);
    }

private:
    std::optional<double> last_;
    double own_ = 0, off_ = 0;
};

// How much further than a lean the rise stays off what is over it, for a lean that is swept from there not to start against it.
inline constexpr double kRiseSkinCm = 1;

// How far the head may be from the clean eye. `rest` is stopped first, `lean` then goes from where that ends, and each is
// stopped by itself: a low ceiling takes nothing from a lean to the side, and a wall no height.
template <class StopRest, class StopLean>
cu::FVector FromClean(const cu::FVector& clean, const cu::FVector& rest, const cu::FVector& lean, StopRest&& stopRest, StopLean&& stopLean) {
    if (rest.X == 0 && rest.Y == 0 && rest.Z == 0) return stopLean(clean, lean);
    const cu::FVector up = stopRest(clean, rest);
    return Plus(up, stopLean(Plus(clean, up), lean));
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

inline vr::Edges EdgesOf(const vr::Fov& f) { return vr::EdgesOf(f.left, f.right, f.up, f.down); }

// Where an eye sees `point`.
inline vr::Mark MarkAt(const Place& eye, const cu::FVector& point) {
    const cu::FVector at = cu::QuatRotateVec(cu::QuatInv(eye.turn), {point.X - eye.at.X, point.Y - eye.at.Y, point.Z - eye.at.Z});
    // Nearer than a centimetre in front of the eye, or behind it.
    if (!(at.X > 1)) return {};
    return {.shown = true, .right = static_cast<float>(at.Y / at.X), .up = static_cast<float>(at.Z / at.X), .ahead = static_cast<float>(at.X)};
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

// The game's own reticle round the marks AimMarks gave, square to the aim and upright as the clean camera is, however the
// head is turned. On a screen it reaches `reach` one unit ahead.
inline void LayReticle(std::array<vr::Mark, 2>& marks, const std::array<Place, 2>& eyes, const cu::FQuat4d& clean, double cmPerMetre, float reach) {
    // One size for both eyes, by how far off it is from between them.
    double away = 0;
    int seenBy = 0;
    for (const vr::Mark& m : marks) if (m.shown) away += m.ahead * std::hypot(m.right, m.up, 1.0f), ++seenBy;
    if (!seenBy) return;
    away /= seenBy;
    const double size = away * vr::ReticleReach(reach, away / cmPerMetre);
    for (std::size_t i = 0; i < 2; ++i) {
        vr::Mark& m = marks[i];
        if (!m.shown) continue;
        const cu::FQuat4d back = cu::QuatInv(eyes[i].turn);
        const auto edge = [&](const cu::FVector& way) {
            const cu::FVector t = cu::QuatRotateVec(back, cu::QuatRotateVec(clean, way));
            return vr::Vec{static_cast<float>(t.Y * size), static_cast<float>(t.Z * size), static_cast<float>(-t.X * size)};
        };
        m.reticle = {true, {m.right * m.ahead, m.up * m.ahead, -m.ahead}, edge({0, 1, 0}), edge({0, 0, 1})};
    }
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

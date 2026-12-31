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
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "view_setup.h"
#include "vr/standing.h"

// Where each eye is in the game's world and what it sees, in Source's frame: inches, and angles as a QAngle.
namespace uht::respawn::eyes {

inline constexpr double kCmPerMetre = 100;

// Half the picture's width and height one unit ahead. The engine has one symmetric lens a view.
struct Lens {
    double across = 0, up = 0;
};

// One time the world is drawn. Without a lens or a near plane, in inches, it has the game's own.
struct Pass {
    Vec3 origin;
    Rot angles;
    std::optional<Lens> lens;
    std::optional<double> nearInches;
};

inline ::cameraunlock::unreal::FRotator ToUnreal(const Rot& neutral) { return {neutral.pitch, neutral.yaw, neutral.roll}; }

// The clean camera in the frame that a headset's View is worked out in.
struct Clean {
    Vec3 at;  // cm
    ::cameraunlock::unreal::FRotator faces;
};
inline Clean CleanOf(const Vec3& origin, const Rot& angles) { return {source::ToNeutral(origin), ToUnreal(source::ToNeutral(angles))}; }

inline Rot AnglesOf(const headset::Place& place) {
    const auto r = ::cameraunlock::unreal::QuatToRotator(place.turn);
    return source::ToSource(Rot{r.Pitch, r.Yaw, r.Roll});
}

inline Pass PassAt(const headset::Place& eye, const Lens& lens) {
    return {source::ToSource(Vec3{eye.at.X, eye.at.Y, eye.at.Z}), AnglesOf(eye), lens, std::nullopt};
}

inline Lens LensOf(const vr::Fov& centred) { return {std::tan(centred.right), std::tan(centred.up)}; }

struct Standing {
    ::cameraunlock::unreal::FQuat4d base{0, 0, 0, 1};  // the way the player's body faces
    headset::Place head;
    std::array<headset::Place, 2> eyes;
};
// `body` is the way it faced in the frame before. `upCm` is how far over the clean camera the eyes are with no lean, what the player
// has set and all, and `stopLean` makes of a place and a lean from it, in cm, how far that goes before a wall.
template <class StopLean>
Standing StandIn(const Clean& clean, const vr::View& view, const std::optional<::cameraunlock::unreal::FQuat4d>& body, double upCm, StopLean&& stopLean) {
    namespace cu = ::cameraunlock::unreal;
    Standing s;
    s.base = headset::Base(clean.faces, vr::AimLimitsOf(view), body);
    const cu::FVector eye{clean.at.x, clean.at.y, clean.at.z};
    const auto goes = [](const cu::FVector&, const cu::FVector& way) { return way; };
    s.head = headset::Head(view, s.base, eye, headset::FromClean(eye, {0, 0, upCm}, headset::Lean(view, s.base, kCmPerMetre), goes, stopLean));
    for (std::size_t i = 0; i < 2; ++i) s.eyes[i] = headset::EyeOf(view, i, s.head, kCmPerMetre);
    return s;
}

// What a trace keeps clear round the eyes: so far from the middle of them to each side, in inches.
inline constexpr double kEyesBoxInches = 3;

// How far off a near plane may be for its corners, in either eye, to be no further than `within` from the middle of the head,
// whichever way it faces. All in inches.
inline double NearWithin(const Standing& s, const std::array<Lens, 2>& lenses, double within) {
    namespace cu = ::cameraunlock::unreal;
    double nearest = within;
    for (std::size_t i = 0; i < 2; ++i) for (const double x : {-1.0, 1.0}) for (const double y : {-1.0, 1.0}) {
        const cu::FVector way = cu::QuatRotateVec(s.eyes[i].turn, {1, x * lenses[i].across, y * lenses[i].up});
        const Vec3 eye{(s.eyes[i].at.X - s.head.at.X) / source::kInchToCm, (s.eyes[i].at.Y - s.head.at.Y) / source::kInchToCm, (s.eyes[i].at.Z - s.head.at.Z) / source::kInchToCm};
        // Where |eye + far * way| is `within`.
        const double a = way.X * way.X + way.Y * way.Y + way.Z * way.Z, b = eye.x * way.X + eye.y * way.Y + eye.z * way.Z;
        const double c = eye.x * eye.x + eye.y * eye.y + eye.z * eye.z - within * within;
        nearest = std::min(nearest, (std::sqrt(b * b - a * c) - b) / a);
    }
    return nearest;
}

// What the game keeps clear round the eyes of a player who does not lean, as `at` is: its box for them is 16 inches from the
// middle to each side, and `over` is how far up nothing is, in inches.
struct Clear {
    ::cameraunlock::unreal::FVector at;
    double over = 0;
};
inline constexpr double kClearAside = 15.5, kClearUnder = 20;

// As NearWithin, for the corners to be in what is clear. 0 with an eye out of it.
inline double NearInClear(const Standing& s, const std::array<Lens, 2>& lenses, const Clear& clear) {
    namespace cu = ::cameraunlock::unreal;
    double nearest = kClearAside;
    for (std::size_t i = 0; i < 2; ++i) for (const double x : {-1.0, 1.0}) for (const double y : {-1.0, 1.0}) {
        const cu::FVector way = cu::QuatRotateVec(s.eyes[i].turn, {1, x * lenses[i].across, y * lenses[i].up});
        const Vec3 eye{(s.eyes[i].at.X - clear.at.X) / source::kInchToCm, (s.eyes[i].at.Y - clear.at.Y) / source::kInchToCm, (s.eyes[i].at.Z - clear.at.Z) / source::kInchToCm};
        const double c = eye.x * eye.x + eye.y * eye.y - kClearAside * kClearAside;
        if (c >= 0 || eye.z >= clear.over || eye.z <= -kClearUnder) return 0;
        const double a = way.X * way.X + way.Y * way.Y, b = eye.x * way.X + eye.y * way.Y;
        if (a > 1e-9) nearest = std::min(nearest, (std::sqrt(b * b - a * c) - b) / a);
        if (way.Z > 1e-9) nearest = std::min(nearest, (clear.over - eye.z) / way.Z);
        if (way.Z < -1e-9) nearest = std::min(nearest, (kClearUnder + eye.z) / -way.Z);
    }
    return nearest;
}

// Near planes nearer than this leave too little of the 24 bits of depth for what is far off: a step is the distance squared
// over 2^24 of these.
inline constexpr double kNearestPlane = 0.89;

// The two eyes' passes in a headset. The near plane is as far off as its corners have room: in what is clear while the head is
// about where the game has it, and at a full lean in the box the lean is stopped by.
inline std::array<Pass, 2> PassesIn(const Standing& s, const std::array<Lens, 2>& lenses, const Clear& clear) {
    const double nearest = std::max({NearInClear(s, lenses, clear), NearWithin(s, lenses, kEyesBoxInches), kNearestPlane});
    std::array passes{PassAt(s.eyes[0], lenses[0]), PassAt(s.eyes[1], lenses[1])};
    for (Pass& one : passes) one.nearInches = nearest;
    return passes;
}

// The camera that puts a point of the world on the HUD's panel where the player sees it through that.
struct Panel {
    headset::Place from;
    vr::Edges edges{};
};
inline Panel PanelOf(const Standing& s, const vr::View& view, double shape) {
    Panel p;
    p.from = {s.head.at, ::cameraunlock::unreal::QuatMul(s.base, headset::Turn(view.panel))};
    p.edges = vr::EdgesOfHud(vr::FromPanel(view, view.panel), static_cast<float>(shape));
    return p;
}

// Where something lands on the picture, as shares of it from its top left. One behind the camera is thrown far off to the
// side it is on, as the engine's own projection has it.
struct OnScreen {
    double x = 0, y = 0;
    bool behind = false;
};
inline constexpr double kNearestInches = 0.001, kFarOff = 100000;

inline OnScreen Landing(double ahead, double right, double up, const vr::Edges& e) {
    OnScreen s;
    s.behind = !(ahead > kNearestInches);
    const double by = s.behind ? kFarOff : 1 / ahead;
    s.x = (right * by - e.left) / (e.right - e.left);
    s.y = (e.up - up * by) / (e.up - e.down);
    return s;
}

inline OnScreen Seen(const Vec3& point, const Panel& panel) {
    namespace cu = ::cameraunlock::unreal;
    const Vec3 p = source::ToNeutral(point);
    const cu::FVector at = cu::QuatRotateVec(cu::QuatInv(panel.from.turn), {p.x - panel.from.at.X, p.y - panel.from.at.Y, p.z - panel.from.at.Z});
    return Landing(at.X / source::kInchToCm, at.Y / source::kInchToCm, at.Z / source::kInchToCm, panel.edges);
}

// Two of the game's own rules for its crosshair (client.dll 0x15ef90, build v2.0.11.0): none with the weapon taken away, and none
// from a camera that watches, but 4 and 5. The aim mark in the headset keeps to them.
constexpr bool AimsAtAll(bool weaponDisabled, int observerMode) { return !weaponDisabled && (observerMode == 0 || observerMode == 4 || observerMode == 5); }

// The game draws its crosshair on the HUD, which comes last. On the panel in front of a player inside the game it would stand
// beside the aim mark, which is where the shot lands.
constexpr bool ShowsCrosshair(bool lastPicture, bool inside) { return lastPicture && !inside; }

// The matrices of the last frame, by which the engine works out how far each pixel has moved, for each eye its own. `views` are
// where the engine has them, for every view it draws the world from.
inline constexpr std::size_t kLastMatricesSize = 0x80;
template <std::size_t Eyes>
class LastMatrices {
public:
    void Put(std::size_t eye, const std::vector<std::uint8_t*>& views) const {
        for (std::size_t i = 0; i < own_[eye].size() / kLastMatricesSize; ++i) std::memcpy(views.at(i), own_[eye].data() + i * kLastMatricesSize, kLastMatricesSize);
    }
    void Keep(std::size_t eye, const std::vector<std::uint8_t*>& views) {
        own_[eye].resize(views.size() * kLastMatricesSize);
        for (std::size_t i = 0; i < views.size(); ++i) std::memcpy(own_[eye].data() + i * kLastMatricesSize, views[i], kLastMatricesSize);
    }
    void Forget(std::size_t eye) { own_[eye].clear(); }
    void Forget() {
        for (auto& own : own_) own.clear();
    }

private:
    std::array<std::vector<std::uint8_t>, Eyes> own_;
};

inline Vec3 Aside(const Vec3& origin, const Rot& angles, double rightInches) {
    const Vec3 right = source::RightOf(angles);
    return {origin.x + right.x * rightInches, origin.y + right.y * rightInches, origin.z + right.z * rightInches};
}

inline Vec3 Along(const Vec3& origin, const Rot& angles, double inches) {
    const Vec3 ahead = source::Forward(angles);
    return {origin.x + ahead.x * inches, origin.y + ahead.y * inches, origin.z + ahead.z * inches};
}

}  // namespace uht::respawn::eyes

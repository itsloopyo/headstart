// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

#include <cameraunlock/unreal/ue_math.h>

#include "view_types.h"

// The first-person swoop: the camera's flight between the game's camera and the
// eye when the player switches first person on or off, in the shared frame
// (view_types.h), so every backend flies the same way for the same time.
namespace uht::flight {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

// How long the camera takes to fly between the game's camera and the eye when
// first person is switched on or off, and the most of that one frame moves it,
// so a long frame does not skip the flight. Anything else that changes the view
// (a gate, a load) is a cut.
constexpr double kFlightSeconds = 0.6;
constexpr double kFlightMostAFrame = 0.05;
// How far behind the eye the camera's way starts to rise over the head, in cm.
constexpr double kFlightLiftCm = 30.0;

// How far the flight has eased from the game's camera to the eye `at` (0 to 1)
// of the way, slow at both ends: what Fly blends its two cameras by.
inline double Share(double at) { return at * at * (3.0 - 2.0 * at); }

// A camera: where it is, how it is turned and its field of view in degrees.
// The two ends of a flight measure the FOV on the same axis, whichever it is.
struct Flown {
    Vec3 location{};
    Rot rotation{};
    double fov = 0;
};

// The game's camera (`from`) moved `at` (0 to 1) of the way to the eye (`to`).
// It turns the short way round, and looks at a place that moves from where the
// game's camera looks to the eye, from as far back as keeps what the picture
// takes in there shrinking evenly while the field of view changes, so the
// character stays in the picture. The last stretch comes in to the eye from
// behind the head, lifted over it by twice its distance from the eye (that
// distance taken as no more than kFlightLiftCm) times the share of the flight
// flown, which is nothing at either end. Pitch and roll are blended as
// numbers, so both ends give them in -180..180.
inline Flown Fly(const Flown& from, const Flown& to, double at) {
    namespace cu = ::cameraunlock::unreal;
    const double share = Share(at);
    const auto mix = [share](double a, double b) { return a + (b - a) * share; };
    const auto ahead = [](const Rot& r) {
        const cu::FVector v = cu::QuatRotateVec(cu::QuatFromEulerDeg(r.pitch, r.yaw, r.roll), cu::FVector{1.0, 0.0, 0.0});
        return Vec3{v.X, v.Y, v.Z};
    };
    const Vec3 fromForward = ahead(from.rotation);
    Flown out;
    out.rotation = {mix(from.rotation.pitch, to.rotation.pitch),
                    from.rotation.yaw + std::remainder(to.rotation.yaw - from.rotation.yaw, 360.0) * share,
                    mix(from.rotation.roll, to.rotation.roll)};
    const Vec3 forward = ahead(out.rotation);
    const double tanFrom = std::tan(from.fov * kDegToRad / 2.0);
    const double tan = mix(tanFrom, std::tan(to.fov * kDegToRad / 2.0));
    const Vec3& a = from.location;
    const Vec3& b = to.location;
    const double awayFrom = (b.x - a.x) * fromForward.x + (b.y - a.y) * fromForward.y + (b.z - a.z) * fromForward.z;
    const double away = awayFrom * tanFrom * (1.0 - share) / tan;
    const Vec3 lookedAt{a.x + fromForward.x * awayFrom, a.y + fromForward.y * awayFrom, a.z + fromForward.z * awayFrom};
    const double lift = 2.0 * std::min(away, kFlightLiftCm) * share;
    out.location = {mix(lookedAt.x, b.x) - forward.x * away, mix(lookedAt.y, b.y) - forward.y * away,
                    mix(lookedAt.z, b.z) - forward.z * away + lift};
    out.fov = 2.0 * std::atan(tan) / kDegToRad;
    return out;
}

// One player's flight, stepped once a frame. A frame's view is the eye's
// (Drawn), the game's because the player switched first person off
// (SwitchedOff), or the game's for any other reason (Held: a gate, no
// character). Switching on flies in from the game's camera, switching off flies
// out from the last eye; every other change cuts.
class Flight {
public:
    enum class View { Drawn, SwitchedOff, Held };
    enum class Way { None, In, Out };

    // `game` is the game's camera this frame; `eye` the eye's, read only when
    // `view` is Drawn. True with `out` set while the camera is under way.
    bool Step(double nowMs, View view, const Flown& game, const Flown& eye, Flown& out) {
        const double step = std::min(std::max(nowMs - ms_, 0.0) / 1000.0, kFlightMostAFrame) / kFlightSeconds;
        ms_ = nowMs;
        const View was = last_;
        last_ = view;
        if (view == View::Drawn) {
            eye_ = eye;
            if (was == View::SwitchedOff) way_ = Way::In;
            if (way_ != Way::In) {
                way_ = Way::None;
                at_ = 1.0;
                return false;
            }
            at_ = std::min(at_ + step, 1.0);
            if (at_ >= 1.0) way_ = Way::None;
        } else {
            if (view == View::SwitchedOff && (was == View::Drawn || way_ == Way::In)) way_ = Way::Out;
            if (view != View::SwitchedOff || way_ != Way::Out) {
                way_ = Way::None;
                at_ = 0.0;
                return false;
            }
            at_ = std::max(at_ - step, 0.0);
            if (at_ <= 0.0) way_ = Way::None;
        }
        if (way_ == Way::None) return false;
        out = Fly(game, eye_, at_);
        return true;
    }

    Way Going() const { return way_; }
    // 0 at the game's camera, 1 at the eye.
    double At() const { return at_; }
    // At(), eased as the flight blends its cameras (flight::Share).
    double Share() const { return flight::Share(at_); }

private:
    Way way_ = Way::None;
    View last_ = View::Held;
    double at_ = 0;
    double ms_ = 0;
    Flown eye_{};
};

}  // namespace uht::flight

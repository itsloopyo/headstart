// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#include <cameraunlock/unreal/ue_math.h>

#include "steering_view.h"

// The swimming of [[module]] unreal.abzu.steering. ABZU's diver swims the way the body points and has no stroke to the
// side or back: the keys turn the body and a button swims it. So the game's own open water step is run on a body that
// points where the keys push, which gives the stroke the game's speed, boost, drag and currents, and the body is then
// put back and turned to the view.
namespace uht::abzu {

namespace cu = ::cameraunlock::unreal;
using steering::Vec3f;

// What the diver's movement keeps of the body, and hands each step a copy of.
struct Body {
    Vec3f velocity;
    Vec3f spin;  // radians a second about the world's axes
    Vec3f centre;
    float unused[3];
    float turn[4];
};
static_assert(sizeof(Body) == 0x40);

// The copy, with what the player's stick or keys push the body to turn by.
struct Before {
    Body body;
    float none, pitch, yaw;
};
static_assert(offsetof(Before, pitch) == 0x44);

inline cu::FQuat4d TurnOf(const Body& b) { return cu::QuatNormalized({b.turn[0], b.turn[1], b.turn[2], b.turn[3]}); }

inline void Turn(Body& b, const cu::FQuat4d& q) {
    b.turn[0] = static_cast<float>(q.X), b.turn[1] = static_cast<float>(q.Y);
    b.turn[2] = static_cast<float>(q.Z), b.turn[3] = static_cast<float>(q.W);
}

// Slower than this the diver drifts, and a boost with no key held goes ahead.
inline constexpr double kDriftSpeed = 100.0;
// Less of the stick than this is a stick at rest.
inline constexpr double kStickRest = 0.1;

class Stroke {
public:
    // Which way the stroke goes, for a view that faces `view` with the keys pushing `right` and `ahead`. With no key
    // held the last stroke's way is kept while the diver still glides along it: the game bends the way a diver moves
    // towards the way the body points.
    cu::FQuat4d Heading(const cu::FQuat4d& view, double right, double ahead, double speed) {
        share_ = std::min(1.0, std::hypot(right, ahead));
        if (share_ > kStickRest) {
            const double aside = std::atan2(right, ahead);
            heading_ = cu::QuatMul(view, {0, 0, std::sin(aside / 2), std::cos(aside / 2)});
        } else {
            share_ = 0;
            if (!gliding_ || speed < kDriftSpeed) heading_ = view;
        }
        gliding_ = true;
        return heading_;
    }

    // How hard the last one was swum, 0 to 1.
    double Share() const { return share_; }

    void LetGo() { *this = {}; }

private:
    cu::FQuat4d heading_{0, 0, 0, 1};
    double share_ = 0;
    bool gliding_ = false;
};

// How quickly the body comes round to the view: most of the way in this long.
inline constexpr double kTurnSeconds = 0.08;

// The body after a step of `seconds`, coming round from `from` to `to`.
inline cu::FQuat4d TurnedTo(const cu::FQuat4d& from, const cu::FQuat4d& to, double seconds) {
    return cu::QuatSlerp(from, to, 1 - std::exp(-std::max(seconds, 0.0) / kTurnSeconds));
}

// How far, in degrees, a body turned `from` has come round the world's up as it turned `to`. In a somersault that is
// nothing, where the yaw of its rotator turns half way round.
inline double CameRound(const cu::FQuat4d& from, const cu::FQuat4d& to) {
    const cu::FQuat4d by = cu::QuatMul(to, cu::QuatInv(from));
    return std::remainder(2 * std::atan2(by.Z, by.W) / steering::kDegToRad, 360.0);
}

// Degrees, to the right and up.
struct Turned {
    double right = 0, up = 0;
};

// The mouse and the stick, pushed `by`, with the game's own Camera options. It comes with Camera Pitch at Inverted, with
// which the mouse pushed away looks up. The stick then takes the game's camera up, which looks down on the diver; at the
// eye it looks up as the mouse does, and the player who chooses the other has both the other way.
inline Turned TurnedBy(const Turned& by, bool invertX, bool invertY) {
    return {invertX ? -by.right : by.right, invertY ? by.up : -by.up};
}

// The mouse and the stick together. The engine has the stick pushed away as -1 here, and the mouse as 1.
inline Turned LookedBy(const Turned& mouse, const Turned& stick, bool invertX, bool invertY) {
    return TurnedBy({mouse.right + stick.right, mouse.up - stick.up}, invertX, invertY);
}

// Who moves the diver, and how.
enum class Moves { ByGame, Swum, SwumLevel, Walked };

// The way the view faces, which the mouse and the stick turn, and the body where the game moves the diver itself.
class Look {
public:
    // The view comes to the eye of a diver whose body points along `facing`, turned `body`. True when it goes on from
    // where a gate held it, as `same` diver, by as far as the body has come round since.
    bool Start(bool same, const cu::FRotator& facing, const cu::FQuat4d& body) {
        const bool resumes = held_ && same;
        if (resumes) Carried(body);
        else yaw_ = facing.Yaw, pitch_ = std::clamp(facing.Pitch, -kPitchLimit, kPitchLimit);
        held_ = false;
        faces_ = faces_ && same;
        body_ = body;
        return resumes;
    }
    // A frame in which the body has come to be turned `body`, by the game itself where the diver is `moved` by it.
    void Follow(bool moved, const cu::FQuat4d& body) {
        if (moved) Carried(body);
        body_ = body;
    }
    // After a step in the player's hands: a `walked` one leaves the body facing the view, away from the heading the
    // game keeps apart.
    void Stepped(bool walked) { faces_ = walked; }
    // Whether the game's own step just now was the one that put the body back to that heading, `body`. The view does not
    // go along with that.
    void PutBack(const cu::FQuat4d& body) {
        if (std::exchange(faces_, false)) body_ = body;
    }
    bool Faces() const { return faces_; }
    // Degrees, to the right and up.
    void Turn(double right, double up) {
        yaw_ = std::remainder(yaw_ + right, 360.0);
        pitch_ = std::clamp(pitch_ + up, -kPitchLimit, kPitchLimit);
    }
    // The view is the game's again: by a flight of the camera, which comes back to the way the body then points, or by
    // a cut.
    void LetGo(bool flies) { held_ = !flies; }

    double Yaw() const { return yaw_; }
    double Pitch() const { return pitch_; }

    static constexpr double kPitchLimit = 80.0;

private:
    void Carried(const cu::FQuat4d& body) { yaw_ = std::remainder(yaw_ + CameRound(body_, body), 360.0); }

    double yaw_ = 0, pitch_ = 0;
    cu::FQuat4d body_{0, 0, 0, 1};
    bool held_ = false, faces_ = false;
};

// Whether the movement keeps the body where it is taken to. One odd frame, as a level comes in, says nothing.
class BodyCheck {
public:
    static constexpr int kFailures = 30;
    // `known`: in open water, the one mode where a body that is not there says the game is not the one this is for.
    void Seen(bool there, bool known) {
        passed_ = there;
        failures_ = there ? 0 : failures_ + known;
    }
    bool Passed() const { return passed_; }
    bool Broken() const { return failures_ >= kFailures; }

private:
    bool passed_ = false;
    int failures_ = 0;
};

// What the player asks of a stroke, each -1 to 1.
struct Keys {
    double right = 0, ahead = 0;
};

// Out of what the movement is told to turn the body by, and how far the swim button is held.
inline Keys KeysOf(const Before& before, bool invertX, bool invertY, float button) {
    const double keys = before.pitch * (invertY ? -1.0 : 1.0);
    return {before.yaw * (invertX ? -1.0 : 1.0), std::clamp(keys + (button >= 0 && button <= 1 ? button : 0.0f), -1.0, 1.0)};
}

// The game's own `step` of `seconds`, run on a body that points where the keys push. `body` is the movement's own, and
// `swim` how hard the game's controller has the button held.
template <class Step>
void Swim(Body& body, Before& before, Stroke& stroke, const cu::FQuat4d& view, const Keys& keys, float& swim, double seconds, Step step) {
    const cu::FQuat4d turned = TurnOf(body);
    const Vec3f v = body.velocity;
    const cu::FQuat4d along = stroke.Heading(view, keys.right, keys.ahead, std::hypot(v.X, v.Y, v.Z));
    // The controller eases this towards how far the button is held, so once it is written no more the stroke ends as the
    // game's own does.
    swim = std::max(swim, static_cast<float>(stroke.Share()));
    for (Body* b : {&body, &before.body}) {
        Turn(*b, along);
        b->spin = {};
    }
    before.pitch = before.yaw = 0;
    step();
    // The game takes how fast the body spins from how far a step turned it.
    Turn(before.body, turned);
    Turn(body, TurnedTo(turned, view, seconds));
}

// The movement's own mode for each of these, null where it is not there to be steered.
struct Modes {
    std::uintptr_t openWater = 0, surface = 0, air = 0, afloat = 0;
};

// By the mode the diver is in, what that mode is about (`state` of the two that walk, 0 where it is left to the player),
// and whether a script or something it is drawn to has it. In every other mode, as riding, in a tunnel, tumbling or
// flipping, and in the climbs and tumbles of an air pocket, the game turns the body and the view goes round with it.
inline Moves MovesIn(std::uintptr_t mode, const Modes& modes, bool taken, std::uint8_t state) {
    if (!mode || taken) return Moves::ByGame;
    if (mode == modes.openWater) return Moves::Swum;
    if (mode == modes.surface) return Moves::SwumLevel;
    return (mode == modes.air || mode == modes.afloat) && state == 0 ? Moves::Walked : Moves::ByGame;
}

// The game's own `step` of `seconds` in an air pocket or afloat. It moves the diver by the view already, each way the
// keys push, and turns the body that way from a heading it keeps apart. So only the body that is drawn is turned to the
// view. `walks` says after the step that the diver does no more than walk or float along.
// `quickTurnAbove` is the speed from which the air pocket's step has the diver spin round when the keys push against the
// way the body points. It points along the view here, so walking backwards would set that off over and over.
template <class Step, class Walks>
void Walk(Body& body, double viewYaw, double seconds, float* quickTurnAbove, Step step, Walks walks) {
    const cu::FQuat4d turned = TurnOf(body);
    const float above = quickTurnAbove ? std::exchange(*quickTurnAbove, std::numeric_limits<float>::max()) : 0;
    step();
    if (quickTurnAbove) *quickTurnAbove = above;
    if (walks()) Turn(body, TurnedTo(turned, cu::QuatFromEulerDeg(0, viewYaw, 0), seconds));
}

// Whether the code in `bytes` reaches fields at every one of `offsets` from a register, which tells a
// mode's step from the rest of what its class can do.
inline bool Reaches(const std::vector<std::uint8_t>& bytes, const std::vector<std::int32_t>& offsets) {
    return std::all_of(offsets.begin(), offsets.end(), [&](std::int32_t offset) {
        for (std::size_t i = 1; i + 4 <= bytes.size(); ++i) {
            std::int32_t v;
            std::memcpy(&v, bytes.data() + i, sizeof v);
            // Before the displacement is the byte that says a register and 32 bits follow.
            if (v == offset && (bytes[i - 1] & 0xc0) == 0x80) return true;
        }
        return false;
    });
}

}  // namespace uht::abzu

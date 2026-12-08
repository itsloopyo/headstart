// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "../../hpl3/src/frame.h"

// Where a model the player holds in front of the camera (Penumbra's
// flashlight, Amnesia's lantern and the arms it hangs on) is drawn while the
// head pose is on: carried with the eye, and either turned about it
// LightMultiplier times as far as the head turned the view, so the light it
// carries leads the view onto what the player turned to, or not turned at all,
// so it slides with the world.
namespace uht::hpl::held {

namespace frame = ::uht::hpl3;

// The most a held model turns: an arm pointing a lamp straight out to the
// side. A large multiplier is held to this, but a head turned further than it
// takes the model with it, so the light never falls behind the view.
inline constexpr double kMaxTurnRad = uht::kPi / 2;

inline constexpr frame::Rot3 kNoTurn{{1, 0, 0, 0, 1, 0, 0, 0, 1}};

// How the model the game calls `name` is drawn: turned with the head (a
// [[follow]] names it), carried with the eye and not turned ([held] carried
// names it), or left where the game put it.
enum class Hold { Turned, Carried, Left };
inline Hold HowHeld(const std::string& name, const std::vector<std::string>& turned, const std::vector<std::string>& carried) {
    if (std::find(turned.begin(), turned.end(), name) != turned.end()) return Hold::Turned;
    if (std::find(carried.begin(), carried.end(), name) != carried.end()) return Hold::Carried;
    return Hold::Left;
}

// The angle of a turn, in radians.
inline double Angle(const frame::Rot3& r) {
    const double c = (r.m[0] + r.m[4] + r.m[8] - 1) / 2;
    return std::acos(c > 1 ? 1 : c < -1 ? -1 : c);
}

// The head's turn, from the clean view to the drawn one, in the clean view's
// own frame.
inline frame::Rot3 HeadTurn(const frame::CameraPose& clean, const frame::CameraPose& drawn) {
    return frame::Mul(frame::Transpose(frame::Compose(clean.yaw, clean.pitch, clean.roll)), frame::Compose(drawn.yaw, drawn.pitch, drawn.roll));
}

// The world turn that carries the clean view `multiplier` times as far as the
// head turned it to the drawn view, about the same axis, its angle held to
// kMaxTurnRad or the head's own turn, whichever is larger.
inline frame::Rot3 Turn(const frame::CameraPose& clean, const frame::CameraPose& drawn, double multiplier) {
    return frame::FromQuat(
        ::cameraunlock::effects::FollowTurn(frame::Orientation(clean), frame::Orientation(drawn), multiplier, kMaxTurnRad));
}

// `m`, a held model's cMatrixf (row-major, its position in the last column),
// carried from the clean eye to the drawn one and turned by `turn` about it.
inline void Carry(const float m[16], const frame::Rot3& turn, const double cleanEye[3], const double drawnEye[3], float out[16]) {
    for (int i = 0; i < 16; ++i) out[i] = m[i];
    frame::SetRotation(out, frame::Mul(turn, frame::RotationOf(m)));
    const double v[3] = {m[3] - cleanEye[0], m[7] - cleanEye[1], m[11] - cleanEye[2]};
    for (int row = 0; row < 3; ++row)
        out[row * 4 + 3] = static_cast<float>(drawnEye[row] + turn.m[row * 3] * v[0] + turn.m[row * 3 + 1] * v[1] + turn.m[row * 3 + 2] * v[2]);
}

}  // namespace uht::hpl::held

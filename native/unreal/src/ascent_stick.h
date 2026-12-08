// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

// How The Ascent's aim stick turns a first-person view. The game points the
// character's aim along the stick; no stick sensitivity or invert setting of
// its own was found (its GameUserSettings.ini keeps AimAssistLevel and nothing
// for the stick, and its code names only the engine's InvertMouse and mouse
// sensitivity), so the stick turns the view at a fixed rate, right turning right and
// up looking up.
namespace uht::ascent {

// How fast a fully deflected aim stick turns the view, in degrees a second.
inline constexpr double kStickYawRate = 200.0;
inline constexpr double kStickPitchRate = 120.0;
// The input is not reflected, so what is read from it is checked to be a
// stick value before it is used.
inline constexpr float kStickLimit = 1.5f;

// The aim stick as right and up, each -1..1.
struct Stick {
    float right = 0, up = 0;
};

// The aim stick from the input the input handler's functions are handed, with
// the stick at float `at` (right, then up). Nothing moves while the player is
// not on a pad, where the stick's place is not known, or where what is there
// is not a stick value.
inline Stick ReadStick(const float* input, std::optional<std::size_t> at, bool gamepad) {
    if (!gamepad || !at) return {};
    const float right = input[*at], up = input[*at + 1];
    if (!(std::fabs(right) <= kStickLimit) || !(std::fabs(up) <= kStickLimit)) return {};
    return {right, up};
}

// Degrees of yaw (right positive) and pitch (up positive) the stick turns the
// view by over `seconds`.
struct StickTurn {
    double yaw = 0, pitch = 0;
};
inline StickTurn TurnBy(const Stick& stick, double seconds) {
    return {stick.right * kStickYawRate * seconds, stick.up * kStickPitchRate * seconds};
}

// Which of `seats`, each holding the controller whose view it is, the input
// handler of `controller` belongs to.
template <class Seats>
std::optional<std::size_t> SeatOf(const Seats& seats, std::uintptr_t controller) {
    if (!controller) return std::nullopt;
    std::size_t i = 0;
    for (const auto& s : seats) {
        if (s.controller == controller) return i;
        ++i;
    }
    return std::nullopt;
}

}  // namespace uht::ascent

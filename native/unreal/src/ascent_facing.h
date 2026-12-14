// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "steering_view.h"

// Which way The Ascent's character points as the camera flies between the
// game's and the eye. Pure, with no engine behind it.
namespace uht::ascent {

// The game works its aim out every frame it takes input; one older than this
// is not where the character aims now.
inline constexpr std::uint64_t kAimFreshMs = 250;
// The first-person key is the keyboard's, and any key takes the game off the
// pad and turns the character to the mouse cursor at once. Within this of
// that, the pad's aim is where they pointed.
inline constexpr std::uint64_t kPadJustLeftMs = 500;

// The game's own aim for each player's controller. Kept apart from the seats,
// since a player has none before their first first-person view.
class GameAims {
public:
    void Note(std::uintptr_t controller, double yaw, bool gamepad, std::uint64_t now) {
        Aim* a = &aims_[0];
        for (Aim& each : aims_) {
            if (each.controller == controller) {
                a = &each;
                break;
            }
            if (each.at < a->at) a = &each;
        }
        if (a->controller != controller) *a = {controller};
        a->yaw = yaw;
        a->at = now;
        a->gamepad = gamepad;
        if (gamepad) {
            a->padYaw = yaw;
            a->padAt = now;
        }
    }

    // The game aims at an actor of its own choosing, so its aim is not where this says.
    void Forget(std::uintptr_t controller) {
        for (Aim& a : aims_)
            if (a.controller == controller) a = {};
    }

    // Where a character with its legs at `legs` points, its torso turning at most `most` degrees off them.
    double Pointed(std::uintptr_t controller, double legs, double most, std::uint64_t now) const {
        for (const Aim& a : aims_) {
            if (a.controller != controller || !controller || now - a.at >= kAimFreshMs) continue;
            if (!a.gamepad && a.padAt && now - a.padAt < kPadJustLeftMs) return a.padYaw;
            return steering::TorsoYaw(legs, a.yaw, most);
        }
        return legs;
    }

private:
    struct Aim {
        std::uintptr_t controller = 0;
        double yaw = 0, padYaw = 0;
        std::uint64_t at = 0, padAt = 0;
        bool gamepad = false;
    };
    std::array<Aim, 4> aims_{};
};

// The yaw the character keeps during a flight.
struct KeptFacing {
    std::optional<double> yaw;
    double last = 0;
    bool out = false;  // the flight is out to the game's camera

    void Keep(std::optional<double> to) {
        yaw = to;
        if (to) last = *to;
    }

    // A frame the view is not at the eye: true on the one where a flight out has just landed.
    bool Landed(bool switchedOff) {
        if (yaw) {
            out = switchedOff;
            return false;
        }
        const bool landed = out && switchedOff;
        out = false;
        return landed;
    }
};

}  // namespace uht::ascent

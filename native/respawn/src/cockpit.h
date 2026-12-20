// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "crosshair_offset.h"
#include "discovery.h"
#include "view_types.h"

namespace uht::respawn {

// Turns the Titan cockpit, placed at `origin` and `angles`, about the clean eye
// by the turn the head put on the view, so it stays where it was in the picture
// and the player looks out of it wherever the head points. The turn is the
// view's and not the cockpit's own: the game holds the cockpit at a fraction of
// the player's pitch. A lean is left out, so leaning moves the eye inside the
// cockpit (titanfall-2-headtracking src/cockpit_hook.h).
void TurnCockpit(const FramePose& frame, Vec3& origin, Rot& angles);

// The cockpit's placement in the CViewSetup, turned for each main view built.
// The turned placement is left in the setup: while it draws the frame the game
// reads the placement there again, to put marks on the cockpit's screens, and
// those have to land on the cockpit as it is drawn.
class CockpitPlacement {
public:
    explicit CockpitPlacement(const CockpitFound& at) : at_(at) {}

    // Before a main view is built from `setup`; no `frame` for one drawn clean.
    // The game writes no placement on a frame with no player, so one still
    // holding the last turn is put back to the game's own first.
    void Place(std::uint8_t* setup, const std::optional<FramePose>& frame);

    // Around a view the game builds clean, from this setup or a copy of it (a
    // picture rendered beside the frame's own): puts the game's own placement
    // in where `setup` holds the last turn, and says whether it did.
    bool Unturn(std::uint8_t* setup) const;
    // Puts the last turn back after an Unturn that did something.
    void Return(std::uint8_t* setup) const { Write(setup, last_->turned); }

private:
    // The origin and angles as the setup holds them.
    using Bytes = std::array<std::uint8_t, 24>;
    struct Turned {
        const std::uint8_t* setup;
        Bytes clean, turned;
    };
    Bytes Read(const std::uint8_t* setup) const;
    void Write(std::uint8_t* setup, const Bytes& bytes) const;

    CockpitFound at_;
    std::optional<Turned> last_;
};

}  // namespace uht::respawn

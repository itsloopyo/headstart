// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"

// [reticle] covers: canvas panels that lay a picture with black edges over the whole screen, a scope's. One that is moved with
// the aim leaves the scene uncovered beside it, so black images of our own hang on each of its sides, further out than any
// head turns, and move and hide with it.
namespace uht::reticle {

namespace cu = ::cameraunlock::unreal;

// A CanvasPanelSlot's anchors (the least and the most, across and down, as shares of the panel) and its offsets. Along an axis
// whose two anchors are one, the offsets are a place and a size, and along the other the margins at both ends.
struct Side {
    std::array<double, 4> anchors;
    std::array<float, 4> offsets;  // left, top, right, bottom
};

// In a panel's own units. The aim is this far off the middle of a 2160 pixel high screen with a 40 degree field of view when
// the head is turned 84 degrees from it.
inline constexpr float kCoverReach = 65536;
// How far each lies over the panel, for the edge to show no line of the scene once both are rounded to whole pixels.
inline constexpr float kCoverOver = 1;

// What is left of a panel, right of it, above it and below it. The first two take the corners.
inline constexpr std::array<Side, 4> kCoverSides{{
    {{0, 0, 0, 1}, {kCoverOver - kCoverReach, -kCoverReach, kCoverReach, -kCoverReach}},
    {{1, 0, 1, 1}, {-kCoverOver, -kCoverReach, kCoverReach, -kCoverReach}},
    {{0, 0, 1, 0}, {0, kCoverOver - kCoverReach, 0, kCoverReach}},
    {{0, 1, 1, 1}, {0, -kCoverOver, 0, kCoverReach}},
}};

struct Covered {
    struct One {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
    };
    One panel;
    std::vector<One> sides;  // held by the panel, for as long as the game leaves them in it
};

// A game that clears its panel takes the sides out with the rest, and it is to be covered anew.
template <class Live>
bool StaysCovered(const Covered& c, const Live& live) {
    return live(c.panel) && std::ranges::all_of(c.sides, live);
}

class ScreenCover {
public:
    // Both references must outlive this. Throws when the build lacks a function it needs.
    ScreenCover(const ue::Discovery& discovery, const cu::Reflection& refl, std::vector<std::string> names, std::string within);

    // Game thread, once a frame. `shown` is whether the panels lie over the screen, and not on a panel in a headset.
    void Frame(bool shown);

private:
    using One = Covered::One;
    One OneOf(std::uintptr_t object) const;
    bool Live(const One& one) const;
    bool Wanted(std::uintptr_t object) const;
    void Cover(std::uintptr_t panel);
    std::uintptr_t AddSide(std::uintptr_t panel, const Side& side);
    void Show(std::uintptr_t image, bool shown);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    std::vector<std::string> names_;
    std::string within_;
    cu::ScriptFunction spawn_, addChild_, setAnchors_, setOffsets_, setColour_, setVisibility_;
    std::uintptr_t statics_ = 0, canvas_ = 0, image_ = 0;
    std::size_t real_ = 4;
    std::uint8_t visible_ = 0, collapsed_ = 0;
    cu::SweepPace pace_;
    std::vector<Covered> covered_;
    bool shown_ = true, said_ = false, saidNot_ = false;
};

}  // namespace uht::reticle

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include "ue3_two_eyes.h"
#include "vr/vr_glass.h"

// What a scope or a camera's zoom takes of an Unreal Engine 3 for a player who stands inside the game: one more view of the
// frame, to the right of both eyes' in the picture they are drawn into. The engine works it out as it does an eye's, so it
// has the game's own effects, as night vision, and what it shows is picked by itself. The glass has the square in its middle.
// The view is as high as the eyes' all the same: the engine paints its whole screen black, HUD and all, where its views leave
// a part of the box around them bare, and only a 32-bit game's can be kept from it (CountAlone).
namespace uht::ue3glass {

// How many pixels wide the view for the glass is, or 0 in a game that has none.
inline int WidthFor(const vr::View& view, bool looksThrough) { return looksThrough ? vr::GlassPixels(view) : 0; }

// How large the picture for two eyes is with `glass` pixels of that beside them, or with 0 where the game has no glass.
inline ue3::Extent PictureFor(ue3::Extent eye, int glass) { return {eye.width * 2 + glass, eye.height}; }

struct Square {
    int x = 0, y = 0, side = 0;
    bool operator==(const Square&) const = default;
};

// The part of a view that reaches `lens` to every side of its middle, for a view that lies at `x`, `y` in the picture and is
// `width` x `height`, seen through `tanH` and `tanV`. Nothing where the game has drawn less than that.
inline std::optional<Square> PartOf(double x, double y, double width, double height, double tanH, double tanV, double lens) {
    constexpr double kLess = 0.99;
    if (!(tanH >= lens * kLess && tanV >= lens * kLess)) return std::nullopt;
    const double side = std::min({lens / tanH * width, lens / tanV * height, width, height});
    if (!(side >= 1)) return std::nullopt;
    return Square{static_cast<int>(std::lround(x + (width - side) / 2)), static_cast<int>(std::lround(y + (height - side) / 2)), static_cast<int>(std::lround(side))};
}

// Whether the engine has listed just these views after the first `before`, in this order.
inline bool Lists(const ue3::Views& views, std::int32_t before, const std::vector<const void*>& wanted) {
    if (!views.of || views.count != before + static_cast<std::int32_t>(wanted.size()) || views.room < views.count) return false;
    std::int32_t at = before;
    for (const void* const view : wanted)
        if (views.of[at++] != reinterpret_cast<std::uintptr_t>(view)) return false;
    return true;
}

// The view for the glass, frame by frame. It can fail to come out right in some, as the first ones, and in a game where it
// never does the aim's mark and the lights would wait for a glass that nobody sees.
class Misses {
public:
    // Whether a frame that was to have a glass has `drawn` it. True once it is to be given up.
    bool GivesUp(bool drawn) {
        missed_ = drawn ? 0 : missed_ + 1;
        return missed_ >= kMost;
    }

private:
    static constexpr int kMost = 30;
    int missed_ = 0;
};

}  // namespace uht::ue3glass

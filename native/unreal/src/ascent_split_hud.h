// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include "discovery.h"
#include <cameraunlock/unreal/split_layout.h>
#include <cameraunlock/unreal/ue_reflection.h>

// Where a widget the game laid out for one whole screen goes while the screen
// is split: into one player's part of the window, by its render transform.
namespace uht::ascent::split_hud {

namespace cu = ::cameraunlock::unreal;

struct Point {
    float x = 0, y = 0;
};

struct Rect {
    Point at, size;
};

// FWidgetTransform.
struct Transform {
    Point translation, scale{1, 1}, shear;
    float angle = 0;
};

// How a widget's transform differs from the game's own.
struct Change {
    Point by;
    float scale = 1;
};

enum class Across { Left, Right };
enum class Down { Top, Bottom };

// Whether the view fills the whole window.
inline bool Whole(const cu::split::Part& part) { return part.w >= 1 && part.h >= 1; }

// The corner of a player's part that is at the outside of the window: the left
// for a part in its left half, and the right, where the game has its HUD, for
// every other.
inline Across Outside(const cu::split::Part& part) { return part.x + part.w <= 0.5 ? Across::Left : Across::Right; }

// How to bring `widget` to a corner of `part` at `scale`, with `margin` (which
// is scaled too) left between them. A widget's render transform turns on its
// own middle. Every length is in the widget's own units. Nothing before the
// widgets are laid out.
inline std::optional<Change> PlaceIn(const Rect& widget, const Rect& window, const cu::split::Part& part, Across across, Down down,
                                     Point margin, float scale) {
    if (!(window.size.x > 0 && window.size.y > 0 && widget.size.x > 0 && widget.size.y > 0)) return std::nullopt;
    const double w = widget.size.x * scale, h = widget.size.y * scale;
    const double left = window.at.x + part.x * window.size.x, top = window.at.y + part.y * window.size.y;
    const double x = across == Across::Left ? left + margin.x * scale : left + part.w * window.size.x - margin.x * scale - w;
    const double y = down == Down::Top ? top + margin.y * scale : top + part.h * window.size.y - margin.y * scale - h;
    return Change{{static_cast<float>(x + w / 2 - widget.at.x - widget.size.x / 2),
                   static_cast<float>(y + h / 2 - widget.at.y - widget.size.y / 2)},
                  scale};
}

// Moves and scales smaller than these are not written.
inline constexpr float kMoved = 0.5f, kScaled = 0.001f;

inline bool Near(Point a, Point b, float within) { return std::fabs(a.x - b.x) < within && std::fabs(a.y - b.y) < within; }

// A widget's place and scale: the game's own, and what was written over them.
// Its shear and angle are always the game's.
struct Held {
    bool held = false;
    Transform game, ours;
};

// One frame: what to write over the transform `now`, if anything. A value the
// game wrote while the widget was moved is its own from then on, the place and
// the scale each by itself.
inline std::optional<Transform> Step(Held& h, const std::optional<Change>& change, const Transform& now) {
    if (!h.held && !change) return std::nullopt;
    Transform to = now;
    if (!h.held || !Near(now.translation, h.ours.translation, kMoved)) h.game.translation = now.translation;
    if (!h.held || !Near(now.scale, h.ours.scale, kScaled)) h.game.scale = now.scale;
    to.translation = h.game.translation;
    to.scale = h.game.scale;
    if (change) {
        to.translation = {to.translation.x + change->by.x, to.translation.y + change->by.y};
        to.scale = {to.scale.x * change->scale, to.scale.y * change->scale};
        h.held = true;
        h.ours = to;
    } else {
        h = {};
    }
    if (Near(now.translation, to.translation, kMoved) && Near(now.scale, to.scale, kScaled)) return std::nullopt;
    return to;
}

// Throws when the build lacks something the rest of this needs.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// `inner`'s size, and where `outer` is, both in `inner`'s units from its top
// left corner, as of their last layout. Game thread.
struct Places {
    Point size;
    Rect outer;
};
Places PlacesOf(std::uintptr_t inner, std::uintptr_t outer);

// One widget held out of the place the game has it in. Game thread.
class MovedWidget {
public:
    std::uintptr_t Widget() const { return widget_; }
    // Moves `widget`, putting back the one held before it if it is another.
    void Move(std::uintptr_t widget, const Change& change);
    // Puts the widget back, if it is still the engine's; whether it was.
    bool PutBack();

private:
    std::uintptr_t widget_ = 0;
    std::int32_t index_ = -1;
    Held held_;
};

}  // namespace uht::ascent::split_hud

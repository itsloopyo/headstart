// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "red_frame.h"

// Where the crosshair goes and when it is ours to move: no engine reads, so it
// runs under the tests.
namespace uht::red::crosshair_place {

// The world point `point` (REDengine metres) as a crosshair root's margin
// (`left`, `top`, in HUD units) through the drawn view: its orientation
// `drawn` and eye `drawnEye`, the first-person camera's vertical FOV, the
// window's client size and the game's inverse UI scale. False when the point
// is behind the drawn view, where the crosshair is left where it was.
inline bool MarginFor(const float drawn[4], const double drawnEye[3], const float point[3], double fovDeg, double width,
                      double height, float inverseUiScale, float& left, float& top) {
    // The point in the drawn view's frame: x right, y forward, z up.
    const float rel[3] = {static_cast<float>(point[0] - drawnEye[0]), static_cast<float>(point[1] - drawnEye[1]),
                          static_cast<float>(point[2] - drawnEye[2])};
    const float inv[4] = {-drawn[0], -drawn[1], -drawn[2], drawn[3]};
    float local[3];
    frame::Turn(inv, rel, local);
    constexpr float kMinForwardM = 0.05f;
    if (local[1] <= kMinForwardM) return false;
    const double tanV = std::tan(fovDeg * 0.5 * 3.14159265358979 / 180.0), tanH = tanV * width / height;
    const double px = local[0] / local[1] / tanH * width * 0.5, py = -local[2] / local[1] / tanV * height * 0.5;
    // A crosshair root's margin is in HUD units: the HUD is laid out large and
    // scaled to the window, and the centre-anchored root moves two units per
    // unit of margin (cyberpunk-2077-headtracking
    // modules/builtin_crosshair.lua:318).
    const double units = inverseUiScale * 0.5;
    left = static_cast<float>(px * units);
    top = static_cast<float>(py * units);
    return true;
}

// Where a crosshair goes when the aim point has left the drawn view: well off
// screen along the last margin's direction, `reach` HUD units out. An aim point
// behind the view has no place on screen, and one pinned at the edge reads as
// the reticle coming loose (cyberpunk-2077-headtracking
// modules/builtin_crosshair.lua:1645-1659). False when the last margin had no
// direction, where the crosshair is left where it was.
inline bool OffScreen(const float last[2], float reach, float& left, float& top) {
    const float len = std::sqrt(last[0] * last[0] + last[1] * last[1]);
    if (len < 1e-3f) return false;
    left = last[0] / len * reach;
    top = last[1] / len * reach;
    return true;
}

// The in-car bracket reticle's canvases sit under the driver-combat HUD's root,
// not under a crosshair controller's, and move one HUD unit per unit of margin
// where a centre-anchored crosshair root moves two, so they take twice the
// crosshair's margin (cyberpunk-2077-headtracking
// modules/builtin_crosshair.lua:317-322, tuned in game to 2.0).
inline constexpr float kBracketScale = 2.0f;

// A bracket canvas's margin for the crosshair's (`left`, `top`). On an aim lock
// the game puts the canvas on its target, through the drawn view, by the
// canvas's translation, and a margin on top of that carries it off the target
// the other way from the head. With nothing locked the translation is exactly
// zero, in first person and the chase camera alike (read off
// crosshair_brackets_v2 on a bike, game 2.51).
inline void BracketMargin(const float translation[2], float left, float top, float out[2]) {
    const bool locked = translation[0] != 0 || translation[1] != 0;
    out[0] = locked ? 0 : left * kBracketScale;
    out[1] = locked ? 0 : top * kBracketScale;
}

// The on-hit and on-kill markers are placed in screen pixels, not in the
// crosshair's HUD units: the kill marker's root takes the pixels as its margin,
// and the hit indicator's root stays at rest while each of its children takes
// the pixels times the inverse UI scale (cyberpunk-2077-headtracking
// modules/builtin_crosshair.lua:2254-2299).
inline float MarginToPixels(float margin, float inverseUiScale) { return margin / (inverseUiScale * 0.5f); }

// Which of a smart weapon's target brackets' two position channels the engine
// places it with: the one that moves while this is not writing it. The other
// is taken to cancel the crosshair's shove, so the two never fight over one
// value (cyberpunk-2077-headtracking modules/builtin_crosshair.lua:2029-2055).
enum class Channel { Unknown, Margin, Translation };
class ChannelProbe {
public:
    // The bracket at `index`'s margin and translation (x, y each) this frame;
    // the channel this is to write once one of them has moved.
    Channel See(std::size_t index, const float margin[2], const float translation[2]) {
        if (index >= first_.size()) first_.resize(index + 1);
        Seen& s = first_[index];
        if (!s.set) {
            s = {true, {margin[0], margin[1]}, {translation[0], translation[1]}};
            return Channel::Unknown;
        }
        if (Moved(s.margin, margin)) return Channel::Translation;
        if (Moved(s.translation, translation)) return Channel::Margin;
        return Channel::Unknown;
    }
    void Clear() { first_.clear(); }

private:
    static constexpr float kMoveUnits = 1.0f;  // SMART_CHANNEL_MOVE_PX
    static bool Moved(const float a[2], const float b[2]) { return std::fabs(a[0] - b[0]) > kMoveUnits || std::fabs(a[1] - b[1]) > kMoveUnits; }
    struct Seen {
        bool set = false;
        float margin[2] = {};
        float translation[2] = {};
    };
    std::vector<Seen> first_;
};

// The engine positions some crosshair roots itself (a smart weapon's lock-on).
// Ported from the fleet mod's margin gate (cyberpunk-2077-headtracking
// modules/builtin_crosshair.lua): a root whose margin is
// off its rest, is not what this wrote last, and is moving is left to the
// engine until it has held still for a moment. Nothing is composed onto the
// engine's value: telling ours from its that way walks the reticle off screen.
inline constexpr float kRestingUnits = 8.0f;    // GATE_RESTING_PX
inline constexpr float kMatchUnits = 1.0f;      // GATE_MATCH_EPS
inline constexpr std::uint64_t kStillMs = 150;  // GATE_STALE_SECONDS

// One root's gate.
class MarginGate {
public:
    // Whether (left, top) is written over the root's margin `current` (left,
    // top) at `nowMs`. A root never written is claimed: one write gives the
    // comparison something to compare.
    bool Admits(const float current[2], float left, float top, std::uint64_t nowMs) {
        bool ours = wrote_ && Near(last_, current);
        // Already where this is about to put it: ours, whoever wrote it.
        if (!ours && std::fabs(current[0] - left) < kMatchUnits && std::fabs(current[1] - top) < kMatchUnits) ours = true;
        const bool off = std::fabs(current[0]) >= kRestingUnits || std::fabs(current[1]) >= kRestingUnits;
        if (wrote_ && off && !ours) {
            if (!anchored_ || !Near(anchor_, current)) {
                anchored_ = true;
                anchor_[0] = current[0], anchor_[1] = current[1];
                stillSince_ = nowMs;
            }
            return nowMs - stillSince_ >= kStillMs;  // until then the engine is moving it
        }
        if (!off) anchored_ = false;
        return true;
    }

    void Wrote(float left, float top) {
        wrote_ = true;
        last_[0] = left, last_[1] = top;
    }

    bool EverWrote() const { return wrote_; }
    // Whether the root still holds the last margin this wrote, and so is put
    // back at rest when the crosshair goes back to the game.
    bool HoldsOurs(const float current[2]) const { return wrote_ && Near(last_, current); }

private:
    static bool Near(const float a[2], const float b[2]) {
        return std::fabs(a[0] - b[0]) < kMatchUnits && std::fabs(a[1] - b[1]) < kMatchUnits;
    }

    bool wrote_ = false;
    float last_[2] = {};
    bool anchored_ = false;
    float anchor_[2] = {};
    std::uint64_t stillSince_ = 0;
};

}  // namespace uht::red::crosshair_place

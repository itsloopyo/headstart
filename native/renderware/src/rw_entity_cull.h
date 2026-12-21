// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

#include "rw_profile.h"
#include "rw_types.h"

// A game that picks what it draws against a frustum of its own in the world,
// worked out from the clean camera before the pose goes on ([entity_cull],
// Manhunt). RenderWare culls the world's sectors with the posed camera, but
// the objects in them were tested against the clean one's 4:3 view, so they
// were missing towards a head turn and past the middle 4:3 of a wide screen.
//
// The game's frustum is left as it is: its own code reads it between frames.
// The backend keeps a second one, for the view as it is drawn, and answers the
// game's two tests with either of them. The game's logic also reads which
// objects were drawn (its target picks do), so once the frame is drawn an
// object only the backend's frustum let in goes back to not drawn: what can be
// aimed at stays the clean view's. What such an object carries keeps its own
// mark; the target picks do not read it.
namespace uht::rw::entity_cull {

// The angle in degrees across a view window's half-extent, both sides.
double FullAngleDeg(double halfExtent);

// An object only the drawn view let in, as the game keeps it: the bit of its
// flags that says it is drawn, and the frame it was last drawn in. The frame is
// set back, so the game takes it as newly in view when it next is, and brings
// it up to date then.
inline constexpr std::uint32_t kDrawnBit = 0x10;
void MarkNotDrawn(std::uint32_t& flags, std::int32_t& lastDrawn);

// What the two tests say of one object, clean view and drawn view. The game
// tests an object's sphere, then its box; both answers carry over from the
// first to the second.
class Verdicts {
public:
    // True when either view's sphere lets it in.
    bool Sphere(std::uintptr_t entity, bool clean, bool drawn);
    struct Box {
        bool testClean, testDrawn;
    };
    // Which boxes are left to test for it.
    Box Left(std::uintptr_t entity) const;
    // True when either lets it in; one only the drawn view let in is kept.
    bool BoxResult(std::uintptr_t entity, bool clean, bool drawn);
    const std::vector<std::uintptr_t>& OnlyDrawn() const { return onlyDrawn_; }
    void Clear();

private:
    std::uintptr_t entity_ = 0;
    bool clean_ = false, drawn_ = false;
    std::vector<std::uintptr_t> onlyDrawn_;
};

// Hooks the game's tests and its world render. Everything it names was found.
void Start(const profile::EntityCull& cull);

// The scene camera begins its update as it is drawn: posed, or widened to
// `window`. The game picks its objects after this. Render thread.
void Fit(const Matrix& cameraToWorld, const V2& window);

// The scene camera draws the clean 4:3 view: the game's own frustum is right.
void Idle();

}  // namespace uht::rw::entity_cull

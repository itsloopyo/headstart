// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include "skeleton.h"
#include <cameraunlock/unreal/ue_reflection.h>

// What The Ascent's character needs changed while the player looks out of its
// eyes, put back when the view is the game's again: the name tag drawn under it
// for an overhead camera is hidden; its reach for things to use is wider and
// favours what the view is turned to; its bounds are wider, so a body the
// engine thinks off screen is not skipped while its arms are out; standing, it
// faces the aim rather than up to 45 degrees off it; and it holds
// its gun the way a first-person shooter does, at the hip and on the line out
// of the eye with the aim button held, both hands on it.
namespace uht::ascent::rig {

namespace cu = ::cameraunlock::unreal;

// Throws when the build lacks a class, field or function this needs.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl, skeleton::Animator& animator);

// One player's frame drawn from the eye.
struct Frame {
    int player = 0;
    std::uintptr_t pawn = 0;
    std::uintptr_t gun = 0;  // the carried gun, or 0
    cu::FVector eye{};       // the clean eye and facing
    cu::FRotator aim{};
    cu::FVector aimPoint{};
};

// Game thread, every frame `frame.player` is drawn from the eye.
void Dress(const Frame& frame);

// Game thread: how many degrees off its legs the game lets `pawn`'s gun and
// torso aim while it stands. 0 where the build does not say.
float AimTwistArc(std::uintptr_t pawn);

// Game thread, a frame `player`'s view is the game's: what Dress changed is put
// back, if the character it changed is still there.
void Undress(int player);

}  // namespace uht::ascent::rig

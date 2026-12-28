// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>

// The Ascent's gamepad crosshair (WB_Crosshair_Gamepad_C), moved onto where
// the shot lands in first person. On a pad the game lays its crosshair out at
// a point ahead of the character, which from a camera over the character is
// where the gun points and from the eye is not. Each frame the widget is given
// the render translation (UWidget::SetRenderTranslation) that takes it from
// where the game laid it out to the shot's point, so there is one crosshair on
// screen and it is the game's. The mouse crosshair is the cursor itself and is
// not moved here. Each local player has a pad crosshair of their own.
namespace uht::ascent::pad_crosshair {

namespace cu = ::cameraunlock::unreal;

// Takes UMG's functions, or waits for them to load: Place looks for them
// again until they are. Throws when one is loaded and not as expected.
void Install(const ue::Discovery& discovery, const cu::Reflection& refl);

// Game thread, every frame `controller`'s view is drawn from the eye: the
// player's pad crosshair goes where the shot lands, `x`/`y` (-1..1 across the
// window, x right and y up), and stays where it last was while `valid` is
// false. The crosshairs are looked for again on a timer while `onPad` says the
// player is on a pad, since the game builds new ones from time to time.
void Place(std::uintptr_t controller, bool onPad, bool valid, double x, double y);

// Game thread, in a frame `controller` is on a pad: whether the game shows them its pad crosshair.
bool Shown(std::uintptr_t controller);

// Game thread, the first frame `controller`'s view is the game's again: its
// crosshair goes back where the game lays it out.
void Release(std::uintptr_t controller);

}  // namespace uht::ascent::pad_crosshair

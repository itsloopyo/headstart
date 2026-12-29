// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

#include "basis.h"
#include "discovery.h"
#include "profile.h"
#include "trackers.h"

// The gs engine's view hook: Camera::SetTransform, composed only when the camera
// component system drives the player's camera. The pose goes into the arguments,
// never into the component or entity the system copies from, so steering, physics
// and the next frame all start from the clean camera.
namespace uht::saber::gs {

// Hooks SetTransform and the Wwise state setter. Throws naming what failed.
void Install(const DiscoveryResult& found, std::uintptr_t moduleBase, const profile::Profile& profile,
             view::Trackers& trackers);

// The player's camera as the game last had it, while the game drives it and no gate is closed. Any thread.
struct Live {
    basis::Basis clean{};
};
std::optional<Live> LiveView();

// Whether a camera is where the player's was last put for a headset: it or a copy of it. Any thread.
bool IsPlayers(const void* camera);

// Puts a camera object, or a copy of one, at `at` as the engine does, which works out the rest from its lens. It is not
// taken for the game's own doing.
void Place(void* camera, const basis::Basis& at);

}  // namespace uht::saber::gs

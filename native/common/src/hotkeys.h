// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "config.h"
#include "trackers.h"

namespace uht::hotkeys {

// Registers the config's key lists, starts polling, and applies
// edits to the config file as they land, the key lists included. The aim mode key is registered only
// where the game has an aiming test, and FirstPersonKey only with a
// `firstPerson` action, which switches the view between first person and the
// game's camera (the game's config must then come from GameDefaults with
// firstPerson set). `trackers` must outlive it.
void Register(const Config& config, view::Trackers& trackers, bool aiming, std::function<void()> firstPerson = {});

// Whether the key lists a game binds differ between two configs: the aim mode
// key only where it has aiming, FirstPersonKey only where it has first person.
bool KeysDiffer(const Config& a, const Config& b, bool aiming, bool firstPerson);

// After an edit to the config file: when a key list changed, polls the new
// lists from now on in place of the old ones. The watcher calls it; Register first.
void Rebind(const Config& config);

}  // namespace uht::hotkeys

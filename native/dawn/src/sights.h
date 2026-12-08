// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discover.h"

// The player's sights, read each frame off the player's stance state
// (discover.h Sights). The stance state object is learnt where the game
// enters or leaves an iron sight stance for the player's character; whether
// the sights are up is then the class that object has this frame, and the
// object must still lead to the player's ZPlayerCharacter. Every other
// character's stance is left alone.
namespace uht::dawn::sights {

void Install(std::uintptr_t moduleBase, const found::Sights& sights);

// Whether the player's sights are up or coming up this frame; false while the
// player's stance state is not known or does not read. Any thread.
bool Up();

// Drops the stance state learnt so far, for a load: the game builds its
// characters again. Any thread.
void Forget();

// How many times since Install another character's iron sight stance was
// entered or left, and how many times a stance's character did not read. Any
// thread.
unsigned long long OthersSeen();
unsigned long long UnreadSeen();

}  // namespace uht::dawn::sights

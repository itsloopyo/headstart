// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Whether The Darkness II's player is in the world with control. The game
// keeps no pointer to its player avatar that the backend has found, so a
// thread looks for it in the game's memory (by its class's vtable) whenever
// the one it knows has gone, which a load or a death does.
namespace uht::evolution::player {

enum class State {
    // No single player avatar with a player is found: the menus and loads in
    // the runs, the reload after the player dies, and while the look is under way.
    Absent,
    // The avatar hides its reticle, as on the floor at the start of Survive
    // The Hit until the player gets control (rig runs d16 and d17).
    Scripted,
    // The avatar's health is 0 or below.
    Dead,
    Playing,
};

void Start();

// Read from the game's memory now; safe from any thread.
State Now();

// Whether the player's posture modifiers have the bit the HUD script reads as
// zoomed (found::Player::posture), read now. Asked only once Now() has said
// Playing, so the avatar is not checked again: each check's reads ask the
// system about their page.
bool Zoomed();

}  // namespace uht::evolution::player

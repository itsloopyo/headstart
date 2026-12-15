// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

#include "discover.h"

// The local player's character and its bones, found by the game's own lookups (discover.h Player). First person, the
// aim state and the character's head all read through here.
namespace uht::frostbite::player {

// `module` is the exe's load address, `size` its image size.
void Install(std::uintptr_t module, std::size_t size, const found::Player& player);
bool Installed();

// The first player, or why there is none. Called under the view's lock only.
const char* Find(std::uintptr_t& player);

// The first player's character, or why there is none. Called under the view's lock only.
const char* Character(std::uintptr_t& character);

// The bones of the first player's animatable (the animatable moved by Player::boneBase), or why they are not read.
// Called under the view's lock only.
const char* Bones(std::uintptr_t& bones);

// The head bone's transform from the game's getter, 16 floats into `out`, or why it is not read. `bones` is what Bones
// gave this frame.
const char* HeadBone(std::uintptr_t bones, float* out);

}  // namespace uht::frostbite::player

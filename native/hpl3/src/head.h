// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "discovery.h"
#include "frame.h"
#include "profile.h"

// The character's own head, turned with the tracked head for the length of the
// game viewport's draw: the neck and head bones of the body entity the profile
// names, each about its own joint, so the body's shadow and reflection look
// where the view does. The bones get the game's own local matrices back after
// the draw, so nothing the game reads afterwards (the camera socket the eye is
// placed at, the bones the next tick animates from) has moved.
namespace uht::hpl3::head {

// Throws when the game does not register what bodies are found and turned with.
void Install(const Discovery& found, const Head& head);

// Before the draw: turns the body's neck and head in `map` when the body is the
// player's (its head within reach of `clean`'s eye).
void Apply(std::uintptr_t map, const CameraPose& clean, const CameraPose& drawn);
// After the draw: gives the bones their own matrices back.
void Restore();

}  // namespace uht::hpl3::head

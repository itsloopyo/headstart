// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discovery.h"
#include "profile.h"

// The combine engine's menu gate: the dialogs GUI_SYSTEM has open, told apart
// by their RTTI. Any open dialog whose class the profile's [dialogs] pass does
// not name holds the pose off. Not thread safe: the camera hook calls it under
// its own lock.
namespace uht::saber::combine::dialogs {

// Where GUI_SYSTEM and GUI_DIALOG are in the running module, and what the
// profile lets stay up. Called once, before HeldBy.
void Configure(const Discovery& found, std::uintptr_t moduleBase, const profile::Profile& profile);

// Empty when the pose may run, else why it is held. The list is walked at most
// once every 100 ms; between walks the last answer is given.
std::string HeldBy();

}  // namespace uht::saber::combine::dialogs

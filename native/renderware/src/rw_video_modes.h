// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "rw_profile.h"

// Windowed sizes in the video mode list of a game that asks for its mode in a
// dialog before it starts RenderWare (Manhunt). RenderWare's Direct3D 8 driver
// keeps one mode that is not exclusive: it draws into the game's window at the
// window's size. The dialog's list is the combo box whose entries each name
// the width and height of the mode their item data holds; each size the
// screen fits is added to it as that windowed mode, and when the player
// starts on one the game's window is given that client size first.
namespace uht::rw::video_modes {

void Start(const profile::VideoModes& modes);

// Whether the game has set its video mode, the dialog being closed.
bool ModeSet();

}  // namespace uht::rw::video_modes

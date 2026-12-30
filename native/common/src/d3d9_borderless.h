// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

// A game's exclusive fullscreen turned into a borderless window over its monitor, so that Alt+Tab and
// other windows work while it runs. The game's device is there before the backend is, so the change is
// made by a Reset: the device says it is lost and then that it has to be reset, the game lets go of what a Reset cannot keep and
// resets it as after any lost device, and that Reset is given a window's parameters. For a game whose
// loop does that, and which draws, tests and resets on the thread that has its window.
//
// The back buffer stays as the game made it, multisampled or not. One that is not the monitor's shape is
// shown with black beside it, in a window inside the game's own.
namespace uht::d3d9_borderless {

// How long a game has to ask after its device. Until the Reset nothing is drawn for 3D or VR.
inline constexpr ULONGLONG kAskForMs = 10000;

// Between two frames, on the thread that presents, once the game's loop runs: a film that is playing may
// end when the device says it is lost. Does nothing for a device that is in a window.
void Start(IDirect3DDevice9* device);
// As if the device had been made with `now`.
void Start(IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& now, ULONGLONG askForMs = kAskForMs);

// The window to hand Present in place of `window`, the one the game asked for. Called ahead of every
// Present: the first after a Reset is where the game's window is put over the monitor.
HWND Target(IDirect3DDevice9* device, HWND window) noexcept;

// Gives the finished picture the brightness that the game set for its fullscreen. The last thing drawn
// ahead of Present.
void Brighten(IDirect3DDevice9* device) noexcept;

}  // namespace uht::d3d9_borderless

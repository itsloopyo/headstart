// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <optional>

// ObsCure's fullscreen shown in a borderless window over its monitor instead
// of exclusive fullscreen, so Alt+Tab, the Windows key and other windows work
// while it runs. The game's device is made before the backend comes in, so it
// is switched by a Reset: the device reports itself lost once, the game's own
// lost-device path releases its resources and resets it, and that Reset is
// handed windowed parameters. The back buffer keeps the game's mode, so none
// of the game's sizes change, and is shown letterboxed in the window.
namespace uht::obscure::borderless {

// The render thread, once: hooks `device`'s TestCooperativeLevel and Reset.
// `beforeReset`, when given, runs first in every Reset of the device, for
// resources of ours a Reset can't keep; `afterReset` after each one that
// worked, for device state of ours a Reset put back to its defaults.
void Start(IDirect3DDevice9* device, void (*beforeReset)(), void (*afterReset)());

// Shows the frame in the borderless window, returning what Present did;
// nothing while the device is not in one, and the game presents as it always did.
std::optional<HRESULT> Present();

}  // namespace uht::obscure::borderless

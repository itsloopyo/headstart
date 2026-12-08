// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Dev builds only (UHT_DEV_INPUT). PrintWindow returns black for Prey's
// window, so a test reads frames from inside the game instead: each new number
// written to Shot.txt beside the DLL saves the next presented back buffer as
// Shot-<n>.bmp there.
namespace uht::cry::dev {

// Hooks IDXGISwapChain::Present. Logs and returns if it cannot.
void StartShots();

}  // namespace uht::cry::dev

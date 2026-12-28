// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

// Dev builds only (UHT_DEV_INPUT), for the combine engine on Direct3D 11
// (SnowRunner): each new number written to Shot.txt beside the DLL saves the
// next presented back buffer as Shot-<n>.bmp there, so a test reads frames from
// inside the game whatever PrintWindow returns. After native/cry's
// cry_dev_shot.cpp. It goes in only where Shot.txt is there from the start: its
// hook on Present keeps the overlay's out, and with it 3D and VR.
namespace uht::saber::combine::dev {

// Hooks IDXGISwapChain::Present. Logs and returns if it cannot.
void StartDxgiShots();

}  // namespace uht::saber::combine::dev

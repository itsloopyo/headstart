// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <windows.h>
#define CINTERFACE
#include <d3d9.h>
#undef CINTERFACE

// Dev builds only (UHT_DEV_INPUT). PrintWindow returns black for MudRunner's
// window, so a test reads frames from inside the game instead: each new number
// written to Shot.txt beside the DLL saves the next presented back buffer as
// Shot-<n>.bmp there. The log also gets the frame rate every 10 s.
namespace uht::saber::combine::dev {

// Hooks Direct3D 9's Present, found through a throwaway device. Logs and
// returns if it cannot.
void StartShots();

}  // namespace uht::saber::combine::dev

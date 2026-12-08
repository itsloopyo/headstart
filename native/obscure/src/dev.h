// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

// Dev builds only (UHT_DEV_INPUT): the frame as presented, saved as
// CameraUnlockFrame.bmp beside the DLL whenever CameraUnlockFrame.request
// appears there, and CameraUnlockPeek.request answered in CameraUnlockPeek.txt.
namespace uht::obscure::dev {

// Hooks IDirect3DDevice9::Present (the game's device exists by the time the
// backend is in, so the slot is read from a throwaway device) and starts the peek.
void StartDevHooks(const std::wstring& dir);

}  // namespace uht::obscure::dev

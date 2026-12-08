// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

namespace uht::dev {

// Dev builds only (UHT_DEV_INPUT): with CameraUnlockInput.txt beside the DLL,
// the game takes its keyboard and mouse from that command file instead of the
// real devices, so a test session can drive it from the background. Call after
// MinHook is initialised and before the hotkeys start.
void StartIsolatedInputIfAsked(const std::wstring& dir);

// A SetCursorPos from the game or the backend moves the script's cursor, for a
// backend that holds the cursor where a crosshair drawn at it has to land.
void LetGameMoveScriptedCursor();

}  // namespace uht::dev

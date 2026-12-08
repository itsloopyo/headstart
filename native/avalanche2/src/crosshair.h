// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include "avalanche2_math.h"
#include "discover.h"

// The HUD's crosshair (the Anark node aim_new), moved onto where the clean aim
// lands in the drawn view. The HUD's script sets only the crosshair's depth
// each frame, from Player:GetCrosshairDepth, so the position change that
// follows the depth's read on the same thread is the crosshair's. The depth's
// read is watched with a debug register breakpoint and the change is met in
// CVector3::INotify, whose vtable slots are swapped: the backend leaves the
// game's code unchanged.
namespace uht::avalanche2::crosshair {

// The eye and forward the main camera's update last drew from, the clean ones
// under them, and when (GetTickCount64, stamped by SetDrawn).
struct Drawn {
    bool posed = false;
    V3 eye, forward;
    V3 cleanEye, cleanForward;
    ULONGLONG atMs = 0;
};

// Set from the camera's update each frame.
void SetDrawn(const Drawn& drawn);

// Swaps every INotify slot 1 found and puts the breakpoint on the depth's
// read. Throws, with no slot swapped, when a slot holds something else.
void Install(const found::Crosshair& crosshair, const found::Player& player, const found::Manager& manager);

}  // namespace uht::avalanche2::crosshair

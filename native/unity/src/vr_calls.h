// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "mono_api.h"

// UniversalHeadTracking.Unity.Vr's internal calls: the player's head inside the game (native/common vr/).
namespace uht::unity::vr_calls {

// `standAside` is run on the render thread before the first picture for a headset is drawn: the 3D presenter
// puts what it draws in the same block, and has to be done with it.
void Register(const mono::Api& api, void (*standAside)());

// Pictures for a headset are going out, or on their way. The render thread's to ask.
bool Showing();

}  // namespace uht::unity::vr_calls

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "mono_api.h"

// UniversalHeadTracking.Unity.Vr's internal calls: the player's head inside the game (native/common unity_vr_frames.h).
namespace uht::unity::vr_calls {

void Register(const mono::Api& api);

}  // namespace uht::unity::vr_calls

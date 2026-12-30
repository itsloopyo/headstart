// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>

namespace uht::vr {

// Whether a VR headset is up for this game, for what is asked without a headset::Headset at hand. Written by the Headset,
// and in an IL2CPP Unity game by its gates. The host for Mono games has Gates.InHeadset for it.
inline std::atomic<bool> gHeadsetUp{false};

}  // namespace uht::vr

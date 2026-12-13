// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/unreal/ue_math.h>

namespace uht::view {

// The view the render hook last handed out on the calling thread, head pose and all. The engine
// projects through the view it has just asked for, so code around a projection reads here the view
// it went through, on whichever thread it ran.
struct GivenView {
    bool valid = false;
    ::cameraunlock::unreal::FVector location{};
    ::cameraunlock::unreal::FRotator rotation{};
};

inline thread_local GivenView t_givenView;

}  // namespace uht::view

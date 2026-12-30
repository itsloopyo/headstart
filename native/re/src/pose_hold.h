// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "profile_shared.h"

namespace uht::re {

// Why the pose is held, empty while it is not. `first` is first person's answer where that was asked for, and `ask` asks
// the gates for the pose. In a VR headset the pose is held by all that holds first person, whatever CutsceneTracking says:
// a cutscene's camera cuts and moves by itself, and would carry a player who stands inside the game along. Held, they see
// the cutscene on a flat screen.
template <class Ask>
std::string PoseHeldBy(const std::optional<::uht::profile::FirstPersonAnswer>& first, bool inHeadset, Ask ask) {
    std::string why = first && first->standsForPose ? first->held : ask();
    if (why.empty() && inHeadset && first) why = first->held;
    return why;
}

}  // namespace uht::re

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <optional>
#include <string>

#include "check.h"
#include "pose_hold.h"

using uht::profile::FirstPersonAnswer;
using uht::re::PoseHeldBy;

// With CutsceneTracking on the gates let the pose through a cutscene. A player in a VR headset then stood on the cutscene's
// own camera in Resident Evil 2, and went with its every cut and turn.
void RunPoseHoldTests() {
    const auto lifted = [] { return std::string{}; };
    const auto held = [] { return std::string("a cut scene"); };
    const std::optional<FirstPersonAnswer> cutscene = FirstPersonAnswer{"a cut scene", false};
    CHECK(PoseHeldBy(cutscene, true, lifted) == "a cut scene");
    CHECK(PoseHeldBy(cutscene, false, lifted).empty());
    CHECK(PoseHeldBy(cutscene, true, held) == "a cut scene" && PoseHeldBy(cutscene, false, held) == "a cut scene");

    // A conversation never holds first person, so the setting alone decides.
    const std::optional<FirstPersonAnswer> conversation = FirstPersonAnswer{"", false};
    CHECK(PoseHeldBy(conversation, true, lifted).empty());
    CHECK(PoseHeldBy(conversation, true, [] { return std::string("a conversation"); }) == "a conversation");

    // The gates are asked once where one answer does for both.
    int asked = 0;
    const auto counts = [&asked] { return ++asked, std::string("asked again"); };
    CHECK(PoseHeldBy(FirstPersonAnswer{"a menu screen", true}, true, counts) == "a menu screen");
    CHECK(PoseHeldBy(FirstPersonAnswer{"", true}, true, counts).empty() && asked == 0);
    CHECK(PoseHeldBy(std::nullopt, false, counts) == "asked again" && asked == 1);
}

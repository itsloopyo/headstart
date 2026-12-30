// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "check.h"

void RunProfileTests();
void RunFrameTests();
void RunLayoutTests();
void RunHiddenMeshTests();
void RunLookTests();
void RunEyesTests();
void RunEyePairTests();
void RunLayerTurnsTests();
void RunHudCoverTests();
void RunHeadsetEffectsTests();
void RunRayTracingTests();
void RunOffCentreTests();
void RunPoseHoldTests();

int main() {
    uht::test::Run("RunProfileTests", [] { RunProfileTests(); });
    uht::test::Run("RunFrameTests", [] { RunFrameTests(); });
    uht::test::Run("RunLayoutTests", [] { RunLayoutTests(); });
    uht::test::Run("RunHiddenMeshTests", [] { RunHiddenMeshTests(); });
    uht::test::Run("RunLookTests", [] { RunLookTests(); });
    uht::test::Run("RunEyesTests", [] { RunEyesTests(); });
    uht::test::Run("RunEyePairTests", [] { RunEyePairTests(); });
    uht::test::Run("RunLayerTurnsTests", [] { RunLayerTurnsTests(); });
    uht::test::Run("RunHudCoverTests", [] { RunHudCoverTests(); });
    uht::test::Run("RunHeadsetEffectsTests", [] { RunHeadsetEffectsTests(); });
    uht::test::Run("RunRayTracingTests", [] { RunRayTracingTests(); });
    uht::test::Run("RunOffCentreTests", [] { RunOffCentreTests(); });
    uht::test::Run("RunPoseHoldTests", [] { RunPoseHoldTests(); });
    return uht::test::Tally();
}

// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "carried.h"

#include "carried_parts.h"

namespace uht::lithtech::carried {

void Install(const Engine& engine, const Profile& profile, const std::vector<Module>& gameModules, double lightMultiplier) {
    InstallLight(engine, profile, gameModules, lightMultiplier);
    InstallHead(engine, profile);
}

void Apply(lt::Object camera, const lt::RigidTransform& clean, const lt::RigidTransform& drawn,
           const std::optional<pose::HeadPose>& head) {
    TurnLights(camera, clean, drawn);
    ApplyHead(clean, head);
}

void Restore() {
    NoteSceneThread();
    RestoreLights();
    RestoreHead();
}

void StandDown() { StandDownHead(); }

}  // namespace uht::lithtech::carried

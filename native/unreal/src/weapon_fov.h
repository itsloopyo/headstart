// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <stdexcept>
#include <string>

#include "profile.h"

namespace uht::weapon {

// What UE4 and UE5 can do with a [weapon] section: one skeletal mesh, turned in
// its bones (weapon_pose.h), with the bone its camera hangs from named.
inline void CheckUe4(const profile::Weapon& w, const std::string& source) {
    if (w.narrowsWithZoom)
        throw std::runtime_error("profile " + source + ": [weapon] narrows_with_zoom = true is UE3's; on UE4 and UE5 the "
                                 "weapon's FOV is read each frame as the game sets it");
    if (w.fovScale || w.fovAspect > 0)
        throw std::runtime_error("profile " + source + ": [weapon] fov_scale and fov_aspect are UE3's");
    if (w.parts.size() != 1)
        throw std::runtime_error("profile " + source + ": [weapon] on UE4 and UE5 turns one skeletal mesh, the one the "
                                 "weapon hangs from; parts names " + std::to_string(w.parts.size()));
    if (w.viewBone.empty())
        throw std::runtime_error("profile " + source + ": [weapon] on UE4 and UE5 needs view_bone, the bone of the mesh "
                                 "the game's camera hangs from, or the camera turns with the weapon");
}

}  // namespace uht::weapon

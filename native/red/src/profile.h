// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "profile_shared.h"
#include "red_path.h"

// A REDengine game's profile: the shared sections, with paths in red_path.h's
// terms, and the lean's collision.
namespace uht::red::profile {

// What the lean is kept out of: the game's collision groups by name, cast one
// by one from the clean eye, the nearest hit counting. [collision] groups
// replaces the engine's four. While every seated_when path reads true and no
// seated_unless path does (seated in a vehicle with its own camera on the
// eye), seated_groups are cast instead: there the eye starts inside the
// vehicle's own hull, and a group that holds the hull blocks every lean at
// once.
struct LeanGroups {
    std::vector<std::string> groups = {"Static", "Terrain", "Dynamic", "Vehicle"};
    std::vector<path::Path> seatedWhen;
    std::vector<path::Path> seatedUnless;
    std::vector<std::string> seatedGroups;
};

struct Profile : uht::profile::Shared<path::Path> {
    uht::profile::CollisionShared collision;
    LeanGroups lean;
    // [vr] eye_raise_m: how far over the game's camera the player's eyes are in a headset, but while one of eye_raise_unless
    // reads true, the player is in a vehicle or aims down the sights. The aim stays the camera's.
    double eyeRaiseM = 0;
    std::vector<path::Path> eyeRaiseUnless;
};

// The groups the lean is cast against, seated or not.
const std::vector<std::string>& LeanGroupsFor(const LeanGroups& lean, bool seated);

// Parses one profile's text; `source` names it in errors. Throws on a key,
// section or value it does not know.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe names
// `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::red::profile
